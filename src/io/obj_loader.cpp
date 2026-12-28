// obj_loader.cpp — tinyobjloader üzerine güvenli OBJ okuyucu.
// Dosya güvenilmez girdi sayılır: boyut sınırları, indeks doğrulaması ve sonlu sayı
// (NaN/Inf olmayan) kontrolü burada yapılır; bozuk dosya yarım değil BOŞ sonuç döner.
// Çokgenler üçgen yelpazesine bölünür, köşeler malzeme kimliğine göre kovalara ayrılır.
#define TINYOBJLOADER_IMPLEMENTATION
#include "tiny_obj_loader.h"

#include "io/obj_loader.h"
#include "core/math/float_bits.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include <algorithm>
#include <unordered_map>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace photon {
namespace {

// ponytail: ceiling — 512MB per input, 50M source verts, 50M triangles.
// A bigger mesh needs a streaming loader, not a larger alloc.
constexpr uintmax_t kMaxObjFileBytes = 512ull * 1024ull * 1024ull;
constexpr size_t kMaxObjVertices = 50'000'000;
constexpr size_t kMaxObjTriangles = 50'000'000;
constexpr size_t kMaxObjCorners = kMaxObjTriangles * 3;

bool regularFileWithin(const std::filesystem::path& p, uintmax_t cap) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec) || ec) return false;
    auto sz = std::filesystem::file_size(p, ec);
    return !ec && sz <= cap;
}

// tinyobjloader MTL dosyasını kendisi açar. Bu yüzden "mtllib" satırları önceden taranır ve
// başvurulan her MTL'nin de normal dosya ve boyut sınırı içinde olduğu doğrulanır.
bool objInputsOk(const std::filesystem::path& objPath) {
    if (!regularFileWithin(objPath, kMaxObjFileBytes)) return false;
    std::ifstream in(objPath);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        size_t i = 0;
        while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i + 6 > line.size() || line.compare(i, 6, "mtllib") != 0) continue;
        size_t j = i + 6;
        if (j >= line.size() || !std::isspace(static_cast<unsigned char>(line[j]))) continue;
        while (j < line.size()) {
            while (j < line.size() && std::isspace(static_cast<unsigned char>(line[j]))) ++j;
            if (j >= line.size()) break;
            size_t k = j;
            while (k < line.size() && !std::isspace(static_cast<unsigned char>(line[k]))) ++k;
            std::filesystem::path mtl(line.substr(j, k - j));
            if (mtl.is_relative()) mtl = objPath.parent_path() / mtl;
            std::error_code ec;
            if (std::filesystem::exists(mtl, ec) && !regularFileWithin(mtl, kMaxObjFileBytes)) return false;
            j = k;
        }
    }
    return true;
}

// İndeks → dizi elemanı erişimi güvenli mi: negatif değil, sınırın altında ve
// [index·comps, index·comps + comps) aralığı kaynak dizinin içinde. (tinyobj OBJ'nin göreli
// negatif indekslerini zaten mutlağa çevirir; burada negatif = eksik/bozuk demektir.)
bool indexElemOk(int index, size_t cap, int comps, size_t srcSize) {
    if (index < 0 || comps <= 0) return false;
    size_t i = static_cast<size_t>(index);
    if (i >= cap) return false;
    size_t base = i * static_cast<size_t>(comps);
    return base + static_cast<size_t>(comps) <= srcSize;
}

/// MTL'deki doku adını dosyaya çevirir: OBJ'nin klasörüne göre; Windows'tan gelen ters eğik
/// çizgiler düzeltilir; verilen alt klasör yoksa yalnız dosya adı OBJ'nin yanında aranır
/// (başka makineden taşınmış modellerde mutlak yollar sık görülür). Bulunamazsa boş.
std::string resolveMtlTexture(std::string name, const std::filesystem::path& baseDir) {
    if (name.empty()) return {};
    std::replace(name.begin(), name.end(), '\\', '/');
    const std::filesystem::path file = pathFromUtf8(name);
    std::error_code ec;
    for (const std::filesystem::path& candidate :
         {file.is_absolute() ? file : baseDir / file, baseDir / file.filename()}) {
        if (std::filesystem::is_regular_file(candidate, ec) && !ec) return pathToUtf8(candidate);
        if (std::string p = pathToUtf8(candidate); isUdimPattern(p) && !udimFiles(p).empty()) return p;
    }
    return {};
}

/// map_Bump hem gri kabartma haritası hem (Blender'ın yazdığı gibi) teğet uzayı normal haritası
/// için kullanılır. Normal haritasının ortalaması mavimsidir (≈ 0.5, 0.5, 1); kabartma gridir.
bool looksLikeNormalMap(const std::string& file) {
    const std::vector<std::string> files = textureFiles(file);
    const auto img = files.empty() ? std::nullopt : loadImageLDR(files.front(), TextureEncoding::Linear);
    if (!img || img->width() <= 0 || img->height() <= 0) return false;
    double r = 0.0, g = 0.0, b = 0.0;
    const int stepX = std::max(1, img->width() / 64), stepY = std::max(1, img->height() / 64);
    int n = 0;
    for (int y = 0; y < img->height(); y += stepY)
        for (int x = 0; x < img->width(); x += stepX) {
            const Color3f c = img->getPixel(x, y);
            r += c.r;
            g += c.g;
            b += c.b;
            ++n;
        }
    r /= n;
    g /= n;
    b /= n;
    return b > 0.7 && b > r + 0.15 && b > g + 0.15;
}

/// MTL → motor malzemesi (F4.17). Eskiden yalnız Kd okunup Lambertian kuruluyordu: parlaklık,
/// dokular, saydamlık ve ışıma kayboluyor, sonuç arayüzde düzenlenemiyordu.
///
/// - PBR uzantısı (Pr/Pm/Pc…, Blender ve çoğu güncel dışa aktarıcı) varsa doğrudan kullanılır.
/// - Yoksa Blinn–Phong: üs Ns → GGX α = √(2/(Ns+2)); motorun pürüzlülüğü algısaldır (α = r²).
///   Ks'nin parlaklığı speküler ağırlığıdır (Blender'ın yazdığı 0.5 = F0 %4).
/// - illum 4/6/7/9 (cam / kırılma) → Dielectric(Ni), renk Tf ya da Kd.
/// - d < 1 ve map_d → opaklık; Ke ve map_Ke → ışıma.
std::shared_ptr<Material> materialFromMtl(const tinyobj::material_t& m, const std::filesystem::path& baseDir) {
    const auto col = [](const tinyobj::real_t* c) {
        return Color3f(static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2])).clamp(0.0f, 1e6f);
    };
    const Color3f kd = col(m.diffuse).clamp(0.0f, 1.0f);
    const float ior = std::isfinite(m.ior) && m.ior > 1.0f ? static_cast<float>(m.ior) : 1.5f;
    const float dissolve = std::isfinite(m.dissolve) ? std::clamp(static_cast<float>(m.dissolve), 0.0f, 1.0f) : 1.0f;

    const bool hasPbr = m.roughness > 0.0f || m.metallic > 0.0f || !m.roughness_texname.empty() ||
                        !m.metallic_texname.empty() || m.clearcoat_thickness > 0.0f || m.sheen > 0.0f;
    float roughness;
    if (hasPbr) {
        roughness = std::clamp(static_cast<float>(m.roughness), 0.0f, 1.0f);
    } else {
        const float ns = std::isfinite(m.shininess) ? std::max(0.0f, static_cast<float>(m.shininess)) : 0.0f;
        roughness = std::clamp(std::pow(2.0f / (ns + 2.0f), 0.25f), 0.0f, 1.0f);
    }

    if (m.illum == 4 || m.illum == 6 || m.illum == 7 || m.illum == 9) {
        // Tf verilmişse (1,1,1'den farklı) camın rengi odur; yoksa Kd (siyah Kd beyaz cam sayılır).
        Color3f tint = col(m.transmittance).clamp(0.0f, 1.0f);
        if (tint.isBlack() || (tint.r > 0.999f && tint.g > 0.999f && tint.b > 0.999f))
            tint = kd.isBlack() ? Color3f(1.0f) : kd;
        return std::make_shared<Dielectric>(std::clamp(ior, 1.0001f, 3.0f), tint, roughness <= 0.1f ? 0.0f : roughness);
    }

    const float metallic = hasPbr ? std::clamp(static_cast<float>(m.metallic), 0.0f, 1.0f) : 0.0f;
    const Color3f ks = col(m.specular);
    const float specular = hasPbr ? 0.5f : std::clamp(ks.luminance(), 0.0f, 1.0f);
    auto d = std::make_shared<DisneyMaterial>(kd, metallic, std::max(0.001f, roughness), specular);
    if (hasPbr) {
        if (m.clearcoat_thickness > 0.0f) {
            d->setClearCoat(std::clamp(static_cast<float>(m.clearcoat_thickness), 0.0f, 1.0f));
            d->setClearCoatRoughness(std::clamp(static_cast<float>(m.clearcoat_roughness), 0.0f, 1.0f));
        }
        if (m.sheen > 0.0f) d->setSheen(std::clamp(static_cast<float>(m.sheen), 0.0f, 1.0f));
        if (m.anisotropy > 0.0f) d->setAnisotropy(std::clamp(static_cast<float>(m.anisotropy), 0.0f, 1.0f));
    }
    if (m.ior > 1.0f && std::isfinite(m.ior)) d->setIor(ior);

    if (const std::string f = resolveMtlTexture(m.diffuse_texname, baseDir); !f.empty()) {
        d->setAlbedoMap(f);
        // Blender, dokulu malzemede Kd'yi çoğu zaman 0.8 gri yazar; doku rengin kendisidir.
        d->setBaseColor(Color3f(1.0f));
    }
    std::string normalFile = resolveMtlTexture(m.normal_texname, baseDir);
    if (normalFile.empty()) {
        const std::string bump = resolveMtlTexture(m.bump_texname, baseDir);
        if (!bump.empty() && looksLikeNormalMap(bump)) {
            normalFile = bump;
        } else if (!bump.empty()) {
            PbrMaps maps = d->pbrMaps(); // gri kabartma
            maps.bump.path = bump;
            d->setPbrMaps(maps);
        }
    }
    if (!normalFile.empty()) d->setNormalMap(normalFile);
    if (const std::string f = resolveMtlTexture(m.roughness_texname, baseDir); !f.empty()) d->setRoughnessMap(f);
    if (const std::string f = resolveMtlTexture(m.metallic_texname, baseDir); !f.empty()) d->setMetalnessMap(f);

    if (const std::string f = resolveMtlTexture(m.alpha_texname, baseDir); !f.empty()) d->setOpacityMap(f);
    if (dissolve < 1.0f) d->setOpacity(dissolve);

    const Color3f ke = col(m.emission);
    const std::string emitFile = resolveMtlTexture(m.emissive_texname, baseDir);
    if (!ke.isBlack()) d->setEmission(ke);
    if (!emitFile.empty()) {
        if (ke.isBlack()) d->setEmission(Color3f(1.0f));
        d->setEmissionMap(emitFile);
    }
    // disp / map_Disp: yükseklik haritası → yer değiştirme (genlik malzeme ayarlarından verilir).
    if (const std::string f = resolveMtlTexture(m.displacement_texname, baseDir); !f.empty()) d->setDisplacementMap(f);
    return d;
}

} // namespace

ObjLoadResult ObjLoader::load(const std::string& path, const Material* defaultMaterial) {
    if (!objInputsOk(path)) {
        std::cerr << "OBJ Loader Error: missing or oversized file: " << path << std::endl;
        return {};
    }

    tinyobj::attrib_t attrib;
    std::vector<tinyobj::shape_t> shapes;
    std::vector<tinyobj::material_t> materials;
    std::string warn, err;

    std::filesystem::path baseDirPath = std::filesystem::path(path).parent_path();
    std::string baseDir = baseDirPath.string();
    // triangulate=false so n-gons reach the fan below instead of being pre-split and the fv!=3 drop.
    bool ret = tinyobj::LoadObj(&attrib, &shapes, &materials, &warn, &err, path.c_str(),
                                baseDir.empty() ? nullptr : baseDir.c_str(), false);

    if (!warn.empty()) {
        std::clog << "OBJ Loader Warning: " << warn << std::endl;
    }
    if (!err.empty()) {
        std::cerr << "OBJ Loader Error: " << err << std::endl;
    }

    ObjLoadResult result;
    if (!ret) return result;

    if (attrib.vertices.size() / 3 > kMaxObjVertices
        || attrib.normals.size() / 3 > kMaxObjVertices
        || attrib.texcoords.size() / 2 > kMaxObjVertices) {
        std::cerr << "OBJ Loader Error: vertex count exceeds limit" << std::endl;
        return {};
    }

    size_t triCount = 0;
    size_t cornerCount = 0;
    std::unordered_map<int, std::shared_ptr<Material>> mtlMaterials; // MTL sırası → paylaşılan malzeme
    const std::filesystem::path mtlDir = std::filesystem::path(pathFromUtf8(path)).parent_path();

    for (const auto& shape : shapes) {
        // Bir OBJ şekli birden çok "usemtl" içerebilir. Her malzeme kimliği için ayrı bir kova
        // (konum/normal/uv/indeks) tutulur; sonunda her kova ayrı bir TriangleMesh olur.
        struct Bucket {
            int matId = -1;
            std::vector<Vec3f> positions;
            std::vector<Vec3f> normals;
            std::vector<Vec2f> uvs;
            std::vector<uint32_t> indices;
        };
        std::vector<Bucket> buckets;
        auto bucketFor = [&](int matId) -> Bucket& {
            for (auto& b : buckets) {
                if (b.matId == matId) return b;
            }
            buckets.push_back(Bucket{matId, {}, {}, {}, {}});
            return buckets.back();
        };

        size_t index_offset = 0;
        for (size_t f = 0; f < shape.mesh.num_face_vertices.size(); f++) {
            size_t fv = size_t(shape.mesh.num_face_vertices[f]);
            if (index_offset > shape.mesh.indices.size()
                || fv > shape.mesh.indices.size() - index_offset) {
                std::cerr << "OBJ Loader Error: face index out of range" << std::endl;
                return {};
            }
            if (fv < 3) {
                index_offset += fv;
                continue;
            }
            // n köşeli yüz yelpazeyle n-2 üçgen verir. Sınır "a > max - b" biçiminde, yani
            // toplamadan ÖNCE çıkarmayla denetlenir; böylece size_t taşması hiç oluşmaz.
            size_t addTris = fv - 2;
            if (addTris > kMaxObjTriangles || triCount > kMaxObjTriangles - addTris
                || addTris > kMaxObjCorners / 3
                || cornerCount > kMaxObjCorners - addTris * 3) {
                std::cerr << "OBJ Loader Error: triangle count exceeds limit" << std::endl;
                return {};
            }
            triCount += addTris;
            cornerCount += addTris * 3;

            int matId = (f < shape.mesh.material_ids.size()) ? shape.mesh.material_ids[f] : -1;
            Bucket& bucket = bucketFor(matId);
            auto pushVert = [&](const tinyobj::index_t& idx) -> bool {
                if (!indexElemOk(idx.vertex_index, kMaxObjVertices, 3, attrib.vertices.size()))
                    return false;
                size_t vi = static_cast<size_t>(idx.vertex_index);
                float x = attrib.vertices[3 * vi + 0];
                float y = attrib.vertices[3 * vi + 1];
                float z = attrib.vertices[3 * vi + 2];
                if (!finite3(x, y, z)) return false;
                bucket.positions.push_back(Vec3f(x, y, z));
                // Normal yoksa dizi boş kalır; TriangleMesh o zaman normalleri üçgenlerden kendisi
                // hesaplar. Köşeler paylaşılmadığı için sonuç düz (faceted) gölgelemedir.
                if (idx.normal_index >= 0) {
                    if (!indexElemOk(idx.normal_index, kMaxObjVertices, 3, attrib.normals.size()))
                        return false;
                    size_t ni = static_cast<size_t>(idx.normal_index);
                    float nx = attrib.normals[3 * ni + 0];
                    float ny = attrib.normals[3 * ni + 1];
                    float nz = attrib.normals[3 * ni + 2];
                    if (!finite3(nx, ny, nz)) return false;
                    bucket.normals.push_back(Vec3f(nx, ny, nz));
                }
                if (idx.texcoord_index >= 0) {
                    if (!indexElemOk(idx.texcoord_index, kMaxObjVertices, 2, attrib.texcoords.size()))
                        return false;
                    size_t ti = static_cast<size_t>(idx.texcoord_index);
                    float u = attrib.texcoords[2 * ti + 0];
                    float v = attrib.texcoords[2 * ti + 1];
                    if (!finiteFloat(u) || !finiteFloat(v)) return false;
                    // OBJ puts v = 0 at the bottom of the image; Image rows start at the top.
                    // (glTF'te v=0 zaten görüntünün üstüdür; gltf_loader bu yüzden v'yi çevirmez.)
                    bucket.uvs.push_back(Vec2f(u, 1.0f - v));
                }
                // Köşeler kaynaklanmaz (weld yok), her köşe ayrı kopyalanır: OBJ'de konum/normal/uv
                // indeksleri birbirinden bağımsız olduğu için en basit doğru yol bu. Bedeli bellek.
                bucket.indices.push_back(static_cast<uint32_t>(bucket.indices.size()));
                return true;
            };
            // ponytail: fan from vertex 0. Concave faces need an ear clip, not this.
            for (size_t i = 1; i + 1 < fv; ++i) {
                if (index_offset + i + 1 >= shape.mesh.indices.size()) return {};
                if (!pushVert(shape.mesh.indices[index_offset])
                    || !pushVert(shape.mesh.indices[index_offset + i])
                    || !pushVert(shape.mesh.indices[index_offset + i + 1])) {
                    std::cerr << "OBJ Loader Error: index out of range or non-finite position" << std::endl;
                    return {};
                }
            }
            index_offset += fv;
        }

        // MTL malzemesi materialFromMtl ile çevrilir; aynı malzemeyi kullanan parçalar onu paylaşır.
        // owned boşsa mesh çağıranın varsayılan malzemesini kullanır (materials, meshes'e paralel).
        size_t filled = 0;
        for (const auto& bucket : buckets) filled += bucket.positions.empty() ? 0 : 1;
        for (auto& bucket : buckets) {
            if (bucket.positions.empty()) continue;
            std::shared_ptr<Material> owned;
            const Material* matPtr = defaultMaterial;
            std::string mtlName;
            if (bucket.matId >= 0 && bucket.matId < static_cast<int>(materials.size())) {
                const auto& mtl = materials[static_cast<size_t>(bucket.matId)];
                std::shared_ptr<Material>& shared = mtlMaterials[bucket.matId];
                if (!shared) shared = materialFromMtl(mtl, mtlDir);
                owned = shared;
                matPtr = owned.get();
                mtlName = mtl.name;
            }
            std::string partName = shape.name;
            if (filled > 1 && !mtlName.empty()) partName = partName.empty() ? mtlName : partName + " · " + mtlName;
            result.names.push_back(partName);
            result.materialNames.push_back(mtlName);
            result.materials.push_back(owned);
            result.meshes.push_back(std::make_shared<TriangleMesh>(
                bucket.positions, bucket.normals, bucket.uvs, bucket.indices, matPtr));
        }
    }

    return result;
}

} // namespace photon
