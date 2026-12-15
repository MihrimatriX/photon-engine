// gltf_loader.cpp — cgltf ile glTF 2.0 okuma ve ortak içe aktarma katmanına (ImportedModel) çevirme.
//
// glTF, ikili tamponlara işaret eden bir JSON'dur: buffer → bufferView → accessor zinciri. Bu
// zincirdeki her uzunluk/ofset güvenilmez girdi sayılıp burada doğrulanır (sparse ve sıkıştırılmış
// görünümler dahil); tek bozuk indeks ya da NaN dosyayı reddeder (ya hep ya hiç).
//
// Dönüşümler:
//   - Düğüm ağacı ImportedNode'a (yerel dönüşüm, ad); mesh'ler düğümün yerel uzayında, aynı
//     primitive'i kullanan düğümler aynı TriangleMesh'i paylaşır (EXT_mesh_gpu_instancing dahil).
//   - İskeletli mesh varsayılan duruşta (eklemlerin dünya matrisi × ters bağlama matrisi) dünya
//     uzayına çözülür; morf hedefleri düğümün/mesh'in varsayılan ağırlıklarıyla uygulanır.
//   - Malzeme: pbrMetallicRoughness + KHR_materials_* → DisneyMaterial; tam geçirgen, dokusuz
//     yalıtkan → Dielectric (hacim soğurması, ince duvar, dispersiyon). Dokular dosya yoluyla bağlanır
//     (gömülüler doku önbelleğine yazılır) ki proje kaydı ve malzeme paneli onları görsün. Faktör ×
//     doku çarpımları, normal ölçeği ve alfa kipleri türetilmiş dokuya pişirilir; motorun dokuyla
//     taşıyamadığı girişlerde (vernik, sheen, emisyon dokusu, ...) doku ortalaması kullanılır ve
//     uyarı verilir. KHR_texture_transform mesh UV'lerine uygulanır.
//   - KHR_lights_punctual → ImportedLight, kameralar → ImportedCamera (dünya uzayında).
//   - Sıkıştırma: EXT_meshopt_compression (meshoptimizer), KHR_draco_mesh_compression (Draco, derlemede
//     varsa). EXT_texture_webp görüntüsü yedek PNG/JPEG'den önce seçilir (libwebp, derlemede varsa).
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

#include "meshoptimizer.h"
#ifdef PHOTON_HAS_DRACO
#include <draco/compression/decode.h>
#include <draco/core/decoder_buffer.h>
#include <draco/mesh/mesh.h>
#endif

#include "io/gltf_loader.h"
#include "io/ktx2_loader.h"
#include "io/mtlx_graph.h"
#include "core/color/transfer.h"
#include "core/image/image_io.h"
#include "core/math/float_bits.h"
#include "core/math/transform.h"
#include "core/platform/path.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/lambertian.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace photon {

namespace fs = std::filesystem;

namespace {

// ponytail: ceiling — 512MB per file and summed buffer byteLengths, 50M verts,
// 50M tris, 1M nodes/meshes, node depth 256. Bigger scenes need streaming.
constexpr uintmax_t kMaxGltfFileBytes = 512ull * 1024ull * 1024ull;
constexpr size_t kMaxGltfVertices = 50'000'000;
constexpr size_t kMaxGltfTriangles = 50'000'000;
constexpr size_t kMaxGltfCorners = kMaxGltfTriangles * 3;
constexpr size_t kMaxGltfNodes = 1'000'000;
constexpr size_t kMaxGltfMeshes = 1'000'000;
constexpr size_t kMaxGltfAccessors = 2'000'000;
constexpr size_t kMaxGltfAttributes = 32;
constexpr int kMaxGltfNodeDepth = 256;
/// EXT_mesh_gpu_instancing: bir düğümün en çok örneği (her örnek sahnede bir düğüm olur).
constexpr size_t kMaxGpuInstances = 100'000;
/// Çözülmüş (meshopt/Draco) verinin toplam sınırı.
constexpr uint64_t kMaxDecodedBytes = 2ull * 1024ull * 1024ull * 1024ull;

bool fileWithin(const fs::path& p, uintmax_t cap) {
    std::error_code ec;
    auto sz = fs::file_size(p, ec);
    return !ec && sz <= cap;
}

// Bozuk dosyada işaretçiler cgltf'in kendi dizilerinin dışını gösterebilir. nodeOwned /
// meshOwned, işaretçinin gerçekten data->nodes / data->meshes dizisinin içinde olduğunu doğrular.
bool nodeOwned(const cgltf_data* data, const cgltf_node* node) {
    return data && data->nodes && node && node >= data->nodes && node < data->nodes + data->nodes_count;
}

bool meshOwned(const cgltf_data* data, const cgltf_mesh* mesh) {
    return data && data->meshes && mesh && mesh >= data->meshes && mesh < data->meshes + data->meshes_count;
}

// Ebeveyn zinciri sonlu mu? cgltf_node_transform_world bu zinciri yukarı doğru yürür;
// döngülü bir dosya (A'nın ebeveyni B, B'ninki A) sonsuz döngü olurdu.
bool parentChainFinite(const cgltf_data* data, const cgltf_node* node) {
    const cgltf_node* p = node;
    for (int steps = 0; p; ++steps) {
        if (steps > kMaxGltfNodeDepth || !nodeOwned(data, p)) return false;
        p = p->parent;
    }
    return true;
}

// Bir accessor elemanının bayt boyutu = bileşen sayısı (VEC3 → 3) × bileşen boyutu (float → 4).
uint64_t accessorElemBytes(const cgltf_accessor* acc) {
    int comps = 0;
    switch (acc->type) {
    case cgltf_type_scalar: comps = 1; break;
    case cgltf_type_vec2: comps = 2; break;
    case cgltf_type_vec3: comps = 3; break;
    case cgltf_type_vec4: case cgltf_type_mat2: comps = 4; break;
    case cgltf_type_mat3: comps = 9; break;
    case cgltf_type_mat4: comps = 16; break;
    default: return 0;
    }
    int compBytes = 0;
    switch (acc->component_type) {
    case cgltf_component_type_r_8: case cgltf_component_type_r_8u: compBytes = 1; break;
    case cgltf_component_type_r_16: case cgltf_component_type_r_16u: compBytes = 2; break;
    case cgltf_component_type_r_32u: case cgltf_component_type_r_32f: compBytes = 4; break;
    default: return 0;
    }
    return static_cast<uint64_t>(comps) * static_cast<uint64_t>(compBytes);
}

// Görünümün baytları: bir uzantının doldurduğu view->data (çözülmüş meshopt) ya da tamponun kendisi.
// cgltf_buffer_view_data ile aynı kural; ek olarak sınırlar doğrulanır.
bool viewSpan(const cgltf_buffer_view* view, const uint8_t*& ptr, size_t& size) {
    if (!view) return false;
    if (view->data) {
        ptr = static_cast<const uint8_t*>(view->data);
        size = view->size;
        return true;
    }
    if (!view->buffer || !view->buffer->data) return false;
    if (view->offset > view->buffer->size || view->size > view->buffer->size - view->offset) return false;
    ptr = static_cast<const uint8_t*>(view->buffer->data) + view->offset;
    size = view->size;
    return true;
}

// Accessor'ın okuyacağı son bayt görünümün içinde mi? Son elemanın bitişi:
//   offset + stride·(count - 1) + elemBoyutu ≤ view.size   (64-bit'te, taşma kontrolüyle).
// bufferView'suz accessor glTF kuralına göre sıfırlarla dolu sayılır, okumak güvenlidir.
bool accessorBytesFit(const cgltf_accessor* acc) {
    if (!acc || acc->count > kMaxGltfCorners) return false;
    if (!acc->buffer_view) return true;
    const uint8_t* ptr = nullptr;
    size_t viewSize = 0;
    if (!viewSpan(acc->buffer_view, ptr, viewSize)) return false;
    if (acc->count == 0) return true;
    const uint64_t elem = accessorElemBytes(acc);
    if (elem == 0 || acc->stride < elem || acc->offset > viewSize) return false;
    if (acc->count > 1 && acc->stride > viewSize) return false;
    const uint64_t last = static_cast<uint64_t>(acc->offset) +
                          static_cast<uint64_t>(acc->stride) * static_cast<uint64_t>(acc->count - 1) + elem;
    return last >= static_cast<uint64_t>(acc->offset) && last <= viewSize;
}

// Tamponlar yüklenmeden ÖNCE, JSON aşamasında sayım sınırları: devasa bir "count" bellek
// tahsisini patlatmasın diye dosya daha baştan reddedilir.
bool countsOk(const cgltf_data* data) {
    if (!data) return false;
    if (data->nodes_count > kMaxGltfNodes || (data->nodes_count && !data->nodes)) return false;
    if (data->meshes_count > kMaxGltfMeshes || (data->meshes_count && !data->meshes)) return false;
    if (data->accessors_count > kMaxGltfAccessors || (data->accessors_count && !data->accessors)) return false;
    if (data->buffer_views_count > kMaxGltfAccessors) return false;
    if (data->buffers_count > kMaxGltfMeshes || (data->buffers_count && !data->buffers)) return false;
    if (data->images_count > kMaxGltfMeshes) return false;
    if (data->materials_count > kMaxGltfMeshes) return false;
    if (data->textures_count > kMaxGltfMeshes) return false;
    if (data->scenes_count > kMaxGltfNodes) return false;
    if (data->animations_count > kMaxGltfMeshes) return false;
    if (data->skins_count > kMaxGltfMeshes) return false;

    for (cgltf_size i = 0; i < data->accessors_count; ++i) {
        if (data->accessors[i].count > kMaxGltfCorners) return false;
    }
    for (cgltf_size i = 0; i < data->meshes_count; ++i) {
        const cgltf_mesh& mesh = data->meshes[i];
        if (mesh.primitives_count > kMaxGltfMeshes) return false;
        if (mesh.primitives_count && !mesh.primitives) return false;
        for (cgltf_size p = 0; p < mesh.primitives_count; ++p) {
            if (mesh.primitives[p].attributes_count > kMaxGltfAttributes) return false;
            if (mesh.primitives[p].targets_count > kMaxGltfAttributes * 8) return false;
        }
    }
    for (cgltf_size i = 0; i < data->nodes_count; ++i) {
        if (data->nodes[i].children_count > data->nodes_count) return false;
        if (data->nodes[i].children_count && !data->nodes[i].children) return false;
    }
    if (data->scene && data->scene->nodes_count > data->nodes_count) return false;
    return true;
}

// Harici .bin dosyalarının boyutu da yüklemeden önce kontrol edilir. "data:" URI'leri
// JSON'un içindedir, dolayısıyla zaten dosya boyutu sınırına dahildir.
bool buffersWithinLimit(const cgltf_data* data, const fs::path& baseDir) {
    uint64_t total = 0;
    for (cgltf_size i = 0; i < data->buffers_count; ++i) {
        const cgltf_buffer& buf = data->buffers[i];
        if (buf.size > kMaxGltfFileBytes) return false;
        if (total > kMaxGltfFileBytes - buf.size) return false;
        total += buf.size;
        if (!buf.uri || std::strncmp(buf.uri, "data:", 5) == 0) continue;
        std::error_code ec;
        auto sz = fs::file_size(baseDir / pathFromUtf8(buf.uri), ec);
        if (!ec && sz > kMaxGltfFileBytes) return false;
    }
    return true;
}

// glTF matrisleri sütun-öncelikli (column-major) saklar: cm[col·4 + row]. Mat4f(row, col)
// erişimiyle yerleştirilir; öteleme son sütunda (col = 3) kalır.
Mat4f fromCgltfColumnMajor(const cgltf_float* cm) {
    Mat4f m;
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row) m(row, col) = cm[col * 4 + row];
    return m;
}

Transform nodeLocal(const cgltf_node* node) {
    cgltf_float m[16];
    cgltf_node_transform_local(node, m);
    return Transform(fromCgltfColumnMajor(m));
}

Transform nodeWorld(const cgltf_node* node) {
    cgltf_float m[16];
    cgltf_node_transform_world(node, m);
    return Transform(fromCgltfColumnMajor(m));
}

bool finiteMatrix(const Mat4f& m) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (!finiteFloat(m(r, c))) return false;
    return true;
}

// ───────────────────────────── Accessor okuma ─────────────────────────────

/// Accessor'ı @p comps bileşenli float dizisine açar: normalize tamsayılar (KHR_mesh_quantization)
/// [0,1]/[-1,1]'e, sparse düzeltmeler uygulanmış olarak. cgltf_accessor_unpack_floats sparse
/// indeksleri sınırlamaz; burada her indeks ve görünüm doğrulanır.
bool readFloats(const cgltf_accessor* acc, size_t comps, std::vector<float>& out) {
    if (!acc || cgltf_num_components(acc->type) != comps) return false;
    if (!accessorBytesFit(acc)) return false;
    out.assign(acc->count * comps, 0.0f);
    if (acc->buffer_view) {
        cgltf_accessor dense = *acc;
        dense.is_sparse = 0;
        for (cgltf_size i = 0; i < acc->count; ++i)
            if (!cgltf_accessor_read_float(&dense, i, out.data() + i * comps, comps)) return false;
    }
    if (acc->is_sparse) {
        const cgltf_accessor_sparse& s = acc->sparse;
        if (s.count > acc->count) return false;
        const auto ic = s.indices_component_type;
        if (ic != cgltf_component_type_r_8u && ic != cgltf_component_type_r_16u && ic != cgltf_component_type_r_32u)
            return false;
        cgltf_accessor idx{};
        idx.component_type = ic;
        idx.type = cgltf_type_scalar;
        idx.count = s.count;
        idx.buffer_view = s.indices_buffer_view;
        idx.offset = s.indices_byte_offset;
        idx.stride = cgltf_component_size(ic);
        cgltf_accessor val = *acc;
        val.is_sparse = 0;
        val.count = s.count;
        val.buffer_view = s.values_buffer_view;
        val.offset = s.values_byte_offset;
        val.stride = static_cast<cgltf_size>(accessorElemBytes(acc));
        if (!idx.buffer_view || !val.buffer_view || !accessorBytesFit(&idx) || !accessorBytesFit(&val)) return false;
        for (cgltf_size k = 0; k < s.count; ++k) {
            const cgltf_size vi = cgltf_accessor_read_index(&idx, k);
            if (vi >= acc->count) return false;
            if (!cgltf_accessor_read_float(&val, k, out.data() + vi * comps, comps)) return false;
        }
    }
    for (float v : out)
        if (!finiteFloat(v)) return false;
    return true;
}

const cgltf_accessor* findAttribute(const cgltf_attribute* attrs, size_t count, cgltf_attribute_type type, int index) {
    for (size_t i = 0; i < count; ++i)
        if (attrs[i].type == type && attrs[i].index == index && attrs[i].data) return attrs[i].data;
    return nullptr;
}

/// Bir primitive'in çözülmüş geometrisi (yerel uzay, üçgen listesi).
struct PrimGeom {
    std::vector<float> pos, nrm, uv;          ///< 3, 3, 2 bileşen
    std::vector<float> tan;                   ///< 4 bileşen (glTF TANGENT: xyz + w el yönü)
    std::vector<float> joints, weights;       ///< 4 bileşen (iskelet)
    std::vector<uint32_t> tri;
    size_t vertexCount() const { return pos.size() / 3; }
};

/// İndeks dizisi (yoksa 0..n-1) ve çizim kipi → üçgen listesi. Nokta/çizgi kipleri boş döner.
bool readTriangles(const cgltf_primitive& prim, size_t vertexCount, std::vector<uint32_t>& tri) {
    std::vector<uint32_t> idx;
    if (prim.indices) {
        const auto comp = prim.indices->component_type;
        if (comp != cgltf_component_type_r_8u && comp != cgltf_component_type_r_16u && comp != cgltf_component_type_r_32u)
            return false;
        if (prim.indices->type != cgltf_type_scalar || prim.indices->is_sparse) return false;
        if (!accessorBytesFit(prim.indices)) return false;
        idx.resize(prim.indices->count);
        for (cgltf_size i = 0; i < prim.indices->count; ++i) {
            const cgltf_size v = cgltf_accessor_read_index(prim.indices, i);
            if (v >= vertexCount) return false;
            idx[i] = static_cast<uint32_t>(v);
        }
    } else {
        if (vertexCount > std::numeric_limits<uint32_t>::max()) return false;
        idx.resize(vertexCount);
        for (size_t i = 0; i < vertexCount; ++i) idx[i] = static_cast<uint32_t>(i);
    }
    tri.clear();
    const size_t n = idx.size();
    switch (prim.type) {
    case cgltf_primitive_type_triangles:
        tri.assign(idx.begin(), idx.begin() + static_cast<std::ptrdiff_t>(n - n % 3));
        break;
    case cgltf_primitive_type_triangle_strip:
        // glTF: i. üçgen {v_i, v_(i+1+i%2), v_(i+2-i%2)} (sarma yönü her adımda korunur).
        for (size_t i = 0; i + 2 < n; ++i) {
            tri.push_back(idx[i]);
            tri.push_back(idx[i + 1 + i % 2]);
            tri.push_back(idx[i + 2 - i % 2]);
        }
        break;
    case cgltf_primitive_type_triangle_fan:
        for (size_t i = 1; i + 1 < n; ++i) {
            tri.push_back(idx[i]);
            tri.push_back(idx[i + 1]);
            tri.push_back(idx[0]);
        }
        break;
    default: break; // nokta, çizgi: yüzey değil
    }
    return true;
}

/// Doku koordinatı kümesinin tercih edilen indeksi; dosyada yoksa 0. kümeye düşer.
const cgltf_accessor* pickUv(const cgltf_attribute* attrs, size_t count, int texCoord) {
    if (const cgltf_accessor* a = findAttribute(attrs, count, cgltf_attribute_type_texcoord, texCoord)) return a;
    return findAttribute(attrs, count, cgltf_attribute_type_texcoord, 0);
}

bool readAccessorPrimitive(const cgltf_primitive& prim, int texCoord, PrimGeom& g) {
    const cgltf_accessor* posAcc = findAttribute(prim.attributes, prim.attributes_count, cgltf_attribute_type_position, 0);
    if (!posAcc) return true;
    if (posAcc->count > kMaxGltfVertices) return false;
    if (!readFloats(posAcc, 3, g.pos)) return false;
    const size_t n = posAcc->count;
    auto optional = [&](const cgltf_accessor* a, size_t comps, std::vector<float>& out) {
        if (!a) return true;
        if (a->count != n) return false;
        return readFloats(a, comps, out);
    };
    if (!optional(findAttribute(prim.attributes, prim.attributes_count, cgltf_attribute_type_normal, 0), 3, g.nrm)) return false;
    if (!optional(pickUv(prim.attributes, prim.attributes_count, texCoord), 2, g.uv)) return false;
    if (!optional(findAttribute(prim.attributes, prim.attributes_count, cgltf_attribute_type_tangent, 0), 4, g.tan)) return false;
    if (!optional(findAttribute(prim.attributes, prim.attributes_count, cgltf_attribute_type_joints, 0), 4, g.joints)) return false;
    if (!optional(findAttribute(prim.attributes, prim.attributes_count, cgltf_attribute_type_weights, 0), 4, g.weights)) return false;
    return readTriangles(prim, n, g.tri);
}

#ifdef PHOTON_HAS_DRACO
/// KHR_draco_mesh_compression: sıkıştırılmış görünüm Draco ile açılır. Öznitelikler Draco'nun
/// benzersiz kimlikleriyle eşlenir (cgltf kimliği accessor işaretçisi olarak saklar).
bool readDracoPrimitive(const cgltf_data* data, const cgltf_primitive& prim, int texCoord, PrimGeom& g) {
    const cgltf_draco_mesh_compression& dc = prim.draco_mesh_compression;
    const uint8_t* bytes = nullptr;
    size_t size = 0;
    if (!viewSpan(dc.buffer_view, bytes, size) || size == 0) return false;
    draco::DecoderBuffer buffer;
    buffer.Init(reinterpret_cast<const char*>(bytes), size);
    draco::Decoder decoder;
    auto status = decoder.DecodeMeshFromBuffer(&buffer);
    if (!status.ok() || !status.value()) return false;
    const std::unique_ptr<draco::Mesh> mesh = std::move(status).value();
    const size_t n = mesh->num_points();
    if (n == 0 || n > kMaxGltfVertices || mesh->num_faces() > kMaxGltfTriangles) return false;
    auto dracoId = [&](cgltf_attribute_type type, int index) -> int {
        for (size_t i = 0; i < dc.attributes_count; ++i) {
            const cgltf_attribute& a = dc.attributes[i];
            if (a.type != type || a.index != index) continue;
            const std::ptrdiff_t id = a.data - data->accessors;
            return id >= 0 && id < std::numeric_limits<int>::max() ? static_cast<int>(id) : -1;
        }
        return -1;
    };
    auto read = [&](int id, int comps, std::vector<float>& out) -> bool {
        if (id < 0) return true;
        const draco::PointAttribute* att = mesh->GetAttributeByUniqueId(static_cast<uint32_t>(id));
        if (!att) return false;
        out.assign(n * static_cast<size_t>(comps), 0.0f);
        for (draco::PointIndex p(0); p < static_cast<uint32_t>(n); ++p) {
            float v[4] = {0, 0, 0, 0};
            if (!att->ConvertValue<float>(att->mapped_index(p), static_cast<int8_t>(comps), v)) return false;
            for (int k = 0; k < comps; ++k) out[p.value() * static_cast<size_t>(comps) + static_cast<size_t>(k)] = v[k];
        }
        for (float v : out)
            if (!finiteFloat(v)) return false;
        return true;
    };
    int uvId = dracoId(cgltf_attribute_type_texcoord, texCoord);
    if (uvId < 0) uvId = dracoId(cgltf_attribute_type_texcoord, 0);
    if (!read(dracoId(cgltf_attribute_type_position, 0), 3, g.pos) || g.pos.empty()) return false;
    if (!read(dracoId(cgltf_attribute_type_normal, 0), 3, g.nrm)) return false;
    if (!read(uvId, 2, g.uv)) return false;
    if (!read(dracoId(cgltf_attribute_type_tangent, 0), 4, g.tan)) return false;
    if (!read(dracoId(cgltf_attribute_type_joints, 0), 4, g.joints)) return false;
    if (!read(dracoId(cgltf_attribute_type_weights, 0), 4, g.weights)) return false;
    g.tri.resize(static_cast<size_t>(mesh->num_faces()) * 3);
    for (draco::FaceIndex f(0); f < mesh->num_faces(); ++f) {
        const auto& face = mesh->face(f);
        for (int k = 0; k < 3; ++k) {
            const uint32_t v = face[k].value();
            if (v >= n) return false;
            g.tri[f.value() * 3 + static_cast<size_t>(k)] = v;
        }
    }
    return true;
}
#endif

// ───────────────────────────── Bağlam ─────────────────────────────

/// Malzemenin mesh'e yansıyan kısmı: hangi UV kümesi ve hangi KHR_texture_transform.
struct MaterialOut {
    std::shared_ptr<Material> material;
    int texCoord = 0;
    Affine2 uv;
};

struct GeomKey {
    const cgltf_primitive* prim;
    const cgltf_node* node; ///< yalnız düğüme bağlı geometride (iskelet, düğüm morf ağırlıkları)
    bool operator<(const GeomKey& o) const { return prim != o.prim ? prim < o.prim : node < o.node; }
};

struct Ctx {
    cgltf_data* data = nullptr;
    fs::path baseDir;
    std::string sourceKey; ///< türetilmiş doku anahtarları için: yol + değişiklik zamanı
    ImportedModel model;
    std::unordered_map<const cgltf_material*, MaterialOut> materials;
    std::unordered_map<const cgltf_image*, std::string> imageFiles;
    std::map<std::string, std::array<float, 4>> averages;
    std::map<GeomKey, std::shared_ptr<TriangleMesh>> geometry;
    std::unordered_set<const cgltf_node*> seen;
    size_t corners = 0;
    bool failed = false;
    std::string error;

    // Uyarı sayaçları
    int missingTextures = 0;
    int unsupportedTextures = 0;
    int uvSetConflicts = 0;
    int uvTransformConflicts = 0;
    int specGloss = 0;
    int skinned = 0;
    int skippedInstances = 0;
    std::set<std::string> averaged;     ///< dokusu ortalamaya indirilen girişler
    std::set<std::string> approximated; ///< yaklaşık çevrilen özellikler
};

std::string nodeName(const cgltf_node* node, size_t fallbackIndex) {
    if (node->name && *node->name) return node->name;
    if (node->mesh && node->mesh->name && *node->mesh->name) return node->mesh->name;
    return "Düğüm " + std::to_string(fallbackIndex + 1);
}

// ───────────────────────────── Dokular ─────────────────────────────

bool decodableImageExtension(std::string ext) {
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" || ext == ".exr" ||
           ext == ".hdr" || ext == ".ktx2" || (ext == ".webp" && webpSupported());
}

/// Görüntünün okunabilir dosya yolu. Dış dosya URI'si (yüzde kodlaması çözülür) olduğu gibi;
/// data: URI, .glb içi gömülü görüntüler ve KTX2 verileri içerik karmasıyla doku önbelleğine yazılır.
std::string imageFile(const cgltf_image* img, Ctx& ctx) {
    if (!img) return {};
    if (auto it = ctx.imageFiles.find(img); it != ctx.imageFiles.end()) return it->second;
    std::string file;
    if (img->uri && std::strncmp(img->uri, "data:", 5) != 0) {
        std::string uri = img->uri;
        uri.resize(cgltf_decode_uri(uri.data()));
        const fs::path p = ctx.baseDir / pathFromUtf8(uri);
        std::error_code ec;
        std::string ext = pathToUtf8(p.extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!fs::is_regular_file(p, ec)) {
            ++ctx.missingTextures;
        } else if (ext == ".ktx2") {
            file = cacheDecodedKtx2File(pathToUtf8(p));
            if (file.empty()) ++ctx.unsupportedTextures;
        } else if (!decodableImageExtension(ext)) {
            ++ctx.unsupportedTextures;
        } else {
            file = pathToUtf8(p);
        }
    } else if (img->uri) {
        const char* comma = std::strstr(img->uri, ";base64,");
        if (comma) {
            const char* b64 = comma + 8;
            size_t len = std::strlen(b64);
            size_t pad = 0;
            while (len > 0 && pad < 2 && b64[len - 1 - pad] == '=') ++pad;
            const size_t size = len / 4 * 3 - pad;
            void* bytes = nullptr;
            cgltf_options options{};
            if (len % 4 == 0 && size > 0 && size <= kMaxGltfFileBytes &&
                cgltf_load_buffer_base64(&options, size, b64, &bytes) == cgltf_result_success) {
                const auto* u8 = static_cast<const uint8_t*>(bytes);
                file = isKtx2Bytes(u8, size) ? cacheDecodedKtx2(u8, size) : cacheEmbeddedTexture(bytes, size);
                std::free(bytes);
            }
        }
        if (file.empty()) ++ctx.unsupportedTextures;
    } else if (img->buffer_view) {
        const uint8_t* bytes = nullptr;
        size_t size = 0;
        if (viewSpan(img->buffer_view, bytes, size)) {
            file = isKtx2Bytes(bytes, size) ? cacheDecodedKtx2(bytes, size) : cacheEmbeddedTexture(bytes, size);
        }
        if (file.empty()) ++ctx.unsupportedTextures;
    }
    ctx.imageFiles[img] = file;
    return file;
}

/// Görünümün doku dosyası (yoksa boş). EXT_texture_webp ve KHR_texture_basisu (KTX2) yedek
/// PNG/JPEG'den önce denenir; çözülemezse yedek source görüntüsüne düşülür.
std::string viewFile(const cgltf_texture_view& v, Ctx& ctx) {
    if (!v.texture) return {};
    if (v.texture->webp_image && webpSupported()) {
        const std::string file = imageFile(v.texture->webp_image, ctx);
        if (!file.empty()) return file;
    }
    if (v.texture->basisu_image) {
        const std::string file = imageFile(v.texture->basisu_image, ctx);
        if (!file.empty()) return file;
    }
    if (v.texture->image) return imageFile(v.texture->image, ctx);
    if (v.texture->webp_image) ++ctx.unsupportedTextures;
    return {};
}

int viewTexCoord(const cgltf_texture_view& v) {
    return v.has_transform && v.transform.has_texcoord ? v.transform.texcoord : v.texcoord;
}

/// KHR_texture_transform: uv' = T · R · S · uv. Dönüş yönü spesifikasyonun metnini ("görüntü saat
/// yönünde döner"), Khronos TextureTransformTest modelini ve three.js'i izler: v aşağı bakan glTF
/// UV uzayında R = [[cos, sin], [−sin, cos]]. README'deki GLSL örneği bunun tersini verir; onu
/// izlemek test modelinde oku "Error" işaretine çevirir.
Affine2 viewTransform(const cgltf_texture_view& v) {
    Affine2 a;
    if (!v.has_transform) return a;
    const cgltf_texture_transform& t = v.transform;
    const float c = std::cos(t.rotation), s = std::sin(t.rotation);
    a.m[0] = t.scale[0] * c;
    a.m[1] = t.scale[1] * s;
    a.m[2] = t.offset[0];
    a.m[3] = -t.scale[0] * s;
    a.m[4] = t.scale[1] * c;
    a.m[5] = t.offset[1];
    for (float& m : a.m)
        if (!finiteFloat(m)) m = 0.0f;
    return a;
}

std::string fileStamp(const std::string& file) {
    std::error_code ec;
    const auto t = fs::last_write_time(pathFromUtf8(file), ec).time_since_epoch().count();
    return file + "|" + std::to_string(t);
}

/// Dokunun kanal ortalamaları (RGBA, [0,1]); @p srgb ise RGB doğrusala çözülür.
std::array<float, 4> averageTexture(const std::string& file, bool srgb, Ctx& ctx) {
    const std::string key = file + (srgb ? "|s" : "|l");
    if (auto it = ctx.averages.find(key); it != ctx.averages.end()) return it->second;
    std::array<float, 4> avg{1.0f, 1.0f, 1.0f, 1.0f};
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (loadRGBA8(file, px, w, h) && w > 0 && h > 0) {
        std::array<double, 4> sum{0, 0, 0, 0};
        const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
        for (size_t i = 0; i < n; ++i)
            for (size_t k = 0; k < 4; ++k) {
                const float v = px[i * 4 + k] / 255.0f;
                sum[k] += (srgb && k < 3) ? srgbDecode(v) : v;
            }
        for (size_t k = 0; k < 4; ++k) avg[k] = static_cast<float>(sum[k] / static_cast<double>(n));
    }
    ctx.averages[key] = avg;
    return avg;
}

/// Dokulu skaler giriş: faktör × doku kanalının ortalaması (motor bu girişi dokuyla taşımaz).
float scalarInput(float factor, const cgltf_texture_view& v, int channel, const char* label, Ctx& ctx) {
    if (factor == 0.0f) return 0.0f; // doku çarpanı sıfırken dokunun etkisi yok, uyarı da gereksiz
    const std::string file = viewFile(v, ctx);
    if (file.empty()) return factor;
    ctx.averaged.insert(label);
    return factor * averageTexture(file, false, ctx)[static_cast<size_t>(channel)];
}

Color3f colorInput(const Color3f& factor, const cgltf_texture_view& v, const char* label, Ctx& ctx) {
    if (factor.r == 0.0f && factor.g == 0.0f && factor.b == 0.0f) return factor;
    const std::string file = viewFile(v, ctx);
    if (file.empty()) return factor;
    ctx.averaged.insert(label);
    const auto a = averageTexture(file, true, ctx);
    return Color3f(factor.r * a[0], factor.g * a[1], factor.b * a[2]);
}

/// Taban rengi dokusu × faktör (doğrusal) → türetilmiş EXR; faktör 1 ise dosyanın kendisi.
std::string baseColorMap(const std::string& file, const Color3f& factor) {
    if (factor.r == 1.0f && factor.g == 1.0f && factor.b == 1.0f) return file;
    const std::optional<Image> img = loadImageLDR(file, TextureEncoding::SRGB);
    if (!img) return file;
    // Kayan noktalı çıktı: 8 bit sRGB görüntüye geri yazmak çarpımı yeniden nicemlerdi.
    Image scaled(img->width(), img->height());
    for (int y = 0; y < img->height(); ++y)
        for (int x = 0; x < img->width(); ++x) {
            const Color3f c = img->getPixel(x, y);
            scaled.setPixel(x, y, Color3f(c.r * factor.r, c.g * factor.g, c.b * factor.b));
        }
    char key[96];
    std::snprintf(key, sizeof(key), "|gltf-base|%g,%g,%g", factor.r, factor.g, factor.b);
    const std::string out = cacheDerivedImage(scaled, fileStamp(file) + key);
    return out.empty() ? file : out;
}

/// 8 bit RGBA'yı türetilmiş PNG olarak doku önbelleğine yazar (varsa yeniden yazmaz).
std::string writeDerivedPng(const std::vector<uint8_t>& rgba, int w, int h, const std::string& key) {
    const std::string path = derivedTexturePath(key, ".png");
    if (path.empty()) return {};
    std::error_code ec;
    if (fs::exists(pathFromUtf8(path), ec)) return path;
    const std::string tmp = path + ".tmp.png";
    if (!saveRGBA8PNG(rgba.data(), w, h, tmp, false)) return {};
    fs::rename(pathFromUtf8(tmp), pathFromUtf8(path), ec);
    return ec ? std::string() : path;
}

uint8_t toByte(float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }

/// Metal-pürüzlülük dokusu (G pürüzlülük, B metal; glTF ve motor aynı kanalları okur) × faktörler.
std::string metalRoughMap(const std::string& file, float rough, float metal) {
    if (rough == 1.0f && metal == 1.0f) return file;
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (!loadRGBA8(file, px, w, h)) return file;
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        px[i + 1] = toByte(px[i + 1] / 255.0f * rough);
        px[i + 2] = toByte(px[i + 2] / 255.0f * metal);
        px[i + 3] = 255;
    }
    char key[64];
    std::snprintf(key, sizeof(key), "|gltf-mr|%g|%g", rough, metal);
    const std::string out = writeDerivedPng(px, w, h, fileStamp(file) + key);
    return out.empty() ? file : out;
}

/// Normal haritası ölçeği (normalTexture.scale): XY ölçeklenip yeniden normalize edilir.
std::string normalMap(const std::string& file, float scale) {
    if (scale == 1.0f) return file;
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (!loadRGBA8(file, px, w, h)) return file;
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        Vec3f n(px[i] / 127.5f - 1.0f, px[i + 1] / 127.5f - 1.0f, px[i + 2] / 127.5f - 1.0f);
        n.x *= scale;
        n.y *= scale;
        n = n.lengthSquared() > 1e-12f ? n.normalized() : Vec3f(0, 0, 1);
        px[i] = toByte(n.x * 0.5f + 0.5f);
        px[i + 1] = toByte(n.y * 0.5f + 0.5f);
        px[i + 2] = toByte(n.z * 0.5f + 0.5f);
    }
    char key[48];
    std::snprintf(key, sizeof(key), "|gltf-nrm|%g", scale);
    const std::string out = writeDerivedPng(px, w, h, fileStamp(file) + key);
    return out.empty() ? file : out;
}

/// Taban rengi dokusunun alfası → opaklık haritası. Dokunun hiç saydam pikseli yoksa boş (sabit
/// opaklık yeter). BLEND: alfa × faktör; MASK: alfa × faktör ≥ eşik ise 1, değilse 0.
std::string opacityMap(const std::string& file, cgltf_alpha_mode mode, float factor, float cutoff) {
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (!loadRGBA8(file, px, w, h)) return {};
    bool anyTransparent = false;
    for (size_t i = 3; i < px.size() && !anyTransparent; i += 4) anyTransparent = px[i] != 255;
    if (!anyTransparent) return {};
    if (mode == cgltf_alpha_mode_blend && factor == 1.0f) return file; // loadOpacityImage alfayı alır
    for (size_t i = 0; i + 3 < px.size(); i += 4) {
        float a = px[i + 3] / 255.0f * factor;
        if (mode == cgltf_alpha_mode_mask) a = a >= cutoff ? 1.0f : 0.0f;
        px[i] = px[i + 1] = px[i + 2] = toByte(a);
        px[i + 3] = 255;
    }
    char key[64];
    std::snprintf(key, sizeof(key), "|gltf-alpha|%d|%g|%g", static_cast<int>(mode), factor, cutoff);
    return writeDerivedPng(px, w, h, fileStamp(file) + key);
}

// ───────────────────────────── Malzemeler ─────────────────────────────

Color3f color3(const cgltf_float* c) { return Color3f(c[0], c[1], c[2]); }

float luminance(const Color3f& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

bool isGray(const Color3f& c) {
    return std::abs(c.r - c.g) < 1e-3f && std::abs(c.g - c.b) < 1e-3f;
}

/// Eski KHR_materials_pbrSpecularGlossiness → metal/pürüzlülük (Khronos dönüştürücüsünün formülü).
/// Algılanan parlaklıklarla metal payı çözülür; taban rengi difüz ve speküler tahminlerinin karışımı.
void specGlossToMetalRough(const Color3f& diffuse, const Color3f& specular, Color3f& base, float& metallic) {
    constexpr float kDielectric = 0.04f;
    auto perceived = [](const Color3f& c) { return std::sqrt(0.299f * c.r * c.r + 0.587f * c.g * c.g + 0.114f * c.b * c.b); };
    const float specStrength = std::max({specular.r, specular.g, specular.b});
    const float oneMinusSpec = 1.0f - specStrength;
    const float d = perceived(diffuse), s = perceived(specular);
    metallic = 0.0f;
    if (s >= kDielectric) {
        const float a = kDielectric;
        const float b = d * oneMinusSpec / (1.0f - kDielectric) + s - 2.0f * kDielectric;
        const float c = kDielectric - s;
        const float disc = std::max(b * b - 4.0f * a * c, 0.0f);
        metallic = std::clamp((-b + std::sqrt(disc)) / (2.0f * a), 0.0f, 1.0f);
    }
    const Color3f fromDiffuse = diffuse * (oneMinusSpec / (1.0f - kDielectric) / std::max(1.0f - metallic, 1e-4f));
    const Color3f fromSpec = (specular - Color3f(kDielectric * (1.0f - metallic))) / std::max(metallic, 1e-4f);
    const float t = metallic * metallic;
    base = (fromDiffuse * (1.0f - t) + fromSpec * t).clamp(0.0f, 1.0f);
}

/// Dokulu tüm görünümler (UV kümesi ve dönüşüm seçimi için).
std::vector<const cgltf_texture_view*> texturedViews(const cgltf_material& m) {
    std::vector<const cgltf_texture_view*> v;
    auto add = [&](const cgltf_texture_view& t) {
        if (t.texture) v.push_back(&t);
    };
    if (m.has_pbr_metallic_roughness) {
        add(m.pbr_metallic_roughness.base_color_texture);
        add(m.pbr_metallic_roughness.metallic_roughness_texture);
    }
    if (m.has_pbr_specular_glossiness) {
        add(m.pbr_specular_glossiness.diffuse_texture);
        add(m.pbr_specular_glossiness.specular_glossiness_texture);
    }
    add(m.normal_texture);
    add(m.emissive_texture);
    return v;
}

MaterialOut convertMaterial(const cgltf_material* m, Ctx& ctx) {
    if (!m) return {};
    if (auto it = ctx.materials.find(m); it != ctx.materials.end()) return it->second;
    MaterialOut out;

    // UV kümesi ve dönüşümü: taban rengi dokusununki (yoksa ilk dokulu girişinki). Motorun mesh'i tek
    // UV kümesi taşır; farklı küme ya da dönüşüm kullanan diğer dokular yaklaşık eşlenir.
    const std::vector<const cgltf_texture_view*> views = texturedViews(*m);
    if (!views.empty()) {
        out.texCoord = viewTexCoord(*views.front());
        out.uv = viewTransform(*views.front());
        bool setConflict = false, xformConflict = false;
        for (const cgltf_texture_view* v : views) {
            setConflict |= viewTexCoord(*v) != out.texCoord;
            xformConflict |= !(viewTransform(*v) == out.uv);
        }
        ctx.uvSetConflicts += setConflict ? 1 : 0;
        ctx.uvTransformConflicts += xformConflict ? 1 : 0;
    }

    // Taban parametreleri (pbrMetallicRoughness yazılmamışsa glTF varsayılanları: beyaz, metal 1, pürüz 1).
    Color3f base(1.0f);
    float alpha = 1.0f, metallic = 1.0f, roughness = 1.0f;
    const cgltf_texture_view* baseView = nullptr;
    std::string mrFile;
    if (m->has_pbr_metallic_roughness) {
        const cgltf_pbr_metallic_roughness& pbr = m->pbr_metallic_roughness;
        base = color3(pbr.base_color_factor);
        alpha = pbr.base_color_factor[3];
        metallic = pbr.metallic_factor;
        roughness = pbr.roughness_factor;
        baseView = &pbr.base_color_texture;
        if (const std::string f = viewFile(pbr.metallic_roughness_texture, ctx); !f.empty())
            mrFile = metalRoughMap(f, std::clamp(roughness, 0.0f, 1.0f), std::clamp(metallic, 0.0f, 1.0f));
    } else if (m->has_pbr_specular_glossiness) {
        const cgltf_pbr_specular_glossiness& sg = m->pbr_specular_glossiness;
        ++ctx.specGloss;
        specGlossToMetalRough(color3(sg.diffuse_factor), color3(sg.specular_factor), base, metallic);
        alpha = sg.diffuse_factor[3];
        roughness = 1.0f - sg.glossiness_factor;
        baseView = &sg.diffuse_texture;
        if (const std::string f = viewFile(sg.specular_glossiness_texture, ctx); !f.empty()) {
            // Pürüzlülük = 1 − parlaklık × doku alfası, metal sabit: motorun G/B kanallarına pişirilir.
            std::vector<uint8_t> px;
            int w = 0, h = 0;
            if (loadRGBA8(f, px, w, h)) {
                for (size_t i = 0; i + 3 < px.size(); i += 4) {
                    px[i + 1] = toByte(1.0f - sg.glossiness_factor * px[i + 3] / 255.0f);
                    px[i + 2] = toByte(metallic);
                    px[i] = 0;
                    px[i + 3] = 255;
                }
                char key[64];
                std::snprintf(key, sizeof(key), "|gltf-sg|%g|%g", sg.glossiness_factor, metallic);
                mrFile = writeDerivedPng(px, w, h, fileStamp(f) + key);
            }
        }
    }
    metallic = std::clamp(metallic, 0.0f, 1.0f);
    roughness = std::clamp(roughness, 0.0f, 1.0f);
    const std::string baseFile = baseView ? viewFile(*baseView, ctx) : std::string();
    const std::string normalFile = viewFile(m->normal_texture, ctx);

    const float ior = m->has_ior ? m->ior.ior : 1.5f;
    const float transmission = m->has_transmission ? m->transmission.transmission_factor : 0.0f;
    const bool transmissionTex = m->has_transmission && m->transmission.transmission_texture.texture;
    const bool clearcoat = m->has_clearcoat && m->clearcoat.clearcoat_factor > 0.0f;
    const bool sheen = m->has_sheen && std::max({m->sheen.sheen_color_factor[0], m->sheen.sheen_color_factor[1],
                                                 m->sheen.sheen_color_factor[2]}) > 0.0f;
    const bool volumetric = m->has_volume && m->volume.thickness_factor > 0.0f;

    // Tam geçirgen, dokusuz yalıtkan: motorun cam malzemesi (hacim soğurması, ince duvar, dispersiyon).
    if (transmission >= 0.99f && !transmissionTex && metallic <= 0.01f && mrFile.empty() && baseFile.empty() &&
        normalFile.empty() && !clearcoat && !sheen && !m->unlit && m->alpha_mode == cgltf_alpha_mode_opaque) {
        auto glass = std::make_shared<Dielectric>(std::clamp(ior > 0.0f ? ior : 1.5f, 1.0001f, 3.0f),
                                                  base.clamp(0.0f, 1.0f), roughness <= 0.02f ? 0.0f : roughness);
        if (volumetric) {
            const float dist = m->volume.attenuation_distance;
            if (std::isfinite(dist) && dist > 0.0f && dist < 1e30f)
                glass->setAbsorption(color3(m->volume.attenuation_color).clamp(0.0f, 1.0f), dist);
            if (m->has_dispersion && m->dispersion.dispersion > 0.0f) glass->setAbbe(20.0f / m->dispersion.dispersion);
            if (m->volume.thickness_texture.texture) ctx.approximated.insert("kalınlık dokusu");
        } else {
            // KHR_materials_volume yoksa (ya da kalınlık 0) glTF yüzeyi ince duvarlı sayar.
            glass->setThinWalled(true);
            if (m->has_iridescence && m->iridescence.iridescence_factor > 0.0f)
                glass->setThinFilm(m->iridescence.iridescence_thickness_max);
        }
        out.material = glass;
        ctx.materials[m] = out;
        return out;
    }

    auto d = std::make_shared<DisneyMaterial>(base.clamp(0.0f, 1.0f), metallic, std::max(0.001f, roughness), 0.5f);
    if (!baseFile.empty()) d->setAlbedoMap(baseColorMap(baseFile, base));
    if (!mrFile.empty()) {
        d->setRoughnessMap(mrFile);
        d->setMetalnessMap(mrFile);
    }
    if (!normalFile.empty()) d->setNormalMap(normalMap(normalFile, m->normal_texture.scale));
    if (m->clearcoat.clearcoat_normal_texture.texture) ctx.approximated.insert("vernik normal haritası");

    // Opaklık (alphaMode). OPAQUE alfayı yok sayar (çoğu PNG alfalıdır; gölge yolu hızlı kalır).
    if (m->alpha_mode != cgltf_alpha_mode_opaque) {
        const std::string mask = baseFile.empty() ? std::string() : opacityMap(baseFile, m->alpha_mode, alpha, m->alpha_cutoff);
        if (!mask.empty()) {
            d->setOpacityMap(mask);
        } else if (m->alpha_mode == cgltf_alpha_mode_blend) {
            d->setOpacity(alpha);
        } else {
            d->setOpacity(alpha >= m->alpha_cutoff ? 1.0f : 0.0f);
        }
    }

    // Emisyon: doku varsa doğrudan emissionMap'e bağlanır (F7.20); faktör × güç çarpan olarak kalır.
    Color3f emitFactor = color3(m->emissive_factor);
    if (m->has_emissive_strength) emitFactor = emitFactor * std::max(0.0f, m->emissive_strength.emissive_strength);
    const std::string emitFile = viewFile(m->emissive_texture, ctx);
    if (!emitFile.empty() && !emitFactor.isBlack()) {
        d->setEmission(emitFactor);
        d->setEmissionMap(emitFile);
    } else if (!emitFactor.isBlack()) {
        d->setEmission(emitFactor);
    }
    if (m->unlit) {
        // Işıktan etkilenmeyen yüzey: dokusu varsa emisyon haritası olarak bağlanır (etiket, ekran).
        d->setBaseColor(Color3f(0.0f));
        d->setSpecular(0.0f);
        if (emitFile.empty()) {
            if (!baseFile.empty() && emitFactor.isBlack()) {
                d->setEmission(Color3f(1.0f));
                d->setEmissionMap(baseColorMap(baseFile, base));
            } else {
                const Color3f unlitEmit =
                    emitFactor + (baseView ? colorInput(base, *baseView, "aydınlatmasız taban rengi", ctx) : base);
                if (!unlitEmit.isBlack()) d->setEmission(unlitEmit);
            }
        }
        ctx.approximated.insert("KHR_materials_unlit");
    }

    if (m->has_ior && ior > 0.0f) d->setIor(ior);
    if (m->has_transmission) {
        d->setSpecularTransmission(scalarInput(transmission, m->transmission.transmission_texture, 0, "geçirgenlik", ctx));
        if (volumetric && std::isfinite(m->volume.attenuation_distance) && m->volume.attenuation_distance < 1e30f)
            ctx.approximated.insert("kısmi geçirgenlikte hacim soğurması");
    }
    if (m->has_specular) {
        const float f = scalarInput(m->specular.specular_factor, m->specular.specular_texture, 3, "speküler", ctx);
        const Color3f c = colorInput(color3(m->specular.specular_color_factor), m->specular.specular_color_texture,
                                     "speküler rengi", ctx);
        // Motorun yalıtkan speküler ağırlığı: 0.5 = F0 0.04 (glTF specular 1, beyaz renk).
        d->setSpecular(std::clamp(0.5f * f * std::max({c.r, c.g, c.b}), 0.0f, 1.0f));
        if (!isGray(c)) ctx.approximated.insert("renkli speküler");
    }
    if (m->has_clearcoat) {
        d->setClearCoat(scalarInput(m->clearcoat.clearcoat_factor, m->clearcoat.clearcoat_texture, 0, "vernik", ctx));
        d->setClearCoatRoughness(std::max(0.001f, scalarInput(m->clearcoat.clearcoat_roughness_factor,
                                                              m->clearcoat.clearcoat_roughness_texture, 1,
                                                              "vernik pürüzlülüğü", ctx)));
    }
    if (m->has_sheen) {
        const Color3f sc = colorInput(color3(m->sheen.sheen_color_factor), m->sheen.sheen_color_texture, "sheen", ctx);
        const float sw = std::max({sc.r, sc.g, sc.b});
        if (sw > 0.0f) {
            d->setSheen(std::clamp(sw, 0.0f, 1.0f));
            d->setSheenColor(sc / sw);
            d->setSheenRoughness(std::max(0.02f, scalarInput(m->sheen.sheen_roughness_factor, m->sheen.sheen_roughness_texture,
                                                             3, "sheen pürüzlülüğü", ctx)));
        }
    }
    if (m->has_iridescence) {
        const cgltf_iridescence& ir = m->iridescence;
        const float f = scalarInput(ir.iridescence_factor, ir.iridescence_texture, 0, "ince film", ctx);
        if (f > 0.0f) {
            float thickness = ir.iridescence_thickness_max;
            if (const std::string tf = viewFile(ir.iridescence_thickness_texture, ctx); !tf.empty()) {
                ctx.averaged.insert("ince film kalınlığı");
                const float t = averageTexture(tf, false, ctx)[1];
                thickness = ir.iridescence_thickness_min + (ir.iridescence_thickness_max - ir.iridescence_thickness_min) * t;
            }
            d->setThinFilm(thickness, ir.iridescence_ior);
            if (f < 0.99f) ctx.approximated.insert("kısmi ince film");
        }
    }
    if (m->has_anisotropy) {
        const cgltf_anisotropy& an = m->anisotropy;
        d->setAnisotropy(scalarInput(an.anisotropy_strength, an.anisotropy_texture, 2, "anizotropi", ctx));
        if (std::abs(an.anisotropy_rotation) > 1e-4f) ctx.approximated.insert("anizotropi yönü");
    }
    if (m->has_diffuse_transmission) {
        const cgltf_diffuse_transmission& dt = m->diffuse_transmission;
        d->setDiffuseTransmission(scalarInput(dt.diffuse_transmission_factor, dt.diffuse_transmission_texture, 3,
                                              "difüz geçirgenlik", ctx));
        const Color3f c = colorInput(color3(dt.diffuse_transmission_color_factor), dt.diffuse_transmission_color_texture,
                                     "difüz geçirgenlik rengi", ctx);
        if (!isGray(c) || luminance(c) < 0.99f) ctx.approximated.insert("difüz geçirgenlik rengi");
    }
    if (m->has_dispersion && m->dispersion.dispersion > 0.0f) ctx.approximated.insert("dispersiyon (yalnız tam geçirgen camda)");

    out.material = d;
    ctx.materials[m] = out;
    return out;
}

// ───────────────────────────── Geometri ─────────────────────────────

/// Morf hedefleri: konum ve normal farkları ağırlıklarla eklenir (düğümün ağırlıkları, yoksa mesh'in).
bool applyMorphTargets(const cgltf_primitive& prim, const cgltf_mesh* mesh, const cgltf_node* node, PrimGeom& g) {
    if (prim.targets_count == 0) return true;
    const cgltf_float* w = nullptr;
    size_t wn = 0;
    if (node && node->weights_count == prim.targets_count) {
        w = node->weights;
        wn = node->weights_count;
    } else if (mesh && mesh->weights_count == prim.targets_count) {
        w = mesh->weights;
        wn = mesh->weights_count;
    }
    if (!w) return true;
    const size_t n = g.vertexCount();
    std::vector<float> delta;
    for (size_t t = 0; t < wn; ++t) {
        if (w[t] == 0.0f || !finiteFloat(w[t])) continue;
        const cgltf_morph_target& tg = prim.targets[t];
        if (tg.attributes_count > kMaxGltfAttributes) return false;
        for (size_t a = 0; a < tg.attributes_count; ++a) {
            const cgltf_attribute& at = tg.attributes[a];
            if (at.type == cgltf_attribute_type_tangent && !g.tan.empty() && at.data) {
                if (at.data->count != n || !readFloats(at.data, 3, delta)) return false;
                for (size_t i = 0; i < n; ++i) {
                    g.tan[i * 4 + 0] += w[t] * delta[i * 3 + 0];
                    g.tan[i * 4 + 1] += w[t] * delta[i * 3 + 1];
                    g.tan[i * 4 + 2] += w[t] * delta[i * 3 + 2];
                }
                continue;
            }
            std::vector<float>* dst = at.type == cgltf_attribute_type_position ? &g.pos
                                      : (at.type == cgltf_attribute_type_normal && !g.nrm.empty()) ? &g.nrm
                                                                                                    : nullptr;
            if (!dst || !at.data) continue;
            if (at.data->count != n || !readFloats(at.data, 3, delta)) return false;
            for (size_t i = 0; i < delta.size(); ++i) (*dst)[i] += w[t] * delta[i];
        }
    }
    return true;
}

/// İskelet: varsayılan duruşta her köşe Σ wᵢ · (eklemᵢ dünya matrisi × ters bağlama matrisiᵢ) ile
/// dünya uzayına taşınır. glTF: iskeletli mesh düğümünün kendi dönüşümü yok sayılır.
bool applySkin(const cgltf_data* data, const cgltf_skin* skin, PrimGeom& g) {
    if (!skin || g.joints.empty() || g.weights.empty()) return true;
    if (skin->joints_count == 0 || skin->joints_count > kMaxGltfNodes || !skin->joints) return false;
    std::vector<Mat4f> jm(skin->joints_count, Mat4f::identity());
    std::vector<float> ibm;
    if (skin->inverse_bind_matrices) {
        if (skin->inverse_bind_matrices->count < skin->joints_count || !readFloats(skin->inverse_bind_matrices, 16, ibm))
            return false;
    }
    for (size_t j = 0; j < skin->joints_count; ++j) {
        const cgltf_node* jn = skin->joints[j];
        if (!nodeOwned(data, jn) || !parentChainFinite(data, jn)) return false;
        const Mat4f inv = ibm.empty() ? Mat4f::identity() : fromCgltfColumnMajor(ibm.data() + j * 16);
        jm[j] = nodeWorld(jn).matrix() * inv;
        if (!finiteMatrix(jm[j])) return false;
    }
    const size_t n = g.vertexCount();
    for (size_t i = 0; i < n; ++i) {
        Mat4f m;
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) m(r, c) = 0.0f;
        float total = 0.0f;
        for (size_t k = 0; k < 4; ++k) {
            const float w = g.weights[i * 4 + k];
            if (w <= 0.0f) continue;
            const float jf = g.joints[i * 4 + k];
            if (jf < 0.0f || jf >= static_cast<float>(skin->joints_count)) return false;
            const Mat4f& J = jm[static_cast<size_t>(jf)];
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) m(r, c) += w * J(r, c);
            total += w;
        }
        if (total <= 0.0f) m = Mat4f::identity();
        const Vec3f p(g.pos[i * 3], g.pos[i * 3 + 1], g.pos[i * 3 + 2]);
        const Vec3f q(m(0, 0) * p.x + m(0, 1) * p.y + m(0, 2) * p.z + m(0, 3),
                      m(1, 0) * p.x + m(1, 1) * p.y + m(1, 2) * p.z + m(1, 3),
                      m(2, 0) * p.x + m(2, 1) * p.y + m(2, 2) * p.z + m(2, 3));
        g.pos[i * 3] = q.x;
        g.pos[i * 3 + 1] = q.y;
        g.pos[i * 3 + 2] = q.z;
        if (!g.nrm.empty()) {
            // Katı ve eşit ölçekli eklemlerde doğrusal kısım yeter; normalize edilir.
            const Vec3f nn(g.nrm[i * 3], g.nrm[i * 3 + 1], g.nrm[i * 3 + 2]);
            Vec3f t(m(0, 0) * nn.x + m(0, 1) * nn.y + m(0, 2) * nn.z, m(1, 0) * nn.x + m(1, 1) * nn.y + m(1, 2) * nn.z,
                    m(2, 0) * nn.x + m(2, 1) * nn.y + m(2, 2) * nn.z);
            if (t.lengthSquared() > 0.0f) t = t.normalized();
            g.nrm[i * 3] = t.x;
            g.nrm[i * 3 + 1] = t.y;
            g.nrm[i * 3 + 2] = t.z;
        }
        if (!g.tan.empty()) {
            const Vec3f tv(g.tan[i * 4], g.tan[i * 4 + 1], g.tan[i * 4 + 2]);
            Vec3f t(m(0, 0) * tv.x + m(0, 1) * tv.y + m(0, 2) * tv.z, m(1, 0) * tv.x + m(1, 1) * tv.y + m(1, 2) * tv.z,
                    m(2, 0) * tv.x + m(2, 1) * tv.y + m(2, 2) * tv.z);
            if (t.lengthSquared() > 0.0f) t = t.normalized();
            g.tan[i * 4] = t.x;
            g.tan[i * 4 + 1] = t.y;
            g.tan[i * 4 + 2] = t.z;
        }
    }
    return true;
}

/// Primitive → TriangleMesh. Normali olmayan primitive'de köşeler üçgen başına ayrılır: glTF düz
/// (yüz) normali ister, TriangleMesh ortak köşelerde normalleri ortalardı.
std::shared_ptr<TriangleMesh> buildMesh(const PrimGeom& g, const Affine2& uvXform) {
    const size_t n = g.vertexCount();
    const bool flat = g.nrm.empty();
    const bool hasTan = g.tan.size() == n * 4;
    std::vector<Vec3f> pos, nrm;
    std::vector<Vec2f> uv;
    std::vector<Vec4f> tan;
    std::vector<uint32_t> idx;
    auto uvAt = [&](size_t i) { return uvXform.apply(Vec2f(g.uv[i * 2], g.uv[i * 2 + 1])); };
    auto tanAt = [&](size_t i) {
        Vec3f tv(g.tan[i * 4], g.tan[i * 4 + 1], g.tan[i * 4 + 2]);
        if (tv.lengthSquared() > 0.0f) tv = tv.normalized();
        const float w = g.tan[i * 4 + 3] < 0.0f ? -1.0f : 1.0f;
        return Vec4f(tv.x, tv.y, tv.z, w);
    };
    if (flat) {
        pos.reserve(g.tri.size());
        idx.reserve(g.tri.size());
        if (!g.uv.empty()) uv.reserve(g.tri.size());
        if (hasTan) tan.reserve(g.tri.size());
        for (size_t c = 0; c < g.tri.size(); ++c) {
            const size_t v = g.tri[c];
            pos.emplace_back(g.pos[v * 3], g.pos[v * 3 + 1], g.pos[v * 3 + 2]);
            if (!g.uv.empty()) uv.push_back(uvAt(v));
            if (hasTan) tan.push_back(tanAt(v));
            idx.push_back(static_cast<uint32_t>(c));
        }
    } else {
        pos.resize(n);
        nrm.resize(n);
        for (size_t i = 0; i < n; ++i) {
            pos[i] = Vec3f(g.pos[i * 3], g.pos[i * 3 + 1], g.pos[i * 3 + 2]);
            Vec3f nn(g.nrm[i * 3], g.nrm[i * 3 + 1], g.nrm[i * 3 + 2]);
            nrm[i] = nn.lengthSquared() > 0.0f ? nn.normalized() : nn;
        }
        if (!g.uv.empty()) {
            uv.resize(n);
            for (size_t i = 0; i < n; ++i) uv[i] = uvAt(i);
        }
        if (hasTan) {
            tan.resize(n);
            for (size_t i = 0; i < n; ++i) tan[i] = tanAt(i);
        }
        idx = g.tri;
    }
    auto mesh = std::make_shared<TriangleMesh>(pos, nrm, uv, idx, nullptr);
    if (!tan.empty()) mesh->setTangents(std::move(tan));
    return mesh;
}

/// Primitive'in mesh'i (önbellekli). nullptr + ctx.failed: bozuk veri; nullptr: boş/çizgi primitive.
std::shared_ptr<TriangleMesh> primitiveMesh(const cgltf_primitive& prim, const cgltf_mesh* mesh, const cgltf_node* node,
                                            const MaterialOut& mat, Ctx& ctx) {
    const bool skinned = node && node->skin;
    const bool nodeWeights = node && node->weights_count > 0 && prim.targets_count > 0;
    const GeomKey key{&prim, (skinned || nodeWeights) ? node : nullptr};
    if (auto it = ctx.geometry.find(key); it != ctx.geometry.end()) return it->second;
    PrimGeom g;
    bool ok = false;
    if (prim.has_draco_mesh_compression) {
#ifdef PHOTON_HAS_DRACO
        ok = readDracoPrimitive(ctx.data, prim, mat.texCoord, g);
        if (ok && !g.tri.empty()) {
            // Draco üçgen listesi verir; nokta/çizgi kipinde yüzey yok.
            if (prim.type != cgltf_primitive_type_triangles) g.tri.clear();
        }
#else
        ctx.failed = true;
        ctx.error = "Dosya Draco ile sıkıştırılmış (KHR_draco_mesh_compression); bu derleme Draco olmadan derlendi.";
        return nullptr;
#endif
    } else {
        if (prim.attributes_count > kMaxGltfAttributes || (prim.attributes_count && !prim.attributes)) ok = false;
        else ok = readAccessorPrimitive(prim, mat.texCoord, g);
    }
    if (ok) ok = applyMorphTargets(prim, mesh, node, g);
    if (ok && skinned) ok = applySkin(ctx.data, node->skin, g);
    if (!ok) {
        ctx.failed = true;
        if (ctx.error.empty()) ctx.error = "glTF verisi bozuk (geçersiz indeks, NaN ya da tampon sınırı dışı)";
        return nullptr;
    }
    std::shared_ptr<TriangleMesh> result;
    if (!g.pos.empty() && !g.tri.empty()) {
        const size_t c = g.tri.size();
        if (c > kMaxGltfCorners || ctx.corners > kMaxGltfCorners - c) {
            ctx.failed = true;
            ctx.error = "glTF üçgen sınırını aşıyor";
            return nullptr;
        }
        ctx.corners += c;
        result = buildMesh(g, mat.uv);
    }
    ctx.geometry[key] = result;
    return result;
}

/// Mesh'in primitive'leri (geometri önbellekli, malzeme paylaşılır); sahneye eklenmeden.
std::vector<ImportedMesh> meshParts(const cgltf_node* node, const cgltf_mesh* mesh, const std::string& name, Ctx& ctx) {
    std::vector<ImportedMesh> parts;
    for (size_t pi = 0; pi < mesh->primitives_count && !ctx.failed; ++pi) {
        const cgltf_primitive& prim = mesh->primitives[pi];
        const MaterialOut mat = convertMaterial(prim.material, ctx);
        std::shared_ptr<TriangleMesh> geom = primitiveMesh(prim, mesh, node, mat, ctx);
        if (!geom) continue;
        ImportedMesh im;
        im.mesh = std::move(geom);
        im.material = mat.material;
        im.name = name;
        if (prim.material && prim.material->name) im.materialName = prim.material->name;
        if (mesh->primitives_count > 1 && !im.materialName.empty()) im.name += " · " + im.materialName;
        for (size_t mi = 0; mi < prim.mappings_count; ++mi) {
            const cgltf_material_mapping& mp = prim.mappings[mi];
            if (!mp.material) continue;
            const MaterialOut vmat = convertMaterial(mp.material, ctx);
            if (vmat.material) {
                im.variantMaterials.emplace_back(static_cast<int>(mp.variant), vmat.material);
            }
        }
        parts.push_back(std::move(im));
    }
    return parts;
}

void addParts(std::vector<ImportedMesh> parts, ImportedNode& out, Ctx& ctx) {
    for (ImportedMesh& im : parts) {
        out.meshes.push_back(static_cast<int>(ctx.model.meshes.size()));
        ctx.model.meshes.push_back(std::move(im));
    }
}

/// EXT_mesh_gpu_instancing: her örnek, mesh'i paylaşan bir çocuk düğüm olur (yerel TRS).
void addGpuInstances(const cgltf_node* node, const std::string& name, ImportedNode& out, Ctx& ctx) {
    const cgltf_mesh_gpu_instancing& gi = node->mesh_gpu_instancing;
    const cgltf_accessor *tr = nullptr, *rot = nullptr, *sc = nullptr;
    for (size_t i = 0; i < gi.attributes_count; ++i) {
        const cgltf_attribute& a = gi.attributes[i];
        if (!a.name || !a.data) continue;
        if (std::strcmp(a.name, "TRANSLATION") == 0) tr = a.data;
        else if (std::strcmp(a.name, "ROTATION") == 0) rot = a.data;
        else if (std::strcmp(a.name, "SCALE") == 0) sc = a.data;
    }
    size_t count = 0;
    for (const cgltf_accessor* a : {tr, rot, sc})
        if (a) count = count == 0 ? a->count : std::min(count, a->count);
    std::vector<float> T, R, S;
    if ((tr && !readFloats(tr, 3, T)) || (rot && !readFloats(rot, 4, R)) || (sc && !readFloats(sc, 3, S))) {
        ctx.failed = true;
        ctx.error = "glTF örnekleme (EXT_mesh_gpu_instancing) verisi bozuk";
        return;
    }
    if (count > kMaxGpuInstances) {
        ctx.skippedInstances += static_cast<int>(count - kMaxGpuInstances);
        count = kMaxGpuInstances;
    }
    const std::vector<ImportedMesh> parts = meshParts(node, node->mesh, name, ctx);
    if (ctx.failed || parts.empty()) return;
    for (size_t i = 0; i < count; ++i) {
        cgltf_node tmp{};
        tmp.has_translation = T.empty() ? 0 : 1;
        tmp.has_rotation = R.empty() ? 0 : 1;
        tmp.has_scale = S.empty() ? 0 : 1;
        for (size_t k = 0; k < 3; ++k) {
            tmp.translation[k] = T.empty() ? 0.0f : T[i * 3 + k];
            tmp.scale[k] = S.empty() ? 1.0f : S[i * 3 + k];
        }
        for (size_t k = 0; k < 4; ++k) tmp.rotation[k] = R.empty() ? (k == 3 ? 1.0f : 0.0f) : R[i * 4 + k];
        ImportedNode inst;
        inst.name = name + " #" + std::to_string(i + 1);
        inst.local = nodeLocal(&tmp);
        std::vector<ImportedMesh> copy = parts;
        for (ImportedMesh& im : copy) im.name = inst.name;
        addParts(std::move(copy), inst, ctx);
        out.children.push_back(std::move(inst));
    }
}

/// Düğümü ve altını çevirir. İçeriği olmayan alt ağaçlar (boş yardımcılar, eklemler) atılır;
/// ışık ve kameralar dünya uzayında ayrıca toplanır. İskeletli mesh kökte, birim dönüşümle durur.
bool convertNode(cgltf_node* node, ImportedNode& out, ImportedNode& root, int depth, Ctx& ctx) {
    if (!nodeOwned(ctx.data, node) || depth > kMaxGltfNodeDepth || !parentChainFinite(ctx.data, node) ||
        !ctx.seen.insert(node).second) {
        ctx.failed = true;
        ctx.error = "glTF düğüm ağacı bozuk (döngü ya da paylaşılan çocuk)";
        return false;
    }
    const size_t index = static_cast<size_t>(node - ctx.data->nodes);
    out.name = nodeName(node, index);
    out.local = nodeLocal(node);
    if (!finiteMatrix(out.local.matrix())) {
        ctx.failed = true;
        ctx.error = "glTF düğüm dönüşümü geçersiz (NaN)";
        return false;
    }
    bool content = false;
    if (node->mesh) {
        if (!meshOwned(ctx.data, node->mesh)) {
            ctx.failed = true;
            ctx.error = "glTF mesh başvurusu geçersiz";
            return false;
        }
        if (node->skin) {
            ImportedNode sk;
            sk.name = out.name;
            addParts(meshParts(node, node->mesh, out.name, ctx), sk, ctx);
            if (!sk.meshes.empty()) {
                ++ctx.skinned;
                root.children.push_back(std::move(sk));
            }
        } else if (node->has_mesh_gpu_instancing) {
            addGpuInstances(node, out.name, out, ctx);
            content = !out.children.empty();
        } else {
            addParts(meshParts(node, node->mesh, out.name, ctx), out, ctx);
            content = !out.meshes.empty();
        }
    }
    if (ctx.failed) return false;
    // Işık/kamera düğümleri readLightsAndCameras'ta dünya uzayında toplanır.
    for (size_t i = 0; i < node->children_count && !ctx.failed; ++i) {
        ImportedNode child;
        if (convertNode(node->children[i], child, root, depth + 1, ctx)) {
            out.children.push_back(std::move(child));
            content = true;
        }
    }
    return content && !ctx.failed;
}

// ───────────────────────────── Işıklar ve kameralar ─────────────────────────────

void accumulateBounds(const ImportedNode& n, const Transform& parent, const ImportedModel& model, AABB& box) {
    const Transform world = parent * n.local;
    for (int k : n.meshes) {
        const auto& mesh = model.meshes[static_cast<size_t>(k)].mesh;
        if (!mesh) continue;
        const AABB b = mesh->bounds();
        for (int c = 0; c < 8; ++c) {
            const Vec3f p((c & 1) ? b.pMax.x : b.pMin.x, (c & 2) ? b.pMax.y : b.pMin.y, (c & 4) ? b.pMax.z : b.pMin.z);
            box.merge(world.transformPoint(p));
        }
    }
    for (const ImportedNode& c : n.children) accumulateBounds(c, world, model, box);
}

/// KHR_lights_punctual ve kameralar. Şiddetler önce glTF'in sayısal değeriyle alınır (Khronos örnek
/// görüntüleyicisi ve three.js böyle yorumlar: 1 cd ≈ motorun 1 birimi); modelin merkezindeki toplam
/// ışınım makul aralığın çok üstündeyse dosya fotometrik birim yazmıştır (Blender "Standard":
/// W × 683 lm/W) ve 683'e bölünür; yine de aralık dışındaysa düzey ölçeklenir, oranlar korunur.
void readLightsAndCameras(Ctx& ctx) {
    AABB box = AABB::empty();
    accumulateBounds(ctx.model.root, Transform(), ctx.model, box);
    const bool hasBox = box.pMin.x <= box.pMax.x;
    const Vec3f center = hasBox ? box.centroid() : Vec3f(0.0f);
    const float diag = hasBox ? (box.pMax - box.pMin).length() : 2.0f;

    std::vector<const cgltf_node*> nodes(ctx.seen.begin(), ctx.seen.end());
    std::sort(nodes.begin(), nodes.end()); // dosya sırası (dizi içindeki adres sırası)
    for (const cgltf_node* node : nodes) {
        if (!node->light && !node->camera) continue;
        const Transform world = nodeWorld(node);
        if (!finiteMatrix(world.matrix())) continue;
        const Vec3f pos = world.transformPoint(Vec3f(0.0f));
        Vec3f fwd = world.transformVector(Vec3f(0, 0, -1));
        fwd = fwd.lengthSquared() > 1e-12f ? fwd.normalized() : Vec3f(0, 0, -1);
        const size_t index = static_cast<size_t>(node - ctx.data->nodes);
        if (const cgltf_light* gl = node->light) {
            ImportedLight l;
            l.name = gl->name && *gl->name ? gl->name : nodeName(node, index);
            l.position = pos;
            l.direction = fwd;
            l.color = color3(gl->color).clamp(0.0f, 1e6f);
            l.intensity = std::max(0.0f, finiteFloat(gl->intensity) ? gl->intensity : 0.0f);
            l.aimDistance = std::max(0.05f * diag, (center - pos).length());
            switch (gl->type) {
            case cgltf_light_type_directional: l.type = ImportedLight::Type::Directional; break;
            case cgltf_light_type_spot: {
                l.type = ImportedLight::Type::Spot;
                const float outer = std::clamp(gl->spot_outer_cone_angle, 0.001f, 0.5f * PI);
                const float inner = std::clamp(gl->spot_inner_cone_angle, 0.0f, outer);
                l.coneAngleDeg = std::clamp(2.0f * outer / DEG_TO_RAD, 1.0f, 179.0f);
                l.coneBlend = std::clamp(1.0f - inner / outer, 0.0f, 1.0f);
                break;
            }
            default: l.type = ImportedLight::Type::Point; break;
            }
            ctx.model.lights.push_back(std::move(l));
        }
        if (const cgltf_camera* gc = node->camera) {
            ImportedCamera cam;
            cam.name = gc->name && *gc->name ? gc->name : nodeName(node, index);
            ImportedCameraKey k;
            k.eye = pos;
            const float along = (center - pos).dot(fwd);
            const float dist = along > 1e-3f ? along : std::max(1.0f, diag);
            k.target = pos + fwd * dist;
            if (gc->type == cgltf_camera_type_orthographic) {
                cam.orthographic = true;
                cam.orthoHeight = std::max(1e-4f, 2.0f * std::abs(gc->data.orthographic.ymag));
            } else {
                const float yfov = gc->data.perspective.yfov;
                k.fovDeg = std::clamp(finiteFloat(yfov) ? yfov / DEG_TO_RAD : 35.0f, 1.0f, 170.0f);
            }
            cam.keys.push_back(k);
            ctx.model.cameras.push_back(std::move(cam));
        }
    }

    // Işık düzeyi: merkezdeki toplam ışınım (yönlü E, nokta/spot I/d²).
    double total = 0.0;
    for (const ImportedLight& l : ctx.model.lights) {
        const float d2 = std::max(1e-6f, l.aimDistance * l.aimDistance);
        total += l.type == ImportedLight::Type::Directional ? l.intensity : l.intensity / d2;
    }
    constexpr double kLow = 0.05, kHigh = 50.0, kTarget = 3.0, kLmPerW = 683.0;
    double scale = 1.0;
    if (total > kHigh) {
        scale = 1.0 / kLmPerW;
        if (total * scale > kHigh || total * scale < kLow) scale = kTarget / total;
    } else if (total > 0.0 && total < kLow) {
        scale = kTarget / total;
    }
    if (scale != 1.0) {
        for (ImportedLight& l : ctx.model.lights) l.intensity *= static_cast<float>(scale);
        ctx.model.warnings.push_back(std::to_string(ctx.model.lights.size()) +
                                     (scale == 1.0 / kLmPerW
                                          ? " ışığın şiddeti fotometrik birimden çevrildi (683 lm/W)"
                                          : " ışığın düzeyi makul aralığın dışındaydı; ölçeklendi, oranlar korundu"));
    }
}

// ───────────────────────────── Sıkıştırma ─────────────────────────────

/// EXT_meshopt_compression: sıkıştırılmış görünümler meshoptimizer ile açılıp view->data'ya konur
/// (cgltf ve accessor okuyucu oradan okur).
bool decodeMeshopt(Ctx& ctx) {
    uint64_t total = 0;
    for (cgltf_size i = 0; i < ctx.data->buffer_views_count; ++i) {
        cgltf_buffer_view& v = ctx.data->buffer_views[i];
        if (!v.has_meshopt_compression) continue;
        const cgltf_meshopt_compression& mc = v.meshopt_compression;
        if (!mc.buffer || !mc.buffer->data || mc.offset > mc.buffer->size || mc.size > mc.buffer->size - mc.offset)
            return false;
        if (mc.count == 0 || mc.count > kMaxGltfCorners || mc.stride == 0 || mc.stride > 256) return false;
        const uint64_t bytes = static_cast<uint64_t>(mc.count) * mc.stride;
        total += bytes;
        if (total > kMaxDecodedBytes) return false;
        // cgltf_free, view->data'yı kendi free'siyle bırakır (cgltf'in kendi meshopt çözümü gibi):
        // tampon malloc ile ayrılır ve view'a atanınca sahipliği cgltf'e geçer.
        std::unique_ptr<uint8_t, decltype(&std::free)> buf(static_cast<uint8_t*>(std::malloc(static_cast<size_t>(bytes))),
                                                           &std::free);
        if (!buf) return false;
        const auto* src = static_cast<const unsigned char*>(mc.buffer->data) + mc.offset;
        int rc = -1;
        switch (mc.mode) {
        case cgltf_meshopt_compression_mode_attributes:
            if (mc.stride % 4 != 0) return false;
            rc = meshopt_decodeVertexBuffer(buf.get(), mc.count, mc.stride, src, mc.size);
            break;
        case cgltf_meshopt_compression_mode_triangles:
            if ((mc.stride != 2 && mc.stride != 4) || mc.count % 3 != 0) return false;
            rc = meshopt_decodeIndexBuffer(buf.get(), mc.count, mc.stride, src, mc.size);
            break;
        case cgltf_meshopt_compression_mode_indices:
            if (mc.stride != 2 && mc.stride != 4) return false;
            rc = meshopt_decodeIndexSequence(buf.get(), mc.count, mc.stride, src, mc.size);
            break;
        default: return false;
        }
        if (rc != 0) return false;
        switch (mc.filter) {
        case cgltf_meshopt_compression_filter_octahedral:
            if (mc.stride != 4 && mc.stride != 8) return false;
            meshopt_decodeFilterOct(buf.get(), mc.count, mc.stride);
            break;
        case cgltf_meshopt_compression_filter_quaternion:
            if (mc.stride != 8) return false;
            meshopt_decodeFilterQuat(buf.get(), mc.count, mc.stride);
            break;
        case cgltf_meshopt_compression_filter_exponential:
            if (mc.stride % 4 != 0) return false;
            meshopt_decodeFilterExp(buf.get(), mc.count, mc.stride);
            break;
        default: break;
        }
        v.data = buf.release();
        v.size = std::min<cgltf_size>(v.size, static_cast<cgltf_size>(bytes));
    }
    return true;
}

/// glTF animasyon kanallarını (T/R/S) örnekler ve ImportedModel::nodeAnimations içine yazar.
void readAnimations(Ctx& ctx) {
    if (!ctx.data || !ctx.data->animations || ctx.data->animations_count == 0) return;

    auto sampleTrack = [](const cgltf_animation_sampler* sm, float t, size_t comps, float* out) -> bool {
        if (!sm || !sm->input || !sm->output || sm->input->count == 0) return false;
        std::vector<float> times, vals;
        if (!readFloats(sm->input, 1, times) || !readFloats(sm->output, comps, vals)) return false;
        const size_t n = times.size();
        const bool cubic = (sm->interpolation == cgltf_interpolation_type_cubic_spline);
        const size_t stride = cubic ? comps * 3 : comps;
        const size_t valOff = cubic ? comps : 0;
        if (vals.size() < n * stride) return false;

        if (n == 1 || t <= times.front()) {
            for (size_t k = 0; k < comps; ++k) out[k] = vals[valOff + k];
            return true;
        }
        if (t >= times.back()) {
            for (size_t k = 0; k < comps; ++k) out[k] = vals[(n - 1) * stride + valOff + k];
            return true;
        }
        size_t hi = 1;
        while (hi < n && times[hi] < t) ++hi;
        const size_t lo = hi - 1;
        if (sm->interpolation == cgltf_interpolation_type_step) {
            for (size_t k = 0; k < comps; ++k) out[k] = vals[lo * stride + valOff + k];
            return true;
        }
        const float dt = std::max(1e-6f, times[hi] - times[lo]);
        const float u = std::clamp((t - times[lo]) / dt, 0.0f, 1.0f);
        for (size_t k = 0; k < comps; ++k) {
            const float a = vals[lo * stride + valOff + k];
            const float b = vals[hi * stride + valOff + k];
            out[k] = a + (b - a) * u;
        }
        return true;
    };

    for (cgltf_size ai = 0; ai < ctx.data->animations_count; ++ai) {
        const cgltf_animation& anim = ctx.data->animations[ai];
        const std::string clipName = anim.name && *anim.name ? anim.name : ("Anim_" + std::to_string(ai + 1));

        struct NodeChannels {
            const cgltf_animation_sampler* tr = nullptr;
            const cgltf_animation_sampler* rot = nullptr;
            const cgltf_animation_sampler* sc = nullptr;
            std::vector<float> times;
        };
        std::map<const cgltf_node*, NodeChannels> byNode;
        for (cgltf_size ci = 0; ci < anim.channels_count; ++ci) {
            const cgltf_animation_channel& ch = anim.channels[ci];
            if (!nodeOwned(ctx.data, ch.target_node) || !ch.sampler || !ch.sampler->input) continue;
            auto& nc = byNode[ch.target_node];
            if (ch.target_path == cgltf_animation_path_type_translation) nc.tr = ch.sampler;
            else if (ch.target_path == cgltf_animation_path_type_rotation) nc.rot = ch.sampler;
            else if (ch.target_path == cgltf_animation_path_type_scale) nc.sc = ch.sampler;
            else continue;
            std::vector<float> ts;
            if (readFloats(ch.sampler->input, 1, ts)) {
                nc.times.insert(nc.times.end(), ts.begin(), ts.end());
            }
        }

        for (auto& [node, nc] : byNode) {
            if (nc.times.empty()) continue;
            std::sort(nc.times.begin(), nc.times.end());
            std::vector<float> uniq;
            for (float t : nc.times) {
                if (uniq.empty() || std::abs(t - uniq.back()) > 1e-4f) uniq.push_back(t);
            }
            const size_t nIdx = static_cast<size_t>(node - ctx.data->nodes);
            ImportedNodeAnimation track;
            track.clipName = clipName;
            track.nodeName = nodeName(node, nIdx);
            track.keys.reserve(uniq.size());
            for (float t : uniq) {
                ImportedNodeAnimKey k;
                k.time = t;
                if (node->has_translation) k.translation = Vec3f(node->translation[0], node->translation[1], node->translation[2]);
                if (node->has_rotation) k.rotation = Vec4f(node->rotation[0], node->rotation[1], node->rotation[2], node->rotation[3]);
                if (node->has_scale) k.scale = Vec3f(node->scale[0], node->scale[1], node->scale[2]);
                float v3[3], v4[4];
                if (nc.tr && sampleTrack(nc.tr, t, 3, v3)) k.translation = Vec3f(v3[0], v3[1], v3[2]);
                if (nc.rot && sampleTrack(nc.rot, t, 4, v4)) {
                    const float len = std::sqrt(v4[0] * v4[0] + v4[1] * v4[1] + v4[2] * v4[2] + v4[3] * v4[3]);
                    if (len > 1e-6f) k.rotation = Vec4f(v4[0] / len, v4[1] / len, v4[2] / len, v4[3] / len);
                }
                if (nc.sc && sampleTrack(nc.sc, t, 3, v3)) k.scale = Vec3f(v3[0], v3[1], v3[2]);
                track.keys.push_back(k);
            }
            ctx.model.nodeAnimations.push_back(std::move(track));
        }
    }
}

/// Dosyanın şart koştuğu (extensionsRequired) ama okunamayan uzantılar.
std::vector<std::string> unsupportedRequired(const cgltf_data* data) {
    std::set<std::string> supported = {
        "KHR_materials_pbrSpecularGlossiness", "KHR_materials_unlit", "KHR_materials_emissive_strength",
        "KHR_materials_ior", "KHR_materials_transmission", "KHR_materials_volume", "KHR_materials_clearcoat",
        "KHR_materials_sheen", "KHR_materials_specular", "KHR_materials_iridescence", "KHR_materials_anisotropy",
        "KHR_materials_dispersion", "KHR_materials_diffuse_transmission", "KHR_materials_variants",
        "KHR_texture_transform", "KHR_texture_basisu", "KHR_mesh_quantization", "KHR_lights_punctual",
        "EXT_meshopt_compression", "KHR_meshopt_compression", "EXT_mesh_gpu_instancing",
#ifdef PHOTON_HAS_DRACO
        "KHR_draco_mesh_compression",
#endif
    };
    if (webpSupported()) supported.insert("EXT_texture_webp");
    std::vector<std::string> out;
    for (cgltf_size i = 0; i < data->extensions_required_count; ++i)
        if (data->extensions_required[i] && !supported.count(data->extensions_required[i]))
            out.emplace_back(data->extensions_required[i]);
    return out;
}

void addWarnings(Ctx& ctx) {
    auto& w = ctx.model.warnings;
    auto join = [](const std::set<std::string>& s) {
        std::string r;
        for (const std::string& x : s) r += (r.empty() ? "" : ", ") + x;
        return r;
    };
    if (ctx.missingTextures) w.push_back(std::to_string(ctx.missingTextures) + " doku dosyası bulunamadı");
    if (ctx.unsupportedTextures)
        w.push_back(std::to_string(ctx.unsupportedTextures) + " doku okunamadı (KTX2 BasisLZ/UASTC" +
                    (webpSupported() ? " desteklenmiyor)" : " veya WebP bu derlemede yok)"));
    if (!ctx.averaged.empty()) w.push_back("Dokuyla değil ortalama değerle alınan girişler: " + join(ctx.averaged));
    if (!ctx.approximated.empty()) w.push_back("Yaklaşık çevrilen özellikler: " + join(ctx.approximated));
    if (ctx.uvSetConflicts)
        w.push_back(std::to_string(ctx.uvSetConflicts) + " malzemede dokular farklı UV kümeleri kullanıyor; taban rengininki alındı");
    if (ctx.uvTransformConflicts)
        w.push_back(std::to_string(ctx.uvTransformConflicts) +
                    " malzemede dokuların UV dönüşümleri farklı; taban rengininki uygulandı");
    if (ctx.specGloss)
        w.push_back(std::to_string(ctx.specGloss) + " eski speküler-parlaklık malzemesi metal/pürüzlülüğe çevrildi");
    if (ctx.skinned) w.push_back(std::to_string(ctx.skinned) + " iskeletli mesh varsayılan duruşuyla alındı");
    if (ctx.skippedInstances) w.push_back(std::to_string(ctx.skippedInstances) + " örnek sınır nedeniyle atlandı");
}

/// Kök düğüm listesi: varsayılan sahne, yoksa ebeveynsiz düğümler.
std::vector<cgltf_node*> rootNodes(cgltf_data* data, bool& ok) {
    std::vector<cgltf_node*> roots;
    ok = true;
    const cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count ? &data->scenes[0] : nullptr);
    if (scene) {
        if (scene->nodes_count && !scene->nodes) {
            ok = false;
            return roots;
        }
        roots.assign(scene->nodes, scene->nodes + scene->nodes_count);
    } else {
        for (size_t i = 0; i < data->nodes_count; ++i)
            if (!data->nodes[i].parent) roots.push_back(&data->nodes[i]);
    }
    return roots;
}

} // namespace

// Akış: dosya boyutu → JSON ayrıştır → sayım/tampon sınırları → tamponları yükle → meshopt aç →
// sahneyi gez → ışık/kamera/animasyon. Herhangi bir adımda hata olursa yarım sonuç yerine boş model döner.
ImportedModel GltfLoader::loadModel(const std::string& path, std::string* error) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return ImportedModel{};
    };
    const fs::path file = pathFromUtf8(path);
    if (!fileWithin(file, kMaxGltfFileBytes)) return fail("glTF dosyası yok ya da çok büyük: " + path);

    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) return fail("glTF okunamadı: " + path);
    std::unique_ptr<cgltf_data, void (*)(cgltf_data*)> guard(data, cgltf_free);

    Ctx ctx;
    ctx.data = data;
    ctx.baseDir = file.parent_path();
    if (!countsOk(data) || !buffersWithinLimit(data, ctx.baseDir)) return fail("glTF sınırları aşıyor: " + path);
    if (const auto missing = unsupportedRequired(data); !missing.empty()) {
        std::string list;
        for (const std::string& m : missing) list += (list.empty() ? "" : ", ") + m;
        return fail("glTF desteklenmeyen zorunlu uzantı kullanıyor: " + list);
    }
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success)
        return fail("glTF tamponları yüklenemedi: " + path);
    if (!decodeMeshopt(ctx)) return fail("glTF meshopt sıkıştırması açılamadı: " + path);

    for (cgltf_size vi = 0; vi < data->variants_count; ++vi) {
        const char* vn = data->variants[vi].name;
        ctx.model.materialVariants.push_back(vn && *vn ? vn : ("Variant_" + std::to_string(vi + 1)));
    }

    ctx.model.root.name = pathToUtf8(file.stem());
    bool rootsOk = true;
    const std::vector<cgltf_node*> roots = rootNodes(data, rootsOk);
    if (!rootsOk) return fail("glTF sahnesi bozuk: " + path);
    for (cgltf_node* n : roots) {
        ImportedNode child;
        if (convertNode(n, child, ctx.model.root, 1, ctx)) ctx.model.root.children.push_back(std::move(child));
        if (ctx.failed) return fail(ctx.error + ": " + path);
    }
    // Sahne ağacı hiç mesh vermediyse (ör. düğümsüz dosya) mesh'ler birim dönüşümle doğrudan alınır.
    if (ctx.model.meshes.empty()) {
        for (size_t mi = 0; mi < data->meshes_count && !ctx.failed; ++mi) {
            const cgltf_mesh& mesh = data->meshes[mi];
            const std::string name = mesh.name && *mesh.name ? mesh.name : "Mesh " + std::to_string(mi + 1);
            addParts(meshParts(nullptr, &mesh, name, ctx), ctx.model.root, ctx);
        }
        if (ctx.failed) return fail(ctx.error + ": " + path);
    }
    readLightsAndCameras(ctx);
    readAnimations(ctx);
    addWarnings(ctx);
    return std::move(ctx.model);
}

GltfLoadResult GltfLoader::load(const std::string& path, const Material* defaultMaterial) {
    GltfLoadResult result;
    std::string err;
    ImportedModel model = loadModel(path, &err);
    if (model.meshes.empty()) {
        if (!err.empty()) std::cerr << err << std::endl;
        return result;
    }
    // Her parçanın dünya dönüşümü (dosya sırası korunur: eski projeler sourceIndex ile eşler).
    std::vector<Transform> world(model.meshes.size());
    std::vector<bool> placed(model.meshes.size(), false);
    auto walk = [&](auto&& self, const ImportedNode& n, const Transform& parent) -> void {
        const Transform w = parent * n.local;
        for (int k : n.meshes) {
            world[static_cast<size_t>(k)] = w;
            placed[static_cast<size_t>(k)] = true;
        }
        for (const ImportedNode& c : n.children) self(self, c, w);
    };
    walk(walk, model.root, Transform());
    for (size_t k = 0; k < model.meshes.size(); ++k) {
        if (!placed[k]) continue;
        const ImportedMesh& im = model.meshes[k];
        const Transform& w = world[k];
        const Mat4f& wm = w.matrix();
        const float det3 = wm(0, 0) * (wm(1, 1) * wm(2, 2) - wm(1, 2) * wm(2, 1)) -
                           wm(0, 1) * (wm(1, 0) * wm(2, 2) - wm(1, 2) * wm(2, 0)) +
                           wm(0, 2) * (wm(1, 0) * wm(2, 1) - wm(1, 1) * wm(2, 0));
        std::vector<Vec3f> pos(im.mesh->positions().size()), nrm(im.mesh->normals().size());
        for (size_t i = 0; i < pos.size(); ++i) pos[i] = w.transformPoint(im.mesh->positions()[i]);
        for (size_t i = 0; i < nrm.size(); ++i) {
            const Vec3f n = w.transformNormal(im.mesh->normals()[i]);
            nrm[i] = n.lengthSquared() > 0.0f ? n.normalized() : n;
        }
        std::vector<uint32_t> idx = im.mesh->indices();
        if (det3 < 0.0f) {
            for (size_t i = 0; i + 2 < idx.size(); i += 3) std::swap(idx[i + 1], idx[i + 2]);
        }
        std::shared_ptr<Material> mat = im.material;
        if (!mat && !defaultMaterial) mat = std::make_shared<Lambertian>(Color3f(0.8f));
        auto mesh = std::make_shared<TriangleMesh>(pos, nrm, im.mesh->uvs(), idx,
                                                   mat ? mat.get() : defaultMaterial);
        if (im.mesh->hasTangents()) {
            std::vector<Vec4f> tans = im.mesh->tangents();
            const float signFlip = det3 < 0.0f ? -1.0f : 1.0f;
            for (Vec4f& t : tans) {
                Vec3f tv = w.transformVector(Vec3f(t.x, t.y, t.z));
                if (tv.lengthSquared() > 1e-12f) tv = tv.normalized();
                t = Vec4f(tv.x, tv.y, tv.z, t.w * signFlip);
            }
            mesh->setTangents(std::move(tans));
        }
        result.meshes.push_back(std::move(mesh));
        result.materials.push_back(std::move(mat));
    }
    result.warnings = std::move(model.warnings);
    return result;
}

bool gltfDracoAvailable() {
#ifdef PHOTON_HAS_DRACO
    return true;
#else
    return false;
#endif
}

} // namespace photon
