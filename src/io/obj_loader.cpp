// obj_loader.cpp — tinyobjloader üzerine güvenli OBJ okuyucu.
// Dosya güvenilmez girdi sayılır: boyut sınırları, indeks doğrulaması ve sonlu sayı
// (NaN/Inf olmayan) kontrolü burada yapılır; bozuk dosya yarım değil BOŞ sonuç döner.
// Çokgenler üçgen yelpazesine bölünür, köşeler malzeme kimliğine göre kovalara ayrılır.
#define TINYOBJLOADER_IMPLEMENTATION
#include "tiny_obj_loader.h"

#include "io/obj_loader.h"
#include "core/math/float_bits.h"
#include "core/platform/path.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include <algorithm>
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

std::string resolveMtlTexture(const std::string& raw, const std::filesystem::path& baseDir) {
    if (raw.empty()) return {};
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string norm = raw;
    for (char& c : norm)
        if (c == '\\') c = '/';
    const fs::path p = pathFromUtf8(norm);
    if (p.is_absolute() && fs::is_regular_file(p, ec)) return pathToUtf8(p);
    if (!baseDir.empty()) {
        const fs::path rel = baseDir / p;
        if (fs::is_regular_file(rel, ec)) return pathToUtf8(rel);
        const fs::path baseOnly = baseDir / p.filename();
        if (fs::is_regular_file(baseOnly, ec)) return pathToUtf8(baseOnly);
    }
    return {};
}

/// Wavefront MTL + PBR uzantıları → DisneyMaterial / Dielectric (F4.17).
std::shared_ptr<Material> buildMtlMaterial(const tinyobj::material_t& mtl, const std::filesystem::path& baseDir) {
    const Color3f kd = Color3f(mtl.diffuse[0], mtl.diffuse[1], mtl.diffuse[2]).clamp(0.0f, 1.0f);
    const Color3f ks = Color3f(mtl.specular[0], mtl.specular[1], mtl.specular[2]).clamp(0.0f, 1.0f);
    const Color3f ke = Color3f(std::max(0.0f, mtl.emission[0]),
                               std::max(0.0f, mtl.emission[1]),
                               std::max(0.0f, mtl.emission[2]));
    const Color3f tf = Color3f(mtl.transmittance[0], mtl.transmittance[1], mtl.transmittance[2]).clamp(0.0f, 1.0f);

    const float dissolve = std::clamp(static_cast<float>(mtl.dissolve), 0.0f, 1.0f);
    const float ior = (mtl.ior > 1.0001f && std::isfinite(mtl.ior)) ? static_cast<float>(mtl.ior) : 1.5f;
    const float metallic = std::clamp(static_cast<float>(mtl.metallic), 0.0f, 1.0f);
    const float ksMax = std::max({ks.r, ks.g, ks.b});

    // Pürüzlülük: önce açık Pr (PBR), yoksa Ns (Phong üssü → Beckmann α = √(2/(Ns+2)) → GGX √α).
    float roughness = 0.65f;
    if (mtl.roughness > 0.0f) {
        roughness = std::clamp(static_cast<float>(mtl.roughness), 0.02f, 1.0f);
    } else if (mtl.shininess > 1.0f) {
        const float ns = std::clamp(static_cast<float>(mtl.shininess), 1.0f, 10000.0f);
        roughness = std::clamp(std::sqrt(std::sqrt(2.0f / (ns + 2.0f))), 0.02f, 1.0f);
    } else if (ksMax < 1e-4f && metallic < 1e-4f) {
        roughness = 0.9f;
    }

    const std::string albedoTex = resolveMtlTexture(mtl.diffuse_texname, baseDir);
    const std::string normalTex = !mtl.normal_texname.empty()
                                      ? resolveMtlTexture(mtl.normal_texname, baseDir)
                                      : resolveMtlTexture(mtl.bump_texname, baseDir);
    const std::string roughTex = !mtl.roughness_texname.empty()
                                     ? resolveMtlTexture(mtl.roughness_texname, baseDir)
                                     : resolveMtlTexture(mtl.specular_highlight_texname, baseDir);
    const std::string metalTex = resolveMtlTexture(mtl.metallic_texname, baseDir);
    const std::string opacityTex = resolveMtlTexture(mtl.alpha_texname, baseDir);
    const std::string emitTex = resolveMtlTexture(mtl.emissive_texname, baseDir);
    const std::string dispTex = resolveMtlTexture(mtl.displacement_texname, baseDir);

    // Saf dielektrik cam (illum 4/6/7 + saydam + dokusuz + metalik değil)
    const bool glassIllum = (mtl.illum == 4 || mtl.illum == 6 || mtl.illum == 7);
    if (glassIllum && dissolve <= 0.2f && albedoTex.empty() && opacityTex.empty() && metallic < 0.05f && ke.isBlack()) {
        Color3f tint = !tf.isBlack() ? tf : (!kd.isBlack() ? kd : Color3f(1.0f));
        return std::make_shared<Dielectric>(ior, tint, mtl.roughness > 0.0f || mtl.shininess > 1.0f ? roughness : 0.0f);
    }

    Color3f baseColor = kd;
    if (baseColor.isBlack() && !albedoTex.empty()) baseColor = Color3f(1.0f);

    float specular = 0.5f;
    if (ksMax > 1e-4f) {
        specular = std::clamp(ksMax, 0.0f, 2.0f);
    } else if (mtl.illum == 1 && mtl.roughness <= 0.0f && mtl.metallic <= 0.0f) {
        specular = 0.0f;
    }

    auto d = std::make_shared<DisneyMaterial>(baseColor, metallic, roughness, specular);
    if (mtl.ior > 1.0001f && std::isfinite(mtl.ior)) d->setIor(ior);

    // Saydamlık: d < 1 iken kırılma indisi varsa (veya illum 4/6/7) iletim, aksi halde alfa opaklık.
    if (dissolve < 0.999f) {
        if ((glassIllum || mtl.ior > 1.01f) && opacityTex.empty() && metallic < 0.1f) {
            d->setSpecularTransmission(1.0f - dissolve);
        } else {
            d->setOpacity(dissolve);
        }
    }
    if (mtl.clearcoat_thickness > 0.0f) {
        d->setClearCoat(std::clamp(static_cast<float>(mtl.clearcoat_thickness), 0.0f, 1.0f));
        d->setClearCoatRoughness(std::clamp(static_cast<float>(mtl.clearcoat_roughness), 0.02f, 1.0f));
    }
    if (mtl.sheen > 0.0f) d->setSheen(std::clamp(static_cast<float>(mtl.sheen), 0.0f, 1.0f));
    if (mtl.anisotropy > 0.0f) d->setAnisotropy(std::clamp(static_cast<float>(mtl.anisotropy), 0.0f, 1.0f));
    if (!ke.isBlack()) d->setEmission(ke);

    if (!albedoTex.empty()) d->setAlbedoMap(albedoTex);
    if (!normalTex.empty()) d->setNormalMap(normalTex);
    if (!roughTex.empty()) d->setRoughnessMap(roughTex);
    if (!metalTex.empty()) d->setMetalnessMap(metalTex);
    if (!opacityTex.empty()) d->setOpacityMap(opacityTex);
    if (!emitTex.empty()) d->setEmissionMap(emitTex);
    if (!dispTex.empty()) d->setDisplacementMap(dispTex);
    return d;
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

    // Aynı MTL girdisini birden çok şekil paylaşıyorsa tek malzeme nesnesi oluşturulur.
    std::vector<std::shared_ptr<Material>> builtMaterials(materials.size());

    size_t triCount = 0;
    size_t cornerCount = 0;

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

        // Tam MTL + PBR → DisneyMaterial / Dielectric (F4.17).
        // owned boşsa mesh çağıranın varsayılan malzemesini kullanır (materials, meshes'e paralel).
        size_t filled = 0;
        for (const auto& bucket : buckets) filled += bucket.positions.empty() ? 0 : 1;
        for (auto& bucket : buckets) {
            if (bucket.positions.empty()) continue;
            std::shared_ptr<Material> owned;
            const Material* matPtr = defaultMaterial;
            std::string mtlName;
            if (bucket.matId >= 0 && bucket.matId < static_cast<int>(materials.size())) {
                const size_t mi = static_cast<size_t>(bucket.matId);
                if (!builtMaterials[mi]) builtMaterials[mi] = buildMtlMaterial(materials[mi], baseDirPath);
                owned = builtMaterials[mi];
                matPtr = owned.get();
                mtlName = materials[mi].name;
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
