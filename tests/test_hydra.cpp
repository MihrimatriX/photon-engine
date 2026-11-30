// Hydra render delegesi (hdPhoton): golden sahneler UsdImaging → Hydra → hdPhoton yolundan render
// edilir ve aynı Mitsuba referansıyla, içe aktarıcı kolunun eşikleriyle karşılaştırılır. Böylece
// Hydra'nın düz malzeme ağından geri kurulan UsdShade, UsdLux parametreleri, örtük küreler, kamera
// izdüşümü ve tampon yönü (Hydra'da satır 0 alttadır) tek ölçütle sınanır.
#include <gtest/gtest.h>

#ifdef PHOTON_HAS_HYDRA

#include "camera/perspective_camera.h"
#include "core/image/image_io.h"
#include "engine/render_session.h"
#include "golden_compare.h"
#include "hydra/hydra_driver.h"
#include "scene/document.h"
#include "scene/model_import.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>

using namespace photon;

namespace {

void runGoldenHydra(const golden::GoldenCase& gc, bool lightsVisible) {
    const std::string dir = std::string(PHOTON_TEST_DATA) + "/golden/";
    const std::optional<Image> ref = loadImageEXR(dir + gc.name + "_mitsuba.exr");
    ASSERT_TRUE(ref.has_value()) << "referans okunamadı";
    hydra::HydraRenderOptions opt;
    opt.width = ref->width();
    opt.height = ref->height();
    opt.spp = gc.spp;
    opt.maxBounces = 64;
    opt.device = "cpu";
    opt.pixelFilter = "box";
    opt.pixelFilterWidth = 1.0f;
    // UsdLux'ta kamera görünürlüğü yok; Mitsuba'da yayıcılar hep görünür (içe aktarıcı kolu da .photon'daki
    // ayarı uygular).
    opt.lightsVisibleToCamera = lightsVisible;
    const hydra::HydraRenderResult r = hydra::renderUsdWithHydra(dir + gc.name + ".usda", opt);
    ASSERT_TRUE(r.image.has_value()) << r.error;
    for (const std::string& w : r.warnings) ADD_FAILURE() << "uyarı: " << w;
    EXPECT_EQ(r.device, "cpu");
    EXPECT_EQ(r.samples, gc.spp);
    golden::compareToReference(*r.image, *ref, gc, std::string(gc.name) + " (Hydra)");
}

/// İçe aktarıcı kolu (importModelFile), Hydra'nın kurallarıyla: kubbe yoksa siyah arka plan, ışıklar
/// kameraya görünmez, kamera USD'deki. Hacim parametreleri iki kolda da varsayılandır.
std::optional<Image> renderImporterArm(const std::string& usdPath, int width, int height, int spp) {
    std::string err;
    std::vector<std::string> warnings;
    ImportExtras extras;
    auto group = importModelFile(usdPath, &err, {}, &warnings, &extras);
    if (!group || extras.cameras.empty() || extras.cameras[0].keys.empty()) return std::nullopt;
    transformImportExtras(extras, group->localTransform);
    SceneGraph graph;
    graph.root()->addChild(std::move(group));
    for (LightDesc& l : extras.lights) l.visibleToCamera = false;
    EnvironmentDesc env;
    env.groundEnabled = false;
    env.hdrPath.clear();
    env.zenith = env.horizon = Color3f(0.0f);
    env.intensity = 0.0f;
    env.background.mode = Background::Mode::Color;
    env.background.color = Color3f(0.0f);
    EnvironmentCache cache;
    auto scene = buildRenderScene(graph, extras.lights, env, cache, false);
    RenderSettings rs;
    rs.width = width;
    rs.height = height;
    rs.maxBounces = 64;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};
    rs.denoiseEnabled = false;
    auto dev = createDevice("cpu");
    if (!dev) return std::nullopt;
    dev->setScene(scene);
    RenderSession session(*dev);
    SessionConfig sc;
    sc.mode = RenderMode::Final;
    sc.targetSpp = spp;
    sc.batchSeconds = 10.0;
    const CameraKey& k = extras.cameras[0].keys[0];
    session.begin(std::make_shared<PerspectiveCamera>(k.eye, k.target, Vec3f(0, 1, 0), k.fovDeg,
                                                      static_cast<float>(width) / height),
                  rs, sc);
    while (session.advance()) {
    }
    return session.resolve();
}

} // namespace

// Eşikler ve örnek sayıları içe aktarıcı kolununkiyle aynı (test_golden_reference.cpp).
TEST(Hydra, CornellDiffuseMatchesMitsuba) { runGoldenHydra({"cornell_diffuse", 256, 0.005, 0.005, 0.02}, false); }
TEST(Hydra, CornellSpecularMatchesMitsuba) { runGoldenHydra({"cornell_specular", 1024, 0.01, 0.035, 0.16}, false); }
TEST(Hydra, HdriMaterialsMatchesMitsuba) {
    runGoldenHydra({"hdri_materials", 1024, 0.006, 0.025, 0.12, 1.0112}, false);
}
TEST(Hydra, ShapeLightsMatchesMitsuba) { runGoldenHydra({"shape_lights", 256, 0.005, 0.008, 0.03}, true); }

#ifdef PHOTON_HAS_OPENVDB
// Hacim (UsdVolVolume + OpenVDBAsset): USD'de standart hacim malzemesi olmadığından Mitsuba referansı
// için .photon'daki yoğunluk ölçeği/albedo gerekir (bkz. test_golden_reference.cpp). Hydra kolu bu
// yüzden içe aktarıcı koluyla karşılaştırılır: alan → ızgara, .vdb yolu, dönüşüm ve ışıklar aynı olmalı.
// İki kol aynı sahneyi kurarsa fark yalnız gürültüdür; hacim düşerse blok p95 eşiği aşılır.
TEST(Hydra, VolumeMatchesImporter) {
    const std::string usd = std::string(PHOTON_TEST_DATA) + "/golden/volume_smoke.usda";
    const int w = 128, h = 96, spp = 64;
    const std::optional<Image> ref = renderImporterArm(usd, w, h, spp);
    ASSERT_TRUE(ref.has_value());
    hydra::HydraRenderOptions opt;
    opt.width = w;
    opt.height = h;
    opt.spp = spp;
    opt.maxBounces = 64;
    opt.device = "cpu";
    opt.pixelFilter = "box";
    opt.pixelFilterWidth = 1.0f;
    const hydra::HydraRenderResult r = hydra::renderUsdWithHydra(usd, opt);
    ASSERT_TRUE(r.image.has_value()) << r.error;
    for (const std::string& wn : r.warnings) ADD_FAILURE() << "uyarı: " << wn;
    golden::compareToReference(*r.image, *ref, {"volume_smoke", spp, 0.003, 0.01, 0.05}, "volume_smoke (Hydra ↔ USD)");
}
#endif

TEST(Hydra, MissingFileReportsError) {
    hydra::HydraRenderOptions opt;
    opt.width = opt.height = 8;
    opt.spp = 1;
    const hydra::HydraRenderResult r = hydra::renderUsdWithHydra("/yok/boyle/bir/sahne.usda", opt);
    EXPECT_FALSE(r.image.has_value());
    EXPECT_FALSE(r.error.empty());
}

TEST(Hydra, SceneWithoutCameraIsFramed) {
    // Kamerasız sahne: sürücü sınır kutusunu kadraja alan bir kamera ekler; küp görüntünün ortasında olmalı.
    const std::filesystem::path p = std::filesystem::temp_directory_path() / "photon_hydra_nocam.usda";
    {
        std::ofstream f(p);
        f << R"(#usda 1.0
(
    metersPerUnit = 1
    upAxis = "Y"
)
def Cube "Box"
{
    double size = 1
    color3f[] primvars:displayColor = [(0.8, 0.8, 0.8)]
}
def DistantLight "Sun"
{
    float inputs:intensity = 3
    bool inputs:normalize = 1
}
)";
    }
    hydra::HydraRenderOptions opt;
    opt.width = 32;
    opt.height = 24;
    opt.spp = 4;
    opt.device = "cpu";
    const hydra::HydraRenderResult r = hydra::renderUsdWithHydra(p.string(), opt);
    ASSERT_TRUE(r.image.has_value()) << r.error;
    ASSERT_FALSE(r.warnings.empty());
    // normalize: intensity lüks cinsinden (E = 3); güneşe bakan +Z yüzü ortadaki bölgeye düşer.
    float centerMax = 0.0f;
    for (int y = 8; y < 16; ++y)
        for (int x = 12; x < 20; ++x) centerMax = std::max(centerMax, r.image->getPixel(x, y).r);
    EXPECT_GT(centerMax, 0.05f);
    EXPECT_LT(r.image->getPixel(0, 0).r, 1e-4f); // kubbe yok: arka plan siyah
}

#endif // PHOTON_HAS_HYDRA
