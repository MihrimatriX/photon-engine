// Üçgen ışın kesişimi testleri (Möller–Trumbore), küçük ölçekli üçgenler dahil.

#include "gtest/gtest.h"
#include "geometry/mesh.h"
#include "geometry/triangle.h"
#include "materials/lambertian.h"

using namespace photon;

TEST(TriangleTest, RayIntersection) {
    auto mat = std::make_shared<Lambertian>(Color3f(1.0f));
    
    // Triangle in the XY plane
    Vec3f v0(-1, -1, 0);
    Vec3f v1(1, -1, 0);
    Vec3f v2(0, 1, 0);
    
    Vec3f n(0, 0, 1);
    Vec2f uv(0, 0);

    Triangle tri(v0, v1, v2, n, n, n, uv, uv, uv, mat.get());

    // Ray hitting front
    Ray r(Vec3f(0, 0, -5), Vec3f(0, 0, 1));
    SurfaceInteraction isect;
    EXPECT_TRUE(tri.intersect(r, isect));
    EXPECT_FLOAT_EQ(isect.t, 5.0f);
    EXPECT_FLOAT_EQ(isect.point.x, 0.0f);
    EXPECT_FLOAT_EQ(isect.point.y, 0.0f); // ray through origin on triangle plane
    EXPECT_FLOAT_EQ(isect.point.z, 0.0f);
    EXPECT_FLOAT_EQ(isect.normal.z, -1.0f); // flipped vs outward (0,0,1) for front-facing ray

    // Ray missing
    Ray r2(Vec3f(2, 2, -5), Vec3f(0, 0, 1));
    EXPECT_FALSE(tri.intersect(r2, isect));
}

// geometry-1: 1e-4 ölçekli üçgen (kenar 0.1 mm) 60° gelişle vurulmalı. Mutlak 1e-6
// determinant eşiğiyle bu üçgen görünmezdi (det ≈ |e1||e2|·cos60° ≈ 5e-9).
TEST(TriangleTest, TinyTriangleIsHit) {
    auto mat = std::make_shared<Lambertian>(Color3f(1.0f));
    const float s = 1e-4f;
    Vec3f n(0, 0, 1);
    Vec2f uv(0, 0);
    Triangle tri(Vec3f(0, 0, 0), Vec3f(s, 0, 0), Vec3f(0, s, 0), n, n, n, uv, uv, uv, mat.get());

    Vec3f target(0.25f * s, 0.25f * s, 0.0f);
    Vec3f dir = Vec3f(std::sin(1.0471976f), 0.0f, -std::cos(1.0471976f)); // normalden 60°
    Ray r(target - dir * 1.0f, dir);
    SurfaceInteraction isect;
    ASSERT_TRUE(tri.intersect(r, isect));
    EXPECT_NEAR(isect.t, 1.0f, 1e-5f);
    EXPECT_NEAR(isect.point.x, target.x, 1e-6f);

    // Paralel ışın yine reddedilir.
    Ray parallel(Vec3f(-1.0f, 0.25f * s, 0.0f), Vec3f(1, 0, 0));
    EXPECT_FALSE(tri.intersect(parallel, isect));
}

// F6.1 (Woop 2013): iki üçgenin paylaştığı çapraz kenara nişan alan ışınlar çatlak/sızıntı
// yapmadan üçgenlerden en az birini vurmalı (farklı ölçeklerde ve açılarda).
TEST(TriangleTest, WatertightSharedEdgeHasZeroMisses) {
    auto mat = std::make_shared<Lambertian>(Color3f(1.0f));
    const Vec3f n(0, 0, 1);
    const Vec2f uv(0, 0);
    for (float scale : {1e-3f, 1.0f, 1e3f}) {
        const Vec3f a(0, 0, 0), b(scale, 0, 0), c(scale, scale, 0), d(0, scale, 0);
        Triangle t0(a, b, c, n, n, n, uv, uv, uv, mat.get());
        Triangle t1(a, c, d, n, n, n, uv, uv, uv, mat.get());
        int misses = 0;
        constexpr int kRays = 2000;
        for (int i = 1; i < kRays; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(kRays);
            const Vec3f p = a + (c - a) * u; // tam ortak kenar üzerinde
            const float ang = static_cast<float>(i % 7) * 0.2f;
            const Vec3f dir = Vec3f(0.3f * std::cos(ang), 0.3f * std::sin(ang), -1.0f).normalized();
            Ray r0(p - dir * (2.0f * scale), dir);
            Ray r1 = r0;
            SurfaceInteraction si0, si1;
            if (!t0.intersect(r0, si0) && !t1.intersect(r1, si1)) {
                ++misses;
            }
        }
        EXPECT_EQ(misses, 0) << "scale=" << scale;
    }
}

TEST(TriangleTest, MikkTSpaceComputesTangentsAndHandedness) {
    auto mat = std::make_shared<Lambertian>(Color3f(1.0f));
    std::vector<Vec3f> pos = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    std::vector<Vec3f> nrm(4, Vec3f(0, 0, 1));
    std::vector<Vec2f> uvPos = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    std::vector<Vec2f> uvMir = {{1, 0}, {0, 0}, {0, 1}, {1, 1}}; // aynalanmış U
    std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};

    TriangleMesh mPos(pos, nrm, uvPos, idx, mat.get());
    ASSERT_TRUE(mPos.hasTangents());
    for (const Vec4f& t : mPos.tangents()) {
        EXPECT_NEAR(t.x, 1.0f, 1e-4f);
        EXPECT_NEAR(t.y, 0.0f, 1e-4f);
        EXPECT_NEAR(t.z, 0.0f, 1e-4f);
        EXPECT_LT(t.w, -0.5f); // v burada +y'ye artar, görüntü baş aşağıdır: yukarısı −y
    }

    TriangleMesh mMir(pos, nrm, uvMir, idx, mat.get());
    ASSERT_TRUE(mMir.hasTangents());
    for (const Vec4f& t : mMir.tangents()) {
        EXPECT_NEAR(t.x, -1.0f, 1e-4f);
        EXPECT_GT(t.w, 0.5f); // aynalanmış UV: işaret de döner
    }
}


