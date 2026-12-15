// test_mesh_light.cpp — Yayıcı (emission) malzemeli bir mesh'in ışık olarak kullanılıp altındaki
// dağınık zemini aydınlattığını doğrular (MeshLight + NEE yolu).
#include <gtest/gtest.h>
#include "engine/scene.h"
#include "geometry/mesh.h"
#include "integrators/path_tracer.h"
#include "materials/lambertian.h"
#include "samplers/independent_sampler.h"
#include <memory>
#include <vector>

using namespace photon;

#include "materials/disney.h"
#include "core/image/image.h"

TEST(MeshLight, EmissiveQuadLightsDiffusePoint) {
    auto emitter = std::make_shared<Lambertian>(Color3f(0.0f), Color3f(8.0f));
    std::vector<Vec3f> lightPos = {
        {-0.5f, 2.0f, -0.5f}, {0.5f, 2.0f, -0.5f}, {0.5f, 2.0f, 0.5f}, {-0.5f, 2.0f, 0.5f}};
    std::vector<uint32_t> lightIdx = {0, 1, 2, 0, 2, 3};
    auto lightMesh = std::make_shared<TriangleMesh>(
        lightPos, std::vector<Vec3f>{}, std::vector<Vec2f>{}, lightIdx, emitter.get());

    auto floorMat = std::make_shared<Lambertian>(Color3f(0.8f));
    std::vector<Vec3f> floorPos = {
        {-1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, -1.0f}, {1.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 1.0f}};
    std::vector<Vec3f> floorN(4, Vec3f(0, 1, 0));
    std::vector<uint32_t> floorIdx = {0, 1, 2, 0, 2, 3};
    auto floor = std::make_shared<TriangleMesh>(floorPos, floorN, std::vector<Vec2f>{}, floorIdx, floorMat.get());

    Scene scene;
    scene.addShape(lightMesh);
    scene.addShape(floor);
    scene.buildAccelerator();

    PathTracer tracer(2, 8);
    IndependentSampler sampler(1);
    Ray ray(Vec3f(0.0f, 1.0f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f));
    Color3f L = tracer.Li(ray, scene, sampler);
    EXPECT_GT(L.r + L.g + L.b, 0.01f);
}

// F7.20: Dokulu emisyon (sol yarı parlak kırmızı, sağ yarı siyah): doğrudan bakışta sol/sağ
// ayrımı korunmalı, alttaki dağınık zemin üzerinde NEE + MIS yansız (sabit yarım-panel ile eşit) olmalı.
TEST(MeshLight, TexturedEmissionMatchesUnbiasedHalfEmitter) {
    auto tex = std::make_shared<Image>(64, 64);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            tex->setPixel(x, y, x < 32 ? Color3f(10.0f, 0.0f, 0.0f) : Color3f(0.0f));
        }
    }
    auto texMat = std::make_shared<DisneyMaterial>(Color3f(0.0f), 0.0f, 0.5f, 0.0f);
    texMat->setEmission(Color3f(1.0f));
    texMat->setEmissionImage(tex);
    EXPECT_TRUE(texMat->hasEmission());
    EXPECT_TRUE(texMat->hasTexturedEmission());

    std::vector<Vec3f> fullPos = {
        {-1.0f, 2.0f, -1.0f}, {1.0f, 2.0f, -1.0f}, {1.0f, 2.0f, 1.0f}, {-1.0f, 2.0f, 1.0f}};
    std::vector<Vec2f> fullUv = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    std::vector<uint32_t> quadIdx = {0, 1, 2, 0, 2, 3};
    auto floorMat = std::make_shared<Lambertian>(Color3f(0.8f));
    std::vector<Vec3f> floorPos = {
        {-2.0f, 0.0f, -2.0f}, {2.0f, 0.0f, -2.0f}, {2.0f, 0.0f, 2.0f}, {-2.0f, 0.0f, 2.0f}};
    std::vector<Vec3f> floorN(4, Vec3f(0, 1, 0));

    Scene texScene;
    texScene.addShape(std::make_shared<TriangleMesh>(fullPos, std::vector<Vec3f>{}, fullUv, quadIdx, texMat.get()));
    texScene.addShape(std::make_shared<TriangleMesh>(floorPos, floorN, std::vector<Vec2f>{}, quadIdx, floorMat.get()));
    texScene.buildAccelerator();

    // Doğrudan bakış: sol yarı (x = -0.5) kırmızı (10,0,0), sağ yarı (x = +0.5) siyah (0,0,0).
    PathTracer pt(2, 8);
    IndependentSampler rng(5);
    const Color3f directLeft = pt.Li(Ray(Vec3f(-0.5f, 1.0f, 0.0f), Vec3f(0, 1, 0)), texScene, rng);
    const Color3f directRight = pt.Li(Ray(Vec3f(0.5f, 1.0f, 0.0f), Vec3f(0, 1, 0)), texScene, rng);
    EXPECT_NEAR(directLeft.r, 10.0f, 0.2f);
    EXPECT_NEAR(directLeft.g, 0.0f, 1e-3f);
    EXPECT_NEAR(directRight.r, 0.0f, 0.2f);

    // Referans sahne: yalnız sol yarıyı kaplayan sabit (10, 0, 0) yayıcı mesh.
    auto refMat = std::make_shared<Lambertian>(Color3f(0.0f), Color3f(10.0f, 0.0f, 0.0f));
    std::vector<Vec3f> halfPos = {
        {-1.0f, 2.0f, -1.0f}, {0.0f, 2.0f, -1.0f}, {0.0f, 2.0f, 1.0f}, {-1.0f, 2.0f, 1.0f}};
    Scene refScene;
    refScene.addShape(std::make_shared<TriangleMesh>(halfPos, std::vector<Vec3f>{}, std::vector<Vec2f>{}, quadIdx, refMat.get()));
    refScene.addShape(std::make_shared<TriangleMesh>(floorPos, floorN, std::vector<Vec2f>{}, quadIdx, floorMat.get()));
    refScene.buildAccelerator();

    // Zeminin solundaki nokta (x = -0.5) sağındakinden (x = +0.5) belirgin şekilde daha parlak olmalı
    // ve ikisi de sabit yarım-panel referansıyla %2 içinde örtüşmeli!
    auto sampleFloor = [&](const Scene& sc, float x, int n) {
        IndependentSampler s(99);
        Color3f sum(0.0f);
        const Ray r(Vec3f(x, 0.5f, 0.0f), Vec3f(0, -1, 0));
        for (int i = 0; i < n; ++i) sum += pt.Li(r, sc, s);
        return sum / static_cast<float>(n);
    };
    const Color3f texL = sampleFloor(texScene, -0.5f, 16000);
    const Color3f texR = sampleFloor(texScene,  0.5f, 16000);
    const Color3f refL = sampleFloor(refScene, -0.5f, 16000);
    const Color3f refR = sampleFloor(refScene,  0.5f, 16000);
    EXPECT_GT(texL.r, texR.r * 1.15f);
    EXPECT_NEAR(texL.r, refL.r, refL.r * 0.03f);
    EXPECT_NEAR(texR.r, refR.r, refR.r * 0.03f);
    EXPECT_NEAR(texL.g, 0.0f, 1e-4f);
}
