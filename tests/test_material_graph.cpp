// Malzeme düğüm grafiği (scene/material_graph): desenler dikişsizdir, bağ kuralları döngüye izin vermez, pişen
// dokular malzemeye doğru değerle gelir ve grafik kütüphane, paket ve proje dosyasında bozulmadan taşınır.
#include <gtest/gtest.h>

#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "io/graph_functions.h"
#include "io/imported_model.h"
#include "materials/disney.h"
#include "scene/material_graph.h"
#include "scene/material_package.h"
#include "scene/material_starters.h"
#include "scene/project_io.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>

using namespace photon;
using mtlx::Value;
namespace fs = std::filesystem;

namespace {

struct TestDir {
    fs::path path = fs::temp_directory_path() / pathFromUtf8("photon_grafik_ğş_" + std::to_string(std::random_device{}()));
    TestDir() {
        fs::create_directories(path / "textures");
        setEmbeddedTextureCacheDir(pathToUtf8(path / "cache"));
    }
    ~TestDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
fs::path dir() {
    static TestDir d;
    return d.path;
}

std::string writePng(const std::string& name, int w, int h, const std::function<std::array<uint8_t, 4>(int, int)>& f) {
    std::vector<uint8_t> px;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (const uint8_t v : f(x, y)) px.push_back(v);
    const std::string path = pathToUtf8(dir() / "textures" / pathFromUtf8(name));
    EXPECT_TRUE(saveRGBA8PNG(px.data(), w, h, path, false));
    return path;
}

SurfaceInteraction at(float u, float v) {
    SurfaceInteraction si;
    si.normal = si.ng = Vec3f(0, 0, 1);
    si.tangent = Vec3f(1, 0, 0);
    si.uv = Vec2f(u, v);
    return si;
}

std::shared_ptr<DisneyMaterial> plain() { return std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.5f, 0.5f); }

/// Grafiği dosyaya pişirip malzemeye takar (atölyenin "kaydet"i gibi).
std::shared_ptr<DisneyMaterial> bakedWith(const std::shared_ptr<MaterialGraph>& g) {
    auto d = plain();
    d->setGraph(g);
    for (const TextureSlot s : graphDrivenSlots(*g)) openGraphSlot(*d, s);
    GraphBaker baker;
    std::string error;
    const GraphMaps maps = baker.files(*g, &error);
    EXPECT_FALSE(maps.empty()) << error;
    applyGraphMaps(*d, maps);
    return d;
}

const DisneyMaterial& disney(const std::shared_ptr<Material>& m) { return dynamic_cast<const DisneyMaterial&>(*m); }

} // namespace

TEST(MaterialGraph, PatternsTileWithoutSeams) {
    using mtlx::Fn;
    // Karonun karşılıklı kenarlarında aynı değer: (0, v) = (1, v) ve (u, 0) = (u, 1), tam sayı olmayan ölçekte de.
    struct Case {
        const char* name;
        Fn fn;
        std::vector<float> params;
    };
    const Case cases[] = {{"gürültü", Fn::Noise, {6, 3, 6, 0.6f, 0.8f, 5, 0}},      {"damarlı", Fn::Noise, {5, 17, 4, 0.5f, 0.0f, 2, 2}},
                          {"hücre", Fn::Cells, {7, 1, 3}},                          {"tuğla", Fn::Bricks, {4, 7, 0.5f, 0.1f, 0.1f, 1}},
                          {"dama", Fn::Checker, {5, 3}},                            {"çizgi", Fn::Stripes, {9, 0.4f, 0.2f, 0, 1}},
                          {"nokta", Fn::Dots, {6, 5, 0.7f, 0.2f, 0.5f, 0, 1}},      {"çizik", Fn::Scratches, {9, 0.9f, 6, 25, 120, 4}},
                          {"düz örgü", Fn::Weave, {7, 0, 0}},                       {"dimi", Fn::Weave, {22, 1, 0}},
                          {"saten", Fn::Weave, {23, 2, 0}}};
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> uni(0.0f, 1.0f);
    for (const Case& c : cases) {
        std::vector<Value> in(1);
        for (const float p : c.params) in.push_back(Value::splat(p));
        auto eval = [&](float u, float v) {
            in[0] = Value{{u, v, 0, 0}};
            return mtlx::evalFunction(c.fn, in.data(), static_cast<int>(in.size()));
        };
        int varied = 0;
        for (int i = 0; i < 400; ++i) {
            const float u = uni(rng), v = uni(rng);
            const Value a = eval(u, v), right = eval(u + 1.0f, v), up = eval(u, v - 1.0f);
            varied += std::abs(a[0] - eval(uni(rng), uni(rng))[0]) > 1e-3f;
            for (int k = 0; k < 3; ++k) {
                ASSERT_TRUE(std::isfinite(a[k])) << c.name;
                ASSERT_GE(a[k], 0.0f) << c.name;
                ASSERT_LE(a[k], 1.0f) << c.name;
                // Kaydırılan uv'nin yuvarlaması keskin kenarda değeri değiştirebilir: komşu noktalarla karşılaştır.
                auto close = [&](const Value& b, float du, float dv) {
                    if (std::abs(a[k] - b[k]) < 2e-2f) return true;
                    for (const float e : {-2e-6f, 2e-6f})
                        if (std::abs(a[k] - eval(u + du + e, v + dv)[k]) < 2e-2f || std::abs(a[k] - eval(u + du, v + dv + e)[k]) < 2e-2f) return true;
                    return false;
                };
                ASSERT_TRUE(close(right, 1.0f, 0.0f)) << c.name << " u=" << u << " v=" << v << " k=" << k << ": " << a[k] << " / " << right[k];
                ASSERT_TRUE(close(up, 0.0f, -1.0f)) << c.name << " u=" << u << " v=" << v << " k=" << k << ": " << a[k] << " / " << up[k];
            }
        }
        EXPECT_GT(varied, 40) << c.name << " düz çıktı";
    }
}

TEST(MaterialGraph, EveryNodeWorksWithDefaults) {
    // Her düğümün her çıktısı "Malzeme"ye bağlanıp pişer; hiçbir varsayılan kopuk ya da sonsuz değildir.
    for (const GraphNodeDef& def : graphNodeDefs()) {
        if (std::string(def.type) == "output") continue;
        for (const GraphOutput& o : def.outputs) {
            auto g = emptyMaterialGraph();
            const int n = g->add(def.type);
            ASSERT_NE(n, 0) << def.type;
            if (std::string(def.type) == "image") g->find(n)->file = writePng("gri.png", 4, 4, [](int, int) { return std::array<uint8_t, 4>{128, 128, 128, 255}; });
            ASSERT_TRUE(g->connect(n, o.key, g->output(), "albedo")) << def.type << "." << o.key;
            GraphBaker baker;
            const GraphMaps maps = baker.images(*g, {32, 1, nullptr});
            ASSERT_EQ(maps.size(), 1u) << def.type;
            if (!maps[0].second.file.empty()) continue; // doku düğümü: dosyanın kendisi
            ASSERT_NE(maps[0].second.image, nullptr) << def.type << "." << o.key;
            EXPECT_GE(maps[0].second.image->width(), 4);
            EXPECT_TRUE(baker.problems().empty()) << def.type;
        }
        EXPECT_FALSE(std::string(def.name).empty());
        EXPECT_FALSE(std::string(def.hint).empty()) << def.type;
        EXPECT_FALSE(std::string(def.category).empty()) << def.type;
    }
    auto g = emptyMaterialGraph();
    for (const GraphNodeDef& def : graphNodeDefs()) g->add(def.type);
    EXPECT_EQ(g->nodes.size(), graphNodeDefs().size()); // ikinci "Malzeme" eklenmez
    GraphBaker baker;
    const auto thumbs = baker.thumbnails(*g, 24);
    EXPECT_EQ(thumbs.size(), graphNodeDefs().size() - 1);
    for (const auto& [id, px] : thumbs) EXPECT_EQ(px.size(), 24u * 24u * 4u);
}

TEST(MaterialGraph, LinksRejectCyclesAndUnknownPorts) {
    MaterialGraph g = *emptyMaterialGraph();
    const int a = g.add("math"), b = g.add("math"), c = g.add("noise");
    EXPECT_TRUE(g.connect(a, "value", b, "a"));
    EXPECT_FALSE(g.connect(b, "value", a, "a")) << "döngü";
    EXPECT_FALSE(g.connect(a, "value", a, "b")) << "kendine";
    EXPECT_FALSE(g.connect(a, "yok", b, "b"));
    EXPECT_FALSE(g.connect(a, "value", b, "op")) << "seçim girişi bağlanmaz";
    EXPECT_FALSE(g.connect(a, "value", 99, "a"));
    EXPECT_TRUE(g.connect(c, "value", b, "a")); // eski bağın yerine
    EXPECT_EQ(g.links.size(), 1u);
    EXPECT_EQ(g.linkTo(b, "a")->from, c);
    ASSERT_TRUE(g.connect(b, "value", g.output(), "roughness"));
    EXPECT_EQ(graphDrivenSlots(g), std::vector<TextureSlot>{TextureSlot::Roughness});

    const std::vector<int> twins = g.duplicate({b, c}, Vec2f(20, 20));
    ASSERT_EQ(twins.size(), 2u);
    EXPECT_EQ(g.linkTo(twins[0], "a")->from, twins[1]) << "kopyaların arasındaki bağ da kopyalanır";
    g.remove(c);
    EXPECT_EQ(g.linkTo(b, "a"), nullptr);
    g.remove(g.output());
    EXPECT_NE(g.output(), 0) << "Malzeme düğümü silinmez";
}

TEST(MaterialGraph, JsonRoundTripAndHostileInput) {
    for (const MaterialStarter& t : materialGraphTemplates()) {
        const nlohmann::json j = materialGraphToJson(*t.preset.graph);
        const auto back = materialGraphFromJson(j);
        ASSERT_NE(back, nullptr) << t.preset.id;
        EXPECT_EQ(materialGraphToJson(*back), j) << t.preset.id;
        EXPECT_EQ(back->links.size(), t.preset.graph->links.size());
    }
    EXPECT_EQ(materialGraphFromJson(nlohmann::json(3)), nullptr);
    EXPECT_EQ(materialGraphFromJson(nlohmann::json::object()), nullptr);
    const auto j = nlohmann::json::parse(R"({"resolution": 99999999, "nodes": [
        {"id": 1, "type": "math", "pos": [1e30, "x"], "values": {"op": 900, "a": "metin", "b": -1e30, "yok": 1}},
        {"id": 1, "type": "math"}, {"id": 2, "type": "math"}, {"id": -4, "type": "math"}, {"id": 5, "type": "bilinmeyen"},
        {"id": 6, "type": "ramp", "values": {"count": 500, "c0": [1, 2], "p0": 1e40}}, 7, {"type": "math"}],
        "links": [[1, "value", 2, "a"], [2, "value", 1, "a"], [5, "value", 1, "b"], [1, "value", 77, "a"], [1, 2], "x"]})");
    const auto g = materialGraphFromJson(j);
    ASSERT_NE(g, nullptr);
    EXPECT_LE(g->resolution, 8192);
    EXPECT_NE(g->output(), 0);
    EXPECT_EQ(g->nodes.size(), 4u); // 1, 2, 6 ve eklenen Malzeme
    EXPECT_EQ(g->links.size(), 1u);
    EXPECT_LE(g->value(*g->find(1), "op")[0], 7.0f);
    EXPECT_LE(g->value(*g->find(6), "count")[0], 8.0f);
    GraphBaker baker;
    EXPECT_FALSE(baker.thumbnails(*g, 16).empty());
}

TEST(MaterialGraph, BakedValuesReachTheMaterial) {
    auto g = emptyMaterialGraph();
    const int c = g->add("color"), r = g->add("value"), ramp = g->add("ramp"), grad = g->add("gradient");
    g->set(c, "color", Color3f(0.2f, 0.5f, 0.05f));
    g->set(r, "value", 0.35f);
    g->connect(c, "color", g->output(), "albedo");
    g->connect(r, "value", g->output(), "roughness");
    // Üç duraklı geçiş, duraklar listede sırasız: 0 siyah, 0,5 kırmızı, 1 beyaz.
    g->set(ramp, "count", 3.0f);
    g->set(ramp, "p1", 1.0f), g->set(ramp, "c1", Color3f(1, 1, 1));
    g->set(ramp, "p2", 0.5f), g->set(ramp, "c2", Color3f(1, 0, 0));
    g->connect(grad, "value", ramp, "t");
    g->connect(ramp, "color", g->output(), "emission");
    const auto d = bakedWith(g);
    EXPECT_FALSE(d->albedoMap().empty());
    const auto p = d->resolve(at(0.3f, 0.6f));
    EXPECT_NEAR(p.baseColor.r, 0.2f, 0.005f);
    EXPECT_NEAR(p.baseColor.g, 0.5f, 0.005f);
    EXPECT_NEAR(p.baseColor.b, 0.05f, 0.005f);
    EXPECT_NEAR(p.roughness, 0.35f, 0.003f);
    EXPECT_NEAR(d->emitted(at(0.25f, 0.5f)).r, 0.5f, 0.01f);
    EXPECT_NEAR(d->emitted(at(0.25f, 0.5f)).g, 0.0f, 0.01f);
    EXPECT_NEAR(d->emitted(at(0.75f, 0.5f)).r, 1.0f, 0.01f);
    EXPECT_NEAR(d->emitted(at(0.75f, 0.5f)).g, 0.5f, 0.01f);

    // Bellekteki taslak aynı sonucu verir ve yuvanın dosyası boşalır.
    GraphBaker baker;
    applyGraphMaps(*d, baker.images(*g, {256, 2, nullptr}));
    EXPECT_TRUE(d->albedoMap().empty());
    EXPECT_NEAR(d->resolve(at(0.3f, 0.6f)).roughness, 0.35f, 0.003f);
    EXPECT_NEAR(d->emitted(at(0.75f, 0.5f)).g, 0.5f, 0.01f);

    // Bağ kalkınca yuva boşalır.
    closeGraphSlot(*d, TextureSlot::Roughness);
    EXPECT_FALSE(textureSlotUsed(*d, TextureSlot::Roughness));
    openGraphSlot(*d, TextureSlot::Coat);
    applyGraphMaps(*d, {{TextureSlot::Coat, {std::make_shared<Image>(4, 4), {}, MapChannel::Auto}}});
    EXPECT_NE(d->pbrImages().coat, nullptr);
    closeGraphSlot(*d, TextureSlot::Coat);
    EXPECT_EQ(d->pbrImages().coat, nullptr);
    EXPECT_EQ(d->clearCoat(), 0.0f);
}

TEST(MaterialGraph, MathAndConversions) {
    auto value = [](const std::function<void(MaterialGraph&, int)>& build) {
        auto g = emptyMaterialGraph();
        build(*g, g->output());
        GraphBaker baker;
        const GraphMaps m = baker.images(*g, {16, 1, nullptr});
        return m.at(0).second.image->getPixel(1, 2).r; // sabit sonuç 4 × 4 piksel
    };
    const float expected[] = {0.75f, 0.45f, 0.09f, 1.0f, std::pow(0.6f, 0.15f), 0.15f, 0.6f, 0.45f};
    for (int op = 0; op < 8; ++op)
        EXPECT_NEAR(value([&](MaterialGraph& g, int out) {
            const int m = g.add("math");
            g.set(m, "a", 0.6f), g.set(m, "b", 0.15f), g.set(m, "op", static_cast<float>(op));
            g.connect(m, "value", out, "roughness");
        }), expected[op], 0.004f) << op;
    // Renk → değer kanal ortalamasıdır; aralık ve eşik.
    EXPECT_NEAR(value([](MaterialGraph& g, int out) {
        const int c = g.add("color");
        g.set(c, "color", Color3f(0.9f, 0.3f, 0.0f));
        g.connect(c, "color", out, "roughness");
    }), 0.4f, 0.004f);
    EXPECT_NEAR(value([](MaterialGraph& g, int out) {
        const int l = g.add("levels");
        g.set(l, "in", 0.5f), g.set(l, "inLow", 0.25f), g.set(l, "inHigh", 0.75f), g.set(l, "outLow", 0.8f), g.set(l, "outHigh", 0.2f);
        g.connect(l, "value", out, "roughness");
    }), 0.5f, 0.004f);
    for (const float x : {0.3f, 0.7f})
        EXPECT_NEAR(value([&](MaterialGraph& g, int out) {
            const int t = g.add("threshold");
            g.set(t, "in", x), g.set(t, "soft", 0.0f);
            g.connect(t, "value", out, "roughness");
        }), x > 0.5f ? 1.0f : 0.0f, 0.004f);
    // Ton 120 derece: kırmızı → yeşil.
    auto g = emptyMaterialGraph();
    const int a = g->add("adjust");
    g->set(a, "color", Color3f(0.6f, 0.0f, 0.0f)), g->set(a, "hue", 120.0f);
    g->connect(a, "color", g->output(), "albedo");
    GraphBaker baker;
    const Color3f c = baker.images(*g, {16, 1, nullptr}).at(0).second.image->getPixel(0, 0);
    EXPECT_NEAR(c.r, 0.0f, 0.01f);
    EXPECT_NEAR(c.g, 0.6f, 0.01f);
    EXPECT_NEAR(c.b, 0.0f, 0.01f);
}

TEST(MaterialGraph, UvTransformTilesAndRotates) {
    // Sol yarı siyah, sağ yarı beyaz geçiş; 3 kez tekrar.
    auto g = emptyMaterialGraph();
    const int uv = g->add("transform"), grad = g->add("gradient");
    g->set(uv, "scaleU", 3.0f), g->set(uv, "scaleV", 1.0f);
    g->connect(uv, "uv", grad, "uv");
    g->connect(grad, "value", g->output(), "roughness");
    GraphBaker baker;
    auto image = [&] { return baker.images(*g, {96, 1, nullptr}).at(0).second.image; };
    EXPECT_NEAR(image()->getPixel(16, 10).r, 0.5f, 0.03f);
    EXPECT_NEAR(image()->getPixel(48, 10).r, 0.5f, 0.03f);
    EXPECT_LT(image()->getPixel(33, 10).r, 0.1f);
    // 90 derece saat yönünün tersine: soldan sağa artan geçiş aşağıdan yukarı artar.
    g->set(uv, "scaleU", 1.0f), g->set(uv, "angle", 90.0f);
    const auto r = image();
    EXPECT_GT(r->getPixel(48, 4).r, 0.9f);
    EXPECT_LT(r->getPixel(48, 91).r, 0.1f);
}

TEST(MaterialGraph, FromMaterialKeepsTheLook) {
    // Paketli doku (R AO, G pürüzlülük, B metalik), ters pürüzlülük ve daraltılmış metal aralığı.
    const std::string color = writePng("kumaş_albedo.png", 8, 8, [](int x, int y) { return std::array<uint8_t, 4>{static_cast<uint8_t>(x * 30), static_cast<uint8_t>(y * 30), 90, 255}; });
    const std::string orm = writePng("kumaş_orm.png", 8, 8, [](int x, int y) { return std::array<uint8_t, 4>{static_cast<uint8_t>(120 + x * 10), static_cast<uint8_t>(y * 30), static_cast<uint8_t>(x * 25), 255}; });
    const std::string mask = writePng("maske.png", 8, 8, [](int x, int) { return std::array<uint8_t, 4>{255, 255, 255, static_cast<uint8_t>(x * 36)}; });
    const auto d = plain();
    setTextureSlot(*d, TextureSlot::Albedo, color);
    setTextureSlot(*d, TextureSlot::Roughness, orm);
    setTextureSlot(*d, TextureSlot::Metalness, orm);
    setTextureSlot(*d, TextureSlot::Ao, orm);
    setTextureSlot(*d, TextureSlot::Opacity, mask);
    setTextureSlot(*d, TextureSlot::Coat, orm);
    setTextureSlotInverted(*d, TextureSlot::Roughness, true);
    setTextureSlotInverted(*d, TextureSlot::Coat, true);
    PbrMaps m = d->pbrMaps();
    m.metalnessMin = 0.2f, m.metalnessMax = 0.7f, m.aoStrength = 0.6f, m.tint = Color3f(0.9f, 0.8f, 1.0f);
    d->setPbrMaps(m);
    const DisneyMaterial before = *d;

    const auto g = graphFromMaterial(*d);
    d->setGraph(g);
    int images = 0;
    for (const GraphNode& n : g->nodes) images += n.type == "image";
    EXPECT_EQ(images, 3) << "aynı dosya tek düğüm";
    EXPECT_EQ(graphDrivenSlots(*g).size(), 6u);
    GraphBaker baker;
    for (const bool files : {false, true}) {
        applyGraphMaps(*d, files ? baker.files(*g) : baker.images(*g, {0, 1, nullptr}));
        for (const auto& [u, v] : {std::pair{0.3125f, 0.1875f}, std::pair{0.8125f, 0.5625f}, std::pair{0.0625f, 0.9375f}}) {
            const auto a = before.resolve(at(u, v)), b = d->resolve(at(u, v));
            EXPECT_NEAR(a.roughness, b.roughness, 0.008f); // 8 pikselden 256'ya büyüyen dokuda ara değer payı
            EXPECT_NEAR(a.metallic, b.metallic, 0.004f);
            EXPECT_NEAR(a.clearCoat, b.clearCoat, 0.004f);
            EXPECT_NEAR(a.baseColor.r, b.baseColor.r, 0.004f);
            EXPECT_NEAR(a.baseColor.b, b.baseColor.b, 0.004f);
            EXPECT_NEAR(before.opacity(at(u, v)), d->opacity(at(u, v)), 0.004f);
        }
    }
    EXPECT_EQ(d->albedoMap(), color) << "doğrudan bağlı doku yeniden pişirilmez";
}

TEST(MaterialGraph, SavedLoadedAndPackagedWithItsImages) {
    const std::string wood = writePng("ahşap_diff.png", 16, 16, [](int x, int y) { return std::array<uint8_t, 4>{static_cast<uint8_t>(x * 15), static_cast<uint8_t>(y * 15), 40, 255}; });
    auto g = emptyMaterialGraph();
    const int img = g->add("image"), mix = g->add("mix"), noise = g->add("noise");
    g->find(img)->file = wood;
    g->connect(img, "color", mix, "a");
    g->connect(noise, "value", mix, "fac");
    g->connect(mix, "color", g->output(), "albedo");
    g->connect(noise, "value", g->output(), "bump");
    g->resolution = 256;
    const auto d = bakedWith(g);
    const Color3f want = d->resolve(at(0.4f, 0.7f)).baseColor;

    MaterialLibrary lib;
    const std::string materials = pathToUtf8(dir() / "kitaplik" / "materials");
    MaterialPreset p = MaterialLibrary::presetFromMaterial(*d, "Grafikli ahşap");
    std::string error;
    ASSERT_TRUE(lib.saveUserPreset(p, materials, &error)) << error;
    EXPECT_EQ(p.id, "benim_grafikli_ahsap"); // Türkçe harfler düşmez
    fs::remove(pathFromUtf8(wood)); // özgün dosya gitse de düğüm kopyasını okur
    MaterialLibrary again;
    ASSERT_TRUE(again.loadFromDirectory(materials));
    const MaterialPreset* q = again.findById(p.id);
    ASSERT_NE(q, nullptr);
    ASSERT_NE(q->graph, nullptr);
    EXPECT_EQ(q->graph->links.size(), g->links.size());
    EXPECT_EQ(q->graph->resolution, 256);
    const std::string own = q->graph->find(img)->file;
    EXPECT_NE(own, wood);
    EXPECT_TRUE(fs::exists(pathFromUtf8(own))) << own;
    const auto back = MaterialLibrary::createMaterial(*q);
    EXPECT_NEAR(disney(back).resolve(at(0.4f, 0.7f)).baseColor.g, want.g, 0.01f);
    // Grafik yeniden hesaplanınca da aynı: düğümün dosyası gerçekten okunuyor.
    GraphBaker baker;
    const auto redo = std::make_shared<DisneyMaterial>(disney(back));
    applyGraphMaps(*redo, baker.files(*q->graph));
    EXPECT_TRUE(baker.problems().empty());
    EXPECT_NEAR(redo->resolve(at(0.4f, 0.7f)).baseColor.g, want.g, 0.01f);

    const std::string package = pathToUtf8(dir() / "grafik.photonmat");
    ASSERT_TRUE(exportMaterialPackage(*q, package, &error)) << error;
    MaterialLibrary other;
    const std::string id = importMaterialPackage(package, other, pathToUtf8(dir() / "baska" / "materials"), &error);
    ASSERT_FALSE(id.empty()) << error;
    const MaterialPreset* r = other.findById(id);
    ASSERT_NE(r->graph, nullptr);
    EXPECT_TRUE(fs::exists(pathFromUtf8(r->graph->find(img)->file)));
    EXPECT_NE(r->graph->find(img)->file, own);
}

TEST(MaterialGraph, ProjectRebakesMissingTextures) {
    dir(); // doku önbelleği baştan bu testin klasörü olsun (parçalı koşuda önceki test başkasını kurmuş olabilir)
    auto g = emptyMaterialGraph();
    const int b = g->add("bricks");
    g->connect(b, "mask", g->output(), "roughness");
    g->resolution = 256;
    const auto d = bakedWith(g);
    const std::string baked = d->roughnessMap();
    ASSERT_TRUE(fs::exists(pathFromUtf8(baked)));
    const float want = d->resolve(at(0.13f, 0.44f)).roughness;

    SceneGraph graph;
    auto node = std::make_unique<SceneNode>("Duvar");
    node->material = d;
    graph.root()->addChild(std::move(node));
    const std::string file = pathToUtf8(dir() / "duvar.photon");
    ProjectData data;
    std::string error;
    ASSERT_TRUE(saveProject(file, graph, data, &error)) << error;
    fs::remove(pathFromUtf8(baked));
    SceneGraph loaded;
    ProjectData out;
    ASSERT_TRUE(loadProject(file, loaded, out, &error)) << error;
    const auto back = std::dynamic_pointer_cast<DisneyMaterial>(loaded.root()->children.at(0)->material);
    ASSERT_NE(back, nullptr);
    ASSERT_NE(back->graph(), nullptr);
    EXPECT_TRUE(fs::exists(pathFromUtf8(baked))) << "silinen doku yeniden pişti";
    EXPECT_NEAR(back->resolve(at(0.13f, 0.44f)).roughness, want, 0.004f);
}

TEST(MaterialGraph, TemplatesBakeAndDiffer) {
    for (const MaterialStarter& t : materialGraphTemplates()) {
        auto m = MaterialLibrary::createMaterial(t.preset);
        auto& d = dynamic_cast<DisneyMaterial&>(*m);
        ensureGraphMaps(d, 128);
        for (const TextureSlot s : graphDrivenSlots(*t.preset.graph)) {
            const auto img = textureSlotImage(d, s);
            ASSERT_NE(img, nullptr) << t.preset.id << " " << textureSlotName(s);
            float lo = 1e9f, hi = -1e9f;
            for (int y = 0; y < img->height(); ++y)
                for (int x = 0; x < img->width(); ++x) lo = std::min(lo, img->getPixel(x, y).r), hi = std::max(hi, img->getPixel(x, y).r);
            EXPECT_GT(hi - lo, 0.02f) << t.preset.id << " " << textureSlotName(s) << " düz çıktı";
        }
        // Yerleşim: düğümler üst üste binmez.
        const MaterialGraph& g = *t.preset.graph;
        for (const GraphNode& a : g.nodes)
            for (const GraphNode& b : g.nodes)
                if (a.id < b.id)
                    EXPECT_TRUE(a.pos.x + kGraphNodeWidth <= b.pos.x || b.pos.x + kGraphNodeWidth <= a.pos.x || a.pos.y + graphNodeHeight(g, a) <= b.pos.y || b.pos.y + graphNodeHeight(g, b) <= a.pos.y)
                        << t.preset.id << ": " << a.type << " / " << b.type;
    }
}

TEST(MaterialGraph, UdimImagesBakePerTile) {
    for (const int n : {1001, 1002})
        writePng("karo_" + std::to_string(n) + ".png", 8, 8, [n](int, int) { return std::array<uint8_t, 4>{static_cast<uint8_t>(n == 1001 ? 51 : 204), 0, 0, 255}; });
    auto g = emptyMaterialGraph();
    const int img = g->add("image"), inv = g->add("invert");
    g->find(img)->file = pathToUtf8(dir() / "textures" / "karo_<UDIM>.png");
    g->set(img, "space", 2.0f);
    g->connect(img, "r", inv, "color");
    g->connect(inv, "color", g->output(), "roughness");
    const auto d = bakedWith(g);
    EXPECT_TRUE(isUdimPattern(d->roughnessMap())) << d->roughnessMap();
    EXPECT_NEAR(d->resolve(at(0.5f, 0.5f)).roughness, 0.8f, 0.01f);
    EXPECT_NEAR(d->resolve(at(1.5f, 0.5f)).roughness, 0.2f, 0.01f);
}
