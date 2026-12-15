// test_mnee.cpp — Manifold Next Event Estimation (MNEE, Hanika et al. 2015) doğrulama testleri:
// 1. Düz cam levha + yönlü ışık (dik ve eğik açı + Beer–Lambert soğurma) → analitik formülle eşleşme
// 2. Düz cam levha + nokta ışık → görünür mesafe 1 / (r1 + d/n + r2)² ile kesin eşleşme
// 3. Analitik cam küre (ball lens) + yönlü ışık → odaklanmış kostik parlaklığı (paraksiyel büyütme)
// 4. Yumuşak normalli üçgen ağ cam küre → köşe normali eğrilik gradyanı ile kostik yakınsaması
// 5. Küçük alan ışığı + cam levha → MNEE açık/kapalı kaba kuvvet referansıyla yansız uyum
#include <gtest/gtest.h>
#include "core/math/constants.h"
#include "core/math/utils.h"
#include "engine/scene.h"
#include "geometry/mesh.h"
#include "geometry/sphere.h"
#include "integrators/mnee.h"
#include "integrators/path_tracer.h"
#include "lights/area_light.h"
#include "lights/directional_light.h"
#include "lights/point_light.h"
#include "materials/dielectric.h"
#include "materials/lambertian.h"
#include "materials/microfacet.h"
#include "samplers/independent_sampler.h"
#include "scene/primitives.h"

#include <cmath>
#include <memory>
#include <vector>

using namespace photon;

namespace {

std::shared_ptr<TriangleMesh> makeFloor(float y, float halfSize, const Material* mat) {
    std::vector<Vec3f> pos = {
        {-halfSize, y, -halfSize},
        { halfSize, y, -halfSize},
        { halfSize, y,  halfSize},
        {-halfSize, y,  halfSize},
    };
    std::vector<Vec3f> nrm(4, Vec3f(0.0f, 1.0f, 0.0f));
    std::vector<Vec2f> uv = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    std::vector<uint32_t> idx = {0, 2, 1, 0, 3, 2};
    return std::make_shared<TriangleMesh>(pos, nrm, uv, idx, mat);
}

std::shared_ptr<TriangleMesh> makeBox(const Vec3f& lo, const Vec3f& hi, const Material* mat) {
    std::vector<Vec3f> p;
    std::vector<Vec3f> n;
    std::vector<uint32_t> idx;
    const Vec3f c = (lo + hi) * 0.5f;
    auto quad = [&](Vec3f a, Vec3f b, Vec3f cc, Vec3f d) {
        const uint32_t base = static_cast<uint32_t>(p.size());
        Vec3f fn = (b - a).cross(cc - a);
        const bool outward = fn.dot(((a + cc) * 0.5f) - c) > 0.0f;
        Vec3f outN = (outward ? fn : -fn).normalized();
        p.insert(p.end(), {a, b, cc, d});
        n.insert(n.end(), {outN, outN, outN, outN});
        if (outward) idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        else idx.insert(idx.end(), {base, base + 2, base + 1, base, base + 3, base + 2});
    };
    const Vec3f v[8] = {{lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {lo.x, hi.y, lo.z},
                        {lo.x, lo.y, hi.z}, {hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}};
    quad(v[0], v[1], v[2], v[3]);
    quad(v[4], v[5], v[6], v[7]);
    quad(v[0], v[1], v[5], v[4]);
    quad(v[3], v[2], v[6], v[7]);
    quad(v[0], v[3], v[7], v[4]);
    quad(v[1], v[2], v[6], v[5]);
    return std::make_shared<TriangleMesh>(p, n, std::vector<Vec2f>{}, idx, mat);
}

Color3f avgLi(const PathTracer& pt, const Scene& scene, const Ray& ray, int n, uint64_t seed = 7) {
    IndependentSampler rng(seed);
    Color3f sum(0.0f);
    for (int i = 0; i < n; ++i) sum += pt.Li(ray, scene, rng);
    return sum / static_cast<float>(n);
}

} // namespace

TEST(Mnee, FlatGlassSlabDirectionalMatchesAnalytic) {
    const float ior = 1.5f;
    const float albedo = 0.8f;
    const float E = 10.0f;
    auto floorMat = std::make_shared<Lambertian>(Color3f(albedo));
    auto glass = std::make_shared<Dielectric>(ior, Color3f(1.0f), 0.0f);
    glass->setAbsorption(Color3f(0.5f, 0.8f, 1.0f), 1.0f); // 1 birim kalınlıkta T = (0.5, 0.8, 1.0)

    for (Vec3f lightTravel : {Vec3f(0.0f, -1.0f, 0.0f), Vec3f(0.3f, -1.0f, 0.1f).normalized()}) {
        Scene scene;
        scene.addShape(makeFloor(0.0f, 10.0f, floorMat.get()));
        scene.addShape(makeBox(Vec3f(-5.0f, 1.0f, -5.0f), Vec3f(5.0f, 2.0f, 5.0f), glass.get()));
        scene.addLight(std::make_shared<DirectionalLight>(lightTravel, Color3f(E)));
        scene.buildAccelerator();

        const Ray camRay(Vec3f(0.0f, 0.5f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f));
        // maxDepth = 1: yalnız doğrudan (tek sekme) aydınlatma — cam alt yüzeyinden gelen çoklu
        // yansıma (GI) analitik formüle karışmadan saf MNEE kostik katkısını doğrular.
        PathTracer ptOff(1, 8);
        ptOff.setEnableMnee(false);
        const Color3f Loff = avgLi(ptOff, scene, camRay, 32);
        EXPECT_NEAR(Loff.luminance(), 0.0f, 1e-5f); // Yönlü ışık + düz yol izleyici: 0

        PathTracer ptOn(1, 8);
        ptOn.setEnableMnee(true);
        const Color3f Lon = avgLi(ptOn, scene, camRay, 32);

        // Analitik çözüm: Snell kırılması cosThetaI = -lightTravel.y, cam içi yol d / cosThetaT.
        const float cosI = -lightTravel.y;
        const float sinI2 = std::max(0.0f, 1.0f - cosI * cosI);
        const float cosT = std::sqrt(std::max(0.0f, 1.0f - sinI2 / (ior * ior)));
        const float F = fresnelDielectric(cosI, 1.0f, ior);
        const float pathLen = 1.0f / cosT;
        const Color3f medT(std::pow(0.5f, pathLen), std::pow(0.8f, pathLen), 1.0f);
        const Color3f expected = medT * ((1.0f - F) * (1.0f - F) * E * (albedo * INV_PI) * cosI);
        EXPECT_NEAR(Lon.r, expected.r, expected.r * 0.01f);
        EXPECT_NEAR(Lon.g, expected.g, expected.g * 0.01f);
        EXPECT_NEAR(Lon.b, expected.b, expected.b * 0.01f);
    }
}

TEST(Mnee, FlatGlassSlabPointLightMatchesApparentDistance) {
    const float ior = 1.5f;
    const float albedo = 0.75f;
    const float I = 50.0f;
    const float r1 = 1.0f, d = 1.0f, r2 = 2.0f; // zemin y=0, levha y=[1,2], nokta ışık y=4

    auto floorMat = std::make_shared<Lambertian>(Color3f(albedo));
    auto glass = std::make_shared<Dielectric>(ior, Color3f(1.0f), 0.0f);

    Scene scene;
    scene.addShape(makeFloor(0.0f, 10.0f, floorMat.get()));
    scene.addShape(makeBox(Vec3f(-5.0f, r1, -5.0f), Vec3f(5.0f, r1 + d, 5.0f), glass.get()));
    scene.addLight(std::make_shared<PointLight>(Vec3f(0.0f, r1 + d + r2, 0.0f), Color3f(I)));
    scene.buildAccelerator();

    PathTracer pt(1, 8);
    pt.setEnableMnee(true);
    const Color3f L = avgLi(pt, scene, Ray(Vec3f(0.0f, 0.5f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f)), 16);

    const float F = fresnelDielectric(1.0f, 1.0f, ior);
    const float apparentDist = r1 + d / ior + r2;
    const float expected = (1.0f - F) * (1.0f - F) * I * (albedo * INV_PI) / (apparentDist * apparentDist);
    EXPECT_NEAR(L.r, expected, expected * 0.01f);
    EXPECT_NEAR(L.g, expected, expected * 0.01f);
    EXPECT_NEAR(L.b, expected, expected * 0.01f);
}

TEST(Mnee, GlassSphereProducesFocusedCausticSpot) {
    // Yarıçap R = 0.5, merkez (0, 1.0, 0), IOR = 1.5 → kalın mercek odak uzaklığı f = n·R / (2(n-1)) = 0.75.
    // Zemin y = 0'da (merkezden z = 1.0): paraksiyel büyütme = (f / (z - f))² = (0.75 / 0.25)² = 9.0!
    const float R = 0.5f, ior = 1.5f, albedo = 0.8f, E = 10.0f;
    auto floorMat = std::make_shared<Lambertian>(Color3f(albedo));
    auto glass = std::make_shared<Dielectric>(ior, Color3f(1.0f), 0.0f);

    Scene scene;
    scene.addShape(makeFloor(0.0f, 10.0f, floorMat.get()));
    scene.addShape(std::make_shared<Sphere>(Vec3f(0.0f, 1.0f, 0.0f), R, glass.get()));
    scene.addLight(std::make_shared<DirectionalLight>(Vec3f(0.0f, -1.0f, 0.0f), Color3f(E)));
    scene.buildAccelerator();

    const Ray centerFloorRay(Vec3f(0.0f, 0.4f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f));
    const Ray unoccludedRay(Vec3f(3.0f, 0.4f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f));

    PathTracer ptOff(1, 8);
    ptOff.setEnableMnee(false);
    EXPECT_NEAR(avgLi(ptOff, scene, centerFloorRay, 16).g, 0.0f, 1e-5f);

    PathTracer ptOn(1, 8);
    ptOn.setEnableMnee(true);
    const Color3f Lcaustic = avgLi(ptOn, scene, centerFloorRay, 16);
    const Color3f Ldirect = avgLi(ptOn, scene, unoccludedRay, 16);

    const float F = fresnelDielectric(1.0f, 1.0f, ior);
    const float expectedCaustic = (1.0f - F) * (1.0f - F) * 9.0f * E * (albedo * INV_PI);
    EXPECT_NEAR(Lcaustic.g, expectedCaustic, expectedCaustic * 0.02f);
    EXPECT_GT(Lcaustic.g, Ldirect.g * 6.0f); // Odaklanmış kostik doğrudan güneşten çok daha parlak!
}

TEST(Mnee, SmoothTriangleMeshSphereConvergesAndFocusesCaustic) {
    auto floorMat = std::make_shared<Lambertian>(Color3f(0.8f));
    auto glass = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);

    // Primitif UV küre (merkez (0, 0.5, 0), yarıçap 0.5, yumuşak köşe normalli) → merkezini y = 1.0'a yerleştir.
    auto unitSphere = makePrimitiveMesh(PrimitiveKind::Sphere);
    std::vector<Vec3f> pos = unitSphere->positions();
    for (auto& p : pos) p = p + Vec3f(0.0f, 0.5f, 0.0f);
    auto meshSphere = std::make_shared<TriangleMesh>(pos, unitSphere->normals(), unitSphere->uvs(),
                                                     unitSphere->indices(), glass.get());

    Scene scene;
    scene.addShape(makeFloor(0.0f, 10.0f, floorMat.get()));
    scene.addShape(meshSphere);
    scene.addLight(std::make_shared<DirectionalLight>(Vec3f(0.0f, -1.0f, 0.0f), Color3f(10.0f)));
    scene.buildAccelerator();

    PathTracer pt(1, 8);
    pt.setEnableMnee(true);
    const Color3f Lmesh = avgLi(pt, scene, Ray(Vec3f(0.02f, 0.4f, 0.01f), Vec3f(0.0f, -1.0f, 0.0f)), 16);
    const Color3f Lsun = avgLi(pt, scene, Ray(Vec3f(3.0f, 0.4f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f)), 16);
    EXPECT_GT(Lmesh.g, Lsun.g * 5.0f); // Üçgen ağ eğrilik gradyanı da belirgin kostik odaklar
}

TEST(Mnee, AreaLightThroughFlatSlabMatchesBruteForceUnbiased) {
    auto floorMat = std::make_shared<Lambertian>(Color3f(0.8f));
    auto glass = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);

    Scene scene;
    scene.addShape(makeFloor(0.0f, 10.0f, floorMat.get()));
    scene.addShape(makeBox(Vec3f(-5.0f, 1.0f, -5.0f), Vec3f(5.0f, 1.6f, 5.0f), glass.get()));
    scene.addLight(std::make_shared<AreaLight>(Vec3f(-0.75f, 3.0f, -0.75f), Vec3f(1.5f, 0.0f, 0.0f),
                                               Vec3f(0.0f, 0.0f, 1.5f), Color3f(12.0f), true));
    scene.buildAccelerator();

    const Ray ray(Vec3f(0.0f, 0.5f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f));
    PathTracer ptBrute(6, 16);
    ptBrute.setEnableMnee(false);
    const Color3f Lref = avgLi(ptBrute, scene, ray, 80000, 101);

    PathTracer ptMnee(6, 16);
    ptMnee.setEnableMnee(true);
    const Color3f Lmnee = avgLi(ptMnee, scene, ray, 4000, 202);

    EXPECT_GT(Lref.g, 0.1f);
    EXPECT_NEAR(Lmnee.g, Lref.g, Lref.g * 0.04f); // Çift sayım yok, 20x az örnekle referansa oturur
}
