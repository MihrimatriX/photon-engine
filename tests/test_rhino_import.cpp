// test_rhino_import.cpp — Rhino .3dm içe aktarma (openNURBS + Open CASCADE). Test dosyaları openNURBS
// yazıcısıyla geçici klasöre üretilir (rhino_testkit): katman ağacı, gizli katman, bloklar ve örnek
// paylaşımı, malzemeler (PBR, klasik, nesne rengi, ebeveynden), birim, Z → Y ekseni, NURBS'ün yeniden
// üçgenlenmesi (alanlar, kapalılık, delik, tekil kırpma, dönel yüzey, ekstrüzyon), SubD, kalite,
// render meshine düşme, bozuk dosya ve proje kaydı. openNURBS'ün örnek dosyaları (gerçek Rhino 7/8
// çıktıları) da açılır.
#include <gtest/gtest.h>

#include "rhino_testkit.h"

#include "io/rhino_loader.h"
#include "materials/disney.h"
#include "scene/model_import.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"
#include "scene/scene_node.h"
#include "core/math/constants.h"
#include "core/platform/path.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <tuple>

using namespace photon;
namespace fs = std::filesystem;

namespace {

fs::path rhinoDir() {
    fs::path d = fs::temp_directory_path() / "photon_rhino_test";
    fs::create_directories(d);
    return d;
}

const fs::path& sceneFile() {
    static const fs::path p = [] {
        fs::path f = rhinoDir() / "sahne.3dm";
        EXPECT_TRUE(rhino_test::writeScene(pathToUtf8(f)));
        return f;
    }();
    return p;
}

ImportedModel loadOrFail(const fs::path& p, CadQuality q = CadQuality::Normal) {
    std::string err;
    ImportedModel m = RhinoLoader::load(pathToUtf8(p), &err, q);
    EXPECT_TRUE(err.empty()) << err;
    return m;
}

const ImportedNode* findNode(const ImportedNode& n, const std::string& name) {
    if (n.name == name) return &n;
    for (const ImportedNode& c : n.children)
        if (const ImportedNode* f = findNode(c, name)) return f;
    return nullptr;
}

/// Düğümün (alt düğümler hariç) üçgenlerinin toplam alanı, model biriminde.
double nodeArea(const ImportedModel& m, const ImportedNode& n) {
    double area = 0.0;
    for (int k : n.meshes) {
        const TriangleMesh& mesh = *m.meshes[static_cast<size_t>(k)].mesh;
        const auto& p = mesh.positions();
        const auto& idx = mesh.indices();
        for (size_t t = 0; t + 2 < idx.size(); t += 3)
            area += 0.5 * static_cast<double>((p[idx[t + 1]] - p[idx[t]]).cross(p[idx[t + 2]] - p[idx[t]]).length());
    }
    return area;
}

size_t nodeTriangles(const ImportedModel& m, const ImportedNode& n) {
    size_t c = 0;
    for (int k : n.meshes) c += m.meshes[static_cast<size_t>(k)].mesh->numTriangles();
    return c;
}

/// Konuma göre kaynaklanmış kapalılık ve işaretli hacim (bkz. test_cad_import.cpp).
struct Closure {
    bool closed = true;
    double volume = 0.0;
};
Closure closure(const ImportedModel& m, const ImportedNode& n) {
    std::map<std::tuple<long, long, long>, int> weld;
    std::map<std::pair<int, int>, int> edges;
    Closure c;
    for (int k : n.meshes) {
        const TriangleMesh& mesh = *m.meshes[static_cast<size_t>(k)].mesh;
        const auto& p = mesh.positions();
        const auto& idx = mesh.indices();
        std::vector<int> id(p.size());
        for (size_t i = 0; i < p.size(); ++i) {
            const auto key = std::make_tuple(std::lround(p[i].x * 1e5), std::lround(p[i].y * 1e5), std::lround(p[i].z * 1e5));
            id[i] = weld.emplace(key, static_cast<int>(weld.size())).first->second;
        }
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            const int v[3] = {id[idx[t]], id[idx[t + 1]], id[idx[t + 2]]};
            for (int e = 0; e < 3; ++e) ++edges[{v[e], v[(e + 1) % 3]}];
            c.volume += p[idx[t]].dot(p[idx[t + 1]].cross(p[idx[t + 2]])) / 6.0;
        }
    }
    for (const auto& [e, cnt] : edges) {
        auto rev = edges.find({e.second, e.first});
        if (cnt != 1 || rev == edges.end() || rev->second != 1) c.closed = false;
    }
    return c;
}

std::shared_ptr<DisneyMaterial> disney(const ImportedModel& m, const ImportedNode& n) {
    return n.meshes.empty() ? nullptr : std::dynamic_pointer_cast<DisneyMaterial>(m.meshes[static_cast<size_t>(n.meshes[0])].material);
}

float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

} // namespace

// Testlerin yazdığı .3dm dosyalarındaki NURBS / B-rep / SubD nesneleri Open CASCADE ile üçgenlenir.
// OCCT'siz derlemede (isteğe bağlı bağımlılık; scripts/build_occt) bu nesnelerin geometrisi yoktur:
// onlara bakan testler başarısız olmak yerine atlanır. Katman, birim, hata ve proje testleri çalışır.
#ifdef PHOTON_TEST_OCCT
#define PHOTON_REQUIRE_OCCT() (void)0
#else
#define PHOTON_REQUIRE_OCCT() GTEST_SKIP() << "Open CASCADE yok: NURBS yeniden üçgenleme sınanamaz (scripts/build_occt)"
#endif

TEST(RhinoImport, AvailableAndExtension) {
    EXPECT_TRUE(RhinoLoader::available());
    EXPECT_TRUE(isSupportedModelFile("model.3dm"));
    EXPECT_TRUE(isSupportedModelFile("MODEL.3DM"));
    EXPECT_NE(supportedModelPatterns().find("*.3dm"), std::string::npos);
}

TEST(RhinoImport, LayerTreeBlocksAndAxis) {
    PHOTON_REQUIRE_OCCT();
    const ImportedModel m = loadOrFail(sceneFile());
    ASSERT_FALSE(m.empty());
    // Rhino Z yukarı, milimetre → motor Y yukarı, metre.
    const Vec3f up = m.root.local.transformPoint(Vec3f(0.0f, 0.0f, 1000.0f));
    EXPECT_NEAR(up.x, 0.0f, 1e-5f);
    EXPECT_NEAR(up.y, 1.0f, 1e-5f);
    EXPECT_NEAR(up.z, 0.0f, 1e-5f);

    // Kökte nesneli iki katman: Gövde (alt katmanı Vidalar ile) ve gizli Gizli.
    ASSERT_EQ(m.root.children.size(), 2u);
    const ImportedNode* body = findNode(m.root, "Gövde");
    const ImportedNode* hidden = findNode(m.root, "Gizli");
    ASSERT_NE(body, nullptr);
    ASSERT_NE(hidden, nullptr);
    EXPECT_TRUE(body->visible);
    EXPECT_FALSE(hidden->visible);
    for (const char* name : {"Kutu", "Küre", "Plaka", "Boru", "Yastık", "Yüzey", "Vidalar"})
        EXPECT_NE(findNode(*body, name), nullptr) << name;
    EXPECT_NE(findNode(*hidden, "Ağ"), nullptr);

    // Blok: iki örnek (adlı ve adsız → blok adı), dönüşümleri ve paylaşılan geometri.
    const ImportedNode* screws = findNode(*body, "Vidalar");
    ASSERT_NE(screws, nullptr);
    ASSERT_EQ(screws->children.size(), 2u);
    const ImportedNode& a = screws->children[0];
    const ImportedNode& b = screws->children[1];
    EXPECT_EQ(a.name, "Vida 1");
    EXPECT_EQ(b.name, "Vida");
    EXPECT_NEAR(a.local.transformPoint(Vec3f(0.0f)).x, 20.0f, 1e-4f);
    EXPECT_NEAR(b.local.transformPoint(Vec3f(0.0f)).x, 25.0f, 1e-4f);
    ASSERT_EQ(a.children.size(), 1u);
    ASSERT_EQ(b.children.size(), 1u);
    EXPECT_EQ(a.children[0].name, "Vida gövdesi");
    ASSERT_FALSE(a.children[0].meshes.empty());
    ASSERT_FALSE(b.children[0].meshes.empty());
    const int ia = a.children[0].meshes[0], ib = b.children[0].meshes[0];
    EXPECT_NE(ia, ib); // her örnek kendi parçası (proje eşlemesi)
    EXPECT_EQ(m.meshes[static_cast<size_t>(ia)].mesh, m.meshes[static_cast<size_t>(ib)].mesh);
}

TEST(RhinoImport, MaterialsFromLayerObjectColorAndParent) {
    PHOTON_REQUIRE_OCCT();
    const ImportedModel m = loadOrFail(sceneFile());
    // Katman malzemesi (PBR): sRGB taban doğrusala çevrilir.
    auto box = disney(m, *findNode(m.root, "Kutu"));
    ASSERT_NE(box, nullptr);
    EXPECT_NEAR(box->metallic(), 1.0f, 1e-4f);
    EXPECT_NEAR(box->baseColor().r, srgbToLinear(0.8f), 1e-3f);
    EXPECT_NEAR(box->baseColor().g, srgbToLinear(0.1f), 1e-3f);
    // Nesne malzemesi (klasik, saydam): ışık geçirir, kırılma indisi korunur.
    auto sphere = disney(m, *findNode(m.root, "Küre"));
    ASSERT_NE(sphere, nullptr);
    EXPECT_NEAR(sphere->specularTransmission(), 0.5f, 1e-3f);
    EXPECT_NEAR(sphere->ior(), 1.5f, 1e-3f);
    EXPECT_GT(sphere->baseColor().b, 0.9f);
    EXPECT_LT(sphere->baseColor().r, 0.01f);
    // Malzemesiz, nesne rengi yeşil.
    auto green = disney(m, *findNode(m.root, "Ağ"));
    ASSERT_NE(green, nullptr);
    EXPECT_GT(green->baseColor().g, 0.9f);
    EXPECT_LT(green->baseColor().r, 0.01f);
    // Blok: tanımdaki nesne malzemeyi ebeveynden alır. Malzemeli örnek camı paylaşır (aynı nesne),
    // malzemesiz örnekte (Vidalar katmanının malzemesi yok) varsayılan kalır.
    const ImportedNode* screws = findNode(m.root, "Vidalar");
    ASSERT_NE(screws, nullptr);
    const ImportedMesh& withGlass = m.meshes[static_cast<size_t>(screws->children[0].children[0].meshes[0])];
    const ImportedMesh& plain = m.meshes[static_cast<size_t>(screws->children[1].children[0].meshes[0])];
    EXPECT_EQ(withGlass.material, m.meshes[static_cast<size_t>(findNode(m.root, "Küre")->meshes[0])].material);
    EXPECT_EQ(plain.material, nullptr);
}

TEST(RhinoImport, NurbsAreRetessellatedAccuratelyAndClosed) {
    PHOTON_REQUIRE_OCCT();
    const ImportedModel m = loadOrFail(sceneFile(), CadQuality::Fine);
    for (const std::string& w : m.warnings) ADD_FAILURE() << "uyarı: " << w;
    // closed: kenarları kaynaklanmış 2-manifold. Kürede kutuplar tekil noktadır; Open CASCADE'in kendi
    // küresi de orada birkaç üst üste üçgen bırakır, o yüzden yalnız hacmi (dışa dönüklük) denetlenir.
    struct Expect {
        const char* name;
        double area;
        double rel;
        bool closed;
        double volume; ///< > 0: beklenen hacim (%1)
    };
    const Expect cases[] = {
        {"Kutu", 2.0 * (10 * 20 + 10 * 30 + 20 * 30), 1e-4, true, 6000.0},
        {"Küre", 4.0 * PI * 25.0, 1e-2, false, 4.0 / 3.0 * PI * 125.0}, // dönel yüzey, tekil kırpmalar
        {"Plaka", 100.0 * 100.0 - PI * 400.0, 5e-3, false, 0.0},          // iç döngü (delik)
        {"Boru", 2.0 * PI * 3.0 * 10.0 + 2.0 * PI * 9.0, 1e-2, true, PI * 9.0 * 10.0}, // ekstrüzyon, dikiş
        {"Yüzey", 100.0, 1e-4, false, 0.0},                                 // tek başına yüzey
    };
    for (const Expect& e : cases) {
        const ImportedNode* n = findNode(m.root, e.name);
        ASSERT_NE(n, nullptr) << e.name;
        EXPECT_NEAR(nodeArea(m, *n), e.area, e.area * e.rel) << e.name;
        const Closure c = closure(m, *n);
        if (e.closed) EXPECT_TRUE(c.closed) << e.name << ": komşu yüzler aynı sınır noktalarında buluşmalı";
        if (e.volume > 0.0) EXPECT_NEAR(c.volume, e.volume, e.volume * 1e-2) << e.name << ": normaller dışa dönük";
    }
    // Delik gerçekten boş: plakanın üçgenlerinden hiçbiri dairenin içinde değil.
    const ImportedNode* plate = findNode(m.root, "Plaka");
    for (int k : plate->meshes) {
        const TriangleMesh& mesh = *m.meshes[static_cast<size_t>(k)].mesh;
        const auto& p = mesh.positions();
        const auto& idx = mesh.indices();
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            const Vec3f c = (p[idx[t]] + p[idx[t + 1]] + p[idx[t + 2]]) / 3.0f;
            EXPECT_GT(std::hypot(c.x, c.y), 19.0f);
        }
    }
}

TEST(RhinoImport, SubDIsSmoothClosedAndFollowsQuality) {
    PHOTON_REQUIRE_OCCT();
    const ImportedModel draft = loadOrFail(sceneFile(), CadQuality::Draft);
    const ImportedModel normal = loadOrFail(sceneFile(), CadQuality::Normal);
    const ImportedNode* d = findNode(draft.root, "Yastık");
    const ImportedNode* n = findNode(normal.root, "Yastık");
    ASSERT_NE(d, nullptr);
    ASSERT_NE(n, nullptr);
    EXPECT_EQ(nodeTriangles(draft, *d), 6u * 16u * 2u); // 2 bölme: her yüz 16 dörtgen
    EXPECT_EQ(nodeTriangles(normal, *n), 6u * 64u * 2u);
    const Closure c = closure(normal, *n);
    EXPECT_TRUE(c.closed);
    // Limit yüzeyi kontrol küpünün içinde kalır (yuvarlatılmış), ama boş değildir.
    EXPECT_GT(c.volume, 0.2);
    EXPECT_LT(c.volume, 1.0);
    // Doku koordinatları (Rhino'nun paketli ya da yüz başına birim kare SubD UV'si): [0, 1] içinde,
    // aralığı kaplar ve hiçbir üçgende ayna/burulma yok (tüm UV üçgenleri aynı yönde).
    float lo = 1.0f, hi = 0.0f, uvArea = 0.0f;
    size_t positive = 0, negative = 0;
    for (int k : n->meshes) {
        const TriangleMesh& mesh = *normal.meshes[static_cast<size_t>(k)].mesh;
        const auto& uv = mesh.uvs();
        const auto& idx = mesh.indices();
        ASSERT_EQ(uv.size(), mesh.positions().size());
        for (const Vec2f& t : uv) {
            lo = std::min({lo, t.x, t.y});
            hi = std::max({hi, t.x, t.y});
        }
        for (size_t t = 0; t + 2 < idx.size(); t += 3) {
            const Vec2f a = uv[idx[t]], b = uv[idx[t + 1]], e = uv[idx[t + 2]];
            const float s = 0.5f * ((b.x - a.x) * (e.y - a.y) - (b.y - a.y) * (e.x - a.x));
            uvArea += std::abs(s);
            if (s > 1e-9f) ++positive;
            if (s < -1e-9f) ++negative;
        }
    }
    EXPECT_GE(lo, -1e-6f);
    EXPECT_LE(hi, 1.0f + 1e-6f);
    EXPECT_LT(lo, 0.05f);
    EXPECT_GT(hi, 0.95f);
    EXPECT_GT(uvArea, 0.5f);
    EXPECT_TRUE(positive == 0 || negative == 0) << positive << " / " << negative;
    // NURBS: kalite üçgen sayısını artırır.
    const ImportedModel fine = loadOrFail(sceneFile(), CadQuality::Fine);
    EXPECT_LT(nodeTriangles(draft, *findNode(draft.root, "Küre")), nodeTriangles(normal, *findNode(normal.root, "Küre")));
    EXPECT_LT(nodeTriangles(normal, *findNode(normal.root, "Küre")), nodeTriangles(fine, *findNode(fine.root, "Küre")));
}

TEST(RhinoImport, InchesScaleRoot) {
    const fs::path p = rhinoDir() / "inc.3dm";
    ASSERT_TRUE(rhino_test::writeScene(pathToUtf8(p), true));
    const ImportedModel m = loadOrFail(p);
    const Vec3f up = m.root.local.transformPoint(Vec3f(0.0f, 0.0f, 1.0f));
    EXPECT_NEAR(up.y, 0.0254f, 1e-6f);
}

TEST(RhinoImport, MismatchedRetessellationFallsBackToRenderMesh) {
    PHOTON_REQUIRE_OCCT();
    const fs::path p = rhinoDir() / "rendermesh.3dm";
    ASSERT_TRUE(rhino_test::writeMismatchedRenderMesh(pathToUtf8(p)));
    const ImportedModel m = loadOrFail(p);
    const ImportedNode* n = findNode(m.root, "Kare");
    ASSERT_NE(n, nullptr);
    EXPECT_NEAR(nodeArea(m, *n), 50.0, 1e-4); // dosyadaki (yarım) mesh
    ASSERT_EQ(m.warnings.size(), 1u);
    EXPECT_NE(m.warnings[0].find("render meshi"), std::string::npos);
}

TEST(RhinoImport, BrokenFileFailsCleanly) {
    const fs::path p = rhinoDir() / "bozuk.3dm";
    {
        std::ofstream out(p, std::ios::binary);
        out << "3D Geometry File Format       8\nbu bir rhino dosyası değil";
        for (int i = 0; i < 4096; ++i) out.put(static_cast<char>((i * 37) & 0xff));
    }
    std::string err;
    const ImportedModel m = RhinoLoader::load(pathToUtf8(p), &err);
    EXPECT_TRUE(m.empty());
    EXPECT_FALSE(err.empty());
    std::string err2;
    EXPECT_EQ(importModelFile(pathToUtf8(p), &err2), nullptr);
    EXPECT_FALSE(err2.empty());
}

TEST(RhinoImport, SceneGroupIgnoresZUpAndKeepsQualityAcrossReload) {
    ModelImportOptions opt;
    opt.cadQuality = CadQuality::Fine;
    opt.zUp = true; // Rhino ekseni dosyadan: ikinci kez döndürülmez
    std::string err;
    auto group = importModelFile(pathToUtf8(sceneFile()), &err, opt);
    ASSERT_NE(group, nullptr) << err;
    EXPECT_EQ(group->cadQuality, static_cast<int>(CadQuality::Fine));
    const Vec3f up = group->localTransform.transformPoint(Vec3f(0.0f, 0.0f, 1000.0f));
    EXPECT_NEAR(up.y, 1.0f, 1e-5f);
    std::set<int> seen;
    size_t tris = 0;
    std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
        if (n.type == SceneNodeType::Mesh) EXPECT_TRUE(seen.insert(n.sourceIndex).second) << n.sourceIndex;
        if (n.mesh) tris += n.mesh->numTriangles();
        for (const auto& c : n.children) walk(*c);
    };
    walk(*group);

    SceneGraph graph;
    graph.root()->addChild(std::move(group));
    ProjectData data;
    const std::string dir = pathToUtf8(rhinoDir());
    const std::string text = projectJsonText(graph, data, dir);
    EXPECT_NE(nlohmann::json::parse(text).dump().find("\"tessellation\":2"), std::string::npos);
    SceneGraph reloaded;
    ProjectData reloadedData;
    ASSERT_TRUE(loadProjectJson(text, dir, reloaded, reloadedData, &err)) << err;
    ASSERT_EQ(reloaded.root()->children.size(), 1u);
    size_t trisBack = 0;
    std::function<void(const SceneNode&)> count = [&](const SceneNode& n) {
        if (n.mesh) trisBack += n.mesh->numTriangles();
        for (const auto& c : n.children) count(*c);
    };
    count(*reloaded.root()->children[0]);
    EXPECT_EQ(trisBack, tris);
}

#ifdef PHOTON_TEST_RHINO_EXAMPLES
// openNURBS deposundaki gerçek Rhino 7/8 dosyaları: NURBS (render meshli), SubD, karışık sahne ve
// openNURBS örnekleriyle yazılmış meshsiz B-rep ve kırpılmış yüzey.
TEST(RhinoImport, RealRhinoFiles) {
    PHOTON_REQUIRE_OCCT();
    const fs::path base = pathFromUtf8(PHOTON_TEST_RHINO_EXAMPLES);
    for (const char* f : {"V7/v7_rhino_logo_nurbs.3dm", "V7/v7_rhino_logo_subd.3dm", "V8/v8_selective_clipping.3dm",
                          "V7/v7_my_brep.3dm", "V7/v7_my_trimmed_surface.3dm", "V7/v7_my_mesh_with_material.3dm"}) {
        const fs::path p = base / f;
        if (!fs::exists(p)) {
            ADD_FAILURE() << "örnek dosya yok: " << pathToUtf8(p);
            continue;
        }
        std::string err;
        const ImportedModel m = RhinoLoader::load(pathToUtf8(p), &err);
        EXPECT_TRUE(err.empty()) << f << ": " << err;
        EXPECT_FALSE(m.meshes.empty()) << f;
        for (const std::string& w : m.warnings)
            EXPECT_EQ(w.find("üçgenlenemedi ve"), std::string::npos) << f << ": " << w;
    }
}
#endif

TEST(RhinoImport, LightsClippingPlanesAndEmbeddedTextures) {
    // Minimal 1x1 kırmızı PNG (geçerli başlık + CRC)
    static const unsigned char kPng1x1[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53,
        0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x08, 0xD7, 0x63, 0xF8, 0xCF, 0xC0, 0x00,
        0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xDD, 0x8D, 0xB0, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E,
        0x44, 0xAE, 0x42, 0x60, 0x82};
    const fs::path cacheDir = rhinoDir() / "embed_cache";
    fs::create_directories(cacheDir);
    setEmbeddedTextureCacheDir(pathToUtf8(cacheDir));

    const fs::path p = rhinoDir() / "f420_extras.3dm";
    ASSERT_TRUE(rhino_test::writeLightsClippingAndEmbedded(pathToUtf8(p), kPng1x1, sizeof(kPng1x1)));

    const ImportedModel m = loadOrFail(p);
    // 1. Gömülü PNG dokusu önbelleğe çıkarılmış ve "Bulunamayan dokular" uyarısı yok
    ASSERT_EQ(m.meshes.size(), 1u); // kesme düzlemi mesh olarak gelmemeli!
    auto mat = std::dynamic_pointer_cast<DisneyMaterial>(m.meshes[0].material);
    ASSERT_NE(mat, nullptr);
    EXPECT_FALSE(mat->albedoMap().empty());
    EXPECT_TRUE(fs::is_regular_file(pathFromUtf8(mat->albedoMap())));
    for (const std::string& w : m.warnings)
        EXPECT_EQ(w.find("Bulunamayan dokular"), std::string::npos) << w;

    // 2. Kesme düzlemi: Rhino z=500 mm, +Z → motor y=0.5 m, +Y (n·p + d = 0 → d = -0.5)
    ASSERT_EQ(m.clippingPlanes.size(), 1u);
    EXPECT_EQ(m.clippingPlanes[0].name, "Kesit");
    EXPECT_TRUE(m.clippingPlanes[0].enabled);
    EXPECT_NEAR(m.clippingPlanes[0].normal.x, 0.0f, 1e-4f);
    EXPECT_NEAR(m.clippingPlanes[0].normal.y, 1.0f, 1e-4f);
    EXPECT_NEAR(m.clippingPlanes[0].normal.z, 0.0f, 1e-4f);
    EXPECT_NEAR(m.clippingPlanes[0].d, -0.5f, 1e-4f);

    // 3. Beş ışık türü (nokta, yönlü, spot, dikdörtgen, tüp) Y-yukarı metre uzayında
    ASSERT_EQ(m.lights.size(), 5u);
    auto findLight = [&](const std::string& name) -> const ImportedLight* {
        for (const auto& l : m.lights)
            if (l.name == name) return &l;
        return nullptr;
    };
    const ImportedLight* pt = findLight("NoktaIşık");
    ASSERT_NE(pt, nullptr);
    EXPECT_EQ(pt->type, ImportedLight::Type::Point);
    EXPECT_NEAR(pt->position.y, 2.0f, 1e-4f);
    EXPECT_NEAR(pt->radius, 0.1f, 1e-4f);

    const ImportedLight* sun = findLight("Güneş");
    ASSERT_NE(sun, nullptr);
    EXPECT_EQ(sun->type, ImportedLight::Type::Directional);
    EXPECT_NEAR(sun->direction.y, -1.0f, 1e-4f);

    const ImportedLight* spot = findLight("SpotIşık");
    ASSERT_NE(spot, nullptr);
    EXPECT_EQ(spot->type, ImportedLight::Type::Spot);
    EXPECT_NEAR(spot->coneAngleDeg, 50.0f, 1e-3f);
    EXPECT_NEAR(spot->coneBlend, 0.4f, 1e-3f);

    const ImportedLight* rect = findLight("PanelIşık");
    ASSERT_NE(rect, nullptr);
    EXPECT_EQ(rect->type, ImportedLight::Type::Area);
    EXPECT_EQ(rect->areaShape, ImportedLight::AreaShape::Rectangle);
    EXPECT_NEAR(rect->position.x, 0.5f, 1e-4f);
    EXPECT_NEAR(rect->position.y, 1.5f, 1e-4f);
    EXPECT_NEAR(rect->width, 1.0f, 1e-4f);
    EXPECT_NEAR(rect->height, 0.5f, 1e-4f);

    const ImportedLight* tube = findLight("TüpIşık");
    ASSERT_NE(tube, nullptr);
    EXPECT_EQ(tube->type, ImportedLight::Type::Area);
    EXPECT_EQ(tube->areaShape, ImportedLight::AreaShape::Tube);
    EXPECT_NEAR(tube->position.x, 0.0f, 1e-4f);
    EXPECT_NEAR(tube->position.y, 1.0f, 1e-4f);
    EXPECT_NEAR(tube->width, 1.0f, 1e-4f);

    setEmbeddedTextureCacheDir("");
}

