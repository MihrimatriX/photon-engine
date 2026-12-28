// .mtlx okuyucusu (io/mtlx_loader): kendi yazdığımız dosyalar aynı ayarlarla geri gelir, dış dosyaların
// alışılmış ağları özgün dokuya bağlanır, anlatılamayanlar dokuya pişer, eksikler uyarı olur.
#include <gtest/gtest.h>

#ifdef PHOTON_HAS_MATERIALX

#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "io/imported_model.h"
#include "io/mtlx_exporter.h"
#include "io/mtlx_loader.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "scene/model_import.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>

using namespace photon;
namespace fs = std::filesystem;

namespace {

/// Bu sürecin klasörü (testler paralel süreçlerde koşar), sonunda silinir. Adı Türkçe karakterli: MaterialX'in
/// kendi dosya okuyucusu burada açamazdı.
struct TestDir {
    fs::path path = fs::temp_directory_path() / pathFromUtf8("photon_mtlx_yükleyici_ğş_" + std::to_string(std::random_device{}()));
    TestDir() {
        fs::create_directories(path / "textures");
        setEmbeddedTextureCacheDir(pathToUtf8(path / "cache"));
    }
    ~TestDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};
const fs::path& testDir() {
    static const TestDir dir;
    return dir.path;
}

std::string picture(const std::string& name, int size, const std::function<Color3f(int, int)>& f, bool alpha = false) {
    const fs::path p = testDir() / pathFromUtf8(name);
    std::vector<uint8_t> px(static_cast<size_t>(size * size) * 4, 255);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const Color3f c = f(x, y);
            uint8_t* o = &px[static_cast<size_t>(y * size + x) * 4];
            o[0] = static_cast<uint8_t>(std::lround(c.r * 255.0f));
            o[1] = static_cast<uint8_t>(std::lround(c.g * 255.0f));
            o[2] = static_cast<uint8_t>(std::lround(c.b * 255.0f));
            if (alpha) o[3] = static_cast<uint8_t>(x < size / 2 ? 0 : 255);
        }
    EXPECT_TRUE(saveRGBA8PNG(px.data(), size, size, pathToUtf8(p), false));
    return pathToUtf8(p);
}

std::string colorPng() { return picture("renk.png", 8, [](int x, int y) { return Color3f(x / 7.0f, y / 7.0f, 0.5f); }); }
std::string ormPng() { return picture("orm.png", 8, [](int x, int y) { return Color3f(0.5f + x / 14.0f, y / 7.0f, x / 7.0f); }); }
std::string normalPng() { return picture("normal.png", 8, [](int x, int) { return Color3f(x < 4 ? 0.7f : 0.3f, 0.6f, 0.9f); }); }

std::string write(const std::string& name, const std::string& body) {
    const fs::path p = testDir() / pathFromUtf8(name);
    std::ofstream f(p, std::ios::binary);
    f << "<?xml version=\"1.0\"?>\n<materialx version=\"1.39\" colorspace=\"lin_rec709\">\n" << body << "</materialx>\n";
    return pathToUtf8(p);
}

/// Tek yüzeyli belge: @p nodes grafik, @p inputs yüzeyin girişleri.
std::string material(const std::string& nodes, const std::string& inputs, const std::string& model = "standard_surface") {
    return nodes + "<" + model + " name=\"SR\" type=\"surfaceshader\">\n" + inputs + "</" + model + ">\n" +
           "<surfacematerial name=\"M\" type=\"material\"><input name=\"surfaceshader\" type=\"surfaceshader\" nodename=\"SR\"/></surfacematerial>\n";
}

struct Loaded {
    std::shared_ptr<Material> material;
    std::vector<std::string> warnings;
    std::string error;
    const DisneyMaterial& d() const { return dynamic_cast<const DisneyMaterial&>(*material); }
    std::string all() const {
        std::string s = error;
        for (const std::string& w : warnings) s += "\n" + w;
        return s;
    }
};

Loaded load(const std::string& path) {
    Loaded r;
    const auto mats = loadMtlxMaterials(path, &r.error, &r.warnings);
    if (!mats.empty()) r.material = mats.front().material;
    return r;
}

Loaded roundTrip(const Material& m, MtlxSurfaceModel model, const std::string& name) {
    const std::string path = pathToUtf8(testDir() / pathFromUtf8(name + ".mtlx"));
    std::string err;
    EXPECT_TRUE(exportMaterialToMtlx(path, m, name, model, &err)) << err;
    return load(path);
}

/// Dokunun bir noktadaki doğrusal değeri (en yakın teksel).
Color3f texel(const Image& img, float u, float v) {
    const int x = std::min(static_cast<int>((u - std::floor(u)) * static_cast<float>(img.width())), img.width() - 1);
    const int y = std::min(static_cast<int>((v - std::floor(v)) * static_cast<float>(img.height())), img.height() - 1);
    return img.getPixel(x, y);
}

std::string fileName(const std::string& p) { return pathToUtf8(pathFromUtf8(p).filename()); }

} // namespace

TEST(MtlxLoader, OurOwnFilesComeBackEditable) {
    PbrMaps maps;
    maps.tint = Color3f(0.9f, 0.8f, 0.5f);
    maps.roughnessMin = 0.2f, maps.roughnessMax = 0.7f;
    maps.metalnessMin = 0.0f, maps.metalnessMax = 0.6f;
    maps.normalStrength = 0.75f;
    maps.normalDirectX = true;
    maps.ao = {ormPng(), MapChannel::Auto, false};
    maps.aoStrength = 0.6f;
    maps.coat = {ormPng(), MapChannel::G, true};
    maps.transmission = {ormPng(), MapChannel::B, false};
    DisneyMaterial m(Color3f(0.8f), 0.0f, 0.5f, 0.4f);
    m.setPbrMaps(maps);
    m.setAlbedoMap(colorPng());
    m.setRoughnessMap(ormPng());
    m.setMetalnessMap(ormPng());
    m.setNormalMap(normalPng());
    m.setClearCoat(0.8f);
    m.setClearCoatRoughness(0.15f);
    m.setSpecularTransmission(0.5f);
    m.setSheen(0.3f);
    m.setSheenColor(Color3f(0.9f, 0.3f, 0.2f));
    m.setIor(1.45f);
    m.setThinFilm(420.0f, 1.33f);
    m.setTextureScale(3.0f);
    TexturePlacement place;
    place.offset = Vec2f(0.1f, 0.0f);
    place.stretch = 0.5f;
    m.setTexturePlacement(place);
    for (const MtlxSurfaceModel model : {MtlxSurfaceModel::OpenPBR, MtlxSurfaceModel::StandardSurface}) {
        const Loaded r = roundTrip(m, model, model == MtlxSurfaceModel::OpenPBR ? "gidis_open" : "gidis_standart");
        ASSERT_TRUE(r.material) << r.all();
        EXPECT_TRUE(r.warnings.empty()) << r.all();
        const DisneyMaterial& d = r.d();
        const PbrMaps& p = d.pbrMaps();
        EXPECT_EQ(fileName(d.albedoMap()), "renk.png");
        EXPECT_EQ(fileName(d.roughnessMap()), "orm.png");
        EXPECT_EQ(fileName(d.metalnessMap()), "orm.png");
        EXPECT_EQ(fileName(d.normalMap()), "normal.png");
        EXPECT_NEAR(p.tint.g, 0.8f, 1e-4f);
        EXPECT_NEAR(p.tint.b, 0.5f, 1e-4f);
        EXPECT_NEAR(p.roughnessMin, 0.2f, 1e-4f);
        EXPECT_NEAR(p.roughnessMax, 0.7f, 1e-4f);
        EXPECT_NEAR(p.metalnessMax, 0.6f, 1e-4f);
        EXPECT_EQ(p.roughnessChannel, MapChannel::Auto);
        EXPECT_EQ(p.metalnessChannel, MapChannel::Auto);
        EXPECT_NEAR(p.normalStrength, 0.75f, 1e-4f);
        EXPECT_TRUE(p.normalDirectX);
        EXPECT_EQ(fileName(p.ao.path), "orm.png");
        EXPECT_NEAR(p.aoStrength, 0.6f, 1e-4f);
        EXPECT_FALSE(p.ao.invert);
        EXPECT_EQ(p.coat.channel, MapChannel::G);
        EXPECT_TRUE(p.coat.invert);
        EXPECT_NEAR(d.clearCoat(), 0.8f, 1e-4f);
        EXPECT_NEAR(d.clearCoatRoughness(), 0.15f, 1e-4f);
        EXPECT_EQ(p.transmission.channel, MapChannel::B);
        EXPECT_NEAR(d.specularTransmission(), 0.5f, 1e-4f);
        EXPECT_NEAR(d.sheen(), 0.3f, 1e-4f);
        EXPECT_NEAR(d.sheenColor().g, 0.3f, 1e-4f);
        EXPECT_NEAR(d.ior(), 1.45f, 1e-4f);
        EXPECT_NEAR(d.specular(), 0.4f, 1e-4f);
        EXPECT_NEAR(d.thinFilmThickness(), 420.0f, 0.1f);
        EXPECT_NEAR(d.textureScale(), 3.0f, 1e-4f);
        EXPECT_NEAR(d.texturePlacement().stretch, 0.5f, 1e-4f);
        EXPECT_NEAR(d.texturePlacement().rotation, 0.0f, 1e-3f);
        // Kayma tam sayı karoya kadar aynı olmalı.
        for (const Vec2f uv : {Vec2f(0.0f, 0.0f), Vec2f(0.3f, 0.7f), Vec2f(0.9f, 0.2f)}) {
            const Vec2f a = m.textureTransform().apply(uv), b = d.textureTransform().apply(uv);
            EXPECT_NEAR(std::remainder(a.x - b.x, 1.0f), 0.0f, 1e-3f);
            EXPECT_NEAR(std::remainder(a.y - b.y, 1.0f), 0.0f, 1e-3f);
        }
    }
}

TEST(MtlxLoader, RotatedNormalMapIsNotRotatedTwice) {
    // Motor normali dokuyla döndürür, MaterialX döndürmez; dışa aktarıcı dönüşü ağa yazar. Geri okurken ağ
    // tanınmalı, yoksa normal iki kez döner.
    DisneyMaterial m(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    PbrMaps maps;
    maps.normalDirectX = true;
    m.setPbrMaps(maps);
    m.setNormalMap(normalPng());
    TexturePlacement place;
    place.rotation = 30.0f;
    m.setTexturePlacement(place);
    const Loaded r = roundTrip(m, MtlxSurfaceModel::OpenPBR, "donuk_normal");
    ASSERT_TRUE(r.material) << r.all();
    EXPECT_EQ(fileName(r.d().normalMap()), "normal.png");
    EXPECT_TRUE(r.d().pbrMaps().normalDirectX);
    EXPECT_NEAR(r.d().texturePlacement().rotation, 30.0f, 1e-2f);

    // Dönüşü ağa yazmayan dış dosya: MaterialX'te normal sabit kalır. Motorun döndürmesinden sonra aynı
    // sonucu vermesi için doku önden ters çevrilir.
    normalPng();
    const Loaded e = load(write("dis_donuk.mtlx", material(R"(
      <texcoord name="uv" type="vector2"/>
      <place2d name="place" type="vector2"><input name="texcoord" type="vector2" nodename="uv"/><input name="rotate" type="float" value="90"/></place2d>
      <image name="img" type="vector3"><input name="file" type="filename" value="normal.png"/><input name="texcoord" type="vector2" nodename="place"/></image>
      <normalmap name="nm" type="vector3"><input name="in" type="vector3" nodename="img"/></normalmap>)",
        R"(<input name="normal" type="vector3" nodename="nm"/>)")));
    ASSERT_TRUE(e.material) << e.all();
    ASSERT_FALSE(e.d().normalMap().empty());
    EXPECT_NE(fileName(e.d().normalMap()), "normal.png");
    const auto baked = loadImageLDR(e.d().normalMap(), TextureEncoding::Linear);
    const auto src = loadImageLDR(normalPng(), TextureEncoding::Linear);
    ASSERT_TRUE(baked && src);
    const Color3f b = texel(*baked, 0.1f, 0.1f), s = texel(*src, 0.1f, 0.1f);
    float nx = 2.0f * b.r - 1.0f, ny = 2.0f * b.g - 1.0f;
    e.d().textureTransform().rotateNormal(nx, ny);
    EXPECT_NEAR(nx, 2.0f * s.r - 1.0f, 0.02f);
    EXPECT_NEAR(ny, 2.0f * s.g - 1.0f, 0.02f);
}

TEST(MtlxLoader, NamesSurvive) {
    const DisneyMaterial m(Color3f(0.5f), 0.0f, 0.5f, 0.5f);
    const std::string path = pathToUtf8(testDir() / "ad.mtlx"), name = "Kırmızı \"Deri\" <1> & ışık";
    std::string err;
    ASSERT_TRUE(exportMaterialToMtlx(path, m, name, MtlxSurfaceModel::OpenPBR, &err)) << err;
    const auto own = loadMtlxMaterials(path, &err);
    ASSERT_EQ(own.size(), 1u) << err;
    EXPECT_EQ(own[0].name, name);
    std::string body = material("", "");
    body.replace(body.find("name=\"M\""), 8, "name=\"M_Tiled_Brass\"");
    const auto other = loadMtlxMaterials(write("ad_dis.mtlx", body), &err);
    ASSERT_EQ(other.size(), 1u) << err;
    EXPECT_EQ(other[0].name, "Tiled Brass");
}

TEST(MtlxLoader, GlassComesBackAsGlass) {
    Dielectric g(1.6f, Color3f(1.0f), 0.1f);
    g.setAbsorption(Color3f(0.2f, 0.7f, 0.4f), 0.03f);
    g.setAbbe(30.0f);
    for (const MtlxSurfaceModel model : {MtlxSurfaceModel::OpenPBR, MtlxSurfaceModel::StandardSurface}) {
        const Loaded r = roundTrip(g, model, "cam");
        const auto* d = dynamic_cast<const Dielectric*>(r.material.get());
        ASSERT_NE(d, nullptr) << r.all();
        EXPECT_NEAR(d->ior(), 1.6f, 1e-4f);
        EXPECT_NEAR(d->roughness(), 0.1f, 1e-4f);
        EXPECT_NEAR(d->abbe(), 30.0f, 1e-3f);
        EXPECT_NEAR(d->absorptionColor().g, 0.7f, 1e-4f);
        EXPECT_NEAR(d->absorptionDistance(), 0.03f, 1e-5f);
    }
    // Bulanık sıvı ve sabun köpüğü.
    Dielectric milk(1.35f, Color3f(1.0f), 0.0f);
    milk.setScattering(4.0f, Color3f(1.0f, 0.8f, 0.6f), 0.5f);
    Dielectric soap(1.33f, Color3f(1.0f), 0.0f);
    soap.setThinWalled(true);
    soap.setThinFilm(450.0f);
    for (const MtlxSurfaceModel model : {MtlxSurfaceModel::OpenPBR, MtlxSurfaceModel::StandardSurface}) {
        const Loaded a = roundTrip(milk, model, "sut"), b = roundTrip(soap, model, "kopuk");
        const auto *m = dynamic_cast<const Dielectric*>(a.material.get()), *s = dynamic_cast<const Dielectric*>(b.material.get());
        ASSERT_TRUE(m && s) << a.all() << b.all();
        EXPECT_NEAR(m->scatterDensity(), 4.0f, 1e-3f);
        EXPECT_NEAR(m->scatterColor().b, 0.6f, 1e-4f);
        EXPECT_NEAR(m->scatterAnisotropy(), 0.5f, 1e-4f);
        EXPECT_EQ(m->absorptionColor(), Color3f(1.0f));
        EXPECT_TRUE(s->thinWalled());
        EXPECT_NEAR(s->thinFilmThickness(), 450.0f, 0.01f);
        EXPECT_NEAR(s->ior(), 1.33f, 1e-4f);
    }
}

TEST(MtlxLoader, ThinWalledBubbleUsesTheFilmIor) {
    // Resmî köpük örneği: yüzeyin indisi 1 (içi hava), rengi veren 1.4'lük film.
    const Loaded r = load(write("bubble.mtlx", material("", R"(<input name="specular_ior" type="float" value="1.0"/><input name="transmission_weight" type="float" value="1"/>
      <input name="thin_film_weight" type="float" value="1"/><input name="thin_film_thickness" type="float" value="0.5"/><input name="thin_film_ior" type="float" value="1.4"/>
      <input name="geometry_thin_walled" type="boolean" value="true"/>)", "open_pbr_surface")));
    const auto* d = dynamic_cast<const Dielectric*>(r.material.get());
    ASSERT_NE(d, nullptr) << r.all();
    EXPECT_NEAR(d->ior(), 1.4f, 1e-5f);
    EXPECT_NEAR(d->thinFilmThickness(), 500.0f, 0.01f);
}

TEST(MtlxLoader, CommonLibraryFileUsesItsOwnTextures) {
    // Doku kitaplıklarının yazdığı kalıp: fileprefix, tiledimage, ayrı haritalar, yer değiştirme, çift bölü.
    colorPng(), ormPng(), normalPng();
    const Loaded r = load(write("kitaplik.mtlx", R"(<nodegraph name="NG" fileprefix="./">
      <tiledimage name="c" type="color3"><input name="file" type="filename" value="renk.png" colorspace="srgb_texture"/><input name="uvtiling" type="vector2" value="2, 2"/></tiledimage>
      <tiledimage name="r" type="float"><input name="file" type="filename" value="orm.png"/><input name="uvtiling" type="vector2" value="2, 2"/></tiledimage>
      <tiledimage name="n" type="vector3"><input name="file" type="filename" value="normal.png"/><input name="uvtiling" type="vector2" value="2, 2"/></tiledimage>
      <normalmap name="nm" type="vector3"><input name="in" type="vector3" nodename="n"/><input name="scale" type="float" value="0.5"/></normalmap>
      <tiledimage name="h" type="float"><input name="file" type="filename" value="orm.png"/><input name="uvtiling" type="vector2" value="2, 2"/></tiledimage>
      <output name="base" type="color3" nodename="c"/><output name="rough" type="float" nodename="r"/><output name="norm" type="vector3" nodename="nm"/><output name="disp" type="float" nodename="h"/>
    </nodegraph>
    <standard_surface name="SR" type="surfaceshader">
      <input name="base" type="float" value="0.5"/>
      <input name="base_color" type="color3" nodegraph="NG" output="base"/>
      <input name="specular_roughness" type="float" nodegraph="NG" output="rough"/>
      <input name="normal" type="vector3" nodegraph="NG" output="norm"/>
    </standard_surface>
    <displacement name="D" type="displacementshader"><input name="displacement" type="float" nodegraph="NG" output="disp"/><input name="scale" type="float" value="0.02"/></displacement>
    <surfacematerial name="Tugla" type="material"><input name="surfaceshader" type="surfaceshader" nodename="SR"/><input name="displacementshader" type="displacementshader" nodename="D"/></surfacematerial>)"));
    ASSERT_TRUE(r.material) << r.all();
    EXPECT_TRUE(r.warnings.empty()) << r.all();
    const DisneyMaterial& d = r.d();
    EXPECT_EQ(fileName(d.albedoMap()), "renk.png");
    EXPECT_NEAR(d.pbrMaps().tint.r, 0.5f, 1e-5f);
    EXPECT_EQ(fileName(d.roughnessMap()), "orm.png");
    EXPECT_EQ(d.pbrMaps().roughnessChannel, MapChannel::R);
    EXPECT_EQ(fileName(d.normalMap()), "normal.png");
    EXPECT_FALSE(d.pbrMaps().normalDirectX);
    EXPECT_NEAR(d.pbrMaps().normalStrength, 0.5f, 1e-5f);
    EXPECT_NEAR(d.textureScale(), 2.0f, 1e-5f);
    EXPECT_EQ(d.texturePlacement(), TexturePlacement{});
    EXPECT_EQ(fileName(d.displacementMap()), "orm.png");
    EXPECT_NEAR(d.displacementScale(), 0.02f, 1e-6f);
    EXPECT_NEAR(d.displacementMidlevel(), 0.0f, 1e-6f);
}

TEST(MtlxLoader, ComplexGraphIsBakedAndTilingKept) {
    colorPng(), ormPng();
    const Loaded r = load(write("agir.mtlx", material(R"(
      <tiledimage name="img" type="color3"><input name="file" type="filename" value="renk.png" colorspace="srgb_texture"/><input name="uvtiling" type="vector2" value="4, 4"/></tiledimage>
      <colorcorrect name="cc" type="color3"><input name="in" type="color3" nodename="img"/><input name="saturation" type="float" value="0"/></colorcorrect>
      <ramplr name="ramp" type="float"><input name="valuel" type="float" value="0.2"/><input name="valuer" type="float" value="0.8"/></ramplr>)",
        R"(<input name="base" type="float" value="1"/><input name="base_color" type="color3" nodename="cc"/>)")));
    ASSERT_TRUE(r.material) << r.all();
    EXPECT_TRUE(r.warnings.empty()) << r.all();
    EXPECT_NEAR(r.d().textureScale(), 4.0f, 1e-5f);
    const auto baked = loadImageLDR(r.d().albedoMap(), TextureEncoding::SRGB);
    const auto src = loadImageLDR(colorPng(), TextureEncoding::SRGB);
    ASSERT_TRUE(baked && src) << r.d().albedoMap();
    EXPECT_EQ(baked->width(), 8); // doku uzayında: kaynağın çözünürlüğü
    const Color3f b = texel(*baked, 0.7f, 0.3f), s = texel(*src, 0.7f, 0.3f);
    EXPECT_NEAR(b.r, b.g, 0.01f);
    EXPECT_NEAR(b.r, s.luminance(), 0.03f);

    // Haritaların tekrarı farklıysa malzemeye tek dönüşüm yazılamaz: farklı olan dokuya işlenir.
    const Loaded two = load(write("iki_uv.mtlx", material(R"(
      <tiledimage name="img" type="color3"><input name="file" type="filename" value="renk.png" colorspace="srgb_texture"/><input name="uvtiling" type="vector2" value="4, 4"/></tiledimage>
      <image name="r" type="float"><input name="file" type="filename" value="orm.png"/></image>)",
        R"(<input name="base" type="float" value="1"/><input name="base_color" type="color3" nodename="img"/><input name="specular_roughness" type="float" nodename="r"/>)")));
    ASSERT_TRUE(two.material) << two.all();
    EXPECT_NEAR(two.d().textureScale(), 1.0f, 1e-5f);
    EXPECT_EQ(fileName(two.d().roughnessMap()), "orm.png");
    const auto tiled = loadImageLDR(two.d().albedoMap(), TextureEncoding::SRGB);
    ASSERT_TRUE(tiled) << two.d().albedoMap();
    // Süzülmüş görüntü kaynak tekselin yalnız ortasında tekselin değerini verir (4 karo × 8 teksel).
    for (const Vec2f at : {Vec2f(1.5f, 1.5f), Vec2f(12.5f, 28.5f), Vec2f(25.5f, 9.5f)}) {
        const Vec2f uv(at.x / 32.0f, at.y / 32.0f);
        const Color3f a = texel(*tiled, uv.x, uv.y), c = texel(*src, uv.x * 4.0f, uv.y * 4.0f);
        EXPECT_NEAR(a.r, c.r, 0.02f);
        EXPECT_NEAR(a.g, c.g, 0.02f);
    }
}

TEST(MtlxLoader, OtherSurfaceModels) {
    ormPng(), colorPng();
    const Loaded g = load(write("gltf.mtlx", material(R"(
      <gltf_colorimage name="c" type="multioutput"><input name="file" type="filename" value="renk.png" colorspace="srgb_texture"/></gltf_colorimage>
      <gltf_image name="orm" type="vector3"><input name="file" type="filename" value="orm.png"/></gltf_image>
      <separate3 name="s" type="multioutput"><input name="in" type="vector3" nodename="orm"/></separate3>)",
        R"(<input name="base_color" type="color3" nodename="c" output="outcolor"/>
           <input name="occlusion" type="float" nodename="s" output="outx"/>
           <input name="roughness" type="float" nodename="s" output="outy"/>
           <input name="metallic" type="float" nodename="s" output="outz"/>
           <input name="clearcoat" type="float" value="0.5"/>)", "gltf_pbr")));
    ASSERT_TRUE(g.material) << g.all();
    EXPECT_TRUE(g.warnings.empty()) << g.all();
    EXPECT_EQ(fileName(g.d().albedoMap()), "renk.png");
    EXPECT_EQ(fileName(g.d().roughnessMap()), "orm.png");
    EXPECT_EQ(fileName(g.d().metalnessMap()), "orm.png");
    EXPECT_EQ(fileName(g.d().pbrMaps().ao.path), "orm.png");
    EXPECT_NEAR(g.d().pbrMaps().aoStrength, 1.0f, 1e-4f);
    EXPECT_NEAR(g.d().clearCoat(), 0.5f, 1e-5f);

    const Loaded p = load(write("onizleme.mtlx", material("", R"(<input name="diffuseColor" type="color3" value="0.1, 0.2, 0.3"/>
        <input name="metallic" type="float" value="0.25"/><input name="roughness" type="float" value="0.4"/>
        <input name="emissiveColor" type="color3" value="0, 2, 0"/>)", "UsdPreviewSurface")));
    ASSERT_TRUE(p.material) << p.all();
    EXPECT_NEAR(p.d().baseColor().b, 0.3f, 1e-5f);
    EXPECT_NEAR(p.d().metallic(), 0.25f, 1e-5f);
    EXPECT_NEAR(p.d().roughness(), 0.4f, 1e-5f);
    EXPECT_NEAR(p.d().emission().g, 2.0f, 1e-5f);

    // Renk uzayı: acescg yazılmış sabit çalışma uzayına çevrilir (beyaz beyaz kalır, kırmızı doygunlaşır).
    const Loaded a = load(write("aces.mtlx", material("", R"(<input name="base" type="float" value="1"/><input name="base_color" type="color3" value="0.5, 0.2, 0.2" colorspace="acescg"/>)")));
    ASSERT_TRUE(a.material) << a.all();
    EXPECT_GT(a.d().baseColor().r, 0.55f);
    EXPECT_LT(a.d().baseColor().g, 0.2f);
}

TEST(MtlxLoader, CustomNodeAndOldVersionAndInclude) {
    // Belgenin kendi tanımladığı düğüm grafiği açılır; 1.38 belgesi güncellenir; xi:include izlenir.
    ormPng();
    write("ortak.mtlx", R"(<nodedef name="ND_koyult" node="koyult"><input name="in" type="float" value="0"/><input name="kat" type="float" value="0.5"/><output name="out" type="float"/></nodedef>
      <nodegraph name="NG_koyult" nodedef="ND_koyult"><multiply name="m" type="float"><input name="in1" type="float" interfacename="in"/><input name="in2" type="float" interfacename="kat"/></multiply><output name="out" type="float" nodename="m"/></nodegraph>)");
    const Loaded r = load(write("ozel.mtlx", R"(<xi:include href="ortak.mtlx"/>)" + material(R"(
      <image name="r" type="float"><input name="file" type="filename" value="orm.png"/></image>
      <koyult name="k" type="float"><input name="in" type="float" nodename="r"/></koyult>)",
        R"(<input name="specular_roughness" type="float" nodename="k"/>)")));
    ASSERT_TRUE(r.material) << r.all();
    EXPECT_TRUE(r.warnings.empty()) << r.all();
    EXPECT_EQ(fileName(r.d().roughnessMap()), "orm.png");
    EXPECT_NEAR(r.d().pbrMaps().roughnessMax, 0.5f, 1e-4f);
}

TEST(MtlxLoader, ProblemsAreReportedNotSilent) {
    const Loaded missing = load(write("eksik.mtlx", material(R"(<image name="r" type="color3"><input name="file" type="filename" value="yok.png"/></image>)",
        R"(<input name="base_color" type="color3" nodename="r"/>)")));
    ASSERT_TRUE(missing.material) << missing.all();
    EXPECT_NE(missing.all().find("yok.png"), std::string::npos) << missing.all();
    EXPECT_GT(missing.d().baseColor().r, 0.5f); // siyah değil: girişin varsayılanı
    EXPECT_TRUE(missing.d().albedoMap().empty());

    const Loaded odd = load(write("gurultu.mtlx", material(R"(<noise3d name="n" type="float"/>)", R"(<input name="specular_roughness" type="float" nodename="n"/>)")));
    ASSERT_TRUE(odd.material) << odd.all();
    EXPECT_NE(odd.all().find("noise3d"), std::string::npos) << odd.all();

    const Loaded bad = load(write("bozuk.mtlx", "<standard_surface name="));
    EXPECT_FALSE(bad.material);
    EXPECT_FALSE(bad.error.empty());
    const Loaded none = load(pathToUtf8(testDir() / "olmayan.mtlx"));
    EXPECT_FALSE(none.material);
    EXPECT_FALSE(none.error.empty());
}

TEST(MtlxLoader, TexturedCoatColorTintsTheBase) {
    // MaterialX'in "döşenmiş pirinç" örneği: beyaz metalin rengini vernik dokusu verir.
    colorPng();
    const Loaded r = load(write("vernik.mtlx", material(R"(
      <image name="img" type="color3"><input name="file" type="filename" value="renk.png" colorspace="srgb_texture"/></image>)",
        R"(<input name="base" type="float" value="1"/><input name="base_color" type="color3" value="1, 0.5, 1"/><input name="metalness" type="float" value="1"/>
           <input name="coat" type="float" value="1"/><input name="coat_color" type="color3" nodename="img"/><input name="coat_anisotropy" type="float" value="0"/>)")));
    ASSERT_TRUE(r.material) << r.all();
    EXPECT_TRUE(r.warnings.empty()) << r.all(); // varsayılan değerdeki coat_anisotropy de bildirilmez
    EXPECT_EQ(fileName(r.d().albedoMap()), "renk.png");
    EXPECT_NEAR(r.d().pbrMaps().tint.g, 0.5f, 1e-5f);
    EXPECT_NEAR(r.d().clearCoat(), 1.0f, 1e-5f);
    EXPECT_EQ(r.d().coatTint(), Color3f(1.0f));
}

TEST(MtlxLoader, HexTilingFallsBackToPlainTiling) {
    colorPng(), normalPng();
    const Loaded r = load(write("altigen.mtlx", material(R"(
      <hextiledimage name="img" type="color3"><input name="file" type="filename" value="renk.png" colorspace="srgb_texture"/><input name="tiling" type="vector2" value="3, 3"/></hextiledimage>
      <hextilednormalmap name="nm" type="vector3"><input name="file" type="filename" value="normal.png"/><input name="tiling" type="vector2" value="3, 3"/><input name="strength" type="float" value="0.5"/><input name="flip_g" type="boolean" value="true"/></hextilednormalmap>)",
        R"(<input name="base" type="float" value="1"/><input name="base_color" type="color3" nodename="img"/><input name="normal" type="vector3" nodename="nm"/>)")));
    ASSERT_TRUE(r.material) << r.all();
    EXPECT_EQ(fileName(r.d().albedoMap()), "renk.png");
    EXPECT_EQ(fileName(r.d().normalMap()), "normal.png");
    EXPECT_TRUE(r.d().pbrMaps().normalDirectX);
    EXPECT_NEAR(r.d().pbrMaps().normalStrength, 0.5f, 1e-5f);
    EXPECT_NEAR(r.d().textureScale(), 3.0f, 1e-5f);
    ASSERT_EQ(r.warnings.size(), 1u) << r.all();
    EXPECT_NE(r.warnings[0].find("hextiledimage, hextilednormalmap"), std::string::npos) << r.all();
}

TEST(MtlxLoader, UdimSetsStaySetsEvenWhenBaked) {
    picture("set_1001.png", 8, [](int, int) { return Color3f(1.0f, 0.0f, 0.0f); });
    picture("set_1002.png", 8, [](int, int) { return Color3f(0.0f, 1.0f, 0.0f); });
    const std::string image = R"(<image name="img" type="color3"><input name="file" type="filename" value="set_&lt;UDIM&gt;.png" colorspace="srgb_texture"/></image>)";
    const Loaded plain = load(write("udim.mtlx", material(image, R"(<input name="base" type="float" value="1"/><input name="base_color" type="color3" nodename="img"/>)")));
    ASSERT_TRUE(plain.material) << plain.all();
    EXPECT_EQ(fileName(plain.d().albedoMap()), "set_<UDIM>.png");
    // Renk düzeltme: ağ pişer, sonuç yine bir settir ve karolar yer değiştirmez.
    const Loaded cc = load(write("udim_cc.mtlx", material(image + R"(<colorcorrect name="cc" type="color3"><input name="in" type="color3" nodename="img"/><input name="hue" type="float" value="0.3333333"/></colorcorrect>)",
        R"(<input name="base" type="float" value="1"/><input name="base_color" type="color3" nodename="cc"/>)")));
    ASSERT_TRUE(cc.material) << cc.all();
    ASSERT_TRUE(isUdimPattern(cc.d().albedoMap())) << cc.d().albedoMap();
    ASSERT_EQ(udimFiles(cc.d().albedoMap()).size(), 2u);
    const auto first = loadImageLDR(udimTilePath(cc.d().albedoMap(), 1001), TextureEncoding::SRGB);
    const auto second = loadImageLDR(udimTilePath(cc.d().albedoMap(), 1002), TextureEncoding::SRGB);
    ASSERT_TRUE(first && second);
    EXPECT_GT(first->getPixel(4, 4).g, 0.9f);  // kırmızı → yeşil
    EXPECT_GT(second->getPixel(4, 4).b, 0.9f); // yeşil → mavi
}

TEST(MtlxLoader, AlphaBecomesCutoutMask) {
    picture("yaprak.png", 8, [](int, int) { return Color3f(0.2f, 0.6f, 0.1f); }, true);
    const Loaded r = load(write("yaprak.mtlx", material(R"(
      <gltf_colorimage name="c" type="multioutput"><input name="file" type="filename" value="yaprak.png" colorspace="srgb_texture"/></gltf_colorimage>)",
        R"(<input name="base_color" type="color3" nodename="c" output="outcolor"/><input name="alpha" type="float" nodename="c" output="outa"/>
           <input name="alpha_mode" type="integer" value="1"/><input name="alpha_cutoff" type="float" value="0.5"/>)", "gltf_pbr")));
    ASSERT_TRUE(r.material) << r.all();
    ASSERT_FALSE(r.d().opacityMap().empty()) << r.all();
    ASSERT_TRUE(r.d().opacityImage());
    EXPECT_NEAR(r.d().opacityImage()->getPixel(1, 4).r, 0.0f, 0.01f);
    EXPECT_NEAR(r.d().opacityImage()->getPixel(6, 4).r, 1.0f, 0.01f);
}

TEST(MtlxLoader, AppImportPathAcceptsMtlx) {
    const std::string path = write("uygulama.mtlx", material("", R"(<input name="base_color" type="color3" value="0.8, 0.1, 0.1"/>)"));
    EXPECT_TRUE(materialFileImportAvailable());
    EXPECT_TRUE(isSupportedMaterialFile(path));
    std::string err;
    const auto mats = importMaterialFile(path, &err, nullptr);
    ASSERT_EQ(mats.size(), 1u) << err;
    EXPECT_EQ(mats[0].name, "M");
}

#endif // PHOTON_HAS_MATERIALX
