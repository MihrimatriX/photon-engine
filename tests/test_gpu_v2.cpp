// test_gpu_v2.cpp — Milestone 4 (GPU Motoru v2) doğrulama testleri:
//   * VK_KHR_ray_query Donanım RT vs Vulkan 1.1 Compute SAH BVH2 vs CPU eşliği
//   * 4 aşamalı Wavefront GPU yürütmesi vs Megakernel vs CPU eşliği
//   * Eşzamanlı Hibrit GPU+CPU vs CPU eşliği
//   * GPU üzerinde Ray Visibility, Light/Shadow Linking, Motion Blur, Light Groups (LG_*) & Cryptomatte
//   * Artımlı güncelleme (F3.8): Materials / Lights / Transforms BLAS'ı yeniden kurmadan anında yansır
//   * Şekilli ışıklar (F2.17): disk, küre, tüp ve tek yüzlü dikdörtgen GPU'da CPU ile aynı
#include <gtest/gtest.h>

#include "camera/perspective_camera.h"
#include "core/image/cryptomatte.h"
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/math/transform.h"
#include "engine/denoiser.h"
#include "engine/hybrid_device.h"
#include "engine/render_device.h"
#include "engine/renderer.h"
#include "engine/scene.h"
#include "engine/vulkan_device.h"
#include "geometry/cylinder.h"
#include "geometry/disk.h"
#include "geometry/mesh.h"
#include "geometry/mesh_instance.h"
#include "geometry/sphere.h"
#include "lights/area_light.h"
#include "lights/environment_light.h"
#include "lights/ies.h"
#include "lights/light_sampler.h"
#include "lights/point_light.h"
#include "lights/shape_lights.h"
#include "lights/spot_light.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/label.h"
#include "materials/labeled_material.h"
#include "materials/lambertian.h"
#include "materials/mirror.h"
#include "scene/primitives.h"
#include "volumes/grid_volume.h"

#include <algorithm>
#include <functional>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <vector>

using namespace photon;

namespace {

bool hasVulkanDevice() {
    for (const DeviceInfo& d : enumerateDevices())
        if (d.usable && d.kind == DeviceKind::Vulkan) return true;
    return false;
}

// Süreç boyunca tek bir VulkanDevice paylaş: yazılım Vulkan'da (llvmpipe) SPIR-V boru
// hatları yalnızca bir kez JIT derlenir, testler arasında sahne setScene() ile değişir.
struct SharedVulkanHolder {
    std::unique_ptr<RenderDevice> dev;
    std::string err;
    bool attempted = false;
};

SharedVulkanHolder& vulkanHolder() {
    static SharedVulkanHolder h;
    return h;
}

class VulkanCleanupEnv : public ::testing::Environment {
public:
    void TearDown() override {
        vulkanHolder().dev.reset();
    }
};

RenderDevice* sharedVulkanDevice(std::string* errOut = nullptr) {
    static bool envRegistered = [] {
        ::testing::AddGlobalTestEnvironment(new VulkanCleanupEnv());
        return true;
    }();
    (void)envRegistered;
    auto& h = vulkanHolder();
    if (!h.attempted) {
        h.attempted = true;
        h.dev = createDevice("vulkan:0", &h.err);
    }
    if (errOut) *errOut = h.err;
    return h.dev.get();
}

std::shared_ptr<TriangleMesh> makeQuad(const Vec3f& p0, const Vec3f& p1, const Vec3f& p2, const Vec3f& p3,
                                       const Material* mat) {
    std::vector<Vec3f> verts = {p0, p1, p2, p3};
    Vec3f n = (p1 - p0).cross(p2 - p0).normalized();
    std::vector<Vec3f> norms = {n, n, n, n};
    std::vector<Vec2f> uvs = {Vec2f(0, 0), Vec2f(1, 0), Vec2f(1, 1), Vec2f(0, 1)};
    std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
    return std::make_shared<TriangleMesh>(std::move(verts), std::move(norms), std::move(uvs), std::move(idx), mat);
}

std::shared_ptr<Scene> buildParityScene() {
    auto scene = std::make_shared<Scene>();
    auto floorMat = std::make_shared<Lambertian>(Color3f(0.65f, 0.65f, 0.65f));
    auto boxMat = std::make_shared<DisneyMaterial>(Color3f(0.8f, 0.25f, 0.15f), 0.1f, 0.35f, 0.5f);
    auto metalMat = std::make_shared<DisneyMaterial>(Color3f(0.85f, 0.72f, 0.35f), 0.9f, 0.25f, 0.5f);
    scene->retainMaterial(floorMat);
    scene->retainMaterial(boxMat);
    scene->retainMaterial(metalMat);
    scene->setMaterialName(floorMat.get(), "FloorClay");
    scene->setMaterialName(boxMat.get(), "HeroPaint");
    scene->setMaterialName(metalMat.get(), "GoldMetal");

    auto floor = makeQuad(Vec3f(-4, 0, -4), Vec3f(-4, 0, 4), Vec3f(4, 0, 4), Vec3f(4, 0, -4), floorMat.get());
    scene->setShapeName(floor.get(), "Floor");
    scene->addShape(floor);

    auto cubeMesh = makePrimitiveMesh(PrimitiveKind::Cube);
    auto cubeInst = std::make_shared<MeshInstance>(
        cubeMesh, Transform::translate(Vec3f(-0.75f, 0.0f, 0.0f)), boxMat.get());
    scene->setShapeName(cubeInst.get(), "HeroCube");
    scene->tagShape(cubeInst.get(), 101);
    scene->addShape(cubeInst);

    auto sphere = std::make_shared<Sphere>(Vec3f(0.8f, 0.55f, 0.1f), 0.55f, metalMat.get());
    scene->setShapeName(sphere.get(), "GoldSphere");
    scene->tagShape(sphere.get(), 102);
    scene->addShape(sphere);

    auto key = std::make_shared<AreaLight>(
        Vec3f(-1.5f, 2.8f, 1.2f), Vec3f(1.4f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 1.4f),
        Color3f(12.0f, 11.0f, 10.0f));
    key->setLightGroup("Key");
    scene->addLight(key);

    auto env = std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.25f);
    env->setLightGroup("Env");
    scene->setEnvironment(env);
    scene->buildAccelerator();
    return scene;
}

Image renderOn(RenderDevice& dev, const Camera& cam, const RenderSettings& rs,
               AovFilms* aovs = nullptr, RenderPassFilms* passes = nullptr) {
    Film film(rs.width, rs.height);
    if (aovs) aovs->resize(rs.width, rs.height);
    if (passes) passes->resize(rs.width, rs.height);
    RenderTargets t{&film, aovs, passes};
    const SampleBatchResult r = dev.render(cam, rs, t, 0, rs.samplesPerPixel, nullptr);
    EXPECT_TRUE(r.completed);
    EXPECT_EQ(r.samplesTraced, static_cast<uint64_t>(rs.width) * rs.height * rs.samplesPerPixel);
    return film.resolve();
}

void verifyParity(const Image& a, const Image& b, double maxRelMeanDiff, double maxRelMse) {
    ASSERT_EQ(a.width(), b.width());
    ASSERT_EQ(a.height(), b.height());
    double sumA = 0.0, sumB = 0.0, sqDiff = 0.0, sqRef = 0.0;
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            const Color3f pa = a.getPixel(x, y);
            const Color3f pb = b.getPixel(x, y);
            ASSERT_TRUE(pa.isFinite()) << "NaN/Inf in image A at " << x << "," << y;
            ASSERT_TRUE(pb.isFinite()) << "NaN/Inf in image B at " << x << "," << y;
            for (int c = 0; c < 3; ++c) {
                sumA += pa[c];
                sumB += pb[c];
                const double d = static_cast<double>(pa[c]) - static_cast<double>(pb[c]);
                sqDiff += d * d;
                sqRef += static_cast<double>(pb[c]) * static_cast<double>(pb[c]);
            }
        }
    }
    const double relMean = std::abs(sumA - sumB) / std::max(sumB, 1e-6);
    const double relMse = sqDiff / std::max(sqRef, 1e-6);
    EXPECT_LT(relMean, maxRelMeanDiff) << "sumA=" << sumA << " sumB=" << sumB;
    EXPECT_LT(relMse, maxRelMse) << "relMse=" << relMse;
}

} // namespace

TEST(VulkanV2, RayQueryHardwareRtMatchesComputeAndCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    auto scene = buildParityScene();
    PerspectiveCamera cam(Vec3f(0.0f, 1.4f, 3.6f), Vec3f(0.0f, 0.45f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);
    RenderSettings rs;
    rs.width = 32;
    rs.height = 32;
    rs.samplesPerPixel = 32;
    rs.maxBounces = 4;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    auto cpu = createDevice("cpu");
    ASSERT_NE(cpu, nullptr);
    cpu->setScene(scene);
    Image imgCpu = renderOn(*cpu, cam, rs);

    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    gpu->setScene(scene);

    rs.gpuMode = GpuMode::Megakernel;
    Image imgCompute = renderOn(*gpu, cam, rs);

    rs.gpuMode = GpuMode::RayQuery;
    Image imgRt = renderOn(*gpu, cam, rs);

    verifyParity(imgCompute, imgCpu, 0.08, 0.08);
    verifyParity(imgRt, imgCpu, 0.08, 0.08);
    verifyParity(imgRt, imgCompute, 0.05, 0.05);
}

TEST(VulkanV2, WavefrontMatchesMegakernelAndCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    auto scene = buildParityScene();
    PerspectiveCamera cam(Vec3f(0.0f, 1.4f, 3.6f), Vec3f(0.0f, 0.45f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);
    RenderSettings rs;
    rs.width = 32;
    rs.height = 32;
    rs.samplesPerPixel = 24;
    rs.maxBounces = 4;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    auto cpu = createDevice("cpu");
    cpu->setScene(scene);
    Image imgCpu = renderOn(*cpu, cam, rs);

    auto* gpu = sharedVulkanDevice();
    ASSERT_NE(gpu, nullptr);
    gpu->setScene(scene);

    rs.gpuMode = GpuMode::Megakernel;
    Image imgMega = renderOn(*gpu, cam, rs);

    rs.gpuMode = GpuMode::Wavefront;
    Image imgWf = renderOn(*gpu, cam, rs);

    verifyParity(imgWf, imgCpu, 0.08, 0.08);
    verifyParity(imgWf, imgMega, 0.05, 0.05);
}

TEST(VulkanV2, HybridMatchesCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    auto scene = buildParityScene();
    PerspectiveCamera cam(Vec3f(0.0f, 1.4f, 3.6f), Vec3f(0.0f, 0.45f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);
    RenderSettings rs;
    rs.width = 24;
    rs.height = 24;
    rs.samplesPerPixel = 24;
    rs.maxBounces = 4;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    auto cpu = createDevice("cpu");
    cpu->setScene(scene);
    Image imgCpu = renderOn(*cpu, cam, rs);

    std::string err;
    auto hybrid = createDevice("hybrid", &err);
    ASSERT_NE(hybrid, nullptr) << err;
    EXPECT_EQ(hybrid->info().kind, DeviceKind::Hybrid);
    hybrid->setScene(scene);

    AovFilms aovs;
    RenderPassFilms passes;
    Image imgHyb = renderOn(*hybrid, cam, rs, &aovs, &passes);

    verifyParity(imgHyb, imgCpu, 0.08, 0.08);
    EXPECT_EQ(passes.lightGroups.size(), 2u);
    EXPECT_FALSE(passes.cryptoObject.manifest().empty());
}

TEST(VulkanV2, GpuVisibilityLightLinkMotionBlurLightGroupsCryptoMatchCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    // 1. Light Linking + Ray Visibility + Light Groups + Cryptomatte GPU doğrulaması
    auto scene = std::make_shared<Scene>();
    auto whiteMat = std::make_shared<Lambertian>(Color3f(0.8f, 0.8f, 0.8f));
    auto mirrorMat = std::make_shared<Mirror>(Color3f(0.95f, 0.95f, 0.95f));
    scene->retainMaterial(whiteMat);
    scene->retainMaterial(mirrorMat);
    scene->setMaterialName(whiteMat.get(), "WhiteClay");
    scene->setMaterialName(mirrorMat.get(), "ChromeMirror");

    auto leftSphere = std::make_shared<Sphere>(Vec3f(-1.0f, 0.0f, 0.0f), 0.6f, whiteMat.get());
    auto rightSphere = std::make_shared<Sphere>(Vec3f(1.0f, 0.0f, 0.0f), 0.6f, whiteMat.get());
    // Kameraya görünmez (yalnız yansımada) orta kutu
    auto ghostCubeMesh = makePrimitiveMesh(PrimitiveKind::Cube);
    auto ghostCube = std::make_shared<MeshInstance>(
        ghostCubeMesh, Transform::translate(Vec3f(0.0f, -0.175f, 0.5f)) * Transform::scale(Vec3f(0.35f)), whiteMat.get());
    ghostCube->setVisibilityMask(VisAll & ~VisCamera);

    scene->tagShape(leftSphere.get(), 11);
    scene->setShapeName(leftSphere.get(), "LeftSphere");
    scene->tagShape(rightSphere.get(), 22);
    scene->setShapeName(rightSphere.get(), "RightSphere");
    scene->tagShape(ghostCube.get(), 33);
    scene->setShapeName(ghostCube.get(), "GhostCube");
    scene->addShape(leftSphere);
    scene->addShape(rightSphere);
    scene->addShape(ghostCube);

    // Kırmızı ışık yalnız LeftSphere'e (uid=11) bağlı, Key grubunda
    auto redLight = std::make_shared<AreaLight>(
        Vec3f(-1.6f, 2.0f, 1.5f), Vec3f(1.2f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 1.2f),
        Color3f(25.0f, 0.0f, 0.0f));
    redLight->setVisibleToCamera(false);
    redLight->setLightGroup("Key");
    LightLinkSet llRed;
    llRed.mode = LightLinkSet::Mode::Include;
    llRed.nodeUids = {11};
    redLight->setLightLink(llRed);
    scene->addLight(redLight);

    // Mavi ışık yalnız RightSphere'e (uid=22) bağlı, Rim grubunda
    auto blueLight = std::make_shared<AreaLight>(
        Vec3f(0.4f, 2.0f, 1.5f), Vec3f(1.2f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 1.2f),
        Color3f(0.0f, 0.0f, 25.0f));
    blueLight->setVisibleToCamera(false);
    blueLight->setLightGroup("Rim");
    LightLinkSet llBlue;
    llBlue.mode = LightLinkSet::Mode::Include;
    llBlue.nodeUids = {22};
    blueLight->setLightLink(llBlue);
    scene->addLight(blueLight);
    scene->buildAccelerator();

    PerspectiveCamera cam(Vec3f(0.0f, 0.0f, 4.5f), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);
    RenderSettings rs;
    rs.width = 32;
    rs.height = 32;
    rs.samplesPerPixel = 24;
    rs.maxBounces = 3;
    rs.denoiseEnabled = false;
    rs.gpuMode = GpuMode::RayQuery;

    auto* gpu = sharedVulkanDevice();
    ASSERT_NE(gpu, nullptr);
    gpu->setScene(scene);

    AovFilms aovs;
    RenderPassFilms passes;
    Image beauty = renderOn(*gpu, cam, rs, &aovs, &passes);

    // GhostCube (merkez x=16, y=16) kameraya görünmez olmalı → siyah / alpha 0
    EXPECT_LT(beauty.getPixel(16, 16).luminance(), 1e-4f);

    // Sol küre (x=7, y=16): yalnız kırmızı ışık (Key)
    const Color3f leftPx = beauty.getPixel(7, 16);
    EXPECT_GT(leftPx.r, 0.1f);
    EXPECT_LT(leftPx.b, 0.01f);

    // Sağ küre (x=24, y=16): yalnız mavi ışık (Rim)
    const Color3f rightPx = beauty.getPixel(24, 16);
    EXPECT_GT(rightPx.b, 0.1f);
    EXPECT_LT(rightPx.r, 0.01f);

    // GPU Light Groups: Σ LG_g == Beauty
    ASSERT_EQ(passes.lightGroups.size(), 2u);
    Image lg0 = passes.lightGroups[0].second.resolve();
    Image lg1 = passes.lightGroups[1].second.resolve();
    float maxLgDiff = 0.0f;
    for (int y = 0; y < rs.height; ++y)
        for (int x = 0; x < rs.width; ++x) {
            const Color3f b = beauty.getPixel(x, y);
            const Color3f s = lg0.getPixel(x, y) + lg1.getPixel(x, y);
            maxLgDiff = std::max({maxLgDiff, std::abs(b.r - s.r), std::abs(b.g - s.g), std::abs(b.b - s.b)});
        }
    EXPECT_LT(maxLgDiff, 1e-3f);

    // GPU Cryptomatte: LeftSphere ve RightSphere kimlikleri doğru ve manifest dolu
    const auto leftRanks = passes.cryptoObject.pixelRanks(7, 16);
    ASSERT_FALSE(leftRanks.empty());
    EXPECT_FLOAT_EQ(leftRanks[0].first, cryptoNameToFloat("LeftSphere"));
    EXPECT_NEAR(leftRanks[0].second, 1.0f, 1e-3f);
    const auto rightRanks = passes.cryptoObject.pixelRanks(24, 16);
    ASSERT_FALSE(rightRanks.empty());
    EXPECT_FLOAT_EQ(rightRanks[0].first, cryptoNameToFloat("RightSphere"));
    EXPECT_NE(passes.cryptoObject.manifestJson().find("\"LeftSphere\""), std::string::npos);

    // 2. GPU Nesne Hareket Bulanıklığı (Motion Blur)
    auto mbScene = std::make_shared<Scene>();
    auto emitMat = std::make_shared<Lambertian>(Color3f(0.0f), Color3f(2.0f, 2.0f, 2.0f));
    mbScene->retainMaterial(emitMat);
    auto cube = makePrimitiveMesh(PrimitiveKind::Cube);
    auto moving = std::make_shared<MeshInstance>(
        cube, Transform::translate(Vec3f(-1.2f, -0.2f, 0.0f)) * Transform::scale(Vec3f(0.4f)), emitMat.get());
    moving->setMotionTransform(Transform::translate(Vec3f(1.2f, -0.2f, 0.0f)) * Transform::scale(Vec3f(0.4f)));
    mbScene->addShape(moving);
    mbScene->buildAccelerator();

    RenderSettings mbRs = rs;
    mbRs.motionBlur = true;
    mbRs.samplesPerPixel = 64;
    mbRs.maxBounces = 1;
    mbRs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    gpu->setScene(mbScene);
    Image mbGpu = renderOn(*gpu, cam, mbRs);

    auto cpu = createDevice("cpu");
    cpu->setScene(mbScene);
    Image mbCpu = renderOn(*cpu, cam, mbRs);

    // Merkezde (x=16, y=16) yatay hareket izi görünmeli ve GPU-CPU uyumlu olmalı
    EXPECT_GT(mbGpu.getPixel(16, 16).luminance(), 0.1f);
    verifyParity(mbGpu, mbCpu, 0.10, 0.10);
}

TEST(VulkanV2, IncrementalMaterialAndLightUpdate) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    auto scene = std::make_shared<Scene>();
    auto mat = std::make_shared<DisneyMaterial>(Color3f(0.9f, 0.05f, 0.05f), 0.0f, 0.5f, 0.5f);
    scene->retainMaterial(mat);
    auto cubeMesh = makePrimitiveMesh(PrimitiveKind::Cube);
    auto inst = std::make_shared<MeshInstance>(
        cubeMesh, Transform::translate(Vec3f(0.0f, -0.6f, 0.0f)) * Transform::scale(Vec3f(1.2f)), mat.get());
    scene->addShape(inst);

    auto light = std::make_shared<AreaLight>(
        Vec3f(-1.0f, 2.5f, 2.0f), Vec3f(2.0f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 1.5f),
        Color3f(10.0f, 10.0f, 10.0f));
    light->setVisibleToCamera(false);
    scene->addLight(light);
    scene->buildAccelerator();

    std::string err;
    auto* dev = sharedVulkanDevice(&err);
    ASSERT_NE(dev, nullptr) << err;
    auto* vkDev = dynamic_cast<VulkanDevice*>(dev);
    ASSERT_NE(vkDev, nullptr);

    PerspectiveCamera cam(Vec3f(0.0f, 0.5f, 3.5f), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);
    RenderSettings rs;
    rs.width = 16;
    rs.height = 16;
    rs.samplesPerPixel = 16;
    rs.maxBounces = 2;
    rs.denoiseEnabled = false;

    vkDev->setScene(scene);
    const VulkanUploadStats s0 = vkDev->uploadStats();
    Image imgRed = renderOn(*vkDev, cam, rs);
    const Color3f cRed = imgRed.getPixel(8, 8);
    EXPECT_GT(cRed.r, cRed.g * 3.0f);

    // 1. Artımlı malzeme güncellemesi: BLAS/TLAS yeniden kurulmadan kırmızı → yeşil
    mat->setBaseColor(Color3f(0.05f, 0.9f, 0.05f));
    vkDev->updateScene(scene, SceneUpdateKind::Materials);
    const VulkanUploadStats s1 = vkDev->uploadStats();
    EXPECT_EQ(s1.materialUpdates, s0.materialUpdates + 1);
    EXPECT_EQ(s1.blasBuilds, s0.blasBuilds);
    EXPECT_EQ(s1.tlasBuilds, s0.tlasBuilds);

    Image imgGreen = renderOn(*vkDev, cam, rs);
    const Color3f cGreen = imgGreen.getPixel(8, 8);
    EXPECT_GT(cGreen.g, cGreen.r * 3.0f);

    // 2. Artımlı ışık güncellemesi: parlaklık 4× artar, BLAS/TLAS değişmez
    light->setRadiance(Color3f(40.0f, 40.0f, 40.0f));
    vkDev->updateScene(scene, SceneUpdateKind::Lights);
    const VulkanUploadStats s2 = vkDev->uploadStats();
    EXPECT_EQ(s2.lightUpdates, s1.lightUpdates + 1);
    EXPECT_EQ(s2.blasBuilds, s0.blasBuilds);
    EXPECT_EQ(s2.tlasBuilds, s0.tlasBuilds);

    Image imgBright = renderOn(*vkDev, cam, rs);
    EXPECT_GT(imgBright.getPixel(8, 8).g, cGreen.g * 2.5f);

    // 3. Artımlı dönüşüm güncellemesi: önbellekli BLAS korunur, yalnız TLAS yeniden kurulur
    vkDev->updateScene(scene, SceneUpdateKind::Transforms);
    const VulkanUploadStats s3 = vkDev->uploadStats();
    EXPECT_EQ(s3.transformUpdates, s2.transformUpdates + 1);
    EXPECT_EQ(s3.blasBuilds, s0.blasBuilds);
    if (vkDev->hasRayQuery()) EXPECT_EQ(s3.tlasBuilds, s0.tlasBuilds + 1);
}

// Kaydırılmış, döndürülmüş ve U/V'si ayrı tekrarlanan doku: taban rengi ve normal haritası GPU'da
// CPU'dakiyle aynı yere düşmeli (iki kod aynı matrisi ayrı ayrı uygular). UV ve kutu eşleme.
TEST(VulkanV2, TexturePlacementMatchesCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";
    auto albedo = std::make_shared<Image>(8, 8);
    auto normal = std::make_shared<Image>(1, 1);
    normal->setPixel(0, 0, Color3f(0.8f, 0.5f, 0.9f)); // görüntüde sağa yatık: dönmezse yandan gelen ışıkta parlaklık değişir
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            albedo->setPixel(x, y, Color3f(0.1f + 0.1f * static_cast<float>(x), 0.1f + 0.1f * static_cast<float>(y),
                                           (x < 3 && y < 2) ? 0.9f : 0.1f));
    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    const std::unique_ptr<RenderDevice> cpu = createDevice("cpu", &err);
    ASSERT_NE(cpu, nullptr) << err;
    for (const auto mapping : {DisneyMaterial::TextureMapping::UV, DisneyMaterial::TextureMapping::Box}) {
        auto mat = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.6f, 0.5f);
        mat->setAlbedoImage(albedo);
        mat->setNormalImage(normal);
        mat->setTextureMapping(mapping);
        mat->setTextureScale(1.3f);
        TexturePlacement p;
        p.offset = Vec2f(0.17f, -0.08f);
        p.rotation = 70.0f;
        p.stretch = 1.6f;
        mat->setTexturePlacement(p);
        auto scene = std::make_shared<Scene>();
        scene->retainMaterial(mat);
        scene->addShape(makeQuad(Vec3f(-1, -1, 0), Vec3f(1, -1, 0), Vec3f(1, 1, 0), Vec3f(-1, 1, 0), mat.get()));
        // Sağdan, yüzeye yatık gelen ışık: normalin yönü parlaklığı doğrudan belirler.
        scene->addLight(std::make_shared<AreaLight>(Vec3f(4.0f, -0.5f, 1.0f), Vec3f(0.0f, 1.0f, 0.0f), Vec3f(0.0f, 0.0f, 1.0f),
                                                    Color3f(40.0f)));
        scene->buildAccelerator();
        PerspectiveCamera cam(Vec3f(0, 0, 2.6f), Vec3f(0, 0, 0), Vec3f(0, 1, 0), 40.0f, 1.0f);
        RenderSettings rs;
        rs.width = rs.height = 48;
        rs.samplesPerPixel = 32;
        rs.maxBounces = 1;
        rs.denoiseEnabled = false;
        AovFilms a, b;
        cpu->setScene(scene);
        const Image cpuImg = renderOn(*cpu, cam, rs, &a);
        gpu->setScene(scene);
        const Image gpuImg = renderOn(*gpu, cam, rs, &b);
        verifyParity(b.albedo.resolve(), a.albedo.resolve(), 0.01, 2e-3);
        verifyParity(gpuImg, cpuImg, 0.02, 0.02);
    }
}

// PBR iş akışlarının tamamı (kanal aralığı, ton, DirectX normali, kabartma, AO, vernik, geçirgenlik, yüzey altı,
// kumaş rengi, anizotropi, Specular/Glossiness) GPU'da CPU'dakiyle aynı yüzeyi vermeli: iki kod ayrı yazılıdır.
TEST(VulkanV2, PbrMapsMatchCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "photon_pbr_gpu";
    fs::create_directories(dir);
    auto file = [&](const char* name, auto&& pixel) {
        std::vector<uint8_t> px(16 * 16 * 4);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) pixel(static_cast<float>(x) / 15.0f, static_cast<float>(y) / 15.0f, &px[static_cast<size_t>(y * 16 + x) * 4]);
        const std::string p = (dir / name).string();
        EXPECT_TRUE(saveRGBA8PNG(px.data(), 16, 16, p, false));
        return p;
    };
    auto b = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    const std::string packed = file("packed.png", [&](float x, float y, uint8_t* o) {
        o[0] = b(0.3f + 0.7f * x), o[1] = b(0.2f + 0.6f * y), o[2] = b(x * y), o[3] = b(1.0f - 0.5f * x);
    });
    const std::string color = file("color.png", [&](float x, float y, uint8_t* o) { o[0] = b(0.2f + 0.7f * x), o[1] = b(0.8f - 0.6f * y), o[2] = b(0.4f), o[3] = 255; });
    const std::string normal = file("normal.png", [&](float x, float, uint8_t* o) { o[0] = b(0.4f + 0.2f * x), o[1] = b(0.7f), o[2] = b(0.93f), o[3] = 255; });
    const std::string height = file("height.png", [&](float x, float y, uint8_t* o) {
        o[0] = o[1] = o[2] = b(0.5f + 0.5f * std::sin(x * 6.0f) * std::cos(y * 5.0f)), o[3] = 255;
    });
    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    const std::unique_ptr<RenderDevice> cpu = createDevice("cpu", &err);
    ASSERT_NE(cpu, nullptr) << err;

    auto metalRough = [&](DisneyMaterial& d, PbrMaps& m) {
        d.setAlbedoMap(color);
        d.setRoughnessMap(packed);
        d.setMetalnessMap(packed);
        d.setNormalMap(normal);
        m.tint = Color3f(0.9f, 0.7f, 1.0f);
        m.roughnessChannel = MapChannel::A;
        m.roughnessMin = 0.9f;
        m.roughnessMax = 0.3f;
        m.metalnessMax = 0.6f;
        m.normalDirectX = true;
        m.normalStrength = 1.4f;
        m.ao = {packed, MapChannel::Auto, false};
        m.aoStrength = 0.7f;
    };
    struct Case {
        const char* name;
        std::function<void(DisneyMaterial&, PbrMaps&)> setup;
    };
    const Case cases[] = {
        {"metal_puruzluluk", metalRough},
        {"kutu_esleme", [&](DisneyMaterial& d, PbrMaps& m) { metalRough(d, m); d.setTextureMapping(DisneyMaterial::TextureMapping::Box); }},
        {"specular_glossiness", [&](DisneyMaterial& d, PbrMaps& m) {
             d.setAlbedoMap(color);
             d.setRoughnessMap(packed);
             m.specGloss = true;
             m.specularFactor = Color3f(0.9f, 0.8f, 0.5f);
             m.specularColorMap = packed;
             m.roughnessMin = 1.0f;
             m.roughnessMax = 0.2f;
         }},
        {"kabartma_ve_katmanlar", [&](DisneyMaterial& d, PbrMaps& m) {
             d.setClearCoat(1.0f);
             d.setClearCoatRoughness(0.6f);
             d.setSheen(0.8f);
             d.setAnisotropy(0.9f);
             m.bump.path = height;
             m.bumpStrength = 3.0f;
             m.coat = {packed, MapChannel::R, true};
             m.coatRoughness = {packed, MapChannel::G, false};
             m.specular = {packed, MapChannel::B, false};
             m.anisotropy = {packed, MapChannel::R, false};
             m.sheenColorMap = color;
         }},
        {"gecirgenlik", [&](DisneyMaterial& d, PbrMaps& m) {
             d.setSpecularTransmission(1.0f);
             m.transmission = {packed, MapChannel::B, false};
         }},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        auto mat = std::make_shared<DisneyMaterial>(Color3f(0.7f, 0.6f, 0.5f), 0.0f, 0.5f, 0.5f);
        PbrMaps maps;
        c.setup(*mat, maps);
        mat->setPbrMaps(maps);
        auto scene = std::make_shared<Scene>();
        scene->retainMaterial(mat);
        scene->addShape(makeQuad(Vec3f(-1, -1, 0), Vec3f(1, -1, 0), Vec3f(1, 1, 0), Vec3f(-1, 1, 0), mat.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.0f, 0.5f), 0.45f, mat.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(2.5f, 1.0f, 1.0f), Vec3f(0.0f, 1.5f, 0.0f), Vec3f(0.0f, 0.0f, 1.5f), Color3f(12.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.4f));
        scene->buildAccelerator();
        PerspectiveCamera cam(Vec3f(0, 0, 3.4f), Vec3f(0, 0, 0), Vec3f(0, 1, 0), 36.0f, 1.0f);
        RenderSettings rs;
        rs.width = rs.height = 40;
        rs.samplesPerPixel = 128;
        rs.maxBounces = 3;
        rs.denoiseEnabled = false;
        AovFilms a, g;
        cpu->setScene(scene);
        const Image cpuImg = renderOn(*cpu, cam, rs, &a);
        gpu->setScene(scene);
        const Image gpuImg = renderOn(*gpu, cam, rs, &g);
        verifyParity(g.albedo.resolve(), a.albedo.resolve(), 0.01, 3e-3);
        verifyParity(g.normal.resolve(), a.normal.resolve(), 0.02, 3e-3);
        verifyParity(gpuImg, cpuImg, 0.03, 0.04);
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// Disk, küre ve tüp ışıkları ile tek yüzlü dikdörtgen: analitik şekillerin GPU kesişimi (ikincil
// BVH), yeni ışık türlerinin örneklemesi/pdf'i ve tek yüzlü yayım CPU ile aynı görüntüyü vermeli.
// Yukarı bakan tek yüzlü panel sahneyi aydınlatmamalı; kamera görünür ışıkları doğrudan görür.
TEST(VulkanV2, ShapeLightsAndOneSidedMatchCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    auto scene = std::make_shared<Scene>();
    auto floorMat = std::make_shared<Lambertian>(Color3f(0.7f, 0.7f, 0.7f));
    auto ballMat = std::make_shared<DisneyMaterial>(Color3f(0.2f, 0.4f, 0.8f), 0.0f, 0.3f, 0.5f);
    scene->retainMaterial(floorMat);
    scene->retainMaterial(ballMat);
    scene->addShape(makeQuad(Vec3f(-4, 0, -4), Vec3f(-4, 0, 4), Vec3f(4, 0, 4), Vec3f(4, 0, -4), floorMat.get()));
    scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.5f, 0.0f), 0.5f, ballMat.get()));

    // Aşağı bakan tek yüzlü elips disk (sol üst) ve aşağı bakan tek yüzlü dikdörtgen (sağ üst).
    auto disk = std::make_shared<DiskLight>(Vec3f(-1.2f, 2.2f, 0.5f), Vec3f(0.6f, 0.0f, 0.0f),
                                            Vec3f(0.0f, -0.15f, 0.35f), Color3f(9.0f, 8.0f, 7.0f), false);
    scene->addLight(disk);
    auto rect = std::make_shared<AreaLight>(Vec3f(0.8f, 2.4f, -0.4f), Vec3f(0.9f, 0.0f, 0.0f),
                                            Vec3f(0.0f, 0.0f, 0.9f), Color3f(6.0f, 6.0f, 8.0f), false);
    scene->addLight(rect);
    // Yukarı bakan tek yüzlü panel: sahneye hiç ışık vermez (iki yüzlü olsaydı zemini yakardı).
    auto away = std::make_shared<AreaLight>(Vec3f(-0.5f, 1.6f, 1.2f), Vec3f(0.0f, 0.0f, 0.8f),
                                            Vec3f(1.0f, 0.0f, 0.0f), Color3f(40.0f), false);
    ASSERT_GT(away->normal().y, 0.99f);
    scene->addLight(away);
    // Kameranın gördüğü küre ve tüp ışıkları.
    auto bulb = std::make_shared<SphereLight>(Vec3f(1.3f, 0.9f, 0.8f), 0.2f, Color3f(20.0f, 14.0f, 8.0f));
    bulb->setVisibleToCamera(true);
    scene->addLight(bulb);
    auto tube = std::make_shared<CylinderLight>(Vec3f(-0.4f, 1.4f, -1.0f), Vec3f(0.9f, 0.2f, 0.0f), 0.06f,
                                                Color3f(30.0f, 30.0f, 40.0f));
    tube->setVisibleToCamera(true);
    scene->addLight(tube);
    scene->buildAccelerator();

    PerspectiveCamera cam(Vec3f(0.0f, 1.6f, 4.0f), Vec3f(0.0f, 0.7f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 45.0f, 1.0f);
    RenderSettings rs;
    rs.width = 32;
    rs.height = 32;
    rs.samplesPerPixel = 64;
    rs.maxBounces = 3;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    auto cpu = createDevice("cpu");
    ASSERT_NE(cpu, nullptr);
    cpu->setScene(scene);
    Image imgCpu = renderOn(*cpu, cam, rs);

    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    gpu->setScene(scene);

    rs.gpuMode = GpuMode::Megakernel;
    Image imgMega = renderOn(*gpu, cam, rs);
    verifyParity(imgMega, imgCpu, 0.06, 0.08);

    rs.gpuMode = GpuMode::Wavefront;
    Image imgWf = renderOn(*gpu, cam, rs);
    verifyParity(imgWf, imgCpu, 0.06, 0.08);

    auto* vkDev = dynamic_cast<VulkanDevice*>(gpu);
    if (vkDev && vkDev->hasRayQuery()) {
        rs.gpuMode = GpuMode::RayQuery;
        Image imgRt = renderOn(*gpu, cam, rs);
        verifyParity(imgRt, imgCpu, 0.06, 0.08);
    }
}

// Disney/OpenPBR lobları: GPU'daki GLSL BSDF, CPU DisneyMaterial ile aynı model (EON difüz, F82, çoklu
// saçılma, Kulla–Conty katmanları, Charlie sheen, specular ağırlığı). Ortam + alan ışığı altında kareyi
// dolduran küre, her yapılandırma ayrı. Eski GLSL modelde fark %27'ye (pürüzlü metal) çıkıyordu; şimdi
// 1024 örnekte her durumda %0,5'in altında, 128 örnekteki sapma gürültüdür.
TEST(VulkanV2, DisneyLobesMatchCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    struct Case {
        const char* name;
        std::function<void(DisneyMaterial&)> setup;
        double maxRelMse = 0.012;
    };
    const std::vector<Case> cases = {
        {"plastic", [](DisneyMaterial&) {}},
        {"specular0", [](DisneyMaterial& m) { m.setSpecular(0.0f); }},
        {"specular025", [](DisneyMaterial& m) { m.setSpecular(0.25f); }},
        {"specular1", [](DisneyMaterial& m) { m.setSpecular(1.0f); }},
        {"ior2", [](DisneyMaterial& m) { m.setIor(2.0f); }},
        {"glossy", [](DisneyMaterial& m) { m.setRoughness(0.15f); }},
        {"metal", [](DisneyMaterial& m) { m.setMetallic(1.0f); m.setRoughness(0.35f); }},
        {"roughMetal", [](DisneyMaterial& m) { m.setMetallic(1.0f); m.setRoughness(0.8f); }},
        {"edgeTint", [](DisneyMaterial& m) { m.setMetallic(1.0f); m.setRoughness(0.3f); m.setEdgeTint(Color3f(0.2f, 0.9f, 0.4f)); }},
        {"eon", [](DisneyMaterial& m) { m.setDiffuseRoughness(1.0f); }},
        {"sheen", [](DisneyMaterial& m) { m.setSheen(1.0f); m.setSheenRoughness(0.4f); }},
        {"coat", [](DisneyMaterial& m) { m.setClearCoat(1.0f); m.setClearCoatRoughness(0.1f); }},
        {"glass", [](DisneyMaterial& m) { m.setSpecularTransmission(1.0f); m.setRoughness(0.2f); }, 0.05},
        {"diffuseTransmission", [](DisneyMaterial& m) { m.setDiffuseTransmission(0.6f); }},
        {"layered", [](DisneyMaterial& m) {
             m.setMetallic(0.5f); m.setRoughness(0.4f); m.setSpecular(0.3f); m.setSheen(0.5f);
             m.setSheenColor(Color3f(0.3f, 0.6f, 1.0f)); m.setClearCoat(0.7f); m.setClearCoatRoughness(0.25f);
             m.setCoatTint(Color3f(1.0f, 0.85f, 0.7f)); m.setDiffuseRoughness(0.5f);
         }},
    };

    PerspectiveCamera cam(Vec3f(0.0f, 0.0f, 3.2f), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 30.0f, 1.0f);
    RenderSettings rs;
    rs.width = 24;
    rs.height = 24;
    rs.samplesPerPixel = 128;
    rs.maxBounces = 8;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    auto cpu = createDevice("cpu");
    ASSERT_NE(cpu, nullptr);

    for (const Case& c : cases) {
        SCOPED_TRACE(c.name);
        auto scene = std::make_shared<Scene>();
        auto mat = std::make_shared<DisneyMaterial>(Color3f(0.75f, 0.35f, 0.2f), 0.0f, 0.5f, 0.5f);
        c.setup(*mat);
        scene->retainMaterial(mat);
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f), 1.0f, mat.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-2.5f, 2.0f, 1.0f), Vec3f(1.0f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.0f), Color3f(8.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.5f));
        scene->buildAccelerator();

        cpu->setScene(scene);
        Image imgCpu = renderOn(*cpu, cam, rs);
        gpu->setScene(scene);
        rs.gpuMode = GpuMode::Megakernel;
        Image imgGpu = renderOn(*gpu, cam, rs);
        double sumA = 0, sumB = 0, sq = 0, sr = 0;
        for (int y = 0; y < imgCpu.height(); ++y)
            for (int x = 0; x < imgCpu.width(); ++x)
                for (int k = 0; k < 3; ++k) {
                    const double a = imgGpu.getPixel(x, y)[k], b = imgCpu.getPixel(x, y)[k];
                    sumA += a; sumB += b; sq += (a - b) * (a - b); sr += b * b;
                }
        EXPECT_NEAR(sumA / sumB, 1.0, 0.02);
        EXPECT_LT(sq / sr, c.maxRelMse);
    }
}

// Principled cam GPU çekirdeklerinde de mikro-yüzey Fresnel'ine orantılı örneklenir ve Rus ruleti
// camın içindeki yolu radyans ölçeklemesi (1/η²) yüzünden öldürmez (CPU: disney.cpp sampleGlassLobe,
// path_tracer.cpp russianRoulette). Beyaz fırında soğurmasız cam küre: her piksel ≈ 1 olmalı.
// Sabit %50/%50 lob seçiminde tam iç yansıma zincirleri 2^k ağırlık üretir; az örnekte pikseller
// 1'in çok üstüne sıçrar ve görüntü CPU'dan belirgin biçimde gürültülü olur.
TEST(VulkanV2, PrincipledGlassFurnaceIsBoundedLikeCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    PerspectiveCamera cam(Vec3f(0.0f, 0.0f, 3.2f), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 30.0f, 1.0f);
    RenderSettings rs;
    rs.width = 24;
    rs.height = 24;
    rs.samplesPerPixel = 32;
    rs.maxBounces = 32;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    auto cpu = createDevice("cpu");
    ASSERT_NE(cpu, nullptr);

    for (float roughness : {0.05f, 0.3f}) {
        SCOPED_TRACE(roughness);
        auto scene = std::make_shared<Scene>();
        auto mat = std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, roughness, 0.5f);
        mat->setSpecularTransmission(1.0f);
        mat->setIor(1.5f);
        scene->retainMaterial(mat);
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f), 1.0f, mat.get()));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 1.0f));
        scene->buildAccelerator();

        auto stats = [](const Image& img, double& mean, double& maxPix, double& var) {
            double s = 0.0, s2 = 0.0;
            maxPix = 0.0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x) {
                    const double v = img.getPixel(x, y).g;
                    s += v;
                    s2 += v * v;
                    maxPix = std::max(maxPix, v);
                }
            const double n = static_cast<double>(img.width()) * img.height();
            mean = s / n;
            var = s2 / n - mean * mean;
        };
        cpu->setScene(scene);
        double cMean, cMax, cVar;
        stats(renderOn(*cpu, cam, rs), cMean, cMax, cVar);
        gpu->setScene(scene);
        for (GpuMode mode : {GpuMode::Megakernel, GpuMode::Wavefront}) {
            rs.gpuMode = mode;
            double gMean, gMax, gVar;
            stats(renderOn(*gpu, cam, rs), gMean, gMax, gVar);
            std::printf("  cam fırını r=%.2f %s: GPU ortalama %.4f en büyük %.3f varyans %.5f | CPU %.4f %.3f %.5f\n", roughness,
                        mode == GpuMode::Megakernel ? "megakernel" : "wavefront", gMean, gMax, gVar, cMean, cMax, cVar);
            // Düzeltmeden önce: GPU varyansı 0.016–0.019 (CPU 0.00002–0.0007), en büyük piksel
            // CPU'nun 1.7–2.3 katı, pürüzlü camda ortalama %2.5 düşük.
            EXPECT_NEAR(gMean, cMean, 0.02 * cMean);
            EXPECT_LT(gMax, 1.3 * cMax);
            EXPECT_LT(gVar, 3.0 * cVar + 2e-4);
        }
    }
}

// ── Aşama 1: GPU Malzeme / Hacim / Etiket / Mavi Gürültü Eşliği ve CPU Hız Testleri ──

// GPU yalnız doğru ortalamayı değil, CPU'ya yakın gürültüyü de vermeli: ortam önem örneklemesi, güneş
// konisi, noktaya özel ışık seçimi ve ışık BVH'si (pt_lights.glsl). Bunlar yokken HDRI'li sahnede GPU
// aynı örnekte CPU'nun ~15 katı gürültülüydü ve ortalama testleri bunu görmüyordu.
TEST(VulkanV2, LightSamplingNoiseMatchesCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";
    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    auto cpu = createDevice("cpu");
    ASSERT_NE(cpu, nullptr);

    auto makeScene = [](bool sun, int ledCount) {
        auto scene = std::make_shared<Scene>();
        auto clay = std::make_shared<Lambertian>(Color3f(0.6f));
        auto paint = std::make_shared<DisneyMaterial>(Color3f(0.7f, 0.2f, 0.15f), 0.0f, 0.4f, 0.5f);
        scene->retainMaterial(clay);
        scene->retainMaterial(paint);
        scene->addShape(makeQuad(Vec3f(-4, -0.6f, -4), Vec3f(-4, -0.6f, 4), Vec3f(4, -0.6f, 4), Vec3f(4, -0.6f, -4), clay.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.0f, 0.0f), 0.6f, paint.get()));
        if (ledCount > 0) {
            for (int i = 0; i < ledCount; ++i) {
                const float a = TWO_PI * static_cast<float>(i) / static_cast<float>(ledCount);
                scene->addLight(std::make_shared<PointLight>(Vec3f(2.0f * std::cos(a), 0.2f + 0.02f * static_cast<float>(i), 2.0f * std::sin(a)),
                                                             Color3f(i % 5 == 0 ? 1.2f : 0.05f)));
            }
        } else {
            // Sönük gök + katı açısı küçük, çok parlak bir pencere
            auto hdr = std::make_shared<Image>(128, 64);
            for (int y = 0; y < 64; ++y)
                for (int x = 0; x < 128; ++x)
                    hdr->setPixel(x, y, x >= 20 && x < 26 && y >= 14 && y < 20 ? Color3f(220.0f, 200.0f, 170.0f) : Color3f(0.15f, 0.2f, 0.3f));
            auto env = std::make_shared<EnvironmentLight>(hdr, 0.4f, 1.0f);
            if (sun) env->setSun(Vec3f(0.5f, 0.7f, 0.4f), std::cos(0.005f), Color3f(20000.0f));
            scene->setEnvironment(env);
        }
        scene->buildAccelerator();
        return scene;
    };

    PerspectiveCamera cam(Vec3f(0.0f, 1.1f, 3.4f), Vec3f(0.0f, -0.1f, 0.0f), Vec3f(0, 1, 0), 38.0f, 1.0f);
    RenderSettings rs;
    rs.width = rs.height = 32;
    rs.maxBounces = 3;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f}; // desen: mavi gürültü (GPU'nun da uyguladığı)
    auto relMse = [](const Image& a, const Image& ref) {
        double e = 0.0;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x)
                for (int c = 0; c < 3; ++c) {
                    const double r = ref.getPixel(x, y)[c], d = a.getPixel(x, y)[c] - r;
                    e += d * d / (r * r + 0.01);
                }
        return e / (3.0 * a.width() * a.height());
    };

    struct Case { const char* name; bool sun; int leds; };
    for (const Case& cs : {Case{"hdri_pencere", false, 0}, Case{"hdri_gunes", true, 0}, Case{"isik_bvh_60", false, 60}}) {
        SCOPED_TRACE(cs.name);
        auto scene = makeScene(cs.sun, cs.leds);
        ASSERT_EQ(scene->lightSampler().usesBvh(), cs.leds > LightSampler::kMaxExhaustive);
        cpu->setScene(scene);
        gpu->setScene(scene);
        RenderSettings refRs = rs;
        refRs.samplesPerPixel = 1024;
        refRs.seed = 77;
        const Image ref = renderOn(*cpu, cam, refRs);
        rs.samplesPerPixel = 32;
        const double cpuErr = relMse(renderOn(*cpu, cam, rs), ref);
        for (GpuMode mode : {GpuMode::Megakernel, GpuMode::Wavefront}) {
            SCOPED_TRACE(static_cast<int>(mode));
            rs.gpuMode = mode;
            const double gpuErr = relMse(renderOn(*gpu, cam, rs), ref);
            std::printf("  %s kip %d: GPU relMSE %.5f | CPU %.5f\n", cs.name, static_cast<int>(mode), gpuErr, cpuErr);
            EXPECT_LT(gpuErr, cpuErr * 4.0 + 1e-4);
            RenderSettings longRs = rs;
            longRs.samplesPerPixel = 256;
            verifyParity(renderOn(*gpu, cam, longRs), ref, 0.02, 0.02);
        }
    }
}

// Çıktı ve kuyruk tamponları, boyut başka bir kipte (AOV'siz, kuyruksuz) değiştikten sonra da yeterli
// olmalı: bayraklara bakan eski denetim küçük tamponu bırakıyor, görüntünün bir kısmı siyah kalıyordu.
TEST(VulkanV2, BuffersFollowSizeChangesAcrossModes) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";
    auto* gpu = sharedVulkanDevice();
    ASSERT_NE(gpu, nullptr);
    auto cpu = createDevice("cpu");
    auto scene = buildParityScene();
    cpu->setScene(scene);
    gpu->setScene(scene);
    PerspectiveCamera cam(Vec3f(0.0f, 1.4f, 4.2f), Vec3f(0.0f, 0.5f, 0.0f), Vec3f(0, 1, 0), 38.0f, 1.0f);
    RenderSettings rs;
    rs.samplesPerPixel = 64;
    rs.maxBounces = 4;
    auto at = [&](int size, GpuMode mode, AovFilms* aovs) {
        rs.width = rs.height = size;
        rs.gpuMode = mode;
        return renderOn(*gpu, cam, rs, aovs);
    };
    AovFilms small, big;
    at(16, GpuMode::Wavefront, &small);   // AOV'li + kuyruklu, küçük
    at(96, GpuMode::Megakernel, nullptr); // boyut AOV'siz ve kuyruksuz büyüdü
    const Image img = at(96, GpuMode::Wavefront, &big);
    AovFilms ref;
    verifyParity(img, renderOn(*cpu, cam, rs, &ref), 0.02, 0.02);
    verifyParity(big.albedo.resolve(), ref.albedo.resolve(), 0.02, 0.02);
}

// Ekran kartlı makinede CPU payı yalnız kazandırdığında ayrılır.
TEST(VulkanV2, HybridNeverStarvesAFastGpu) {
    EXPECT_EQ(HybridDevice::cpuSamples(1, 0.65), 0);
    EXPECT_EQ(HybridDevice::cpuSamples(100, 0.65), 35);
    EXPECT_EQ(HybridDevice::cpuSamples(100, 0.95), 0);
    EXPECT_EQ(HybridDevice::cpuSamples(4, 0.15), 3);
}

// OIDN'in ekran kartı arka ucu CPU'dakiyle aynı görüntüyü verir; boyut ve kalite değişince de.
TEST(Denoiser, GpuMatchesCpu) {
    if (!denoiseAvailable()) GTEST_SKIP() << "OIDN yok";
    Denoiser gpu, cpu(Denoiser::Backend::Cpu);
    EXPECT_FALSE(cpu.onGpu());
    if (!gpu.onGpu()) GTEST_SKIP() << "OIDN için uygun ekran kartı yok";
    auto noisy = [](int w, int h) {
        Image img(w, h);
        uint32_t s = 1u;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                s = s * 1664525u + 1013904223u;
                const float n = static_cast<float>(s >> 8) / 16777216.0f;
                img.setPixel(x, y, Color3f(x < w / 2 ? 0.2f : 1.5f) * (0.5f + n));
            }
        return img;
    };
    auto flat = [](int w, int h, const Color3f& c) {
        Image img(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) img.setPixel(x, y, c);
        return img;
    };
    struct Case { int w, h; bool aux; Denoiser::Quality q; };
    for (const Case& c : {Case{160, 96, true, Denoiser::Quality::High}, Case{160, 96, true, Denoiser::Quality::Fast},
                          Case{97, 61, false, Denoiser::Quality::High}}) {
        Image a = noisy(c.w, c.h), b = a;
        const Image alb = flat(c.w, c.h, Color3f(0.5f)), nrm = flat(c.w, c.h, Color3f(0.0f, 0.0f, 1.0f));
        ASSERT_TRUE(gpu.run(a, c.aux ? &alb : nullptr, c.aux ? &nrm : nullptr, c.q));
        ASSERT_TRUE(cpu.run(b, c.aux ? &alb : nullptr, c.aux ? &nrm : nullptr, c.q));
        ASSERT_TRUE(gpu.onGpu()) << "GPU çalışması CPU'ya düştü";
        verifyParity(a, b, 0.005, 0.001);
    }
}

TEST(VulkanV2, Stage1MaterialsMatchCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    auto cpu = createDevice("cpu");
    ASSERT_NE(cpu, nullptr);

    // Ortak kamera ve ayarlar (küçük çözünürlük, yeterli örnek: llvmpipe'ta hızlı ve düşük gürültü)
    PerspectiveCamera cam(Vec3f(0.0f, 0.5f, 3.2f), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 36.0f, 1.0f);
    RenderSettings rs;
    rs.width = 24;
    rs.height = 24;
    rs.samplesPerPixel = 64;
    rs.maxBounces = 6;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    auto runCase = [&](const char* name, const std::shared_ptr<Scene>& scene, bool alsoWavefront,
                       double maxMeanDiff = 0.08, double maxMse = 0.08) {
        SCOPED_TRACE(name);
        cpu->setScene(scene);
        Image imgCpu = renderOn(*cpu, cam, rs);
        gpu->setScene(scene);
        auto runMode = [&](const char* modeName, GpuMode mode) {
            SCOPED_TRACE(modeName);
            rs.gpuMode = mode;
            verifyParity(renderOn(*gpu, cam, rs), imgCpu, maxMeanDiff, maxMse);
        };
        runMode("megakernel", GpuMode::Megakernel);
        // Donanım RT, RT çekirdekli kartta varsayılan moddur.
        if (gpu->info().hardwareRayTracing) runMode("rayquery", GpuMode::RayQuery);
        if (alsoWavefront) runMode("wavefront", GpuMode::Wavefront);
    };

    // 1) Anizotropik GGX + teğet-uzayı normal haritası (F9.11)
    {
        auto scene = std::make_shared<Scene>();
        auto normImg = std::make_shared<Image>(16, 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                normImg->setPixel(x, y, Color3f(0.65f, 0.58f, 0.96f));
        auto mat = std::make_shared<DisneyMaterial>(Color3f(0.85f, 0.72f, 0.35f), 0.95f, 0.35f, 0.5f);
        mat->setAnisotropy(0.85f);
        mat->setNormalImage(normImg);
        scene->retainMaterial(mat);
        scene->addShape(makeQuad(Vec3f(-1.2f, -1.0f, 0.0f), Vec3f(1.2f, -1.0f, 0.0f),
                                 Vec3f(1.2f, 1.0f, 0.0f), Vec3f(-1.2f, 1.0f, 0.0f), mat.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.5f, 2.0f, 1.8f), Vec3f(1.2f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.2f), Color3f(14.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.35f));
        scene->buildAccelerator();
        runCase("aniso_normal", scene, true);
    }

    // 2) Airy ince film: Disney + ince duvarlı Dielectric (F9.11)
    {
        auto scene = std::make_shared<Scene>();
        auto filmDisney = std::make_shared<DisneyMaterial>(Color3f(0.7f, 0.7f, 0.75f), 0.85f, 0.25f, 0.5f);
        filmDisney->setThinFilm(480.0f, 1.45f);
        auto filmGlass = std::make_shared<Dielectric>(1.38f, Color3f(0.95f, 0.98f, 1.0f), 0.0f);
        filmGlass->setThinWalled(true);
        filmGlass->setThinFilm(520.0f);
        scene->retainMaterial(filmDisney);
        scene->retainMaterial(filmGlass);
        scene->addShape(std::make_shared<Sphere>(Vec3f(-0.65f, 0.0f, 0.0f), 0.55f, filmDisney.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.65f, 0.0f, 0.0f), 0.55f, filmGlass.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.0f, 2.2f, 1.5f), Vec3f(2.0f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.2f), Color3f(10.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.4f));
        scene->buildAccelerator();
        runCase("thin_film", scene, false);
    }

    // 3) 3B Voronoi metalik pullar (F9.11)
    {
        auto scene = std::make_shared<Scene>();
        auto flakes = std::make_shared<DisneyMaterial>(Color3f(0.12f, 0.18f, 0.55f), 0.05f, 0.4f, 0.5f);
        flakes->setFlakes(0.7f, 0.12f, 0.35f, Color3f(0.95f, 0.85f, 0.45f));
        flakes->setClearCoat(0.6f);
        scene->retainMaterial(flakes);
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.0f, 0.0f), 0.85f, flakes.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.5f, 2.0f, 1.8f), Vec3f(1.5f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.2f), Color3f(12.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.3f));
        scene->buildAccelerator();
        runCase("metallic_flakes", scene, false, 0.08, 0.12);
    }

    // 4) Dokulu emisyon (doğrudan + üçgen ışık NEE, F7.20/F9.11)
    {
        auto scene = std::make_shared<Scene>();
        auto floorMat = std::make_shared<Lambertian>(Color3f(0.75f, 0.75f, 0.75f));
        auto emitImg = std::make_shared<Image>(16, 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                emitImg->setPixel(x, y, x < 8 ? Color3f(1.0f, 0.1f, 0.05f) : Color3f(0.05f, 0.25f, 1.0f));
        auto emitMat = std::make_shared<DisneyMaterial>(Color3f(0.0f), 0.0f, 0.5f, 0.5f);
        emitMat->setEmission(Color3f(8.0f));
        emitMat->setEmissionImage(emitImg);
        scene->retainMaterial(floorMat);
        scene->retainMaterial(emitMat);
        scene->addShape(makeQuad(Vec3f(-3.0f, -0.8f, -3.0f), Vec3f(-3.0f, -0.8f, 3.0f),
                                 Vec3f(3.0f, -0.8f, 3.0f), Vec3f(3.0f, -0.8f, -3.0f), floorMat.get()));
        scene->addShape(makeQuad(Vec3f(-0.9f, 0.1f, -0.2f), Vec3f(0.9f, 0.1f, -0.2f),
                                 Vec3f(0.9f, 1.1f, -0.2f), Vec3f(-0.9f, 1.1f, -0.2f), emitMat.get()));
        scene->buildAccelerator();
        runCase("textured_emission", scene, true);
    }

    // Opaklık haritası: kesik kartın arkasındaki renkli duvar, kartın gölgesi ve yarı saydam çarpan. Varsayılan
    // GPU modu (wavefront) haritayı kamera ışınında atlıyordu, delikli yüzeyler dolu görünüyordu.
    {
        auto scene = std::make_shared<Scene>();
        auto wall = std::make_shared<Lambertian>(Color3f(0.15f, 0.7f, 0.25f));
        auto mask = std::make_shared<Image>(16, 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) mask->setPixel(x, y, Color3f((x / 4 + y / 4) % 2 ? 1.0f : 0.0f));
        auto card = std::make_shared<DisneyMaterial>(Color3f(0.8f, 0.05f, 0.05f), 0.0f, 0.6f, 0.5f);
        card->setOpacityImage(mask);
        card->setOpacity(0.8f);
        scene->retainMaterial(wall);
        scene->retainMaterial(card);
        scene->addShape(makeQuad(Vec3f(-2.0f, -2.0f, -0.8f), Vec3f(2.0f, -2.0f, -0.8f), Vec3f(2.0f, 2.0f, -0.8f), Vec3f(-2.0f, 2.0f, -0.8f), wall.get()));
        scene->addShape(makeQuad(Vec3f(-0.8f, -0.8f, 0.0f), Vec3f(0.8f, -0.8f, 0.0f), Vec3f(0.8f, 0.8f, 0.0f), Vec3f(-0.8f, 0.8f, 0.0f), card.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.5f, 2.0f, 1.8f), Vec3f(1.5f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 1.2f), Color3f(12.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.3f));
        scene->buildAccelerator();
        runCase("opacity_cutout", scene, true, 0.03, 0.02);
    }

    // Küçük ürün: 3 cm'lik cam bloğun 0.05 mm önünde kısmen saydam etiket. Sabit ışın ofseti (0.1 mm) saydam
    // noktadan geçen ışına camın ön yüzünü atlatıyor, etiketin arkası parlak bir dikdörtgen oluyordu.
    {
        auto scene = std::make_shared<Scene>();
        auto wall = std::make_shared<Lambertian>(Color3f(0.75f, 0.35f, 0.15f));
        auto glass = std::make_shared<Dielectric>(1.5f, Color3f(0.9f, 0.6f, 0.4f), 0.0f);
        auto label = std::make_shared<DisneyMaterial>(Color3f(0.02f), 0.0f, 0.6f, 0.5f);
        auto mask = std::make_shared<Image>(16, 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) mask->setPixel(x, y, Color3f(y >= 6 && y < 9 ? 1.0f : 0.0f));
        label->setOpacityImage(mask);
        scene->retainMaterial(wall);
        scene->retainMaterial(glass);
        scene->retainMaterial(label);
        const float r = 0.015f, d = 0.008f;
        const auto V = [](float x, float y, float z) { return Vec3f(x, y, z); };
        const std::vector<std::array<Vec3f, 4>> faces = {
            {V(-r, -r, d), V(r, -r, d), V(r, r, d), V(-r, r, d)},     {V(r, -r, -d), V(-r, -r, -d), V(-r, r, -d), V(r, r, -d)},
            {V(r, -r, d), V(r, -r, -d), V(r, r, -d), V(r, r, d)},     {V(-r, -r, -d), V(-r, -r, d), V(-r, r, d), V(-r, r, -d)},
            {V(-r, r, d), V(r, r, d), V(r, r, -d), V(-r, r, -d)},     {V(-r, -r, -d), V(r, -r, -d), V(r, -r, d), V(-r, -r, d)}};
        for (const auto& f : faces) scene->addShape(makeQuad(f[0], f[1], f[2], f[3], glass.get()));
        const float l = 0.011f, z = d + 5e-5f;
        scene->addShape(makeQuad(V(-l, -l, z), V(l, -l, z), V(l, l, z), V(-l, l, z), label.get()));
        scene->addShape(makeQuad(V(-0.1f, -0.1f, -0.03f), V(0.1f, -0.1f, -0.03f), V(0.1f, 0.1f, -0.03f), V(-0.1f, 0.1f, -0.03f), wall.get()));
        // Yalnız gök: camın topladığı ışık odakları az örnekte gürültü yapıp farkı gizlerdi.
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.8f));
        scene->buildAccelerator();
        const PerspectiveCamera saved = cam;
        rs.samplesPerPixel = 256;
        cam = PerspectiveCamera(V(0.01f, 0.012f, 0.09f), V(0, 0, 0), V(0, 1, 0), 28.0f, 1.0f);
        runCase("thin_label_on_glass", scene, true, 0.02, 0.01);
        cam = saved;
        rs.samplesPerPixel = 64;
    }

    // Renkli dolu cam: yansıma da boyanır ve Fresnel tamdır; pürüzlü camda çoklu saçılma lobu da olmalı.
    for (const float roughness : {0.0f, 0.2f, 0.6f}) {
        auto scene = std::make_shared<Scene>();
        auto wall = std::make_shared<Lambertian>(Color3f(0.7f, 0.7f, 0.7f));
        auto glass = std::make_shared<Dielectric>(1.6f, Color3f(0.9f, 0.5f, 0.3f), roughness);
        scene->retainMaterial(wall);
        scene->retainMaterial(glass);
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f), 0.9f, glass.get()));
        scene->addShape(makeQuad(Vec3f(-3.0f, -3.0f, -1.2f), Vec3f(3.0f, -3.0f, -1.2f), Vec3f(3.0f, 3.0f, -1.2f), Vec3f(-3.0f, 3.0f, -1.2f), wall.get()));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.8f));
        scene->buildAccelerator();
        rs.samplesPerPixel = 256;
        runCase(roughness == 0.0f ? "tinted_glass" : roughness < 0.5f ? "tinted_glass_r02" : "tinted_glass_r06", scene, true, 0.02, 0.01);
        rs.samplesPerPixel = 64;
    }

    // 5) Rastgele yürüyüşlü yüzey altı saçılma (SSS, F9.11)
    {
        auto scene = std::make_shared<Scene>();
        auto sss = std::make_shared<DisneyMaterial>(Color3f(0.85f, 0.55f, 0.42f), 0.0f, 0.4f, 0.5f);
        sss->setSubsurface(1.0f);
        sss->setSubsurfaceRadius(Color3f(1.0f, 0.35f, 0.15f));
        sss->setSubsurfaceScale(0.25f);
        sss->setSubsurfaceAnisotropy(0.25f);
        scene->retainMaterial(sss);
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.0f, 0.0f), 0.85f, sss.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.2f, 2.0f, 1.8f), Vec3f(1.6f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.2f), Color3f(12.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.35f));
        scene->buildAccelerator();
        runCase("subsurface_sss", scene, true, 0.08, 0.10);
    }
}

// Ürün çekimlerinin özellikleri: gölge yakalayıcı, cam içi soğurma ve saçılma, dispersiyon, IES profili ve
// ince camın arkasındaki fon. Eskiden bu sahneler CPU'ya düşerdi; üç GPU çekirdeği de CPU ile aynı olmalı.
class VulkanProduct : public ::testing::Test {
protected:
    void SetUp() override {
        if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";
        std::string err;
        gpu = sharedVulkanDevice(&err);
        ASSERT_NE(gpu, nullptr) << err;
        cpu = createDevice("cpu");
        ASSERT_NE(cpu, nullptr);
        rs.width = 24;
        rs.height = 24;
        rs.samplesPerPixel = 512;
        rs.maxBounces = 10;
        rs.denoiseEnabled = false;
        rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};
    }

    double meanAlpha(const AovFilms& a) const {
        double s = 0.0;
        for (int y = 0; y < rs.height; ++y)
            for (int x = 0; x < rs.width; ++x) s += a.alpha.resolvedPixel(x, y).r;
        return s / (rs.width * rs.height);
    }

    // Kapsama yalnız şeffaf fonda karşılaştırılır.
    void runCase(const char* name, const std::shared_ptr<Scene>& scene, double maxMean, double maxMse) {
        SCOPED_TRACE(name);
        ASSERT_EQ(scene->cpuOnlyFeature(), nullptr);
        const PerspectiveCamera cam(Vec3f(0.0f, 1.3f, 3.6f), Vec3f(0.0f, 0.35f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 36.0f, 1.0f);
        const bool wantAlpha = scene->background().mode == Background::Mode::Transparent;
        AovFilms aCpu, aGpu;
        cpu->setScene(scene);
        const Image ref = renderOn(*cpu, cam, rs, &aCpu);
        gpu->setScene(scene);
        std::vector<std::pair<const char*, GpuMode>> modes = {{"megakernel", GpuMode::Megakernel}, {"wavefront", GpuMode::Wavefront}};
        if (gpu->info().hardwareRayTracing) modes.push_back({"rayquery", GpuMode::RayQuery});
        for (const auto& [modeName, mode] : modes) {
            SCOPED_TRACE(modeName);
            rs.gpuMode = mode;
            verifyParity(renderOn(*gpu, cam, rs, &aGpu), ref, maxMean, maxMse);
            if (wantAlpha) EXPECT_NEAR(meanAlpha(aGpu), meanAlpha(aCpu), 0.012);
        }
    }

    /// Fotonlu render, kaba kuvvetle izlenenle aynı olmalı (üç GPU kipinde de).
    void runCaustics(const std::shared_ptr<Scene>& scene, const PerspectiveCamera& cam, double maxMean, double maxMse) {
        gpu->setScene(scene);
        rs.caustics = false;
        rs.gpuMode = GpuMode::Auto;
        rs.samplesPerPixel = 4096;
        const Image ref = renderOn(*gpu, cam, rs, nullptr);
        rs.caustics = true;
        rs.samplesPerPixel = 256;
        std::vector<std::pair<const char*, GpuMode>> modes = {{"megakernel", GpuMode::Megakernel}, {"wavefront", GpuMode::Wavefront}};
        if (gpu->info().hardwareRayTracing) modes.push_back({"rayquery", GpuMode::RayQuery});
        for (const auto& [name, mode] : modes) {
            SCOPED_TRACE(name);
            rs.gpuMode = mode;
            verifyParity(renderOn(*gpu, cam, rs, nullptr), ref, maxMean, maxMse);
        }
    }
    static std::shared_ptr<TriangleMesh> floorQuad(const Material* m) {
        return makeQuad(Vec3f(-4, 0, -4), Vec3f(-4, 0, 4), Vec3f(4, 0, 4), Vec3f(4, 0, -4), m);
    }
    // Parlak pencereli bir oda: MIS telafisi açılır, gölge yakalayıcı telafisiz dağılımı kullanmalıdır.
    static std::shared_ptr<Image> studioHdri() {
        auto img = std::make_shared<Image>(32, 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 32; ++x)
                img->setPixel(x, y, (y >= 3 && y < 7 && x >= 5 && x < 9) ? Color3f(18.0f, 17.0f, 15.0f)
                                                                        : Color3f(0.25f, 0.3f, 0.4f));
        return img;
    }
    static std::shared_ptr<Scene> litScene() {
        auto scene = std::make_shared<Scene>();
        auto floorMat = std::make_shared<Lambertian>(Color3f(0.7f));
        scene->retainMaterial(floorMat);
        scene->addShape(floorQuad(floorMat.get()));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 1.0f));
        return scene;
    }

    RenderDevice* gpu = nullptr;
    std::unique_ptr<RenderDevice> cpu;
    RenderSettings rs;
};

// Gölge yakalayıcı: düz renk fon, şeffaf fon ve HDRI
TEST_F(VulkanProduct, ShadowCatcher) {
    for (const auto mode : {Background::Mode::Color, Background::Mode::Transparent, Background::Mode::Environment}) {
        auto scene = std::make_shared<Scene>();
        auto floorMat = std::make_shared<Lambertian>(Color3f(0.8f));
        auto red = std::make_shared<DisneyMaterial>(Color3f(0.75f, 0.1f, 0.08f), 0.0f, 0.4f, 0.5f);
        scene->retainMaterial(floorMat);
        scene->retainMaterial(red);
        auto floor = floorQuad(floorMat.get());
        scene->addShape(floor);
        scene->setShadowCatcher(floor.get());
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.5f, 0.0f), 0.5f, red.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.6f, 2.4f, 0.6f), Vec3f(1.0f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.0f), Color3f(9.0f)));
        auto env = std::make_shared<EnvironmentLight>(studioHdri(), 0.4f, 0.8f);
        ASSERT_TRUE(env->misCompensated());
        scene->setEnvironment(env);
        Background bg;
        bg.mode = mode;
        bg.color = Color3f(0.9f, 0.92f, 0.95f);
        scene->setBackground(bg);
        scene->buildAccelerator();
        runCase(mode == Background::Mode::Color ? "catcher_color"
                : mode == Background::Mode::Transparent ? "catcher_alpha" : "catcher_hdri", scene, 0.012, 0.002);
    }
}

// Otomatik zemin sahnenin 200 katıdır: ışın ofseti zeminin boyuyla büyüseydi gölge ışını alan ışığının paneline
// takılır, zemin karanlık kalırdı. Eğik dev düzlem kendi kendini de gölgelememeli.
TEST_F(VulkanProduct, HugeGroundIsLitByAreaLights) {
    for (const float tilt : {0.0f, 0.3f}) {
        auto scene = std::make_shared<Scene>();
        auto floorMat = std::make_shared<Lambertian>(Color3f(0.7f));
        auto ballMat = std::make_shared<Lambertian>(Color3f(0.6f, 0.3f, 0.2f));
        scene->retainMaterial(floorMat);
        scene->retainMaterial(ballMat);
        const float s = 700.0f, z = s * tilt;
        scene->addShape(makeQuad(Vec3f(-s, -z, -s), Vec3f(-s, -z, s), Vec3f(s, z, s), Vec3f(s, z, -s), floorMat.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.5f, 0.0f), 0.5f, ballMat.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.6f, 2.4f, 0.6f), Vec3f(1.0f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.0f), Color3f(9.0f)));
        scene->buildAccelerator();
        runCase(tilt > 0.0f ? "huge_ground_tilted" : "huge_ground", scene, 0.01, 0.002);
    }
}

// Renkli cam ve içindeki sıvı (iç içe iki ortam)
TEST_F(VulkanProduct, TintedGlassAndLiquid) {
    auto scene = litScene();
    auto amber = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
    amber->setAbsorption(Color3f(0.85f, 0.45f, 0.1f), 0.5f);
    auto wine = std::make_shared<Dielectric>(1.33f, Color3f(1.0f), 0.2f);
    wine->setAbsorption(Color3f(0.6f, 0.05f, 0.1f), 0.3f);
    scene->retainMaterial(amber);
    scene->retainMaterial(wine);
    scene->addShape(std::make_shared<Sphere>(Vec3f(-0.6f, 0.5f, 0.0f), 0.5f, amber.get()));
    scene->addShape(std::make_shared<Sphere>(Vec3f(0.6f, 0.55f, 0.0f), 0.55f, amber.get()));
    scene->addShape(std::make_shared<Sphere>(Vec3f(0.6f, 0.55f, 0.0f), 0.35f, wine.get()));
    scene->buildAccelerator();
    runCase("tinted_glass", scene, 0.01, 0.002);
}

// Kadehteki şarap: havaya ve cama bakan yüzleri ayrı malzemelerdir, aynı ortamı kapatırlar.
TEST_F(VulkanProduct, LiquidClosedByTwoMaterials) {
    auto scene = litScene();
    auto glass = std::make_shared<Dielectric>(1.52f, Color3f(1.0f));
    auto top = std::make_shared<Dielectric>(1.345f, Color3f(1.0f));
    auto wall = std::make_shared<Dielectric>(1.345f / 1.52f, Color3f(1.0f));
    for (const auto& m : {glass, top, wall}) {
        if (m != glass) m->setAbsorption(Color3f(0.6f, 0.05f, 0.1f), 0.5f);
        scene->retainMaterial(m);
    }
    const auto quad = [&](float y, bool up, const Material* m) {
        return up ? makeQuad(Vec3f(-1, y, -1), Vec3f(-1, y, 1), Vec3f(1, y, 1), Vec3f(1, y, -1), m)
                  : makeQuad(Vec3f(-1, y, -1), Vec3f(1, y, -1), Vec3f(1, y, 1), Vec3f(-1, y, 1), m);
    };
    scene->addShape(quad(0.5f, true, top.get()));    // hava → şarap
    scene->addShape(quad(0.25f, false, wall.get())); // şarap → cam
    scene->addShape(quad(0.1f, false, glass.get())); // cam → hava
    scene->buildAccelerator();
    runCase("liquid_interface", scene, 0.012, 0.003);
}

// Köşede kir, kenarda aşınma, yukarıda toz: komşuluk ışınları GPU'da da aynı kapsamayı verir.
TEST_F(VulkanProduct, DirtAndWear) {
    const auto check = [&](const char* name, bool sphere, const std::function<void(SurfaceDirt&)>& set) {
        auto scene = litScene();
        auto m = std::make_shared<DisneyMaterial>(Color3f(0.8f, 0.75f, 0.7f), 0.0f, 0.5f, 0.5f);
        PbrMaps maps;
        set(maps.dirt);
        m->setPbrMaps(maps);
        scene->retainMaterial(m);
        if (sphere) {
            scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.6f, 0.0f), 0.6f, m.get()));
        } else {
            std::vector<Vec3f> p;
            for (int i = 0; i < 8; ++i) p.push_back({i & 1 ? 0.6f : -0.6f, i & 2 ? 0.9f : 0.0f, i & 4 ? 0.5f : -0.5f});
            scene->addShape(std::make_shared<TriangleMesh>(
                p, std::vector<Vec3f>{}, std::vector<Vec2f>{},
                std::vector<uint32_t>{0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5}, m.get()));
        }
        scene->buildAccelerator();
        runCase(name, scene, 0.012, 0.004);
    };
    check("corner dirt", false, [](SurfaceDirt& d) { d.amount = 1.0f, d.radius = 0.3f, d.color = Color3f(0.05f, 0.02f, 0.01f); });
    check("worn edges", false, [](SurfaceDirt& d) { d.wearAmount = 1.0f, d.wearRadius = 0.15f, d.wearColor = Color3f(0.9f, 0.3f, 0.1f); });
    check("settled dust", true, [](SurfaceDirt& d) { d.amount = 0.8f, d.radius = 0.0f, d.settle = 1.0f, d.color = Color3f(0.1f); });
}

// Kostikler: fotonlarla bulunan ışık, yol izleyicinin kaba kuvvetle bulduğuyla aynıdır (büyük ışık, çok örnek).
TEST_F(VulkanProduct, CausticPhotonsMatchPathTracing) {
    const auto build = [] {
        auto scene = std::make_shared<Scene>();
        auto floorMat = std::make_shared<Lambertian>(Color3f(0.7f));
        auto glass = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
        glass->setAbsorption(Color3f(0.9f, 0.5f, 0.3f), 1.0f);
        auto metal = std::make_shared<DisneyMaterial>(Color3f(0.95f, 0.7f, 0.4f), 1.0f, 0.15f, 0.5f);
        for (const std::shared_ptr<Material>& m : {std::shared_ptr<Material>(floorMat), std::shared_ptr<Material>(glass), std::shared_ptr<Material>(metal)})
            scene->retainMaterial(m);
        scene->addShape(floorQuad(floorMat.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(-0.6f, 0.6f, 0.0f), 0.45f, glass.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.6f, 0.45f, 0.1f), 0.45f, metal.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-0.9f, 3.0f, -0.9f), Vec3f(1.8f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 1.8f), Color3f(6.0f)));
        return scene;
    };
    auto scene = build();
    scene->buildAccelerator();
    const PerspectiveCamera cam(Vec3f(0.0f, 2.2f, 3.0f), Vec3f(0.0f, 0.2f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 36.0f, 1.0f);
    runCaustics(scene, cam, 0.01, 0.002);
}

// Işık kostik cismin kutusunun içinde: camın içine gömülü lamba (renkli cam, soğurma ilk parçada da sayılır) ve
// kalın camlı vitrinin içindeki panel. Fotonlar kutunun dışından başlasa bu ışık hiç bulunmazdı.
TEST_F(VulkanProduct, CausticsOfALightInsideTheCaster) {
    const auto floorMat = std::make_shared<Lambertian>(Color3f(0.7f));
    const auto glass = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
    {
        SCOPED_TRACE("embedded lamp");
        const auto amber = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
        amber->setAbsorption(Color3f(0.9f, 0.5f, 0.2f), 0.4f);
        auto scene = std::make_shared<Scene>();
        scene->retainMaterial(floorMat);
        scene->retainMaterial(amber);
        scene->addShape(floorQuad(floorMat.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.8f, 0.0f), 0.6f, amber.get()));
        scene->addLight(std::make_shared<SphereLight>(Vec3f(0.1f, 0.8f, 0.0f), 0.25f, Color3f(8.0f)));
        scene->buildAccelerator();
        runCaustics(scene, PerspectiveCamera(Vec3f(0.0f, 2.2f, 3.0f), Vec3f(0.0f, 0.3f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f), 0.01, 0.002);
    }
    {
        SCOPED_TRACE("glass case");
        auto scene = std::make_shared<Scene>();
        scene->retainMaterial(floorMat);
        scene->retainMaterial(glass);
        scene->addShape(floorQuad(floorMat.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.45f, 0.0f), 0.2f, floorMat.get()));
        std::vector<Vec3f> p;
        std::vector<uint32_t> faces;
        for (const float half : {0.7f, 0.62f}) { // dış ve iç yüz; iç yüzün normali boşluğa bakar
            const auto base = static_cast<uint32_t>(p.size());
            for (int i = 0; i < 8; ++i) p.push_back({i & 1 ? half : -half, 0.8f + (i & 2 ? half : -half), i & 4 ? half : -half});
            const uint32_t box[] = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4, 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};
            for (size_t i = 0; i < 36; i += 3) {
                const bool inner = base > 0;
                faces.insert(faces.end(), {base + box[i], base + box[i + (inner ? 2 : 1)], base + box[i + (inner ? 1 : 2)]});
            }
        }
        scene->addShape(std::make_shared<TriangleMesh>(p, std::vector<Vec3f>{}, std::vector<Vec2f>{}, faces, glass.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-0.4f, 1.3f, -0.4f), Vec3f(0.8f, 0.0f, 0.0f), Vec3f(0.0f, 0.0f, 0.8f), Color3f(6.0f)));
        scene->buildAccelerator();
        runCaustics(scene, PerspectiveCamera(Vec3f(0.5f, 2.4f, 3.4f), Vec3f(0.0f, 0.4f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f), 0.01, 0.003);
    }
}

// Saçan ortam: süt ve bulanık renkli cam (kanaldan kanala değişen σt, ileri saçılma)
TEST_F(VulkanProduct, ScatteringGlass) {
    auto scene = litScene();
    auto milk = std::make_shared<Dielectric>(1.35f, Color3f(1.0f), 0.0f);
    milk->setScattering(12.0f, Color3f(0.98f, 0.96f, 0.9f), 0.0f);
    auto opal = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
    opal->setAbsorption(Color3f(0.3f, 0.7f, 0.9f), 0.5f);
    opal->setScattering(3.0f, Color3f(0.9f), 0.6f);
    scene->retainMaterial(milk);
    scene->retainMaterial(opal);
    scene->addShape(std::make_shared<Sphere>(Vec3f(-0.6f, 0.5f, 0.0f), 0.5f, milk.get()));
    scene->addShape(std::make_shared<Sphere>(Vec3f(0.6f, 0.5f, 0.0f), 0.5f, opal.get()));
    scene->buildAccelerator();
    runCase("scattering_glass", scene, 0.01, 0.003);
}

// Dispersiyon: güçlü ayrışan kırıcı
TEST_F(VulkanProduct, Dispersion) {
    auto scene = litScene();
    auto gem = std::make_shared<Dielectric>(2.0f, Color3f(1.0f), 0.0f);
    gem->setAbbe(12.0f);
    scene->retainMaterial(gem);
    scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 0.6f, 0.0f), 0.6f, gem.get()));
    scene->setEnvironment(std::make_shared<EnvironmentLight>(studioHdri(), 0.4f, 0.8f));
    scene->buildAccelerator();
    runCase("dispersion", scene, 0.015, 0.02);
}

// IES: eksenel simetrik olmayan profil (0–90° dilimi), iki farklı eksen
TEST_F(VulkanProduct, IesProfile) {
    std::string err;
    const std::string ies = "IESNA:LM-63-2002\nTILT=NONE\n1 1000 1 5 3 1 2 0 0 0\n1 1 50\n"
                            "0 20 40 60 90\n0 45 90\n1000 900 400 50 0\n1000 600 900 100 0\n1000 200 700 300 0\n";
    auto profile = parseIes(ies, &err);
    ASSERT_NE(profile, nullptr) << err;
    auto scene = std::make_shared<Scene>();
    auto wall = std::make_shared<Lambertian>(Color3f(0.7f));
    scene->retainMaterial(wall);
    scene->addShape(floorQuad(wall.get()));
    scene->addShape(makeQuad(Vec3f(-4, 0, -1.2f), Vec3f(4, 0, -1.2f), Vec3f(4, 4, -1.2f), Vec3f(-4, 4, -1.2f), wall.get()));
    scene->addLight(std::make_shared<SpotLight>(Vec3f(-0.7f, 1.7f, -0.4f), Vec3f(0.0f, -1.0f, 0.0f), Color3f(4.0f), 180.0f, 0.0f, profile));
    scene->addLight(std::make_shared<SpotLight>(Vec3f(0.8f, 1.6f, 0.3f), Vec3f(0.1f, -0.8f, -0.6f), Color3f(3.0f, 2.5f, 2.0f), 110.0f, 0.5f, profile));
    scene->buildAccelerator();
    runCase("ies", scene, 0.006, 0.0005);
}

// İnce cam (pencere): arkasında ortam değil seçilen fon görünür, düz geçiş sekme sayılmaz
TEST_F(VulkanProduct, ThinPaneBackground) {
    for (const auto mode : {Background::Mode::Color, Background::Mode::Transparent}) {
        auto scene = std::make_shared<Scene>();
        auto pane = std::make_shared<Dielectric>(1.5f, Color3f(0.7f, 0.85f, 0.8f), 0.0f);
        pane->setThinWalled(true);
        auto clay = std::make_shared<Lambertian>(Color3f(0.6f, 0.4f, 0.3f));
        scene->retainMaterial(pane);
        scene->retainMaterial(clay);
        for (int k = 0; k < 3; ++k) {
            const float z = 1.0f + 0.2f * static_cast<float>(k);
            scene->addShape(makeQuad(Vec3f(-0.9f, 0.0f, z), Vec3f(0.6f, 0.0f, z), Vec3f(0.6f, 1.4f, z), Vec3f(-0.9f, 1.4f, z), pane.get()));
        }
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.3f, 0.4f, 0.0f), 0.4f, clay.get()));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(studioHdri(), 0.4f, 0.8f));
        Background bg;
        bg.mode = mode;
        bg.color = Color3f(0.2f, 0.5f, 0.9f);
        scene->setBackground(bg);
        scene->buildAccelerator();
        rs.maxBounces = 3; // üç cam katı + bir difüz sekme: düz geçişler sekme harcasaydı bilye kararırdı
        runCase(mode == Background::Mode::Color ? "thin_pane_color" : "thin_pane_alpha", scene, 0.012, 0.003);
        rs.maxBounces = 10;
    }
}

TEST(VulkanV2, Stage1VolumesLabelsAndBlueNoiseMatchCpu) {
    if (!hasVulkanDevice()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";

    std::string err;
    auto* gpu = sharedVulkanDevice(&err);
    ASSERT_NE(gpu, nullptr) << err;
    auto cpu = createDevice("cpu");
    ASSERT_NE(cpu, nullptr);

    PerspectiveCamera cam(Vec3f(0.0f, 0.3f, 3.6f), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 38.0f, 1.0f);
    RenderSettings rs;
    rs.width = 24;
    rs.height = 24;
    rs.samplesPerPixel = 48;
    rs.maxBounces = 5;
    rs.denoiseEnabled = false;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};

    // 1) Heterojen GridVolume: yoğunluk + kara cisim emisyonu + Henyey-Greenstein saçılma (F7.22)
    {
        SCOPED_TRACE("grid_volume");
        auto asset = std::make_shared<VolumeAsset>();
        const int N = 8;
        std::vector<float> dens(N * N * N, 0.0f);
        std::vector<float> temp(N * N * N, 0.0f);
        for (int z = 0; z < N; ++z)
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) {
                    const float dx = (x - 3.5f) / 3.5f;
                    const float dy = (y - 3.5f) / 3.5f;
                    const float dz = (z - 3.5f) / 3.5f;
                    const float r2 = dx * dx + dy * dy + dz * dz;
                    const size_t i = static_cast<size_t>((z * N + y) * N + x);
                    if (r2 < 0.85f) {
                        dens[i] = 1.0f - r2;
                        temp[i] = r2 < 0.35f ? 2.2f * (1.0f - r2 / 0.35f) : 0.0f;
                    }
                }
        const Transform gridXf = Transform::translate(Vec3f(-0.7f, -0.7f, -0.7f)) * Transform::scale(Vec3f(0.2f));
        asset->grids.push_back(makeDenseGrid("density", N, N, N, std::move(dens), gridXf));
        asset->grids.push_back(makeDenseGrid("temperature", N, N, N, std::move(temp), gridXf));

        VolumeParams vp;
        vp.densityGrid = "density";
        vp.temperatureGrid = "temperature";
        vp.density = 2.5f;
        vp.albedo = Color3f(0.75f, 0.8f, 0.85f);
        vp.anisotropy = 0.35f;
        vp.blackbodyIntensity = 0.8f;
        vp.temperatureScale = 1000.0f;

        auto scene = std::make_shared<Scene>();
        auto floorMat = std::make_shared<Lambertian>(Color3f(0.55f, 0.55f, 0.55f));
        scene->retainMaterial(floorMat);
        scene->addShape(makeQuad(Vec3f(-3, -1.0f, -3), Vec3f(-3, -1.0f, 3),
                                 Vec3f(3, -1.0f, 3), Vec3f(3, -1.0f, -3), floorMat.get()));
        scene->addVolume(std::make_shared<GridVolume>(asset, vp, Transform()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.2f, 2.2f, 1.5f), Vec3f(1.8f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.2f), Color3f(10.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.2f));
        scene->buildAccelerator();

        cpu->setScene(scene);
        Image imgCpu = renderOn(*cpu, cam, rs);
        gpu->setScene(scene);
        rs.gpuMode = GpuMode::Megakernel;
        Image imgMega = renderOn(*gpu, cam, rs);
        verifyParity(imgMega, imgCpu, 0.09, 0.12);
        rs.gpuMode = GpuMode::Wavefront;
        Image imgWf = renderOn(*gpu, cam, rs);
        verifyParity(imgWf, imgCpu, 0.09, 0.12);
    }

    // 2) Etiketler: Düzlemsel + Silindirik + Küresel izdüşümler GPU–CPU eşliği (F4.25)
    {
        SCOPED_TRACE("labels_3_projections");
        auto lblImg = std::make_shared<LabelImage>();
        lblImg->width = 16;
        lblImg->height = 16;
        lblImg->color = std::make_shared<Image>(16, 16);
        lblImg->alpha = std::make_shared<Image>(16, 16);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) {
                const bool stripe = ((x / 4) + (y / 4)) % 2 == 0;
                lblImg->color->setPixel(x, y, stripe ? Color3f(0.95f, 0.15f, 0.1f) : Color3f(0.95f, 0.85f, 0.15f));
                const bool mask = x >= 2 && x < 14 && y >= 2 && y < 14;
                lblImg->alpha->setPixel(x, y, Color3f(mask ? 1.0f : 0.0f));
            }

        auto baseMat = std::make_shared<DisneyMaterial>(Color3f(0.15f, 0.25f, 0.55f), 0.1f, 0.4f, 0.5f);

        Label planar;
        planar.pixels = lblImg;
        planar.projection = Label::Projection::Planar;
        planar.center = Vec3f(0.0f, 0.0f, 0.01f);
        planar.normal = Vec3f(0.0f, 0.0f, 1.0f);
        planar.width = 0.7f;
        planar.depth = 0.2f;
        planar.twoSided = true;

        Label cyl = planar;
        cyl.projection = Label::Projection::Cylindrical;
        cyl.center = Vec3f(0.0f, 0.0f, 0.45f);
        cyl.width = 0.8f;
        cyl.depth = 0.45f;

        Label sph = planar;
        sph.projection = Label::Projection::Spherical;
        sph.center = Vec3f(0.0f, 0.0f, 0.45f);
        sph.width = 0.75f;
        sph.depth = 0.45f;

        const Transform xfPlanar = Transform::translate(Vec3f(-1.05f, 0.0f, 0.0f));
        const Transform xfCyl = Transform::translate(Vec3f(0.0f, 0.0f, 0.0f));
        const Transform xfSph = Transform::translate(Vec3f(1.05f, 0.0f, 0.0f));

        auto matPlanar = std::make_shared<LabeledMaterial>(baseMat, std::vector<Label>{planar}, xfPlanar);
        auto matCyl = std::make_shared<LabeledMaterial>(baseMat, std::vector<Label>{cyl}, xfCyl);
        auto matSph = std::make_shared<LabeledMaterial>(baseMat, std::vector<Label>{sph}, xfSph);

        auto scene = std::make_shared<Scene>();
        scene->retainMaterial(baseMat);
        scene->retainMaterial(matPlanar);
        scene->retainMaterial(matCyl);
        scene->retainMaterial(matSph);

        scene->addShape(makeQuad(Vec3f(-1.5f, -0.45f, 0.0f), Vec3f(-0.6f, -0.45f, 0.0f),
                                 Vec3f(-0.6f, 0.45f, 0.0f), Vec3f(-1.5f, 0.45f, 0.0f), matPlanar.get()));
        scene->addShape(std::make_shared<Cylinder>(Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 0.5f, 0.0f), 0.45f, matCyl.get()));
        scene->addShape(std::make_shared<Sphere>(Vec3f(1.05f, 0.0f, 0.0f), 0.45f, matSph.get()));
        scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.5f, 2.0f, 2.0f), Vec3f(3.0f, 0.0f, 0.0f),
                                                    Vec3f(0.0f, 0.0f, 1.2f), Color3f(10.0f)));
        scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.35f));
        scene->buildAccelerator();

        cpu->setScene(scene);
        Image imgCpu = renderOn(*cpu, cam, rs);
        gpu->setScene(scene);
        rs.gpuMode = GpuMode::Megakernel;
        Image imgMega = renderOn(*gpu, cam, rs);
        verifyParity(imgMega, imgCpu, 0.08, 0.08);
        rs.gpuMode = GpuMode::Wavefront;
        Image imgWf = renderOn(*gpu, cam, rs);
        verifyParity(imgWf, imgCpu, 0.08, 0.08);
    }

    // 3) GPU Mavi Gürültü + kare başına tohum (frameSeed, F5.16)
    {
        SCOPED_TRACE("gpu_blue_noise_and_frame_seed");
        auto scene = buildParityScene();
        RenderSettings bnRs;
        bnRs.width = 24;
        bnRs.height = 24;
        bnRs.samplesPerPixel = 24;
        bnRs.maxBounces = 4;
        bnRs.denoiseEnabled = false;
        bnRs.samplingPattern = SamplingPattern::BlueNoise;
        bnRs.filter = PixelFilter{PixelFilterType::Box, 1.0f};
        PerspectiveCamera pcam(Vec3f(0.0f, 1.4f, 3.6f), Vec3f(0.0f, 0.45f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);

        cpu->setScene(scene);
        Image imgCpu = renderOn(*cpu, pcam, bnRs);
        gpu->setScene(scene);
        bnRs.gpuMode = GpuMode::Megakernel;
        Image imgGpu = renderOn(*gpu, pcam, bnRs);
        verifyParity(imgGpu, imgCpu, 0.08, 0.08);

        // frameSeed=0 vs frameSeed=3: 1 spp'de farklı gürültü, aynı tohumda deterministik
        bnRs.samplesPerPixel = 1;
        bnRs.frameSeed = 0;
        Image f0a = renderOn(*gpu, pcam, bnRs);
        Image f0b = renderOn(*gpu, pcam, bnRs);
        bnRs.frameSeed = 3;
        Image f3 = renderOn(*gpu, pcam, bnRs);
        double diffSame = 0.0, diffOther = 0.0;
        for (int y = 0; y < bnRs.height; ++y)
            for (int x = 0; x < bnRs.width; ++x)
                for (int c = 0; c < 3; ++c) {
                    diffSame += std::abs(f0a.getPixel(x, y)[c] - f0b.getPixel(x, y)[c]);
                    diffOther += std::abs(f0a.getPixel(x, y)[c] - f3.getPixel(x, y)[c]);
                }
        EXPECT_LT(diffSame, 1e-4);
        EXPECT_GT(diffOther, 1.0);
    }
}

TEST(Stage1CpuSpeedups, EmbreePacket8MatchesScalar) {
    auto scene = buildParityScene();
    auto diskMat = std::make_shared<Lambertian>(Color3f(0.2f, 0.8f, 0.3f));
    scene->retainMaterial(diskMat);
    scene->addShape(std::make_shared<Disk>(Vec3f(0.0f, 1.3f, -0.5f), Vec3f(0.4f, 0.0f, 0.0f),
                                           Vec3f(0.0f, 0.0f, 0.4f), diskMat.get()));
    scene->buildAccelerator();

    PerspectiveCamera cam(Vec3f(0.0f, 1.4f, 3.6f), Vec3f(0.0f, 0.45f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);
    std::vector<Ray> allRays;
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            Ray r = cam.generateRay((x + 0.5f) / 8.0f, 1.0f - (y + 0.5f) / 8.0f, Vec2f(0.5f, 0.5f));
            r.visibilityMask = VisCamera;
            allRays.push_back(r);
        }
    }

    // Tam (8) ve kısmi (5, 3) paket boyutlarını tekil intersect ile birebir karşılaştır
    const int chunks[] = {8, 8, 8, 8, 8, 8, 8, 5, 3};
    size_t offset = 0;
    int totalHits = 0;
    for (int cnt : chunks) {
        Ray pRays[8];
        SurfaceInteraction pIsects[8];
        bool pHits[8] = {};
        for (int i = 0; i < cnt; ++i) pRays[i] = allRays[offset + static_cast<size_t>(i)];
        const int nHit = scene->intersect8(pRays, pIsects, pHits, cnt);
        int counted = 0;
        for (int i = 0; i < cnt; ++i) {
            Ray sRay = allRays[offset + static_cast<size_t>(i)];
            SurfaceInteraction sIsect;
            const bool sHit = scene->intersect(sRay, sIsect);
            ASSERT_EQ(pHits[i], sHit) << "ray " << (offset + i);
            if (sHit) {
                ++counted;
                EXPECT_NEAR(pIsects[i].t, sIsect.t, 1e-4f);
                EXPECT_NEAR((pIsects[i].point - sIsect.point).length(), 0.0f, 1e-4f);
                EXPECT_NEAR((pIsects[i].normal - sIsect.normal).length(), 0.0f, 1e-3f);
                EXPECT_EQ(pIsects[i].material, sIsect.material);
            }
        }
        EXPECT_EQ(nHit, counted);
        totalHits += counted;
        offset += static_cast<size_t>(cnt);
    }
    EXPECT_GT(totalHits, 10);
}

TEST(Stage1CpuSpeedups, IncrementalEnvironmentAndDeterministicPackets) {
    auto scene = buildParityScene();
    PerspectiveCamera cam(Vec3f(0.0f, 1.4f, 3.6f), Vec3f(0.0f, 0.45f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);
    RenderSettings rs;
    rs.width = 24;
    rs.height = 24;
    rs.samplesPerPixel = 8;
    rs.maxBounces = 3;
    rs.denoiseEnabled = false;

    Renderer renderer;
    rs.numThreads = 1;
    Image t1 = renderer.render(*scene, cam, rs);
    rs.numThreads = 4;
    Image t4 = renderer.render(*scene, cam, rs);
    double maxThreadDiff = 0.0;
    for (int y = 0; y < rs.height; ++y)
        for (int x = 0; x < rs.width; ++x)
            for (int c = 0; c < 3; ++c)
                maxThreadDiff = std::max(maxThreadDiff, std::abs(static_cast<double>(t1.getPixel(x, y)[c]) -
                                                                 static_cast<double>(t4.getPixel(x, y)[c])));
    EXPECT_LT(maxThreadDiff, 1e-6);

    // frameSeed: 0 ile 7 farklı gürültü üretir
    rs.samplesPerPixel = 1;
    rs.frameSeed = 0;
    Image s0 = renderer.render(*scene, cam, rs);
    rs.frameSeed = 7;
    Image s7 = renderer.render(*scene, cam, rs);
    double seedDiff = 0.0;
    for (int y = 0; y < rs.height; ++y)
        for (int x = 0; x < rs.width; ++x)
            for (int c = 0; c < 3; ++c)
                seedDiff += std::abs(s0.getPixel(x, y)[c] - s7.getPixel(x, y)[c]);
    EXPECT_GT(seedDiff, 1.0);

    // Artımlı ortam güncellemesi: BVH'yi kurmadan parlak ortam hemen yansır
    rs.samplesPerPixel = 8;
    rs.frameSeed = 0;
    auto dimEnv = std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.1f);
    scene->updateEnvironment(dimEnv);
    Image imgDim = renderer.render(*scene, cam, rs);
    auto brightEnv = std::make_shared<EnvironmentLight>(nullptr, 0.0f, 4.0f);
    scene->updateEnvironment(brightEnv);
    Image imgBright = renderer.render(*scene, cam, rs);

    double meanDim = 0.0, meanBright = 0.0;
    for (int y = 0; y < rs.height; ++y)
        for (int x = 0; x < rs.width; ++x) {
            meanDim += imgDim.getPixel(x, y).luminance();
            meanBright += imgBright.getPixel(x, y).luminance();
        }
    EXPECT_GT(meanBright, meanDim * 1.8);
}
