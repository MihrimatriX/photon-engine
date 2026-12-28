// MaterialX düğüm grafikleri (io/mtlx_graph, io/mtlx_library, usd_loader'ın grafik pişirmesi):
//   * IR: sabit katlama, doku uzayı tespiti (afin UV zinciri), prosedürel pişirme, gürültülerin
//     temel özellikleri;
//   * standart kütüphane: alt grafikli düğümler (checkerboard, hsvadjust, colorcorrect, place2d,
//     switch) MaterialX'in kendi tanımıyla açılır;
//   * USD: tanınmayan doku ağları pişirilip dokuya çevrilir; .mtlx dosyası USD referansıyla okunur;
//     pişirilemeyen düğüm uyarıda adıyla görünür.
#include <gtest/gtest.h>

#include "core/image/image_io.h"
#include "io/imported_model.h"
#include "io/mtlx_graph.h"

#ifdef PHOTON_HAS_MATERIALX
#include "io/mtlx_library.h"
#endif
#ifdef PHOTON_HAS_USD
#include "io/usd_loader.h"
#include "materials/disney.h"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>

using namespace photon;
using namespace photon::mtlx;
namespace fs = std::filesystem;

namespace {

fs::path testDir() {
    static const fs::path dir = [] {
        fs::path d = fs::temp_directory_path() / "photon_mtlx_tests";
        std::error_code ec;
        fs::remove_all(d, ec);
        fs::create_directories(d);
        setEmbeddedTextureCacheDir((d / "cache").string());
        return d;
    }();
    return dir;
}

/// 4×4 dama dokusu (siyah/beyaz; 0 ve 1 sRGB'de de 0 ve 1'dir). Sol üst teksel beyaz.
std::string checkerPng() {
    const fs::path p = testDir() / "checker.png";
    if (!fs::exists(p)) {
        Image img(4, 4);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) img.setPixel(x, y, Color3f(((x + y) % 2) == 0 ? 1.0f : 0.0f));
        EXPECT_TRUE(saveImagePNG(img, p.string(), ToneMapOperator::Linear, 0.0f, false));
    }
    return p.string();
}

std::shared_ptr<const GraphImage> testLoader(const std::string& path, const std::string&, bool, void*) {
    std::optional<Image> img = loadImageLDR(path, TextureEncoding::Linear);
    if (!img) return nullptr;
    auto g = std::make_shared<GraphImage>();
    g->rgb = std::make_shared<const Image>(std::move(*img));
    g->key = path;
    return g;
}

} // namespace

// ─────────────────────────────── IR ───────────────────────────────

TEST(MaterialXGraph, ConstantGraphFoldsToValue) {
    Graph g;
    const int a = g.constant(Value{{0.2f, 0.4f, 0.6f, 0}}, 3);
    const int b = g.constant(Value::splat(0.5f), 1);
    const int m = g.add(Op::Multiply, 3, {a, b});
    const int c = g.constant(Value{{1, 0, 0, 0}}, 3);
    const int mix = g.add(Op::Mix, 3, {c, m, g.constant(Value::splat(0.25f), 1)}); // fg, bg, mix
    const BakeResult r = bake(g, mix);
    EXPECT_EQ(r.kind, BakeResult::Kind::Constant);
    EXPECT_EQ(r.components, 3);
    // mix = bg·(1 − t) + fg·t = (0.1, 0.2, 0.3)·0.75 + (1, 0, 0)·0.25
    EXPECT_NEAR(r.value[0], 0.1f * 0.75f + 0.25f, 1e-6f);
    EXPECT_NEAR(r.value[1], 0.2f * 0.75f, 1e-6f);
    EXPECT_NEAR(r.value[2], 0.3f * 0.75f, 1e-6f);
}

TEST(MaterialXGraph, AffineImageChainBakesInTextureSpace) {
    // image(texcoord · 4 + (0.25, 0)) · 0.5 → doku görüntünün çözünürlüğünde, dönüşüm malzemeye.
    Graph g;
    GraphImage gi;
    gi.rgb = testLoader(checkerPng(), "", true, nullptr)->rgb;
    const int img = g.addImage(gi);
    const int tc = g.add(Op::TexCoord, 2, {});
    const int sc = g.add(Op::Multiply, 2, {tc, g.constant(Value{{4, 4, 0, 0}}, 2)});
    const int off = g.add(Op::Add, 2, {sc, g.constant(Value{{0.25f, 0, 0, 0}}, 2)});
    const int sample = g.add(Op::Image, 3, {off}, img);
    const int out = g.add(Op::Multiply, 3, {sample, g.constant(Value::splat(0.5f), 1)});
    const BakeResult r = bake(g, out);
    ASSERT_EQ(r.kind, BakeResult::Kind::Texture);
    EXPECT_TRUE(r.textureSpace);
    EXPECT_EQ(r.image.width(), 4);
    EXPECT_EQ(r.image.height(), 4);
    EXPECT_NEAR(r.uv.m[0], 4.0f, 1e-6f);
    EXPECT_NEAR(r.uv.m[4], 4.0f, 1e-6f);
    EXPECT_NEAR(r.uv.m[2], 0.25f, 1e-6f);
    EXPECT_NEAR(r.uv.m[5], 0.0f, 1e-6f);
    // Teksel merkezleri kaynağın tekselleri: değerler 0 ya da 0.5, dama deseni korunur.
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            EXPECT_NEAR(r.image.getPixel(x, y).r, ((x + y) % 2) == 0 ? 0.5f : 0.0f, 1e-5f) << x << "," << y;
    EXPECT_NEAR(r.value[0], 0.25f, 1e-5f); // ortalama
}

TEST(MaterialXGraph, TexcoordUsedOutsideImageForcesMeshUvBake) {
    // Görüntü × rampa: rampa ağ UV'sini okur, doku uzayına geçilemez.
    Graph g;
    GraphImage gi;
    gi.rgb = testLoader(checkerPng(), "", true, nullptr)->rgb;
    const int img = g.addImage(gi);
    const int tc = g.add(Op::TexCoord, 2, {});
    const int sample = g.add(Op::Image, 3, {tc}, img);
    const int ramp = g.add(Op::RampLR, 3, {g.constant(Value::splat(0), 3), g.constant(Value::splat(1), 3), tc});
    const int out = g.add(Op::Multiply, 3, {sample, ramp});
    BakeOptions opt;
    opt.maxResolution = 256;
    const BakeResult r = bake(g, out, opt);
    ASSERT_EQ(r.kind, BakeResult::Kind::Texture);
    EXPECT_FALSE(r.textureSpace);
    EXPECT_EQ(r.image.width(), 256);
    // Beyaz teksellerin merkezleri: (3, 1) sağda (rampa ~0.88), (0, 0) solda (rampa ~0.13).
    EXPECT_NEAR(r.image.getPixel(224, 96).r, 224.5f / 256.0f, 0.03f);
    EXPECT_NEAR(r.image.getPixel(32, 32).r, 32.5f / 256.0f, 0.03f);
}

TEST(MaterialXGraph, ProceduralRampUsesMaterialXUvOrientation) {
    // ramptb: t = 1 (üst) valuet. Pişmiş görüntünün ilk satırı üsttür.
    Graph g;
    const int tc = g.add(Op::TexCoord, 2, {});
    const int ramp = g.add(Op::RampTB, 1, {g.constant(Value::splat(1), 1), g.constant(Value::splat(0), 1), tc});
    BakeOptions opt;
    opt.proceduralResolution = 64;
    const BakeResult r = bake(g, ramp, opt);
    ASSERT_EQ(r.kind, BakeResult::Kind::Texture);
    EXPECT_EQ(r.image.width(), 64);
    EXPECT_GT(r.image.getPixel(10, 0).r, 0.98f);
    EXPECT_LT(r.image.getPixel(10, 63).r, 0.02f);
    EXPECT_NEAR(r.value[0], 0.5f, 1e-3f);
}

TEST(MaterialXGraph, NoiseBasics) {
    // Perlin gürültüsü kafes noktalarında sıfır, aralığı sınırlı, deterministik.
    for (int i = -3; i <= 3; ++i) EXPECT_NEAR(perlinNoise2d(static_cast<float>(i), static_cast<float>(2 * i)), 0.0f, 1e-6f);
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 4000; ++i) {
        const float x = 0.137f * static_cast<float>(i), y = 0.071f * static_cast<float>(i % 97);
        const float n = perlinNoise2d(x, y);
        lo = std::min(lo, n);
        hi = std::max(hi, n);
        EXPECT_EQ(n, perlinNoise2d(x, y));
    }
    EXPECT_GE(lo, -1.0f);
    EXPECT_LE(hi, 1.0f);
    EXPECT_LT(lo, -0.3f);
    EXPECT_GT(hi, 0.3f);
    // Hücre gürültüsü hücre içinde sabit, [0, 1).
    EXPECT_EQ(cellNoise2d(2.1f, 5.2f), cellNoise2d(2.9f, 5.8f));
    EXPECT_NE(cellNoise2d(2.1f, 5.2f), cellNoise2d(3.1f, 5.2f));
    for (int i = 0; i < 100; ++i) {
        const float c = cellNoise2d(static_cast<float>(i) * 1.3f, 0.5f);
        EXPECT_GE(c, 0.0f);
        EXPECT_LT(c, 1.0f);
    }
    // Worley (F1 uzaklığı): hücre merkezinin yakınında küçük, jitter 0'da kafes merkezlerinde sıfır.
    EXPECT_NEAR(worleyNoise2d(3.5f, 1.5f, 0.0f, 0, 1)[0], 0.0f, 1e-5f);
    EXPECT_GT(worleyNoise2d(3.0f, 1.0f, 0.0f, 0, 1)[0], 0.5f);
}

// ─────────────────────────────── standart kütüphane ───────────────────────────────

#ifdef PHOTON_HAS_MATERIALX

namespace {

std::shared_ptr<const Library> stdlib() {
    std::string err;
    auto lib = Library::load({PHOTON_MTLX_SOURCE_LIBRARIES}, &err);
    EXPECT_NE(lib, nullptr) << err;
    return lib;
}

/// Düğüm örneği: yazılmış sabitler, bağlı IR düğümleri, dizgiler; gerisi nodedef varsayılanı.
class TestResolver final : public InputResolver {
public:
    TestResolver(const Library& lib, BuildContext& ctx, std::string nodedef)
        : m_lib(lib), m_ctx(ctx), m_nodedef(std::move(nodedef)) {}
    std::map<std::string, Value> values;
    std::map<std::string, int> nodes;
    std::map<std::string, std::string> strings;
    std::map<std::string, std::string> files;

    int input(const std::string& name, int components) override {
        if (auto it = nodes.find(name); it != nodes.end()) return it->second;
        Library::InputInfo info;
        const bool known = m_lib.input(m_nodedef, name, info);
        const int n = known && componentsOf(info.type) > 0 ? componentsOf(info.type) : components;
        if (auto it = values.find(name); it != values.end()) return m_ctx.graph->constant(it->second, std::max(n, 1));
        return known ? m_lib.defaultInput(m_ctx, m_nodedef, name, n) : -1;
    }
    std::string string(const std::string& name) override {
        if (auto it = strings.find(name); it != strings.end()) return it->second;
        Library::InputInfo info;
        return m_lib.input(m_nodedef, name, info) ? info.value : std::string();
    }
    bool file(const std::string& name, std::string& path, std::string& colorspace) override {
        auto it = files.find(name);
        if (it == files.end()) return false;
        path = it->second;
        colorspace.clear();
        return true;
    }

private:
    const Library& m_lib;
    BuildContext& m_ctx;
    std::string m_nodedef;
};

struct Built {
    Graph g;
    BuildContext ctx;
    Built() {
        ctx.graph = &g;
        ctx.loadImage = &testLoader;
    }
};

std::string joined(const std::vector<std::string>& v) {
    std::string s;
    for (const std::string& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}

} // namespace

TEST(MaterialXLibrary, LoadsStandardLibrary) {
    auto lib = stdlib();
    ASSERT_NE(lib, nullptr);
    EXPECT_GT(lib->nodeDefCount(), 500u);
    EXPECT_EQ(lib->category("ND_checkerboard_color3"), "checkerboard");
    EXPECT_EQ(lib->outputType("ND_UsdUVTexture_23", "rgb"), "color3");
    EXPECT_EQ(lib->outputType("ND_UsdUVTexture_23", "a"), "float");
    Library::InputInfo info;
    ASSERT_TRUE(lib->input("ND_image_color3", "texcoord", info));
    EXPECT_EQ(info.type, "vector2");
    EXPECT_EQ(info.defaultGeomProp, "UV0");
}

TEST(MaterialXLibrary, CheckerboardExpandsFromNodeGraph) {
    auto lib = stdlib();
    ASSERT_NE(lib, nullptr);
    Built b;
    TestResolver r(*lib, b.ctx, "ND_checkerboard_color3");
    r.values["color1"] = Value{{1, 0, 0, 0}};
    r.values["color2"] = Value{{0, 0, 1, 0}};
    r.values["uvtiling"] = Value{{2, 2, 0, 0}};
    const int out = lib->buildNode(b.ctx, "ND_checkerboard_color3", "", r);
    ASSERT_GE(out, 0) << joined(b.ctx.unsupported);
    EXPECT_TRUE(b.ctx.unsupported.empty()) << joined(b.ctx.unsupported);
    const Value a = b.g.eval(out, Vec2f(0.1f, 0.1f)), d = b.g.eval(out, Vec2f(0.6f, 0.6f));
    const Value c = b.g.eval(out, Vec2f(0.6f, 0.1f));
    EXPECT_NEAR(a[0], d[0], 1e-6f);
    EXPECT_NEAR(a[2], d[2], 1e-6f);
    EXPECT_NEAR(a[0] + c[0], 1.0f, 1e-6f); // biri kırmızı, öteki mavi
    EXPECT_NEAR(a[2] + c[2], 1.0f, 1e-6f);
    EXPECT_NEAR(a[1], 0.0f, 1e-6f);
}

TEST(MaterialXLibrary, HsvAdjustAndColorCorrectMatchDefinitions) {
    auto lib = stdlib();
    ASSERT_NE(lib, nullptr);
    {
        // Ton yarım tur: kırmızı → camgöbeği.
        Built b;
        TestResolver r(*lib, b.ctx, "ND_hsvadjust_color3");
        r.values["in"] = Value{{1, 0, 0, 0}};
        r.values["amount"] = Value{{0.5f, 1, 1, 0}};
        const int out = lib->buildNode(b.ctx, "ND_hsvadjust_color3", "", r);
        ASSERT_GE(out, 0) << joined(b.ctx.unsupported);
        const BakeResult res = bake(b.g, out);
        EXPECT_EQ(res.kind, BakeResult::Kind::Constant);
        EXPECT_NEAR(res.value[0], 0.0f, 1e-5f);
        EXPECT_NEAR(res.value[1], 1.0f, 1e-5f);
        EXPECT_NEAR(res.value[2], 1.0f, 1e-5f);
    }
    {
        // Kazanç ve pozlama: çıktı = giriş · kazanç · 2^pozlama (ton, doygunluk, gama, kontrast varsayılan).
        Built b;
        TestResolver r(*lib, b.ctx, "ND_colorcorrect_color3");
        r.values["in"] = Value{{0.5f, 0.4f, 0.8f, 0}};
        r.values["gain"] = Value::splat(0.25f);
        r.values["exposure"] = Value::splat(1.0f);
        const int out = lib->buildNode(b.ctx, "ND_colorcorrect_color3", "", r);
        ASSERT_GE(out, 0) << joined(b.ctx.unsupported);
        const BakeResult res = bake(b.g, out);
        EXPECT_EQ(res.kind, BakeResult::Kind::Constant);
        EXPECT_NEAR(res.value[0], 0.25f, 1e-4f);
        EXPECT_NEAR(res.value[1], 0.20f, 1e-4f);
        EXPECT_NEAR(res.value[2], 0.40f, 1e-4f);
    }
}

TEST(MaterialXLibrary, Place2dIsRecognisedAsUvTransform) {
    // image(place2d(scale 0.5, offset (0.1, 0))): place2d'nin switch'i sabit "operationorder" ile
    // tek dala katlanır, zincir afin olarak tanınır → doku uzayında pişirme, UV = uv / 0.5 − offset.
    auto lib = stdlib();
    ASSERT_NE(lib, nullptr);
    Built b;
    TestResolver place(*lib, b.ctx, "ND_place2d_vector2");
    place.nodes["texcoord"] = b.g.add(Op::TexCoord, 2, {}); // place2d'nin texcoord varsayılanı (0, 0)
    place.values["scale"] = Value{{0.5f, 0.5f, 0, 0}};
    place.values["offset"] = Value{{0.1f, 0, 0, 0}};
    const int uv = lib->buildNode(b.ctx, "ND_place2d_vector2", "", place);
    ASSERT_GE(uv, 0) << joined(b.ctx.unsupported);
    TestResolver img(*lib, b.ctx, "ND_image_color3");
    img.nodes["texcoord"] = uv;
    img.files["file"] = checkerPng();
    const int out = lib->buildNode(b.ctx, "ND_image_color3", "", img);
    ASSERT_GE(out, 0) << joined(b.ctx.unsupported);
    EXPECT_TRUE(b.ctx.unsupported.empty()) << joined(b.ctx.unsupported);
    const BakeResult res = bake(b.g, out);
    ASSERT_EQ(res.kind, BakeResult::Kind::Texture);
    EXPECT_TRUE(res.textureSpace);
    EXPECT_NEAR(res.uv.m[0], 2.0f, 1e-5f);
    EXPECT_NEAR(res.uv.m[4], 2.0f, 1e-5f);
    EXPECT_NEAR(res.uv.m[2], -0.1f, 1e-5f);
    EXPECT_NEAR(res.uv.m[5], 0.0f, 1e-5f);
}

TEST(MaterialXLibrary, GeometricNodesAreReportedNotBaked) {
    auto lib = stdlib();
    ASSERT_NE(lib, nullptr);
    Built b;
    TestResolver r(*lib, b.ctx, "ND_noise3d_color3");
    EXPECT_LT(lib->buildNode(b.ctx, "ND_noise3d_color3", "", r), 0);
    ASSERT_FALSE(b.ctx.unsupported.empty());
}

// ─────────────────────────────── USD ───────────────────────────────

#ifdef PHOTON_HAS_USD

namespace {

const char* kPlane = R"(
    int[] faceVertexCounts = [4]
    int[] faceVertexIndices = [0, 1, 2, 3]
    point3f[] points = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)]
    texCoord2f[] primvars:st = [(0, 0), (1, 0), (1, 1), (0, 1)] (
        interpolation = "vertex"
    )
    uniform token subdivisionScheme = "none"
)";

const std::string kHeader = "#usda 1.0\n(\n    metersPerUnit = 1\n    upAxis = \"Y\"\n)\n";

std::string writeFile(const std::string& name, const std::string& text) {
    const fs::path p = testDir() / name;
    std::ofstream f(p, std::ios::binary);
    f << text;
    return p.string();
}

std::string planeWith(const std::string& material) {
    return "def Mesh \"Plane\" (\n    prepend apiSchemas = [\"MaterialBindingAPI\"]\n)\n{" + std::string(kPlane) +
           "    rel material:binding = <" + material + ">\n}\n";
}

ImportedModel loadUsd(const std::string& path) {
    std::string err;
    ImportedModel m = UsdLoader::load(path, &err);
    EXPECT_FALSE(m.empty()) << err;
    return m;
}

bool isFloatImageFileForTest(const std::string& p) { return fs::path(p).extension() == ".exr"; }

const DisneyMaterial* firstDisney(const ImportedModel& m) {
    return m.meshes.empty() ? nullptr : dynamic_cast<const DisneyMaterial*>(m.meshes[0].material.get());
}

std::string warnings(const ImportedModel& m) {
    std::string s;
    for (const std::string& w : m.warnings) s += w + "\n";
    return s;
}

} // namespace

TEST(MaterialXUsd, UnrecognisedTextureNetworkIsBaked) {
    // base_color = tiledimage(checker, 4×4) · 0.5; specular_roughness = ramplr(0.2 → 0.8);
    // base = constant(0.5) + 0.25 (sabite katlanır).
    checkerPng();
    const std::string path = writeFile("baked.usda", kHeader + R"(
def Material "Mat"
{
    token outputs:mtlx:surface.connect = </Mat/SR.outputs:out>
    def Shader "SR"
    {
        uniform token info:id = "ND_standard_surface_surfaceshader"
        color3f inputs:base_color.connect = </Mat/Mul.outputs:out>
        float inputs:specular_roughness.connect = </Mat/Ramp.outputs:out>
        float inputs:base.connect = </Mat/Base.outputs:out>
        token outputs:out
    }
    def Shader "Tile"
    {
        uniform token info:id = "ND_tiledimage_color3"
        asset inputs:file = @checker.png@
        float2 inputs:uvtiling = (4, 4)
        color3f outputs:out
    }
    def Shader "Mul"
    {
        uniform token info:id = "ND_multiply_color3FA"
        color3f inputs:in1.connect = </Mat/Tile.outputs:out>
        float inputs:in2 = 0.5
        color3f outputs:out
    }
    def Shader "Ramp"
    {
        uniform token info:id = "ND_ramplr_float"
        float inputs:valuel = 0.2
        float inputs:valuer = 0.8
        float outputs:out
    }
    def Shader "C"
    {
        uniform token info:id = "ND_constant_float"
        float inputs:value = 0.5
        float outputs:out
    }
    def Shader "Base"
    {
        uniform token info:id = "ND_add_float"
        float inputs:in1.connect = </Mat/C.outputs:out>
        float inputs:in2 = 0.25
        float outputs:out
    }
}
)" + planeWith("/Mat"));
    const ImportedModel m = loadUsd(path);
    const DisneyMaterial* d = firstDisney(m);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(warnings(m).find("pişirilemedi"), std::string::npos) << warnings(m);

    // Taban rengi: doku uzayında pişmiş EXR (4×4, 0.5 × 0.75 = taban ağırlığı ile çarpılmış).
    ASSERT_FALSE(d->albedoMap().empty());
    std::optional<Image> albedo = loadImageEXR(d->albedoMap());
    ASSERT_TRUE(albedo.has_value()) << d->albedoMap();
    EXPECT_EQ(albedo->width(), 4);
    EXPECT_NEAR(albedo->getPixel(0, 0).r, 0.5f * 0.75f, 1e-3f);
    EXPECT_NEAR(albedo->getPixel(1, 0).r, 0.0f, 1e-3f);
    // Döşeme malzemenin UV'sine geçti: köşe (1, 1) → st = (4, 4), motor v = 1 − t.
    const auto& p = m.meshes[0].mesh->positions();
    const auto& uv = m.meshes[0].mesh->uvs();
    ASSERT_EQ(uv.size(), p.size());
    for (size_t i = 0; i < p.size(); ++i)
        if ((p[i] - Vec3f(1, 1, 0)).length() < 1e-6f) {
            EXPECT_NEAR(uv[i].x, 4.0f, 1e-5f);
            EXPECT_NEAR(uv[i].y, 1.0f - 4.0f, 1e-5f);
        }

    // Pürüzlülük: ağ UV'sinde pişmiş rampa (soldan sağa 0.2 → 0.8).
    ASSERT_FALSE(d->roughnessMap().empty());
    std::optional<Image> rough = loadImageLDR(d->roughnessMap(), TextureEncoding::Linear);
    ASSERT_TRUE(rough.has_value());
    EXPECT_NEAR(rough->getPixel(0, 0).g, 0.2f, 0.01f);
    EXPECT_NEAR(rough->getPixel(rough->width() - 1, 0).g, 0.8f, 0.01f);
}

TEST(MaterialXUsd, MtlxFileReferencedFromUsd) {
    // .mtlx: düğüm grafiği (tiledimage → colorcorrect kazancı) + standard_surface + surfacematerial.
    checkerPng();
    writeFile("look.mtlx", R"(<?xml version="1.0"?>
<materialx version="1.39">
  <nodegraph name="NG_look">
    <tiledimage name="img" type="color3">
      <input name="file" type="filename" value="checker.png" />
      <input name="uvtiling" type="vector2" value="2, 2" />
    </tiledimage>
    <colorcorrect name="cc" type="color3">
      <input name="in" type="color3" nodename="img" />
      <input name="gain" type="float" value="0.5" />
      <input name="saturation" type="float" value="0" />
    </colorcorrect>
    <output name="base_out" type="color3" nodename="cc" />
  </nodegraph>
  <standard_surface name="SR_look" type="surfaceshader">
    <input name="base" type="float" value="1" />
    <input name="base_color" type="color3" nodegraph="NG_look" output="base_out" />
    <input name="specular_roughness" type="float" value="0.25" />
    <input name="metalness" type="float" value="1" />
  </standard_surface>
  <surfacematerial name="Look" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR_look" />
  </surfacematerial>
</materialx>
)");
    const std::string path = writeFile("uses_mtlx.usda", kHeader + std::string("def Scope \"Looks\" (\n    references = @look.mtlx@</MaterialX>\n)\n{\n}\n") +
                                                             planeWith("/Looks/Materials/Look"));
    const ImportedModel m = loadUsd(path);
    const DisneyMaterial* d = firstDisney(m);
    ASSERT_NE(d, nullptr) << warnings(m);
    EXPECT_EQ(warnings(m).find("pişirilemedi"), std::string::npos) << warnings(m);
    EXPECT_NEAR(d->roughness(), 0.25f, 1e-5f);
    EXPECT_NEAR(d->metallic(), 1.0f, 1e-5f);
    ASSERT_FALSE(d->albedoMap().empty()) << warnings(m);
    std::optional<Image> albedo = loadImageEXR(d->albedoMap());
    ASSERT_TRUE(albedo.has_value()) << d->albedoMap();
    EXPECT_EQ(albedo->width(), 4);
    const Color3f white = albedo->getPixel(0, 0); // beyaz · 0.5 (doygunluk 0 griyi değiştirmez)
    EXPECT_NEAR(white.r, 0.5f, 1e-3f);
    EXPECT_NEAR(white.g, 0.5f, 1e-3f);
    EXPECT_NEAR(white.b, 0.5f, 1e-3f);
    EXPECT_NEAR(albedo->getPixel(1, 0).r, 0.0f, 1e-3f);
}

TEST(MaterialXUsd, StandaloneMtlxMaterialsCarryTheirTiling) {
    // Nesneye sonradan uygulanacak malzemeler: eşit döşeme malzemenin doku ölçeğine geçer; ötelemeli
    // döşeme (mesh'in UV'si değiştirilemez) ağ UV'sinde dokuya pişirilir.
    checkerPng();
    const std::string path = writeFile("standalone.mtlx", R"(<?xml version="1.0"?>
<materialx version="1.39">
  <tiledimage name="tiled_img" type="color3">
    <input name="file" type="filename" value="checker.png" />
    <input name="uvtiling" type="vector2" value="3, 3" />
  </tiledimage>
  <multiply name="tiled_dim" type="color3">
    <input name="in1" type="color3" nodename="tiled_img" />
    <input name="in2" type="float" value="0.5" />
  </multiply>
  <standard_surface name="SR_tiled" type="surfaceshader">
    <input name="base" type="float" value="1" />
    <input name="base_color" type="color3" nodename="tiled_dim" />
  </standard_surface>
  <surfacematerial name="Tiled" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR_tiled" />
  </surfacematerial>
  <tiledimage name="shift_img" type="color3">
    <input name="file" type="filename" value="checker.png" />
    <input name="uvtiling" type="vector2" value="2, 2" />
    <input name="uvoffset" type="vector2" value="0.125, 0" />
  </tiledimage>
  <standard_surface name="SR_shift" type="surfaceshader">
    <input name="base" type="float" value="1" />
    <input name="base_color" type="color3" nodename="shift_img" />
  </standard_surface>
  <surfacematerial name="Shifted" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR_shift" />
  </surfacematerial>
</materialx>
)");
    std::string err;
    std::vector<std::string> warn;
    const auto mats = UsdLoader::loadMaterials(path, &err, &warn);
    ASSERT_EQ(mats.size(), 2u) << err;
    const DisneyMaterial* tiled = nullptr;
    const DisneyMaterial* shifted = nullptr;
    for (const auto& m : mats) {
        if (m.name == "Tiled") tiled = dynamic_cast<const DisneyMaterial*>(m.material.get());
        if (m.name == "Shifted") shifted = dynamic_cast<const DisneyMaterial*>(m.material.get());
    }
    ASSERT_NE(tiled, nullptr);
    ASSERT_NE(shifted, nullptr);
    EXPECT_NEAR(tiled->textureScale(), 3.0f, 1e-5f);
    std::optional<Image> a = loadImageEXR(tiled->albedoMap());
    ASSERT_TRUE(a.has_value()) << tiled->albedoMap();
    EXPECT_EQ(a->width(), 4); // doku uzayında: kaynak çözünürlüğü
    EXPECT_NEAR(a->getPixel(0, 0).r, 0.5f, 1e-3f);

    EXPECT_NEAR(shifted->textureScale(), 1.0f, 1e-6f);
    ASSERT_FALSE(shifted->albedoMap().empty());
    std::optional<Image> b = isFloatImageFileForTest(shifted->albedoMap()) ? loadImageEXR(shifted->albedoMap())
                                                                          : loadImageLDR(shifted->albedoMap(), TextureEncoding::Linear);
    ASSERT_TRUE(b.has_value()) << shifted->albedoMap();
    ASSERT_GE(b->width(), 256);
    // Kaynak st = (2s − 0.125, 2t). Üst satırın teksel merkezleri: t = 0.9375 (kaynak v = 0.125);
    // s = 0.25 → kaynak s = 0.375 → teksel 1 (siyah); s = 0.375 → 0.625 → teksel 2 (beyaz).
    const int W = b->width();
    auto px = [&](float s, float t) {
        return b->getPixel(std::clamp(static_cast<int>(s * static_cast<float>(W)), 0, W - 1),
                           std::clamp(static_cast<int>((1.0f - t) * static_cast<float>(W)), 0, W - 1)).r;
    };
    EXPECT_NEAR(px(0.25f, 0.9375f), 0.0f, 0.05f);
    EXPECT_NEAR(px(0.375f, 0.9375f), 1.0f, 0.05f);
}

TEST(MaterialXUsd, LookAssignmentsDoNotDuplicateMaterials) {
    // usdMtlx her "look" ataması için malzemeye başvuran bir kopya çıkarır; kütüphaneye bir kez girer.
    const std::string path = writeFile("look_assign.mtlx", R"(<?xml version="1.0"?>
<materialx version="1.39">
  <standard_surface name="SR_red" type="surfaceshader">
    <input name="base_color" type="color3" value="0.8, 0.1, 0.1" />
  </standard_surface>
  <surfacematerial name="M_Red" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR_red" />
  </surfacematerial>
  <look name="L_Main">
    <materialassign name="Body" geom="Body" material="M_Red" />
    <materialassign name="Lid" geom="Lid" material="M_Red" />
  </look>
</materialx>
)");
    std::string err;
    const auto mats = UsdLoader::loadMaterials(path, &err, nullptr);
    ASSERT_EQ(mats.size(), 1u) << err;
    EXPECT_EQ(mats[0].name, "M_Red");
}

TEST(MaterialXUsd, RepeatedImportReusesBakedTexture) {
    // Pişmiş doku grafiğin yapısal özetiyle önbelleğe girer: aynı dosya yeniden açılınca pişirilmez,
    // kaynak görüntü değişince yeniden pişirilir.
    const fs::path src = testDir() / "reuse.png";
    auto writeSource = [&](float v) {
        Image img(4, 4);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) img.setPixel(x, y, Color3f(x < 2 ? v : 0.0f));
        ASSERT_TRUE(saveImagePNG(img, src.string(), ToneMapOperator::Linear, 0.0f, false));
    };
    writeSource(1.0f);
    const std::string path = writeFile("reuse.mtlx", R"(<?xml version="1.0"?>
<materialx version="1.39">
  <tiledimage name="img" type="color3">
    <input name="file" type="filename" value="reuse.png" />
    <input name="uvtiling" type="vector2" value="2, 2" />
    <input name="uvoffset" type="vector2" value="0.25, 0" />
  </tiledimage>
  <standard_surface name="SR" type="surfaceshader">
    <input name="base_color" type="color3" nodename="img" />
  </standard_surface>
  <surfacematerial name="M" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR" />
  </surfacematerial>
</materialx>
)");
    auto albedoOf = [&] {
        const auto mats = UsdLoader::loadMaterials(path, nullptr, nullptr);
        EXPECT_EQ(mats.size(), 1u);
        const auto* d = mats.empty() ? nullptr : dynamic_cast<const DisneyMaterial*>(mats[0].material.get());
        return d ? d->albedoMap() : std::string();
    };
    const std::string first = albedoOf();
    ASSERT_FALSE(first.empty());
    const auto bakedAt = fs::last_write_time(first);
    const std::string second = albedoOf();
    EXPECT_EQ(second, first);
    EXPECT_EQ(fs::last_write_time(second), bakedAt); // önbellekten: yeniden yazılmadı

    writeSource(0.5f);
    fs::last_write_time(src, fs::last_write_time(src) + std::chrono::seconds(2));
    const std::string third = albedoOf();
    ASSERT_FALSE(third.empty());
    EXPECT_NE(third, first);
}

#ifdef PHOTON_HAS_OCIO
TEST(MaterialXUsd, TextureColorSpacesAreConvertedWithOcio) {
    // ACEScg (AP1) dokusu doğrusal Rec.709'a çevrilir: (0.5, 0.4, 0.3) → (0.579, 0.388, 0.282).
    Image ap1(2, 2);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) ap1.setPixel(x, y, Color3f(0.5f, 0.4f, 0.3f));
    ASSERT_TRUE(saveImageEXR(ap1, (testDir() / "ap1.exr").string()));
    auto expectRec709 = [](const DisneyMaterial* d, const char* what) {
        ASSERT_NE(d, nullptr) << what;
        ASSERT_FALSE(d->albedoMap().empty()) << what;
        std::optional<Image> a = loadImageEXR(d->albedoMap());
        ASSERT_TRUE(a.has_value()) << what << ": " << d->albedoMap();
        const Color3f c = a->getPixel(0, 0);
        EXPECT_NEAR(c.r, 0.5788f, 2e-3f) << what;
        EXPECT_NEAR(c.g, 0.3880f, 2e-3f) << what;
        EXPECT_NEAR(c.b, 0.2823f, 2e-3f) << what;
    };

    // 1) UsdUVTexture, dosya özniteliğinde colorSpace üst verisi.
    const std::string usd = writeFile("ap1_usd.usda", kHeader + R"(
def Material "Mat"
{
    token outputs:surface.connect = </Mat/PS.outputs:surface>
    def Shader "PS"
    {
        uniform token info:id = "UsdPreviewSurface"
        color3f inputs:diffuseColor.connect = </Mat/Tex.outputs:rgb>
        token outputs:surface
    }
    def Shader "Tex"
    {
        uniform token info:id = "UsdUVTexture"
        asset inputs:file = @ap1.exr@ (
            colorSpace = "acescg"
        )
        float3 outputs:rgb
    }
}
)" + planeWith("/Mat"));
    const ImportedModel m = loadUsd(usd);
    expectRec709(firstDisney(m), "UsdUVTexture");

    // 2) MaterialX: görüntünün dosya girişinde colorspace, ve 3) belge düzeyinde colorspace.
    for (const bool documentLevel : {false, true}) {
        const std::string doc = std::string(R"(<?xml version="1.0"?>
<materialx version="1.39")") + (documentLevel ? R"( colorspace="acescg")" : "") + R"(>
  <image name="img" type="color3">
    <input name="file" type="filename" value="ap1.exr")" + (documentLevel ? "" : R"( colorspace="acescg")") + R"( />
  </image>
  <standard_surface name="SR" type="surfaceshader">
    <input name="base" type="float" value="1" />
    <input name="base_color" type="color3" nodename="img" />
  </standard_surface>
  <surfacematerial name="M" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR" />
  </surfacematerial>
</materialx>
)";
        const std::string path = writeFile(documentLevel ? "ap1_doc.mtlx" : "ap1_input.mtlx", doc);
        std::string err;
        const auto mats = UsdLoader::loadMaterials(path, &err, nullptr);
        ASSERT_EQ(mats.size(), 1u) << err;
        expectRec709(dynamic_cast<const DisneyMaterial*>(mats[0].material.get()),
                     documentLevel ? "MaterialX belge colorspace" : "MaterialX giriş colorspace");
    }

    // 4) Belge renk uzayı sabit renklere de uygulanır.
    const std::string constant = writeFile("ap1_const.mtlx", R"(<?xml version="1.0"?>
<materialx version="1.39" colorspace="acescg">
  <standard_surface name="SR" type="surfaceshader">
    <input name="base" type="float" value="1" />
    <input name="base_color" type="color3" value="0.5, 0.4, 0.3" />
  </standard_surface>
  <surfacematerial name="M" type="material">
    <input name="surfaceshader" type="surfaceshader" nodename="SR" />
  </surfacematerial>
</materialx>
)");
    const auto cm = UsdLoader::loadMaterials(constant, nullptr, nullptr);
    ASSERT_EQ(cm.size(), 1u);
    const auto* d = dynamic_cast<const DisneyMaterial*>(cm[0].material.get());
    ASSERT_NE(d, nullptr);
    EXPECT_NEAR(d->baseColor().r, 0.5788f, 2e-3f);
    EXPECT_NEAR(d->baseColor().g, 0.3880f, 2e-3f);
    EXPECT_NEAR(d->baseColor().b, 0.2823f, 2e-3f);
}
#endif

TEST(MaterialXUsd, UnbakeableNodeIsNamedInWarning) {
    const std::string path = writeFile("noise3d.usda", kHeader + R"(
def Material "Mat"
{
    token outputs:mtlx:surface.connect = </Mat/SR.outputs:out>
    def Shader "SR"
    {
        uniform token info:id = "ND_standard_surface_surfaceshader"
        color3f inputs:base_color.connect = </Mat/N.outputs:out>
        token outputs:out
    }
    def Shader "N"
    {
        uniform token info:id = "ND_noise3d_color3"
        color3f outputs:out
    }
}
)" + planeWith("/Mat"));
    const ImportedModel m = loadUsd(path);
    const std::string w = warnings(m);
    EXPECT_NE(w.find("pişirilemedi"), std::string::npos) << w;
    EXPECT_NE(w.find("noise3d"), std::string::npos) << w;
    const DisneyMaterial* d = firstDisney(m);
    ASSERT_NE(d, nullptr);
    EXPECT_TRUE(d->albedoMap().empty());
}

#endif // PHOTON_HAS_USD
#endif // PHOTON_HAS_MATERIALX
