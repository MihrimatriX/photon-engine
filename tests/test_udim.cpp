// test_udim.cpp — UDIM doku setleri: karoların bulunması, doğru karodan örnekleme (CPU ve GPU), malzeme, proje ve
// paketle taşınması. Yanlışsa modelin parçaları birbirinin dokusunu giyer ya da set başka makinede kaybolur.
#include <gtest/gtest.h>

#include "camera/perspective_camera.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "engine/render_device.h"
#include "engine/render_session.h"
#include "engine/scene.h"
#include "geometry/mesh.h"
#include "io/mtlx_exporter.h"
#include "lights/environment_light.h"
#include "materials/disney.h"
#include "scene/material_library.h"
#include "scene/material_package.h"
#include "scene/package.h"
#include "scene/primitives.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"
#include "scene/texture_set.h"
#include "scene/texture_slots.h"

#include <filesystem>
#include <fstream>
#include <random>

using namespace photon;
namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    TempDir() : m_path(fs::temp_directory_path() / ("photon_udim_" + std::to_string(std::random_device{}()))) { fs::create_directories(m_path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(m_path, ec);
    }
    std::string png(const std::string& name, const Color3f& c, int size = 8) const {
        std::vector<uint8_t> px;
        for (int i = 0; i < size * size; ++i)
            for (float v : {c.r, c.g, c.b, 1.0f}) px.push_back(static_cast<uint8_t>(std::lround(v * 255.0f)));
        const std::string p = pathToUtf8(m_path / pathFromUtf8(name));
        EXPECT_TRUE(saveRGBA8PNG(px.data(), size, size, p, false));
        return p;
    }
    std::string str() const { return pathToUtf8(m_path); }
    fs::path path() const { return m_path; }

private:
    fs::path m_path;
};

const Color3f kRed(1.0f, 0.0f, 0.0f), kGreen(0.0f, 1.0f, 0.0f), kBlue(0.0f, 0.0f, 1.0f);

/// Üç karo: 1001 kırmızı, 1002 yeşil, 1011 (üst satır) mavi; 1012 yok. Karoların çözünürlüğü farklı.
std::string rgbSet(const TempDir& dir, const std::string& prefix = "çanta_BaseColor_") {
    dir.png(prefix + "1001.png", kRed, 8);
    const std::string one = dir.png(prefix + "1002.png", kGreen, 16);
    dir.png(prefix + "1011.png", kBlue, 32);
    return one;
}

void expectColor(const Color3f& c, const Color3f& want, float tol = 1e-4f) {
    EXPECT_NEAR(c.r, want.r, tol);
    EXPECT_NEAR(c.g, want.g, tol);
    EXPECT_NEAR(c.b, want.b, tol);
}

/// Üç karonun rengi ve olmayanın ortalaması.
void expectRgbSet(const Image* img) {
    ASSERT_NE(img, nullptr);
    ASSERT_NE(img->udim(), nullptr);
    expectColor(img->sampleBilinear(0.5f, 0.5f), kRed);
    expectColor(img->sampleBilinear(1.5f, 0.5f), kGreen);
    expectColor(img->sampleBilinear(0.5f, -0.5f), kBlue);
}

} // namespace

TEST(Udim, FindsTheSetFromOneTile) {
    const TempDir dir;
    const std::string one = rgbSet(dir);
    const std::string pattern = udimPatternOf(one);
    EXPECT_EQ(pattern, dir.str() + one.substr(dir.str().size(), 1) + "çanta_BaseColor_<UDIM>.png");
    const auto files = udimFiles(pattern);
    ASSERT_EQ(files.size(), 3u);
    EXPECT_EQ(files[2].number, 1011);
    EXPECT_EQ(files[2].column(), 0);
    EXPECT_EQ(files[2].row(), 1);
    EXPECT_EQ(files[1].path, one);
    EXPECT_EQ(textureFiles(pattern).size(), 3u);

    // Numara adın ortasında, noktayla ya da iki sayıyla.
    dir.png("kol.1001.normal.png", kRed);
    EXPECT_NE(udimPatternOf(dir.png("kol.1003.normal.png", kRed)).find("kol.<UDIM>.normal.png"), std::string::npos);
    dir.png("eski_1005_1001.png", kRed);
    EXPECT_NE(udimPatternOf(dir.png("eski_1005_1002.png", kRed)).find("eski_1005_<UDIM>.png"), std::string::npos);

    // Çözünürlük, sıra numarası ve tek başına duran karo set sayılmaz.
    dir.png("foto_1024.png", kRed);
    EXPECT_TRUE(udimPatternOf(dir.png("foto_1025.png", kRed)).empty());
    EXPECT_TRUE(udimPatternOf(dir.png("tek_1001.png", kRed)).empty());
    dir.png("ahsap1001.png", kRed);
    EXPECT_TRUE(udimPatternOf(dir.png("ahsap1002.png", kRed)).empty());

    const std::vector<std::string> shown = collapseUdim({dir.str() + "/foto_1024.png", files[0].path, files[1].path, files[2].path});
    EXPECT_EQ(shown, (std::vector<std::string>{dir.str() + "/foto_1024.png", pattern}));
}

TEST(Udim, SamplesTheTileUnderTheUv) {
    const TempDir dir;
    DisneyMaterial mat(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    mat.setAlbedoMap(udimPatternOf(rgbSet(dir)));
    const Image* img = mat.albedoImage().get();
    expectRgbSet(img);
    const Color3f mean(1.0f / 3.0f);
    expectColor(img->sampleBilinear(1.5f, -0.5f), mean, 0.01f); // 1012 yok
    expectColor(img->sampleBilinear(2.5f, 0.5f), mean, 0.01f);
    expectColor(img->sampleBilinear(-0.5f, 0.5f), mean, 0.01f);
    expectColor(img->sampleBilinear(0.5f, 1.5f), mean, 0.01f);
    // Karo komşusuna ya da karşı kenarına karışmaz; setin dış kenarındaki nokta kendi karosundadır.
    for (const float lod : {0.0f, 1.0f, 2.5f}) {
        expectColor(img->sampleMip(0.999f, 0.5f, lod), kRed);
        expectColor(img->sampleMip(0.001f, 0.001f, lod), kRed);
        expectColor(img->sampleMip(1.001f, 0.999f, lod), kGreen);
        expectColor(img->sampleMip(2.0f, 1.0f, lod), kGreen);
        expectColor(img->sampleMip(0.0f, 1.0f, lod), kRed);
        expectColor(img->sampleMip(1.0f, -0.25f, lod), kBlue);
    }
    // Özet: 2 × 2 karo, üst satır üstte.
    EXPECT_EQ(img->width(), 64);
    EXPECT_EQ(img->height(), 64);
    expectColor(img->getPixel(4, 60), kRed);
    expectColor(img->getPixel(60, 60), kGreen);
    expectColor(img->getPixel(4, 4), kBlue);
    // Aynı seti kullanan ikinci malzeme görüntüyü paylaşır; türetilmiş kanal da karolardan gelir.
    DisneyMaterial other(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    other.setAlbedoMap(mat.albedoMap());
    EXPECT_EQ(other.albedoImage().get(), img);
    PbrMaps m;
    m.coat = {mat.albedoMap(), MapChannel::G, false};
    other.setPbrMaps(m);
    ASSERT_NE(other.pbrImages().coat, nullptr);
    EXPECT_NEAR(other.pbrImages().coat->sampleBilinear(1.5f, 0.5f).r, 1.0f, 1e-4f);
    EXPECT_NEAR(other.pbrImages().coat->sampleBilinear(0.5f, 0.5f).r, 0.0f, 1e-4f);
}

TEST(Udim, TextureSetKeepsTilesTogether) {
    const TempDir dir;
    rgbSet(dir, "Canta_BaseColor.");
    for (const char* n : {"Canta_Roughness.1001.png", "Canta_Roughness.1002.png", "Canta_Normal.1001.png", "Canta_Normal.1002.png"}) dir.png(n, Color3f(0.5f, 0.5f, 1.0f), 4);
    const auto sets = recognizeTextureSets(imagesInFolder(dir.str()));
    ASSERT_EQ(sets.size(), 1u);
    ASSERT_EQ(sets[0].files.size(), 3u);
    ASSERT_NE(sets[0].find(TextureRole::Roughness), nullptr);
    EXPECT_TRUE(isUdimPattern(sets[0].find(TextureRole::Roughness)->path));
    const auto mat = std::dynamic_pointer_cast<DisneyMaterial>(MaterialLibrary::createMaterial(presetFromTextureSet(sets[0])));
    ASSERT_TRUE(mat);
    expectRgbSet(mat->albedoImage().get());
    ASSERT_NE(mat->normalImage(), nullptr);
    EXPECT_NE(mat->normalImage()->udim(), nullptr);
    // Tek karo takılıyken de setin kalanı bulunur.
    DisneyMaterial one(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    ASSERT_TRUE(setTextureSlot(one, TextureSlot::Albedo, dir.str() + "/Canta_BaseColor.1001.png"));
    EXPECT_EQ(unusedSiblingTextures(one, one.albedoMap()).size(), 2u);
}

TEST(Udim, TravelsWithMaterialProjectAndPackage) {
    const TempDir src, user, out;
    const std::string pattern = udimPatternOf(rgbSet(src));
    MaterialPreset p;
    p.name = "Çanta";
    p.albedoMap = pattern;
    std::string err;

    // .photonmat → başka bilgisayarın kütüphanesi
    const std::string file = out.str() + "/canta.photonmat";
    ASSERT_TRUE(exportMaterialPackage(p, file, &err)) << err;
    MaterialLibrary lib;
    const std::string id = importMaterialPackage(file, lib, user.str() + "/materials", &err);
    ASSERT_FALSE(id.empty()) << err;
    const MaterialPreset got = *lib.findById(id);
    EXPECT_EQ(got.albedoMap.rfind(user.str(), 0), 0u) << got.albedoMap;
    const auto mat = std::dynamic_pointer_cast<DisneyMaterial>(MaterialLibrary::createMaterial(got));
    ASSERT_TRUE(mat);
    expectRgbSet(mat->albedoImage().get());
    // Kütüphane yeniden açılınca da
    MaterialLibrary again;
    ASSERT_TRUE(again.loadFromDirectory(user.str() + "/materials"));
    ASSERT_NE(again.findById(id), nullptr);
    EXPECT_EQ(udimFiles(again.findById(id)->albedoMap).size(), 3u) << again.findById(id)->albedoMap;

    // Proje: göreli yol; .photonpack: karolar pakette
    SceneGraph graph;
    auto fill = [&](SceneGraph& g) {
        auto n = std::make_unique<SceneNode>("kutu", SceneNodeType::Mesh);
        n->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
        n->material = mat;
        g.root()->addChild(std::move(n));
    };
    auto albedoOf = [](const SceneGraph& g) {
        const auto d = g.root()->children.empty() ? nullptr : std::dynamic_pointer_cast<DisneyMaterial>(g.root()->children[0]->material);
        return d ? d->albedoImage() : nullptr;
    };
    fill(graph);
    const std::string project = user.str() + "/sahne.photon";
    ASSERT_TRUE(saveProject(project, graph, ProjectData{}, &err)) << err;
    std::ifstream in(pathFromUtf8(project));
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_EQ(text.find(user.str()), std::string::npos) << "yol göreli yazılmalı";
    SceneGraph loaded;
    ProjectData data;
    ASSERT_TRUE(loadProject(project, loaded, data, &err)) << err;
    expectRgbSet(albedoOf(loaded).get());

    std::vector<std::string> warnings;
    ASSERT_TRUE(savePackage(out.str() + "/sahne.photonpack", graph, ProjectData{}, &err, &warnings)) << err;
    EXPECT_TRUE(warnings.empty()) << warnings.front();
    SceneGraph packed;
    ASSERT_TRUE(loadPackage(out.str() + "/sahne.photonpack", packed, data, &err, out.str() + "/acik")) << err;
    expectRgbSet(albedoOf(packed).get());

    // MaterialX: karolar belgenin yanında, dosya adı standart "<UDIM>" deseni
    const std::string mtlx = out.str() + "/canta.mtlx";
    ASSERT_TRUE(exportMaterialToMtlx(mtlx, *mat, "Çanta", MtlxSurfaceModel::OpenPBR, &err)) << err;
    std::ifstream xmlFile(pathFromUtf8(mtlx));
    const std::string xml((std::istreambuf_iterator<char>(xmlFile)), std::istreambuf_iterator<char>());
    EXPECT_NE(xml.find("_&lt;UDIM&gt;.png"), std::string::npos) << xml;
    size_t copied = 0;
    for (const auto& e : fs::directory_iterator(out.path() / "canta_dokular")) copied += e.is_regular_file() ? 1 : 0;
    EXPECT_EQ(copied, 3u);
}

// Her çeyreği başka karoya düşen levha: CPU ve üç GPU çekirdeği aynı görüntüyü vermeli.
TEST(Udim, GpuMatchesCpu) {
    std::string err;
    auto gpu = createDevice("vulkan:0", &err);
    if (!gpu) GTEST_SKIP() << err;
    auto cpu = createDevice("cpu");
    ASSERT_TRUE(cpu);
    const TempDir dir;
    auto mat = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    mat->setAlbedoMap(udimPatternOf(rgbSet(dir)));
    ASSERT_TRUE(mat->albedoImage());
    auto scene = std::make_shared<Scene>();
    scene->retainMaterial(mat);
    // UV: u 0..2, v 1..−1 (alttan üste).
    const std::vector<Vec3f> pos = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    const std::vector<Vec3f> nrm(4, Vec3f(0, 0, 1));
    const std::vector<Vec2f> uv = {{0, 1}, {2, 1}, {2, -1}, {0, -1}};
    const std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
    scene->addShape(std::make_shared<TriangleMesh>(pos, nrm, uv, idx, mat.get()));
    auto sky = std::make_shared<Image>(8, 4);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 8; ++x) sky->setPixel(x, y, Color3f(1.0f));
    scene->setEnvironment(std::make_shared<EnvironmentLight>(sky, 0.0f, 1.0f));
    scene->buildAccelerator();
    const auto cam = std::make_shared<PerspectiveCamera>(Vec3f(0, 0, 4), Vec3f(0, 0, 0), Vec3f(0, 1, 0), 26.0f, 1.0f);
    RenderSettings rs;
    rs.width = rs.height = 32;
    rs.samplesPerPixel = 128;
    rs.maxBounces = 3;
    auto render = [&](RenderDevice& dev) {
        dev.setScene(scene);
        RenderSession session(dev);
        SessionConfig sc;
        sc.targetSpp = rs.samplesPerPixel;
        session.begin(cam, rs, sc);
        while (session.advance()) {
        }
        return session.resolve();
    };
    const Image ref = render(*cpu);
    auto quarter = [](const Image& img, int qx, int qy) {
        Color3f sum(0.0f);
        for (int y = 4; y < 12; ++y)
            for (int x = 4; x < 12; ++x) sum += img.getPixel(qx * 16 + x, qy * 16 + y);
        return sum * (1.0f / 64.0f);
    };
    // Görüntüde alt sol kırmızı, alt sağ yeşil, üst sol mavi, üst sağ ortalama.
    EXPECT_GT(quarter(ref, 0, 1).r, 4.0f * quarter(ref, 0, 1).g);
    EXPECT_GT(quarter(ref, 1, 1).g, 4.0f * quarter(ref, 1, 1).r);
    EXPECT_GT(quarter(ref, 0, 0).b, 4.0f * quarter(ref, 0, 0).r);
    EXPECT_NEAR(quarter(ref, 1, 0).r, quarter(ref, 1, 0).b, 0.03f);
    std::vector<GpuMode> modes = {GpuMode::Wavefront, GpuMode::Megakernel};
    if (gpu->info().hardwareRayTracing) modes.push_back(GpuMode::RayQuery);
    for (const GpuMode mode : modes) {
        SCOPED_TRACE(static_cast<int>(mode));
        rs.gpuMode = mode;
        const Image img = render(*gpu);
        for (int qy = 0; qy < 2; ++qy)
            for (int qx = 0; qx < 2; ++qx) expectColor(quarter(img, qx, qy), quarter(ref, qx, qy), 0.02f);
    }
}
