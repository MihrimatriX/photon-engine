// Başka bilgisayarda render'ın kuralları (scene/render_job.h, scene/project_camera.h):
//   - projede kayıtlı çıktı ayarları okunur; eksik, yanlış türde ve ölçüsüz değerler zararsızdır;
//   - "--frames" sözdizimi ve karelerin numaraları uygulamanınkiyle aynıdır (0 ilk kare, tohum = kare);
//   - çıktı adları; sahne özeti (--info).
#include <gtest/gtest.h>
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "materials/disney.h"
#include "scene/primitives.h"
#include "scene/project_camera.h"
#include "scene/render_job.h"

#include <cmath>
#include <filesystem>

using namespace photon;
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {

ProjectOutput outputOf(const json& render) {
    ProjectData d;
    d.render = render;
    return projectOutput(d);
}

CameraTrack trackOf(float seconds, float fps, const char* name) {
    CameraTrack t;
    t.name = name;
    t.fps = fps;
    t.setKey(CameraKey{});
    CameraKey end;
    end.time = seconds;
    end.eye = Vec3f(4.0f, 2.0f, 1.0f);
    t.setKey(end);
    return t;
}

} // namespace

TEST(RenderJob, OutputDefaultsWithoutSavedSettings) {
    for (const json& render : {json::object(), json{{"output", 5}}, json(nullptr), json::array({1, 2})}) {
        const ProjectOutput o = outputOf(render);
        EXPECT_EQ(o.width, 1280);
        EXPECT_EQ(o.height, 720);
        EXPECT_EQ(o.spp, 64);
        EXPECT_EQ(o.maxBounces, 8);
        EXPECT_TRUE(o.denoise);
        EXPECT_EQ(o.noise, 0.0f);
        EXPECT_EQ(o.timeLimit, 0.0f);
        EXPECT_EQ(o.format, OutputFormat::Png);
        EXPECT_FALSE(o.saved);
    }
}

TEST(RenderJob, OutputReadsWhatTheAppSaves) {
    const ProjectOutput o = outputOf({{"maxBounces", 12},
                                      {"denoise", true}, // viewport'un anahtarı: render penceresininki kazanır
                                      {"adaptive", true},
                                      {"noiseThreshold", 0.01f},
                                      {"output", {{"width", 3840}, {"height", 2160}, {"spp", 1024}, {"format", 2}, {"passes", true},
                                                  {"denoise", false}, {"maxSeconds", 90.0f}, {"turntableSpp", 48}}}});
    EXPECT_TRUE(o.saved);
    EXPECT_EQ(o.width, 3840);
    EXPECT_EQ(o.height, 2160);
    EXPECT_EQ(o.spp, 1024);
    EXPECT_EQ(o.frameSpp, 48);
    EXPECT_EQ(o.maxBounces, 12);
    EXPECT_FALSE(o.denoise);
    EXPECT_FLOAT_EQ(o.noise, 0.01f);
    EXPECT_FLOAT_EQ(o.timeLimit, 90.0f);
    EXPECT_EQ(o.format, OutputFormat::Exr);
    EXPECT_TRUE(o.passes);

    // 0.5.1 ve öncesi: render penceresinin gürültü gidermesi ve kare örneği kaydedilmiyordu.
    const ProjectOutput old = outputOf({{"denoise", false}, {"output", {{"width", 640}, {"height", 480}, {"spp", 128}}}});
    EXPECT_FALSE(old.denoise);
    EXPECT_EQ(old.frameSpp, 128);
    EXPECT_EQ(old.noise, 0.0f);
}

TEST(RenderJob, OutputFromUntrustedFileIsClamped) {
    const ProjectOutput huge = outputOf({{"maxBounces", 1e30},
                                         {"adaptive", true},
                                         {"noiseThreshold", -5},
                                         {"output", {{"width", 2000000000}, {"height", 1e300}, {"spp", 9007199254740993ll}, {"format", 77},
                                                     {"maxSeconds", 1e20}, {"turntableSpp", -4}}}});
    EXPECT_EQ(huge.width, 16384);
    EXPECT_EQ(huge.height, 16384);
    EXPECT_EQ(huge.spp, 65536);
    EXPECT_EQ(huge.frameSpp, 1);
    EXPECT_EQ(huge.maxBounces, 256);
    EXPECT_GT(huge.noise, 0.0f);
    EXPECT_EQ(huge.timeLimit, 7.0f * 86400.0f);
    EXPECT_EQ(huge.format, OutputFormat::Exr);

    const ProjectOutput low = outputOf({{"maxBounces", -3}, {"output", {{"width", 0}, {"height", -1080}, {"spp", 0}, {"maxSeconds", -1}}}});
    EXPECT_EQ(low.width, 16);
    EXPECT_EQ(low.height, 16);
    EXPECT_EQ(low.spp, 1);
    EXPECT_EQ(low.maxBounces, 1);
    EXPECT_EQ(low.timeLimit, 0.0f);

    const ProjectOutput wrong = outputOf({{"denoise", "evet"}, {"adaptive", 1},
                                          {"output", {{"width", "1920"}, {"height", nullptr}, {"spp", json::array()}, {"denoise", 0}}}});
    EXPECT_EQ(wrong.width, 1280);
    EXPECT_EQ(wrong.height, 720);
    EXPECT_EQ(wrong.spp, 64);
    EXPECT_TRUE(wrong.denoise);
    EXPECT_EQ(wrong.noise, 0.0f);
}

TEST(RenderJob, ParsesFrameRanges) {
    const auto parse = [](const char* text) {
        FrameRange r;
        EXPECT_TRUE(parseFrameRange(text, r)) << text;
        return r;
    };
    const FrameRange range = parse("1-120");
    EXPECT_EQ(range.first, 1);
    EXPECT_EQ(range.last, 120);
    EXPECT_EQ(range.step, 1);
    EXPECT_EQ(parse("0-119x2").step, 2);
    const FrameRange one = parse("37");
    EXPECT_EQ(one.first, 37);
    EXPECT_EQ(one.last, 37);
    EXPECT_EQ(framesInRange(parse("all"), 5), (std::vector<int>{0, 1, 2, 3, 4}));
    EXPECT_EQ(framesInRange(parse("1-8x3"), 100), (std::vector<int>{1, 4, 7}));
    EXPECT_EQ(framesInRange(parse("3-120"), 5), (std::vector<int>{3, 4})); // izin dışı atlanır
    EXPECT_TRUE(framesInRange(parse("5"), 5).empty());
    EXPECT_EQ(framesInRange(parse("0-2147483647x2147483647"), 3), (std::vector<int>{0})); // taşma yok

    FrameRange untouched;
    untouched.first = 9;
    for (const char* bad : {"", "-", "-5", "5-", "a", "1-b", "10-3", "1-5x0", "1-5x", "x2", "1 - 5", "1-5x-2", "+1", "1.5", "99999999999", "ALL"})
        EXPECT_FALSE(parseFrameRange(bad, untouched)) << bad;
    EXPECT_EQ(untouched.first, 9);
}

TEST(RenderJob, OutputNames) {
    EXPECT_EQ(framePath("urun.png", 37), "urun.0037.png");
    EXPECT_EQ(framePath("urun.v2.exr", 0), "urun.v2.0000.exr");
    EXPECT_EQ(framePath("urun.png", 12345), "urun.12345.png");
    EXPECT_EQ(fs::path(framePath("çıktı/ürün adı.png", 1)).generic_string(), fs::path("çıktı/ürün adı.0001.png").generic_string());
    EXPECT_EQ(defaultOutputName("sahneler/Ürün ğş.photonpack"), "Ürün ğş.png");
    EXPECT_EQ(defaultOutputName("a.photon", OutputFormat::Jpeg), "a.jpg");
    EXPECT_EQ(defaultOutputName("a.b.photon", OutputFormat::Exr), "a.b.exr");
}

TEST(RenderJob, ActiveTrackIsTheOneOpenInTheApp) {
    ProjectData d;
    EXPECT_EQ(activeTrack(d), nullptr);
    CameraTrack still;
    still.setKey(CameraKey{});
    d.cameraTracks = {still, trackOf(1.0f, 24.0f, "a"), trackOf(2.0f, 24.0f, "b")};
    EXPECT_EQ(activeTrack(d)->name, "a"); // kayıt yok: oynatılabilen ilk iz
    d.render["activeTrack"] = 2;
    EXPECT_EQ(activeTrack(d)->name, "b");
    for (const json& bad : {json(0), json(99), json(-7), json("b"), json(nullptr)}) {
        d.render["activeTrack"] = bad;
        EXPECT_EQ(activeTrack(d)->name, "a") << bad;
    }
    d.cameraTracks = {still};
    EXPECT_EQ(activeTrack(d), nullptr);
}

TEST(RenderJob, TrackFramesAreIndependentOfTheRange) {
    // Kare yalnız kendi numarasından hesaplanır: aralığı bilgisayarlara bölmek sonucu değiştirmez.
    const CameraTrack track = trackOf(2.0f, 24.0f, "tur");
    EXPECT_EQ(track.frameCount(), 49);
    RenderSettings rs, frame;
    rs.width = 200;
    rs.height = 100;
    rs.seed = 5;
    OrbitCamera base;
    trackFrameCamera(track, 37, base, rs, frame);
    EXPECT_EQ(frame.frameSeed, 37u);
    EXPECT_EQ(frame.seed, 5u);
    EXPECT_EQ(frame.width, 200);
    const CameraParams a = cameraParamsFor(orbitFromKey(track.evaluate(0.0f), base));
    EXPECT_NEAR((a.eye - track.keys.front().eye).length(), 0.0f, 1e-4f);

    CameraTrack endless = trackOf(1e30f, 240.0f, "bozuk");
    EXPECT_GE(endless.frameCount(), 1);
    EXPECT_LE(endless.frameCount(), 1000001);
}

TEST(RenderJob, CameraJsonRoundTrip) {
    OrbitCamera c;
    c.target[0] = 1.0f;
    c.target[1] = 2.0f;
    c.target[2] = 3.0f;
    c.radius = 7.5f;
    c.theta = 1.1f;
    c.phi = -0.4f;
    c.fov = 42.0f;
    OrbitCamera back;
    readCamera(cameraJson(c), back);
    EXPECT_TRUE(cameraParamsFor(back) == cameraParamsFor(c));
}

TEST(RenderJob, SceneInfoCountsInstancesAndFiles) {
    const fs::path dir = fs::temp_directory_path() / "photon_scene_info";
    fs::create_directories(dir);
    const std::string tex = (dir / "doku.png").string(), gone = (dir / "silinmis.png").string();
    ASSERT_TRUE(saveImagePNG(Image(2, 2), tex));
    fs::remove(gone);

    SceneGraph graph;
    auto mat = std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, 0.5f, 0.5f);
    mat->setAlbedoMap(tex);
    mat->setNormalMap(gone);
    auto cube = makePrimitiveMesh(PrimitiveKind::Cube);
    auto group = std::make_unique<SceneNode>("Grup", SceneNodeType::Group);
    for (int i = 0; i < 3; ++i) {
        auto n = std::make_unique<SceneNode>("Kutu", SceneNodeType::Mesh);
        n->mesh = cube;
        n->material = mat;
        group->addChild(std::move(n));
    }
    graph.root()->addChild(std::move(group));
    ProjectData d;
    d.environment.hdrPath = (fs::path(PHOTON_ASSETS_DIR) / "environments" / "studio_small_09_1k.hdr").string();

    const SceneInfo info = sceneInfo(graph, d);
    EXPECT_EQ(info.nodes, 4u);
    EXPECT_EQ(info.meshes, 3u);
    EXPECT_EQ(info.geometries, 1u);
    EXPECT_EQ(info.triangles, 3u * cube->indices().size() / 3u);
    EXPECT_EQ(info.textures, 2u);
    EXPECT_EQ(info.otherFiles, 1u);
    ASSERT_EQ(info.missing.size(), 1u);
    EXPECT_NE(info.missing[0].find("silinmis"), std::string::npos);
}
