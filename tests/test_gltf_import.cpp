// glTF 2.0 içe aktarıcısı (io/gltf_loader): düğüm ağacı ve adlar, paylaşılan mesh, eski düz biçim,
// şerit/yelpaze, sparse ve nicemlenmiş öznitelikler, KHR_texture_transform, faktör × doku pişirme,
// KHR_materials_* eşlemeleri, ışıklar ve kameralar, GPU örnekleme, iskelet ve morf duruşu,
// EXT_meshopt_compression, KHR_draco_mesh_compression, EXT_texture_webp ve proje dosyasının eski
// düzeni. Her test küçük bir .gltf dosyasını (gömülü base64 tamponla) kendisi yazar; Khronos örnek
// modelleriyle elle yapılan karşılaştırma docs/architecture.md §glTF'te.
#include <gtest/gtest.h>

#include "core/image/image_io.h"
#include "core/math/constants.h"
#include "geometry/surface_interaction.h"
#include "io/gltf_loader.h"
#include "io/imported_model.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "scene/model_import.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"
#include "scene/scene_node.h"

#include <meshoptimizer.h>
#include <nlohmann/json.hpp>

#ifdef PHOTON_TEST_DRACO
#include <draco/compression/encode.h>
#include <draco/mesh/triangle_soup_mesh_builder.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace photon;
namespace fs = std::filesystem;

namespace {

fs::path testDir() {
    static const fs::path dir = [] {
        fs::path d = fs::temp_directory_path() / "photon_gltf_tests";
        std::error_code ec;
        fs::remove_all(d, ec);
        fs::create_directories(d);
        setEmbeddedTextureCacheDir((d / "cache").string());
        return d;
    }();
    return dir;
}

std::string base64(const std::vector<uint8_t>& in) {
    static const char* tbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const uint32_t v = (uint32_t(in[i]) << 16) | (uint32_t(in[i + 1]) << 8) | in[i + 2];
        for (int k = 3; k >= 0; --k) out += tbl[(v >> (6 * k)) & 63];
    }
    if (i + 1 == in.size()) {
        const uint32_t v = uint32_t(in[i]) << 16;
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == in.size()) {
        const uint32_t v = (uint32_t(in[i]) << 16) | (uint32_t(in[i + 1]) << 8);
        out += tbl[(v >> 18) & 63];
        out += tbl[(v >> 12) & 63];
        out += tbl[(v >> 6) & 63];
        out += '=';
    }
    return out;
}

/// Tek tamponlu glTF yazıcısı: görünümler ve erişiciler eklenir, JSON'un geri kalanı (düğümler,
/// mesh'ler, malzemeler...) testte elle yazılır.
struct Gltf {
    std::vector<uint8_t> bin;
    nlohmann::json views = nlohmann::json::array();
    nlohmann::json accessors = nlohmann::json::array();

    int view(const void* data, size_t bytes, int stride = 0) {
        while (bin.size() % 4) bin.push_back(0);
        nlohmann::json v = {{"buffer", 0}, {"byteOffset", bin.size()}, {"byteLength", bytes}};
        if (stride) v["byteStride"] = stride;
        const auto* p = static_cast<const uint8_t*>(data);
        bin.insert(bin.end(), p, p + bytes);
        views.push_back(v);
        return static_cast<int>(views.size()) - 1;
    }
    int accessor(nlohmann::json a) {
        accessors.push_back(std::move(a));
        return static_cast<int>(accessors.size()) - 1;
    }
    /// float erişici; VEC3'te min/max da yazılır (POSITION için şart).
    int floats(const std::vector<float>& v, const char* type) {
        const int comps = std::strcmp(type, "SCALAR") == 0 ? 1 : std::strcmp(type, "VEC2") == 0 ? 2
                          : std::strcmp(type, "VEC3") == 0 ? 3 : std::strcmp(type, "VEC4") == 0 ? 4 : 16;
        nlohmann::json a = {{"bufferView", view(v.data(), v.size() * 4)}, {"componentType", 5126},
                            {"count", v.size() / static_cast<size_t>(comps)}, {"type", type}};
        if (comps == 3) {
            std::vector<float> lo(3, 1e30f), hi(3, -1e30f);
            for (size_t i = 0; i < v.size(); ++i) {
                lo[i % 3] = std::min(lo[i % 3], v[i]);
                hi[i % 3] = std::max(hi[i % 3], v[i]);
            }
            a["min"] = lo;
            a["max"] = hi;
        }
        return accessor(a);
    }
    int indices(const std::vector<uint32_t>& v) {
        return accessor({{"bufferView", view(v.data(), v.size() * 4)}, {"componentType", 5125},
                         {"count", v.size()}, {"type", "SCALAR"}});
    }
    std::string write(const std::string& name, nlohmann::json doc) {
        doc["asset"] = {{"version", "2.0"}};
        if (!bin.empty()) {
            doc["buffers"] = nlohmann::json::array(
                {{{"byteLength", bin.size()}, {"uri", "data:application/octet-stream;base64," + base64(bin)}}});
            doc["bufferViews"] = views;
            doc["accessors"] = accessors;
        }
        const fs::path p = testDir() / (name + ".gltf");
        std::ofstream(p, std::ios::binary) << doc.dump(1);
        return p.string();
    }
};

/// (0,0,0) (1,0,0) (0,1,0) üçgeni, +Z normalli, UV'leri köşelerle aynı.
nlohmann::json unitTriangle(Gltf& g) {
    const int pos = g.floats({0, 0, 0, 1, 0, 0, 0, 1, 0}, "VEC3");
    const int nrm = g.floats({0, 0, 1, 0, 0, 1, 0, 0, 1}, "VEC3");
    const int uv = g.floats({0, 0, 1, 0, 0, 1}, "VEC2");
    const int idx = g.indices({0, 1, 2});
    return {{"attributes", {{"POSITION", pos}, {"NORMAL", nrm}, {"TEXCOORD_0", uv}}}, {"indices", idx}};
}

ImportedModel loadOk(const std::string& path) {
    std::string err;
    ImportedModel m = GltfLoader::loadModel(path, &err);
    EXPECT_FALSE(m.empty()) << err;
    return m;
}

const ImportedNode* findNode(const ImportedNode& n, const std::string& name) {
    if (n.name == name) return &n;
    for (const ImportedNode& c : n.children)
        if (const ImportedNode* f = findNode(c, name)) return f;
    return nullptr;
}

/// Her mesh parçasının dünya dönüşümü (ImportedModel::meshes sırası).
std::vector<Transform> worldOfParts(const ImportedModel& m) {
    std::vector<Transform> world(m.meshes.size());
    std::function<void(const ImportedNode&, const Transform&)> walk = [&](const ImportedNode& n, const Transform& p) {
        const Transform w = p * n.local;
        for (int k : n.meshes) world[static_cast<size_t>(k)] = w;
        for (const ImportedNode& c : n.children) walk(c, w);
    };
    walk(m.root, Transform());
    return world;
}

const ImportedMesh* partNamed(const ImportedModel& m, const std::string& name) {
    for (const ImportedMesh& im : m.meshes)
        if (im.name == name) return &im;
    return nullptr;
}

void expectNear(const Vec3f& a, const Vec3f& b, float eps = 1e-4f) {
    EXPECT_NEAR(a.x, b.x, eps);
    EXPECT_NEAR(a.y, b.y, eps);
    EXPECT_NEAR(a.z, b.z, eps);
}

bool hasUv(const TriangleMesh& mesh, float u, float v, float eps = 1e-4f) {
    for (const Vec2f& t : mesh.uvs())
        if (std::abs(t.x - u) < eps && std::abs(t.y - v) < eps) return true;
    return false;
}

Color3f emissionOf(const DisneyMaterial& d) { return d.emitted(SurfaceInteraction{}); }

} // namespace

TEST(GltfImport, HierarchyNamesAndSharedMesh) {
    Gltf g;
    const nlohmann::json prim = unitTriangle(g);
    const std::string path = g.write("hierarchy", {
        {"scene", 0},
        {"scenes", {{{"nodes", {0}}}}},
        {"nodes", {{{"name", "Araba"}, {"translation", {10, 0, 0}}, {"children", {1, 2}}},
                   {{"name", "Teker Sol"}, {"mesh", 0}, {"translation", {0, 0, 1}}},
                   {{"name", "Teker Sag"}, {"mesh", 0}, {"translation", {0, 0, -1}}}}},
        {"meshes", {{{"name", "Teker"}, {"primitives", {prim}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 2u);
    const ImportedNode* car = findNode(m.root, "Araba");
    ASSERT_NE(car, nullptr);
    ASSERT_EQ(car->children.size(), 2u);
    EXPECT_EQ(car->children[0].name, "Teker Sol");
    EXPECT_EQ(car->children[1].name, "Teker Sag");
    // Aynı glTF mesh'i: tek geometri, iki düğüm.
    EXPECT_EQ(m.meshes[0].mesh, m.meshes[1].mesh);
    // Mesh yerel uzayda kalır; konum düğüm zincirinden gelir.
    expectNear(m.meshes[0].mesh->positions()[1], Vec3f(1, 0, 0));
    const auto world = worldOfParts(m);
    expectNear(world[0].transformPoint(Vec3f(0.0f)), Vec3f(10, 0, 1));
    expectNear(world[1].transformPoint(Vec3f(0.0f)), Vec3f(10, 0, -1));

    // Eski düz biçim: aynı sıra, dünya uzayına gömülü, ayrı mesh'ler.
    const GltfLoadResult flat = GltfLoader::load(path, nullptr);
    ASSERT_EQ(flat.meshes.size(), 2u);
    expectNear(flat.meshes[0]->positions()[0], Vec3f(10, 0, 1));
    expectNear(flat.meshes[1]->positions()[0], Vec3f(10, 0, -1));
}

TEST(GltfImport, StripAndFanKeepWinding) {
    Gltf g;
    // Şerit: 4 köşe → 2 üçgen; yelpaze: merkez + 4 köşe → 3 üçgen. Normal yok → düz normaller.
    const int strip = g.floats({0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0}, "VEC3");
    const int fan = g.floats({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, -1, 1, 0}, "VEC3");
    const std::string path = g.write("modes", {
        {"nodes", {{{"name", "Serit"}, {"mesh", 0}}, {{"name", "Yelpaze"}, {"mesh", 1}}}},
        {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", strip}}}, {"mode", 5}}}}},
                    {{"primitives", {{{"attributes", {{"POSITION", fan}}}, {"mode", 6}}}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 2u);
    const size_t expected[2] = {2, 3};
    for (size_t k = 0; k < 2; ++k) {
        const TriangleMesh& mesh = *m.meshes[k].mesh;
        ASSERT_EQ(mesh.indices().size(), expected[k] * 3) << m.meshes[k].name;
        for (size_t t = 0; t < mesh.indices().size(); t += 3) {
            const Vec3f a = mesh.positions()[mesh.indices()[t]];
            const Vec3f b = mesh.positions()[mesh.indices()[t + 1]];
            const Vec3f c = mesh.positions()[mesh.indices()[t + 2]];
            EXPECT_GT((b - a).cross(c - a).z, 0.0f) << m.meshes[k].name << " üçgen " << t / 3;
        }
    }
}

TEST(GltfImport, SparseAndQuantizedAttributes) {
    Gltf g;
    // Sparse: taban konumlar sıfır, köşe 1 ve 2 seyrek değerlerle (0'dan farklı) değiştirilir.
    const std::vector<float> zeros(9, 0.0f);
    const int baseView = g.view(zeros.data(), zeros.size() * 4);
    const std::vector<uint16_t> sparseIdx = {1, 2};
    const std::vector<float> sparseVal = {2, 0, 0, 0, 3, 0};
    const int idxView = g.view(sparseIdx.data(), sparseIdx.size() * 2);
    const int valView = g.view(sparseVal.data(), sparseVal.size() * 4);
    const int sparsePos = g.accessor({{"bufferView", baseView}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"},
                                      {"min", {0, 0, 0}}, {"max", {2, 3, 0}},
                                      {"sparse", {{"count", 2},
                                                  {"indices", {{"bufferView", idxView}, {"componentType", 5123}}},
                                                  {"values", {{"bufferView", valView}}}}}});
    // Nicemleme (KHR_mesh_quantization): konum SHORT (normalize değil), UV UNSIGNED_SHORT normalize.
    const std::vector<int16_t> qpos = {0, 0, 0, 0, 100, 0, 0, 0, 0, 50, 0, 0}; // VEC3 + dolgu (adım 8 bayt)
    const std::vector<uint16_t> quv = {0, 0, 65535, 0, 0, 32768};
    const int qposView = g.view(qpos.data(), qpos.size() * 2, 8);
    const int quvView = g.view(quv.data(), quv.size() * 2);
    const int qPos = g.accessor({{"bufferView", qposView}, {"componentType", 5122}, {"count", 3}, {"type", "VEC3"},
                                 {"min", {0, 0, 0}}, {"max", {100, 50, 0}}});
    const int qUv = g.accessor({{"bufferView", quvView}, {"componentType", 5123}, {"normalized", true}, {"count", 3},
                                {"type", "VEC2"}});
    const std::string path = g.write("sparse_quant", {
        {"extensionsUsed", {"KHR_mesh_quantization"}},
        {"extensionsRequired", {"KHR_mesh_quantization"}},
        {"nodes", {{{"name", "Seyrek"}, {"mesh", 0}}, {{"name", "Nicem"}, {"mesh", 1}, {"scale", {0.01, 0.01, 0.01}}}}},
        {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", sparsePos}}}}}}},
                    {{"primitives", {{{"attributes", {{"POSITION", qPos}, {"TEXCOORD_0", qUv}}}}}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 2u);
    const TriangleMesh& sparse = *partNamed(m, "Seyrek")->mesh;
    // Normalsiz primitive üçgen başına açılır: köşe sırası korunur.
    ASSERT_EQ(sparse.positions().size(), 3u);
    expectNear(sparse.positions()[0], Vec3f(0, 0, 0));
    expectNear(sparse.positions()[1], Vec3f(2, 0, 0));
    expectNear(sparse.positions()[2], Vec3f(0, 3, 0));

    const ImportedMesh* q = partNamed(m, "Nicem");
    ASSERT_NE(q, nullptr);
    expectNear(q->mesh->positions()[1], Vec3f(100, 0, 0));
    EXPECT_TRUE(hasUv(*q->mesh, 1.0f, 0.0f));
    EXPECT_TRUE(hasUv(*q->mesh, 0.0f, 32768.0f / 65535.0f));
    const auto world = worldOfParts(m);
    expectNear(world[1].transformPoint(Vec3f(100, 0, 0)), Vec3f(1, 0, 0));
}

TEST(GltfImport, TextureTransformAndFactorBakes) {
    // 1×1 beyaz doku ve 1×1 (pürüz 255, metal 255) doku.
    const uint8_t white[4] = {255, 255, 255, 255};
    ASSERT_TRUE(saveRGBA8PNG(white, 1, 1, (testDir() / "white.png").string(), false));
    Gltf g;
    const nlohmann::json prim = unitTriangle(g);
    nlohmann::json p0 = prim, p1 = prim, p2 = prim;
    p0["material"] = 0;
    p1["material"] = 1;
    p2["material"] = 2;
    // KHR_texture_transform: offset (0.5, 0), rotation π/2, scale (2, 2).
    const nlohmann::json xform = {{"KHR_texture_transform", {{"offset", {0.5, 0.0}}, {"rotation", PI / 2}, {"scale", {2.0, 2.0}}}}};
    const std::string path = g.write("texture_transform", {
        {"extensionsUsed", {"KHR_texture_transform"}},
        {"images", {{{"uri", "white.png"}}}},
        {"textures", {{{"source", 0}}}},
        {"materials",
         {{{"name", "Donuk"}, {"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}, {"extensions", xform}}}}}},
          {{"name", "Yarim"},
           {"pbrMetallicRoughness", {{"baseColorFactor", {0.5, 1, 1, 1}}, {"baseColorTexture", {{"index", 0}}},
                                     {"metallicRoughnessTexture", {{"index", 0}}}, {"roughnessFactor", 0.5}}}},
          {{"name", "Tam"}, {"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}}}}}}}},
        {"nodes", {{{"name", "A"}, {"mesh", 0}}, {{"name", "B"}, {"mesh", 1}}, {{"name", "C"}, {"mesh", 2}}}},
        {"meshes", {{{"primitives", {p0}}}, {{"primitives", {p1}}}, {{"primitives", {p2}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 3u);

    // uv' = T · R · S · uv, R = [[cos, sin], [−sin, cos]] (görüntü saat yönünde döner; Khronos
    // TextureTransformTest'in okları bu yönde doğru işarete çıkar).
    const TriangleMesh& a = *partNamed(m, "A")->mesh;
    EXPECT_TRUE(hasUv(a, 0.5f, 0.0f));
    EXPECT_TRUE(hasUv(a, 0.5f, -2.0f)); // (1, 0)
    EXPECT_TRUE(hasUv(a, 2.5f, 0.0f));  // (0, 1)

    // Faktör 1: dosyanın kendisi. Faktör (0.5, 1, 1): türetilmiş doğrusal EXR.
    const auto* full = dynamic_cast<const DisneyMaterial*>(partNamed(m, "C")->material.get());
    ASSERT_NE(full, nullptr);
    EXPECT_EQ(fs::path(full->albedoMap()).filename(), "white.png");
    const auto* half = dynamic_cast<const DisneyMaterial*>(partNamed(m, "B")->material.get());
    ASSERT_NE(half, nullptr);
    ASSERT_NE(half->albedoMap(), full->albedoMap());
    const auto baked = loadImageEXR(half->albedoMap());
    ASSERT_TRUE(baked.has_value());
    EXPECT_NEAR(baked->getPixel(0, 0).r, 0.5f, 1e-3f);
    EXPECT_NEAR(baked->getPixel(0, 0).g, 1.0f, 1e-3f);
    // Pürüz/metal dokusu (G, B) faktörlerle çarpılıp tek dosyaya pişirilir.
    EXPECT_FALSE(half->roughnessMap().empty());
    EXPECT_EQ(half->roughnessMap(), half->metalnessMap());
    std::vector<uint8_t> mr;
    int w = 0, h = 0;
    ASSERT_TRUE(loadRGBA8(half->roughnessMap(), mr, w, h));
    EXPECT_NEAR(mr[1], 128, 1);
    EXPECT_EQ(mr[2], 255);
}

TEST(GltfImport, MaterialExtensionsMapToEngineMaterials) {
    Gltf g;
    const nlohmann::json prim = unitTriangle(g);
    nlohmann::json meshes = nlohmann::json::array(), nodes = nlohmann::json::array();
    const char* names[] = {"Cam", "Ince", "Vernik", "SpecGloss", "Isiksiz", "Isiyan"};
    for (int i = 0; i < 6; ++i) {
        nlohmann::json p = prim;
        p["material"] = i;
        meshes.push_back({{"primitives", {p}}});
        nodes.push_back({{"name", names[i]}, {"mesh", i}});
    }
    const std::string path = g.write("materials", {
        {"extensionsUsed", {"KHR_materials_transmission", "KHR_materials_volume", "KHR_materials_ior",
                            "KHR_materials_dispersion", "KHR_materials_iridescence", "KHR_materials_clearcoat",
                            "KHR_materials_sheen", "KHR_materials_anisotropy", "KHR_materials_specular",
                            "KHR_materials_pbrSpecularGlossiness", "KHR_materials_unlit",
                            "KHR_materials_emissive_strength"}},
        {"materials",
         {{{"pbrMetallicRoughness", {{"metallicFactor", 0.0}, {"roughnessFactor", 0.0}}},
           {"extensions",
            {{"KHR_materials_transmission", {{"transmissionFactor", 1.0}}},
             {"KHR_materials_ior", {{"ior", 1.4}}},
             {"KHR_materials_volume", {{"thicknessFactor", 1.0}, {"attenuationDistance", 2.0},
                                       {"attenuationColor", {0.5, 0.6, 0.7}}}},
             {"KHR_materials_dispersion", {{"dispersion", 0.1}}}}}},
          {{"pbrMetallicRoughness", {{"metallicFactor", 0.0}, {"roughnessFactor", 0.0}}},
           {"extensions",
            {{"KHR_materials_transmission", {{"transmissionFactor", 1.0}}},
             {"KHR_materials_iridescence", {{"iridescenceFactor", 1.0}, {"iridescenceThicknessMaximum", 300.0}}}}}},
          {{"pbrMetallicRoughness", {{"metallicFactor", 0.0}, {"roughnessFactor", 0.4}}},
           {"extensions",
            {{"KHR_materials_clearcoat", {{"clearcoatFactor", 0.8}, {"clearcoatRoughnessFactor", 0.2}}},
             {"KHR_materials_sheen", {{"sheenColorFactor", {0.5, 0.25, 0.0}}, {"sheenRoughnessFactor", 0.3}}},
             {"KHR_materials_anisotropy", {{"anisotropyStrength", 0.6}}},
             {"KHR_materials_specular", {{"specularFactor", 0.5}}}}}},
          {{"extensions",
            {{"KHR_materials_pbrSpecularGlossiness",
              {{"diffuseFactor", {0.8, 0.2, 0.2, 1.0}}, {"specularFactor", {0.04, 0.04, 0.04}},
               {"glossinessFactor", 0.75}}}}}},
          {{"pbrMetallicRoughness", {{"baseColorFactor", {0.2, 0.4, 0.6, 1.0}}}},
           {"extensions", {{"KHR_materials_unlit", nlohmann::json::object()}}}},
          {{"emissiveFactor", {1.0, 0.5, 0.0}},
           {"extensions", {{"KHR_materials_emissive_strength", {{"emissiveStrength", 4.0}}}}}}}},
        {"nodes", nodes},
        {"meshes", meshes},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 6u);

    // Hacimli tam geçirgen yalıtkan → cam: soğurma, IOR, Abbe = 20 / dispersiyon.
    const auto* glass = dynamic_cast<const Dielectric*>(partNamed(m, "Cam")->material.get());
    ASSERT_NE(glass, nullptr);
    EXPECT_FALSE(glass->thinWalled());
    EXPECT_NEAR(glass->ior(), 1.4f, 1e-5f);
    EXPECT_NEAR(glass->absorptionDistance(), 2.0f, 1e-5f);
    EXPECT_NEAR(glass->absorptionColor().g, 0.6f, 1e-5f);
    EXPECT_NEAR(glass->abbe(), 200.0f, 1e-3f);

    // Hacimsiz → ince duvar; ince film kalınlığı iridescence'tan.
    const auto* thin = dynamic_cast<const Dielectric*>(partNamed(m, "Ince")->material.get());
    ASSERT_NE(thin, nullptr);
    EXPECT_TRUE(thin->thinWalled());
    EXPECT_NEAR(thin->thinFilmThickness(), 300.0f, 1e-3f);

    const auto* coat = dynamic_cast<const DisneyMaterial*>(partNamed(m, "Vernik")->material.get());
    ASSERT_NE(coat, nullptr);
    EXPECT_NEAR(coat->clearCoat(), 0.8f, 1e-5f);
    EXPECT_NEAR(coat->clearCoatRoughness(), 0.2f, 1e-5f);
    EXPECT_NEAR(coat->sheen(), 0.5f, 1e-5f);
    EXPECT_NEAR(coat->sheenRoughness(), 0.3f, 1e-5f);
    EXPECT_NEAR(coat->anisotropy(), 0.6f, 1e-5f);
    EXPECT_NEAR(coat->specular(), 0.25f, 1e-5f); // glTF specular 0.5 → motorun 0.5 × 0.5'i

    // Speküler/parlaklık (F0 0.04) → metal 0, renk aynı, pürüz = 1 − parlaklık.
    const auto* sg = dynamic_cast<const DisneyMaterial*>(partNamed(m, "SpecGloss")->material.get());
    ASSERT_NE(sg, nullptr);
    EXPECT_LT(sg->metallic(), 0.02f);
    EXPECT_NEAR(sg->roughness(), 0.25f, 1e-4f);
    EXPECT_NEAR(sg->baseColor().r, 0.8f, 0.02f);
    EXPECT_NEAR(sg->baseColor().g, 0.2f, 0.02f);

    // Işıktan etkilenmeyen yüzey: taban rengini yayar.
    const auto* unlit = dynamic_cast<const DisneyMaterial*>(partNamed(m, "Isiksiz")->material.get());
    ASSERT_NE(unlit, nullptr);
    EXPECT_NEAR(emissionOf(*unlit).b, 0.6f, 1e-5f);
    EXPECT_NEAR(unlit->baseColor().r, 0.0f, 1e-6f);

    const auto* emissive = dynamic_cast<const DisneyMaterial*>(partNamed(m, "Isiyan")->material.get());
    ASSERT_NE(emissive, nullptr);
    expectNear(Vec3f(emissionOf(*emissive).r, emissionOf(*emissive).g, emissionOf(*emissive).b), Vec3f(4, 2, 0));
}

TEST(GltfImport, LightsAndCameras) {
    Gltf g;
    const nlohmann::json prim = unitTriangle(g);
    const float s = std::sqrt(0.5f);
    const std::string path = g.write("lights", {
        {"extensionsUsed", {"KHR_lights_punctual"}},
        {"extensions",
         {{"KHR_lights_punctual",
           {{"lights",
             {{{"name", "Spot"}, {"type", "spot"}, {"intensity", 10.0}, {"color", {1.0, 0.5, 0.25}},
               {"spot", {{"innerConeAngle", 0.2}, {"outerConeAngle", 0.4}}}},
              {{"name", "Nokta"}, {"type", "point"}, {"intensity", 10.0}}}}}}}},
        {"cameras",
         {{{"type", "perspective"}, {"perspective", {{"yfov", 0.8}, {"znear", 0.01}}}},
          {{"type", "orthographic"}, {"orthographic", {{"xmag", 2.0}, {"ymag", 1.5}, {"znear", 0.01}, {"zfar", 100.0}}}}}},
        {"nodes",
         {{{"name", "Model"}, {"mesh", 0}},
          // −Z'yi −Y'ye çeviren dönüş (X ekseni etrafında −90°).
          {{"name", "SpotDugumu"}, {"translation", {0, 2, 0}}, {"rotation", {-s, 0, 0, s}},
           {"extensions", {{"KHR_lights_punctual", {{"light", 0}}}}}},
          {{"name", "NoktaDugumu"}, {"translation", {0, 0, 2}}, {"extensions", {{"KHR_lights_punctual", {{"light", 1}}}}}},
          {{"name", "Kamera"}, {"translation", {0, 0, 5}}, {"camera", 0}},
          {{"name", "Orto"}, {"translation", {0, 0, 5}}, {"camera", 1}}}},
        {"meshes", {{{"primitives", {prim}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.lights.size(), 2u);
    const ImportedLight& spot = m.lights[0];
    EXPECT_EQ(spot.type, ImportedLight::Type::Spot);
    EXPECT_EQ(spot.name, "Spot");
    expectNear(spot.position, Vec3f(0, 2, 0));
    expectNear(spot.direction, Vec3f(0, -1, 0));
    EXPECT_NEAR(spot.coneAngleDeg, 2.0f * 0.4f / DEG_TO_RAD, 1e-3f);
    EXPECT_NEAR(spot.coneBlend, 0.5f, 1e-5f);
    EXPECT_NEAR(spot.color.g, 0.5f, 1e-6f);
    // Merkezdeki toplam ışınım makul aralıkta: şiddet glTF'in sayısal değeriyle kalır.
    EXPECT_NEAR(spot.intensity, 10.0f, 1e-4f);
    EXPECT_EQ(m.lights[1].type, ImportedLight::Type::Point);
    EXPECT_NEAR(m.lights[1].intensity, 10.0f, 1e-4f);

    ASSERT_EQ(m.cameras.size(), 2u);
    EXPECT_FALSE(m.cameras[0].orthographic);
    EXPECT_NEAR(m.cameras[0].keys[0].fovDeg, 0.8f / DEG_TO_RAD, 1e-3f);
    expectNear(m.cameras[0].keys[0].eye, Vec3f(0, 0, 5));
    EXPECT_LT(m.cameras[0].keys[0].target.z, 5.0f);
    EXPECT_TRUE(m.cameras[1].orthographic);
    EXPECT_NEAR(m.cameras[1].orthoHeight, 3.0f, 1e-5f);
}

TEST(GltfImport, PhotometricLightUnitsAreDetected) {
    // Blender'ın "Standard" dışa aktarımı: W × 683 / 4π cd. Merkezde 6830 / 2² ışınım → 683'e bölünür.
    Gltf g;
    const nlohmann::json prim = unitTriangle(g);
    const std::string path = g.write("lights_photometric", {
        {"extensionsUsed", {"KHR_lights_punctual"}},
        {"extensions", {{"KHR_lights_punctual", {{"lights", {{{"type", "point"}, {"intensity", 6830.0}}}}}}}},
        {"nodes", {{{"mesh", 0}}, {{"translation", {0, 0, 2}}, {"extensions", {{"KHR_lights_punctual", {{"light", 0}}}}}}}},
        {"meshes", {{{"primitives", {prim}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.lights.size(), 1u);
    EXPECT_NEAR(m.lights[0].intensity, 10.0f, 1e-3f);
    EXPECT_FALSE(m.warnings.empty());
}

TEST(GltfImport, GpuInstancingSharesGeometry) {
    Gltf g;
    const nlohmann::json prim = unitTriangle(g);
    const int tr = g.floats({0, 0, 0, 3, 0, 0, 6, 0, 0}, "VEC3");
    const std::string path = g.write("instancing", {
        {"extensionsUsed", {"EXT_mesh_gpu_instancing"}},
        {"nodes", {{{"name", "Agac"}, {"mesh", 0}, {"translation", {0, 1, 0}},
                    {"extensions", {{"EXT_mesh_gpu_instancing", {{"attributes", {{"TRANSLATION", tr}}}}}}}}}},
        {"meshes", {{{"primitives", {prim}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 3u);
    for (const ImportedMesh& im : m.meshes) EXPECT_EQ(im.mesh, m.meshes[0].mesh);
    const auto world = worldOfParts(m);
    expectNear(world[2].transformPoint(Vec3f(0.0f)), Vec3f(6, 1, 0));
    EXPECT_EQ(m.meshes[1].name, "Agac #2");
}

TEST(GltfImport, SkinRestPoseAndMorphWeights) {
    Gltf g;
    const int pos = g.floats({0, 0, 0, 1, 0, 0, 0, 1, 0}, "VEC3");
    const std::vector<uint8_t> joints(12, 0);
    const int jointsAcc = g.accessor({{"bufferView", g.view(joints.data(), joints.size())}, {"componentType", 5121},
                                      {"count", 3}, {"type", "VEC4"}});
    const int weights = g.floats({1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, "VEC4");
    const int ibm = g.floats({1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, "MAT4");
    const int delta = g.floats({0, 0, 1, 0, 0, 1, 0, 0, 1}, "VEC3");
    const std::string path = g.write("skin_morph", {
        {"nodes",
         {// İskeletli mesh: düğümün kendi dönüşümü (5, 0, 0) yok sayılır; eklem (0, 1, 0)'da.
          {{"name", "Deri"}, {"mesh", 0}, {"skin", 0}, {"translation", {5, 0, 0}}},
          {{"name", "Eklem"}, {"translation", {0, 1, 0}}},
          // Morf: mesh ağırlığı 0.5; ikinci düğüm kendi ağırlığını (0.25) verir.
          {{"name", "Morf"}, {"mesh", 1}},
          {{"name", "MorfDugum"}, {"mesh", 1}, {"weights", {0.25}}}}},
        {"skins", {{{"joints", {1}}, {"inverseBindMatrices", ibm}}}},
        {"meshes",
         {{{"primitives", {{{"attributes", {{"POSITION", pos}, {"JOINTS_0", jointsAcc}, {"WEIGHTS_0", weights}}}}}}},
          {{"weights", {0.5}},
           {"primitives", {{{"attributes", {{"POSITION", pos}}}, {"targets", {{{"POSITION", delta}}}}}}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 3u);
    const auto world = worldOfParts(m);
    for (size_t k = 0; k < m.meshes.size(); ++k) {
        const ImportedMesh& im = m.meshes[k];
        const Vec3f p = world[k].transformPoint(im.mesh->positions()[0]);
        if (im.name == "Deri") expectNear(p, Vec3f(0, 1, 0));
        else if (im.name == "Morf") expectNear(p, Vec3f(0, 0, 0.5f));
        else if (im.name == "MorfDugum") expectNear(p, Vec3f(0, 0, 0.25f));
        else ADD_FAILURE() << "beklenmeyen parça: " << im.name;
    }
}

TEST(GltfImport, MeshoptCompressedBuffers) {
    const std::vector<float> pos = {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0};
    const std::vector<uint32_t> idx = {0, 1, 2, 2, 1, 3};
    meshopt_encodeVertexVersion(0); // EXT_meshopt_compression yalnız 0. sürümü tanımlar
    std::vector<uint8_t> vbuf(meshopt_encodeVertexBufferBound(4, 12));
    vbuf.resize(meshopt_encodeVertexBuffer(vbuf.data(), vbuf.size(), pos.data(), 4, 12));
    std::vector<uint8_t> ibuf(meshopt_encodeIndexBufferBound(idx.size(), 4));
    ibuf.resize(meshopt_encodeIndexBuffer(ibuf.data(), ibuf.size(), idx.data(), idx.size()));
    ASSERT_FALSE(vbuf.empty());
    ASSERT_FALSE(ibuf.empty());

    std::vector<uint8_t> packed = vbuf;
    while (packed.size() % 4) packed.push_back(0);
    const size_t ioff = packed.size();
    packed.insert(packed.end(), ibuf.begin(), ibuf.end());
    nlohmann::json doc = {
        {"asset", {{"version", "2.0"}}},
        {"extensionsUsed", {"EXT_meshopt_compression"}},
        {"extensionsRequired", {"EXT_meshopt_compression"}},
        {"buffers",
         {{{"byteLength", packed.size()}, {"uri", "data:application/octet-stream;base64," + base64(packed)}},
          {{"byteLength", 48 + 24}, {"extensions", {{"EXT_meshopt_compression", {{"fallback", true}}}}}}}},
        {"bufferViews",
         {{{"buffer", 1}, {"byteOffset", 0}, {"byteLength", 48}, {"byteStride", 12},
           {"extensions", {{"EXT_meshopt_compression", {{"buffer", 0}, {"byteOffset", 0}, {"byteLength", vbuf.size()},
                                                        {"byteStride", 12}, {"mode", "ATTRIBUTES"}, {"count", 4}}}}}},
          {{"buffer", 1}, {"byteOffset", 48}, {"byteLength", 24},
           {"extensions", {{"EXT_meshopt_compression", {{"buffer", 0}, {"byteOffset", ioff}, {"byteLength", ibuf.size()},
                                                        {"byteStride", 4}, {"mode", "TRIANGLES"}, {"count", 6}}}}}}}},
        {"accessors",
         {{{"bufferView", 0}, {"componentType", 5126}, {"count", 4}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {1, 1, 0}}},
          {{"bufferView", 1}, {"componentType", 5125}, {"count", 6}, {"type", "SCALAR"}}}},
        {"nodes", {{{"mesh", 0}}}},
        {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", 0}}}, {"indices", 1}}}}}}},
    };
    const fs::path p = testDir() / "meshopt.gltf";
    std::ofstream(p, std::ios::binary) << doc.dump();
    const ImportedModel m = loadOk(p.string());
    ASSERT_EQ(m.meshes.size(), 1u);
    const TriangleMesh& mesh = *m.meshes[0].mesh;
    ASSERT_EQ(mesh.indices().size(), 6u);
    // Normalsiz → üçgen başına açılmış; ikinci üçgenin son köşesi (1, 1, 0).
    expectNear(mesh.positions()[mesh.indices()[5]], Vec3f(1, 1, 0));
    expectNear(mesh.positions()[mesh.indices()[1]], Vec3f(1, 0, 0));
}

TEST(GltfImport, DracoCompressedPrimitive) {
#ifndef PHOTON_TEST_DRACO
    GTEST_SKIP() << "Bu derlemede Draco yok";
#else
    ASSERT_TRUE(gltfDracoAvailable());
    draco::TriangleSoupMeshBuilder builder;
    builder.Start(2);
    const int posAtt = builder.AddAttribute(draco::GeometryAttribute::POSITION, 3, draco::DT_FLOAT32);
    const int uvAtt = builder.AddAttribute(draco::GeometryAttribute::TEX_COORD, 2, draco::DT_FLOAT32);
    const float p[2][9] = {{0, 0, 0, 1, 0, 0, 0, 1, 0}, {0, 1, 0, 1, 0, 0, 1, 1, 0}};
    const float t[2][6] = {{0, 0, 1, 0, 0, 1}, {0, 1, 1, 0, 1, 1}};
    for (int f = 0; f < 2; ++f) {
        builder.SetAttributeValuesForFace(posAtt, draco::FaceIndex(f), p[f], p[f] + 3, p[f] + 6);
        builder.SetAttributeValuesForFace(uvAtt, draco::FaceIndex(f), t[f], t[f] + 2, t[f] + 4);
    }
    std::unique_ptr<draco::Mesh> mesh = builder.Finalize();
    ASSERT_NE(mesh, nullptr);
    draco::Encoder enc;
    enc.SetAttributeQuantization(draco::GeometryAttribute::POSITION, 14);
    enc.SetAttributeQuantization(draco::GeometryAttribute::TEX_COORD, 12);
    draco::EncoderBuffer out;
    ASSERT_TRUE(enc.EncodeMeshToBuffer(*mesh, &out).ok());
    const uint32_t posId = mesh->attribute(posAtt)->unique_id();
    const uint32_t uvId = mesh->attribute(uvAtt)->unique_id();

    const std::vector<uint8_t> bytes(out.data(), out.data() + out.size());
    nlohmann::json doc = {
        {"asset", {{"version", "2.0"}}},
        {"extensionsUsed", {"KHR_draco_mesh_compression"}},
        {"extensionsRequired", {"KHR_draco_mesh_compression"}},
        {"buffers", {{{"byteLength", bytes.size()}, {"uri", "data:application/octet-stream;base64," + base64(bytes)}}}},
        {"bufferViews", {{{"buffer", 0}, {"byteOffset", 0}, {"byteLength", bytes.size()}}}},
        {"accessors",
         {{{"componentType", 5126}, {"count", mesh->num_points()}, {"type", "VEC3"}, {"min", {0, 0, 0}}, {"max", {1, 1, 0}}},
          {{"componentType", 5126}, {"count", mesh->num_points()}, {"type", "VEC2"}},
          {{"componentType", 5125}, {"count", 6}, {"type", "SCALAR"}}}},
        {"nodes", {{{"mesh", 0}}}},
        {"meshes",
         {{{"primitives",
            {{{"attributes", {{"POSITION", 0}, {"TEXCOORD_0", 1}}},
              {"indices", 2},
              {"extensions", {{"KHR_draco_mesh_compression",
                               {{"bufferView", 0}, {"attributes", {{"POSITION", posId}, {"TEXCOORD_0", uvId}}}}}}}}}}}}},
    };
    const fs::path path = testDir() / "draco.gltf";
    std::ofstream(path, std::ios::binary) << doc.dump();
    const ImportedModel m = loadOk(path.string());
    ASSERT_EQ(m.meshes.size(), 1u);
    const TriangleMesh& tm = *m.meshes[0].mesh;
    EXPECT_EQ(tm.indices().size(), 6u);
    bool corner = false;
    for (const Vec3f& v : tm.positions()) corner |= (v - Vec3f(1, 1, 0)).length() < 1e-3f;
    EXPECT_TRUE(corner);
    EXPECT_TRUE(hasUv(tm, 1.0f, 1.0f, 1e-3f)); // 12 bit nicemleme
#endif
}

TEST(GltfImport, RequiredUnsupportedExtensionFails) {
    Gltf g;
    const nlohmann::json prim = unitTriangle(g);
    const std::string path = g.write("required", {
        {"extensionsUsed", {"KHR_future_magic"}},
        {"extensionsRequired", {"KHR_future_magic"}},
        {"nodes", {{{"mesh", 0}}}},
        {"meshes", {{{"primitives", {prim}}}}},
    });
    std::string err;
    EXPECT_TRUE(GltfLoader::loadModel(path, &err).empty());
    EXPECT_NE(err.find("KHR_future_magic"), std::string::npos) << err;
}

namespace {

// 2×2 kayıpsız WebP: kırmızı, yeşil / mavi, yarı saydam beyaz.
const uint8_t kWebP[] = {
    0x52, 0x49, 0x46, 0x46, 0x30, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c,
    0x23, 0x00, 0x00, 0x00, 0x2f, 0x01, 0x40, 0x00, 0x10, 0x1f, 0x20, 0x10, 0x48, 0xde, 0x1f, 0x3a,
    0x8d, 0xf9, 0x17, 0x10, 0x14, 0xfc, 0x1f, 0x9d, 0x80, 0xa0, 0xe8, 0xba, 0xe5, 0x22, 0x66, 0x0f,
    0xc2, 0x0d, 0x18, 0x22, 0xfa, 0x1f, 0x02, 0x00};

// 13×4 kayıpsız WebP (method 6): satır başına 8 pikselden uzun, böylece AVX2/SSE çekirdeklerinin
// hem ana döngüsü hem de satır sonu (8'den az piksel) yolu çalışır. Pikseller wideWebPPixel'den.
const uint8_t kWideWebP[] = {
    0x52, 0x49, 0x46, 0x46, 0x4c, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c,
    0x40, 0x00, 0x00, 0x00, 0x2f, 0x0c, 0xc0, 0x00, 0x10, 0xb9, 0x0a, 0x44, 0xf4, 0x3f, 0x76, 0x51,
    0xf8, 0xe8, 0x7f, 0x18, 0x14, 0xb4, 0x91, 0xa4, 0xdc, 0xdd, 0x33, 0xf3, 0xbf, 0x7f, 0xbb, 0xef,
    0x60, 0xc5, 0x82, 0x29, 0xee, 0x0b, 0x60, 0xbf, 0xff, 0x17, 0x08, 0x24, 0x63, 0x8f, 0x1a, 0x4e,
    0x11, 0xa8, 0xb1, 0x94, 0x8c, 0x9c, 0x07, 0x25, 0x15, 0x35, 0x1f, 0x5a, 0x3a, 0x7a, 0xae, 0x06,
    0x50, 0xfb, 0xc7, 0x01};

std::array<uint8_t, 4> wideWebPPixel(int x, int y) {
    return {static_cast<uint8_t>(x * 19 + y * 7), static_cast<uint8_t>(x * x + y * 3),
            static_cast<uint8_t>(255 - x * 11 - y * 13), static_cast<uint8_t>(255 - ((x + y) % 4) * 40)};
}

void writeWebP(const fs::path& p) {
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(kWebP), sizeof(kWebP));
}

} // namespace

TEST(GltfImport, WebPDecodesFromMemory) {
    if (!webpSupported()) GTEST_SKIP() << "Bu derlemede WebP yok";
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_TRUE(loadRGBA8Memory(kWebP, sizeof(kWebP), px, w, h));
    ASSERT_EQ(w, 2);
    ASSERT_EQ(h, 2);
    ASSERT_EQ(px.size(), 16u);
    const uint8_t expected[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128};
    for (int i = 0; i < 16; ++i) EXPECT_EQ(px[static_cast<size_t>(i)], expected[i]) << i;
    const auto rgb = loadImageLDRMemory(kWebP, static_cast<int>(sizeof(kWebP)), TextureEncoding::Linear);
    ASSERT_TRUE(rgb.has_value());
    EXPECT_NEAR(rgb->getPixel(0, 1).b, 1.0f, 1e-6f);

    // Geniş satırlar: SIMD ana döngüsü + satır sonu, RGBA ve RGB çıkışı.
    ASSERT_TRUE(loadRGBA8Memory(kWideWebP, sizeof(kWideWebP), px, w, h));
    ASSERT_EQ(w, 13);
    ASSERT_EQ(h, 4);
    ASSERT_EQ(px.size(), 13u * 4u * 4u);
    const auto wide = loadImageLDRMemory(kWideWebP, static_cast<int>(sizeof(kWideWebP)), TextureEncoding::Linear);
    ASSERT_TRUE(wide.has_value());
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 13; ++x) {
            const std::array<uint8_t, 4> e = wideWebPPixel(x, y);
            for (int c = 0; c < 4; ++c)
                EXPECT_EQ(px[static_cast<size_t>((y * 13 + x) * 4 + c)], e[static_cast<size_t>(c)]) << x << "," << y;
            EXPECT_NEAR(wide->getPixel(x, y).r, e[0] / 255.0f, 1e-4f) << x << "," << y;
            EXPECT_NEAR(wide->getPixel(x, y).b, e[2] / 255.0f, 1e-4f) << x << "," << y;
        }
}

TEST(GltfImport, WebPDecodesFromFile) {
    if (!webpSupported()) GTEST_SKIP() << "Bu derlemede WebP yok";
    writeWebP(testDir() / "tex_file.webp");
    const auto img = loadImageLDR((testDir() / "tex_file.webp").string(), TextureEncoding::Linear);
    ASSERT_TRUE(img.has_value());
    EXPECT_NEAR(img->getPixel(1, 0).g, 1.0f, 1e-6f);
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_TRUE(loadRGBA8((testDir() / "tex_file.webp").string(), px, w, h));
    ASSERT_EQ(px.size(), 16u);
    EXPECT_EQ(px[15], 128);
}

TEST(GltfImport, WebPTextures) {
    if (!webpSupported()) GTEST_SKIP() << "Bu derlemede WebP yok";
    writeWebP(testDir() / "tex.webp");

    // EXT_texture_webp: WebP kaynağı yedek PNG'den önce gelir; gömülü WebP de doku önbelleğine yazılır.
    const uint8_t white[4] = {255, 255, 255, 255};
    ASSERT_TRUE(saveRGBA8PNG(white, 1, 1, (testDir() / "fallback.png").string(), false));
    Gltf g;
    nlohmann::json prim = unitTriangle(g);
    const int embedded = g.view(kWebP, sizeof(kWebP));
    prim["material"] = 0;
    nlohmann::json prim2 = prim;
    prim2["material"] = 1;
    const std::string path = g.write("webp", {
        {"extensionsUsed", {"EXT_texture_webp"}},
        {"images", {{{"uri", "fallback.png"}}, {{"uri", "tex.webp"}}, {{"bufferView", embedded}, {"mimeType", "image/webp"}}}},
        {"textures", {{{"source", 0}, {"extensions", {{"EXT_texture_webp", {{"source", 1}}}}}},
                      {{"extensions", {{"EXT_texture_webp", {{"source", 2}}}}}}}},
        {"materials", {{{"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}}}}}},
                       {{"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 1}}}}}}}},
        {"nodes", {{{"name", "Dis"}, {"mesh", 0}}, {{"name", "Gomulu"}, {"mesh", 1}}}},
        {"meshes", {{{"primitives", {prim}}}, {{"primitives", {prim2}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 2u);
    for (const char* name : {"Dis", "Gomulu"}) {
        const ImportedMesh* part = partNamed(m, name);
        ASSERT_NE(part, nullptr) << name;
        const auto* d = dynamic_cast<const DisneyMaterial*>(part->material.get());
        ASSERT_NE(d, nullptr) << name;
        EXPECT_EQ(fs::path(d->albedoMap()).extension(), ".webp") << name;
    }
    for (const std::string& wmsg : m.warnings) EXPECT_EQ(wmsg.find("okunamadı"), std::string::npos) << wmsg;
}

TEST(GltfImport, OldProjectsKeepFlatLayout) {
    Gltf g;
    const nlohmann::json prim = unitTriangle(g);
    const std::string path = g.write("project_layout", {
        {"nodes", {{{"name", "Kok"}, {"translation", {0, 0, 4}}, {"children", {1}}},
                   {{"name", "Parca"}, {"mesh", 0}, {"scale", {2, 2, 2}}}}},
        {"meshes", {{{"primitives", {prim}}}}},
    });
    auto worldPositions = [](const SceneNode& group) {
        std::vector<Vec3f> out;
        std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
            if (n.mesh)
                for (const Vec3f& p : n.mesh->positions()) out.push_back(n.worldTransform().transformPoint(p));
            for (const auto& c : n.children) walk(*c);
        };
        walk(group);
        std::sort(out.begin(), out.end(), [](const Vec3f& a, const Vec3f& b) {
            return a.x != b.x ? a.x < b.x : a.y != b.y ? a.y < b.y : a.z < b.z;
        });
        return out;
    };

    // Yeni içe aktarma: düğüm ağacı, kayıtta "layout": 2.
    std::string err;
    SceneGraph graph;
    auto group = importModelFile(path, &err);
    ASSERT_NE(group, nullptr) << err;
    EXPECT_FALSE(group->legacyFlatImport);
    const std::vector<Vec3f> expected = worldPositions(*group);
    graph.root()->addChild(std::move(group));
    ProjectData data;
    nlohmann::json saved = nlohmann::json::parse(projectJsonText(graph, data, testDir().string()));
    const std::string text = saved.dump();
    EXPECT_NE(text.find("\"layout\":2"), std::string::npos);

    // Eski proje: layout yazılmamış → düz biçimde açılır, aynı dünya konumları, yeniden kayıtta yine
    // layout yazılmaz (parça eşlemesi bozulmasın).
    ModelImportOptions legacy;
    legacy.legacyFlatGltf = true;
    SceneGraph oldGraph;
    auto oldGroup = importModelFile(path, &err, legacy);
    ASSERT_NE(oldGroup, nullptr) << err;
    EXPECT_TRUE(oldGroup->legacyFlatImport);
    oldGraph.root()->addChild(std::move(oldGroup));
    const std::string oldText = projectJsonText(oldGraph, data, testDir().string());
    EXPECT_EQ(oldText.find("\"layout\""), std::string::npos);

    SceneGraph reloaded;
    ProjectData reloadedData;
    ASSERT_TRUE(loadProjectJson(oldText, testDir().string(), reloaded, reloadedData, &err)) << err;
    ASSERT_EQ(reloaded.root()->children.size(), 1u);
    const SceneNode& back = *reloaded.root()->children[0];
    EXPECT_TRUE(back.legacyFlatImport);
    const std::vector<Vec3f> got = worldPositions(back);
    ASSERT_EQ(got.size(), expected.size());
    for (size_t i = 0; i < got.size(); ++i) expectNear(got[i], expected[i]);
    EXPECT_EQ(projectJsonText(reloaded, reloadedData, testDir().string()).find("\"layout\""), std::string::npos);
}

// F7.7: glTF TANGENT (VEC4) özniteliği ve ellilik (w = ±1) okunup Mesh + SurfaceInteraction'a taşınmalı.
TEST(GltfImport, ImportsExplicitVertexTangentsAndHandedness) {
    Gltf g;
    const int pos = g.floats({0, 0, 0, 1, 0, 0, 0, 1, 0}, "VEC3");
    const int nrm = g.floats({0, 0, 1, 0, 0, 1, 0, 0, 1}, "VEC3");
    const int uv = g.floats({0, 0, 1, 0, 0, 1}, "VEC2");
    const int tan = g.floats({0, 1, 0, -1, 0, 1, 0, -1, 0, 1, 0, -1}, "VEC4");
    const int idx = g.indices({0, 1, 2});
    const std::string path = g.write("tangents", {
        {"nodes", {{{"name", "TanMesh"}, {"mesh", 0}}}},
        {"meshes", {{{"primitives", {{{"attributes", {{"POSITION", pos}, {"NORMAL", nrm}, {"TEXCOORD_0", uv}, {"TANGENT", tan}}}, {"indices", idx}}}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 1u);
    const TriangleMesh& mesh = *m.meshes[0].mesh;
    ASSERT_TRUE(mesh.hasTangents());
    ASSERT_EQ(mesh.tangents().size(), 3u);
    EXPECT_NEAR(mesh.tangents()[0].y, 1.0f, 1e-4f);
    EXPECT_NEAR(mesh.tangents()[0].w, -1.0f, 1e-4f);

    Ray r(Vec3f(0.25f, 0.25f, 2.0f), Vec3f(0, 0, -1));
    SurfaceInteraction si;
    ASSERT_TRUE(mesh.intersect(r, si));
    EXPECT_NEAR(si.tangent.y, 1.0f, 1e-4f);
    EXPECT_LT(si.tangentSign, 0.0f);
}

// F7.20: glTF emissiveTexture ortalanmadan doğrudan emissionMap'e bağlanmalı.
TEST(GltfImport, EmissiveTexturePreservedWithoutAveraging) {
    // 2×1 PNG: sol piksel yeşil (0,255,0), sağ piksel siyah (0,0,0)
    Image img(2, 1);
    img.setPixel(0, 0, Color3f(0.0f, 1.0f, 0.0f));
    img.setPixel(1, 0, Color3f(0.0f, 0.0f, 0.0f));
    const fs::path pngPath = testDir() / "emit_split.png";
    ASSERT_TRUE(saveImagePNG(img, pngPath.string(), ToneMapOperator::Linear, 0.0f, true));

    Gltf g;
    nlohmann::json prim = unitTriangle(g);
    prim["material"] = 0;
    const std::string path = g.write("emit_tex", {
        {"images", {{{"uri", "emit_split.png"}}}},
        {"textures", {{{"source", 0}}}},
        {"materials", {{{"emissiveFactor", {2.0, 2.0, 2.0}},
                        {"emissiveTexture", {{"index", 0}}}}}},
        {"nodes", {{{"name", "Screen"}, {"mesh", 0}}}},
        {"meshes", {{{"primitives", {prim}}}}},
    });
    const ImportedModel m = loadOk(path);
    ASSERT_EQ(m.meshes.size(), 1u);
    const auto* d = dynamic_cast<const DisneyMaterial*>(m.meshes[0].material.get());
    ASSERT_NE(d, nullptr);
    EXPECT_FALSE(d->emissionMap().empty());
    EXPECT_TRUE(d->hasTexturedEmission());

    SurfaceInteraction siL, siR;
    siL.uv = Vec2f(0.25f, 0.5f);
    siR.uv = Vec2f(0.75f, 0.5f);
    const Color3f eL = d->emitted(siL);
    const Color3f eR = d->emitted(siR);
    EXPECT_GT(eL.g, 1.9f);
    EXPECT_LT(eR.g, 0.05f);
}


