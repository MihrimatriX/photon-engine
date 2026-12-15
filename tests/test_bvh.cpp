// test_bvh.cpp — BVH testleri: doğru nesneye çarpma / ıskalama ve mesh, tek tek üçgenler ile BVH
// sonuçlarının (t, normal) birebir aynı olması. Hızlandırma yapısı sonucu değiştirmemeli,
// yalnız hızlandırmalı.
#include "gtest/gtest.h"
#include "geometry/bvh.h"
#include "geometry/sphere.h"
#include "geometry/mesh.h"
#include "geometry/mesh_instance.h"
#include "geometry/triangle.h"
#include "core/math/transform.h"
#include "materials/lambertian.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <random>
#include <vector>

using namespace photon;

TEST(BVHTest, BuildAndIntersection) {
    auto mat = std::make_shared<Lambertian>(Color3f(1.0f));
    
    std::vector<std::shared_ptr<Shape>> primitives;
    primitives.push_back(std::make_shared<Sphere>(Vec3f(-2, 0, 0), 1.0f, mat.get()));
    primitives.push_back(std::make_shared<Sphere>(Vec3f(2, 0, 0), 1.0f, mat.get()));
    
    BVH bvh;
    bvh.build(primitives);

    // Ray hitting first sphere
    Ray r1(Vec3f(-2, 0, -5), Vec3f(0, 0, 1));
    SurfaceInteraction isect1;
    EXPECT_TRUE(bvh.intersect(r1, isect1));
    EXPECT_FLOAT_EQ(isect1.point.x, -2.0f);

    // Ray hitting second sphere
    Ray r2(Vec3f(2, 0, -5), Vec3f(0, 0, 1));
    SurfaceInteraction isect2;
    EXPECT_TRUE(bvh.intersect(r2, isect2));
    EXPECT_FLOAT_EQ(isect2.point.x, 2.0f);

    // Ray missing both
    Ray r3(Vec3f(0, 0, -5), Vec3f(0, 0, 1));
    SurfaceInteraction isect3;
    EXPECT_FALSE(bvh.intersect(r3, isect3));
}

TEST(BVHTest, MeshQuadMatchesPerTriangle) {
    auto mat = std::make_shared<Lambertian>(Color3f(0.5f));
    std::vector<Vec3f> pos = {{-0.5f, 0, -0.5f}, {0.5f, 0, -0.5f}, {0.5f, 0, 0.5f}, {-0.5f, 0, 0.5f}};
    std::vector<Vec3f> nrm(4, Vec3f(0, 1, 0));
    std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
    auto mesh = std::make_shared<TriangleMesh>(pos, nrm, std::vector<Vec2f>{}, idx, mat.get());

    Ray ray(Vec3f(0.1f, 2.0f, 0.2f), Vec3f(0, -1, 0));
    SurfaceInteraction fromMesh;
    Ray meshRay = ray;
    ASSERT_TRUE(mesh->intersect(meshRay, fromMesh));

    SurfaceInteraction fromTris;
    bool triHit = false;
    for (size_t i = 0; i < mesh->numTriangles(); ++i) {
        auto tri = mesh->getTriangle(i);
        Ray triRay = ray;
        SurfaceInteraction hit;
        if (tri->intersect(triRay, hit) && (!triHit || hit.t < fromTris.t)) {
            fromTris = hit;
            triHit = true;
        }
    }
    ASSERT_TRUE(triHit);
    EXPECT_NEAR(fromMesh.t, fromTris.t, 1e-4f);
    EXPECT_NEAR(fromMesh.normal.x, fromTris.normal.x, 1e-4f);
    EXPECT_NEAR(fromMesh.normal.y, fromTris.normal.y, 1e-4f);
    EXPECT_NEAR(fromMesh.normal.z, fromTris.normal.z, 1e-4f);

    BVH bvh;
    std::vector<std::shared_ptr<Shape>> prims = {mesh};
    bvh.build(prims);
    SurfaceInteraction fromBvh;
    Ray bvhRay = ray;
    ASSERT_TRUE(bvh.intersect(bvhRay, fromBvh));
    EXPECT_NEAR(fromBvh.t, fromMesh.t, 1e-4f);
    EXPECT_NEAR(fromBvh.ng.x, fromMesh.ng.x, 1e-4f);
    EXPECT_NEAR(fromBvh.ng.y, fromMesh.ng.y, 1e-4f);
    EXPECT_NEAR(fromBvh.ng.z, fromMesh.ng.z, 1e-4f);
}

namespace {

bool bruteIntersect(const std::vector<std::shared_ptr<Shape>>& shapes, Ray ray, SurfaceInteraction& best) {
    bool hitAny = false;
    for (const auto& s : shapes) {
        SurfaceInteraction tmp;
        Ray r = ray;
        if (s->intersect(r, tmp) && (!hitAny || tmp.t < best.t)) {
            best = tmp;
            ray.tMax = tmp.t;
            hitAny = true;
        }
    }
    return hitAny;
}

bool bruteIntersectAny(const std::vector<std::shared_ptr<Shape>>& shapes, const Ray& ray) {
    for (const auto& s : shapes) {
        SurfaceInteraction tmp;
        Ray r = ray;
        if (s->intersect(r, tmp)) return true;
    }
    return false;
}

std::shared_ptr<TriangleMesh> makeRandomTriangleSoup(int numTris, float scale, std::mt19937& rng, const Material* mat) {
    std::uniform_real_distribution<float> centerDist(-10.0f * scale, 10.0f * scale);
    std::uniform_real_distribution<float> offDist(-0.6f * scale, 0.6f * scale);
    std::vector<Vec3f> verts;
    std::vector<Vec3f> norms;
    std::vector<uint32_t> idx;
    verts.reserve(static_cast<size_t>(numTris) * 3);
    norms.reserve(static_cast<size_t>(numTris) * 3);
    idx.reserve(static_cast<size_t>(numTris) * 3);
    for (int i = 0; i < numTris; ++i) {
        Vec3f c(centerDist(rng), centerDist(rng), centerDist(rng));
        Vec3f v0 = c + Vec3f(offDist(rng), offDist(rng), offDist(rng));
        Vec3f v1 = c + Vec3f(offDist(rng), offDist(rng), offDist(rng));
        Vec3f v2 = c + Vec3f(offDist(rng), offDist(rng), offDist(rng));
        Vec3f e1 = v1 - v0, e2 = v2 - v0;
        Vec3f n = e1.cross(e2);
        if (n.lengthSquared() < 1e-18f * scale * scale * scale * scale) {
            v1 = v0 + Vec3f(0.25f * scale, 0.0f, 0.0f);
            v2 = v0 + Vec3f(0.0f, 0.25f * scale, 0.0f);
            n = Vec3f(0.0f, 0.0f, 1.0f);
        } else {
            n = n.normalized();
        }
        const uint32_t base = static_cast<uint32_t>(verts.size());
        verts.push_back(v0);
        verts.push_back(v1);
        verts.push_back(v2);
        norms.push_back(n);
        norms.push_back(n);
        norms.push_back(n);
        idx.push_back(base + 0);
        idx.push_back(base + 1);
        idx.push_back(base + 2);
    }
    return std::make_shared<TriangleMesh>(std::move(verts), std::move(norms), std::vector<Vec2f>{}, std::move(idx), mat);
}

} // namespace

// F2.10: 10.000 rastgele üçgen + 100 küre, eksen paralel ve rastgele ışınlarda BVH (intersect ve
// intersectAny) kaba kuvvetle birebir uyuşmalıdır.
TEST(BVHTest, DifferentialRandomized10kTrianglesAndSpheres) {
    auto mat = std::make_shared<Lambertian>(Color3f(0.7f));
    std::mt19937 rng(20260410u);

    std::vector<std::shared_ptr<Shape>> shapes;
    shapes.push_back(makeRandomTriangleSoup(10000, 1.0f, rng, mat.get()));
    std::uniform_real_distribution<float> posDist(-10.0f, 10.0f);
    std::uniform_real_distribution<float> radDist(0.15f, 0.65f);
    for (int i = 0; i < 100; ++i) {
        shapes.push_back(std::make_shared<Sphere>(Vec3f(posDist(rng), posDist(rng), posDist(rng)), radDist(rng), mat.get()));
    }

    BVH bvh;
    bvh.build(shapes);

    std::uniform_real_distribution<float> dirDist(-1.0f, 1.0f);
    std::uniform_real_distribution<float> origDist(-14.0f, 14.0f);
    int hits = 0;
    const int totalRays = 2000;
    for (int i = 0; i < totalRays; ++i) {
        Vec3f o(origDist(rng), origDist(rng), origDist(rng));
        Vec3f d;
        if (i < 120) {
            // Eksen paralel ışınlar (sıfır bileşenli yönler, AABB slab uç durumları)
            const int axis = i % 3;
            const float sign = (i & 1) ? 1.0f : -1.0f;
            d = Vec3f(axis == 0 ? sign : 0.0f, axis == 1 ? sign : 0.0f, axis == 2 ? sign : 0.0f);
        } else {
            do {
                d = Vec3f(dirDist(rng), dirDist(rng), dirDist(rng));
            } while (d.lengthSquared() < 1e-4f);
            d = d.normalized();
        }

        Ray rBvh(o, d, 1e-4f, 50.0f);
        Ray rBrute(o, d, 1e-4f, 50.0f);
        SurfaceInteraction siBvh, siBrute;
        const bool hBvh = bvh.intersect(rBvh, siBvh);
        const bool hBrute = bruteIntersect(shapes, rBrute, siBrute);
        ASSERT_EQ(hBvh, hBrute) << "ray " << i;
        if (hBvh) {
            ++hits;
            EXPECT_NEAR(siBvh.t, siBrute.t, 1e-4f * std::max(1.0f, siBrute.t)) << "ray " << i;
            EXPECT_NEAR(std::abs(siBvh.ng.dot(siBrute.ng)), 1.0f, 1e-3f) << "ray " << i;
        }

        // Gölge sorgusu (intersectAny) — tMax kısaltılmış ve tam menzilde
        const float shadowMax = hBrute ? (siBrute.t * 0.5f) : 25.0f;
        Ray rSh(o, d, 1e-4f, shadowMax);
        EXPECT_EQ(bvh.intersectAny(rSh), bruteIntersectAny(shapes, rSh)) << "shadow ray " << i;
    }
    EXPECT_GT(hits, 400);
}

// F2.10: 1e-4 ölçeğindeki sahnede ve dönüşümlü MeshInstance örneklerinde BVH kaba kuvvetle uyuşmalıdır.
TEST(BVHTest, DifferentialTinyScaleAndTransformedInstances) {
    auto mat = std::make_shared<Lambertian>(Color3f(0.5f));
    std::mt19937 rng(987654u);

    constexpr float kScale = 1e-4f;
    auto baseMesh = makeRandomTriangleSoup(600, kScale, rng, mat.get());

    std::vector<std::shared_ptr<Shape>> shapes;
    shapes.push_back(baseMesh);
    shapes.push_back(std::make_shared<MeshInstance>(
        baseMesh,
        Transform::translate(Vec3f(12.0f * kScale, -4.0f * kScale, 6.0f * kScale)) *
            Transform::rotateY(0.73f) * Transform::scale(Vec3f(0.8f, 1.3f, 0.9f)),
        mat.get()));
    shapes.push_back(std::make_shared<MeshInstance>(
        baseMesh,
        Transform::translate(Vec3f(-10.0f * kScale, 7.0f * kScale, -8.0f * kScale)) *
            Transform::rotateX(-0.55f) * Transform::rotateZ(1.1f),
        mat.get()));
    shapes.push_back(std::make_shared<Sphere>(Vec3f(0.0f, 0.0f, 0.0f), 2.5f * kScale, mat.get()));

    BVH bvh;
    bvh.build(shapes);

    std::uniform_real_distribution<float> origDist(-16.0f * kScale, 16.0f * kScale);
    std::uniform_real_distribution<float> targetDist(-10.0f * kScale, 10.0f * kScale);
    std::uniform_real_distribution<float> dirDist(-1.0f, 1.0f);
    int hits = 0;
    for (int i = 0; i < 800; ++i) {
        Vec3f o(origDist(rng), origDist(rng), origDist(rng));
        Vec3f d;
        if (i < 60) {
            const int axis = i % 3;
            const float sign = (i & 1) ? 1.0f : -1.0f;
            d = Vec3f(axis == 0 ? sign : 0.0f, axis == 1 ? sign : 0.0f, axis == 2 ? sign : 0.0f);
        } else if (i < 460) {
            Vec3f tgt(targetDist(rng), targetDist(rng), targetDist(rng));
            d = tgt - o;
            if (d.lengthSquared() < 1e-16f) d = Vec3f(1.0f, 0.0f, 0.0f);
            d = d.normalized();
        } else {
            do {
                d = Vec3f(dirDist(rng), dirDist(rng), dirDist(rng));
            } while (d.lengthSquared() < 1e-4f);
            d = d.normalized();
        }
        Ray rBvh(o, d, 1e-8f, 100.0f * kScale);
        Ray rBrute(o, d, 1e-8f, 100.0f * kScale);
        SurfaceInteraction siBvh, siBrute;
        const bool hBvh = bvh.intersect(rBvh, siBvh);
        const bool hBrute = bruteIntersect(shapes, rBrute, siBrute);
        ASSERT_EQ(hBvh, hBrute) << "tiny ray " << i;
        if (hBvh) {
            ++hits;
            EXPECT_NEAR(siBvh.t, siBrute.t, 1e-3f * kScale) << "tiny ray " << i;
        }
        Ray rSh(o, d, 1e-8f, 100.0f * kScale);
        EXPECT_EQ(bvh.intersectAny(rSh), bruteIntersectAny(shapes, rSh)) << "tiny shadow ray " << i;
    }
    EXPECT_GT(hits, 80);
}
