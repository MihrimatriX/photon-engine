// test_scene_warnings.cpp — Sessiz bozulmalar yerine açık davranış: tersi olmayan dönüşümler
// (F1.41) ve aynı düzlemde üst üste binen yayıcılar ([lighting-2026-12-12]).
#include <gtest/gtest.h>
#include "core/image/image.h"
#include "core/math/transform.h"
#include "engine/scene.h"
#include "lights/area_light.h"
#include "lights/emitter_overlap.h"
#include "materials/disney.h"
#include "materials/lambertian.h"
#include "scene/scene_graph.h"
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

using namespace photon;

TEST(DegenerateTransform, TryInverseReportsSingularMatrices) {
    Mat4f inv;
    EXPECT_TRUE(Mat4f::scale(Vec3f(2.0f, 3.0f, 4.0f)).tryInverse(inv));
    EXPECT_NEAR(inv.data[0][0], 0.5f, 1e-6f);
    EXPECT_FALSE(Mat4f::scale(Vec3f(1.0f, 0.0f, 1.0f)).tryInverse(inv));
    Mat4f nan = Mat4f::identity();
    nan.data[1][1] = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(nan.tryInverse(inv));
}

TEST(DegenerateTransform, IsInvertibleIsRelativeToScale) {
    EXPECT_TRUE(Transform{}.isInvertible());
    EXPECT_TRUE(Transform::scale(Vec3f(1e-4f)).isInvertible());   // mm'lik model metre sahnede
    EXPECT_TRUE(Transform::scale(Vec3f(1e5f)).isInvertible());
    EXPECT_TRUE((Transform::translate(Vec3f(5, 6, 7)) * Transform::rotateY(1.1f) * Transform::scale(Vec3f(0.01f, 2.0f, 30.0f)))
                    .isInvertible());
    EXPECT_FALSE(Transform::scale(Vec3f(0.0f)).isInvertible());
    EXPECT_FALSE(Transform::scale(Vec3f(1.0f, 1.0f, 0.0f)).isInvertible()); // yassılmış eksen
    EXPECT_FALSE(Transform(Mat4f::scale(Vec3f(1.0f, std::numeric_limits<float>::infinity(), 1.0f))).isInvertible());
    // Çakışan iki eksen (hacim yok) ölçek sıfır olmasa da tersinir değildir.
    Mat4f sheared = Mat4f::identity();
    sheared.data[0][1] = 1.0f;
    sheared.data[1][1] = 0.0f;
    EXPECT_FALSE(Transform(sheared).isInvertible());
    // Ebeveynden gelen sıfır ölçek çocukta da yakalanır.
    EXPECT_FALSE((Transform::scale(Vec3f(0.0f)) * Transform::translate(Vec3f(1, 0, 0))).isInvertible());
}

namespace {

std::shared_ptr<TriangleMesh> unitQuad() {
    return std::make_shared<TriangleMesh>(
        std::vector<Vec3f>{{-0.5f, -0.5f, 0}, {0.5f, -0.5f, 0}, {0.5f, 0.5f, 0}, {-0.5f, 0.5f, 0}}, std::vector<Vec3f>{},
        std::vector<Vec2f>{}, std::vector<uint32_t>{0, 1, 2, 0, 2, 3}, nullptr);
}

SceneNode* addQuad(SceneGraph& g, const char* name, const Transform& xf, std::shared_ptr<Material> mat) {
    auto n = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
    n->mesh = unitQuad();
    n->material = std::move(mat);
    n->localTransform = xf;
    return g.root()->addChild(std::move(n));
}

} // namespace

// Sıfır ölçekli parça eskiden ters yerine birim matrisle kesişiyordu: görünmemesi gereken nesne
// başlangıç noktasında, özgün boyutunda beliriyordu. Artık sahneye alınmaz ve adıyla bildirilir.
TEST(DegenerateTransform, ZeroScaleNodeIsSkippedAndReported) {
    SceneGraph g;
    auto mat = std::make_shared<Lambertian>(Color3f(0.8f));
    addQuad(g, "Sağlam", Transform::translate(Vec3f(0, 0, -5)), mat);
    addQuad(g, "Sıfır ölçekli", Transform::translate(Vec3f(3, 0, 0)) * Transform::scale(Vec3f(0.0f)), mat);

    Scene scene;
    g.compileInto(scene);
    scene.buildAccelerator();
    ASSERT_EQ(scene.warnings().size(), 1u);
    EXPECT_NE(scene.warnings()[0].find("Sıfır ölçekli"), std::string::npos);
    EXPECT_EQ(scene.warnings()[0].find("Sağlam"), std::string::npos);

    // Birim matrisle yorumlansaydı dörtgen z = 0'da, başlangıç noktasının çevresinde dururdu.
    SurfaceInteraction hit;
    Ray ray(Vec3f(0.1f, 0.1f, 2.0f), Vec3f(0, 0, -1));
    ASSERT_TRUE(scene.intersect(ray, hit));
    EXPECT_NEAR(hit.point.z, -5.0f, 1e-4f);
}

TEST(EmitterOverlap, CoplanarDuplicatesAreCountedNeighboursAreNot) {
    auto tri = [](Vec3f a, Vec3f b, Vec3f c) { return std::make_shared<TriangleLight>(a, b, c, Color3f(5.0f)); };
    std::vector<std::shared_ptr<Light>> owned;
    auto ptrs = [&] {
        std::vector<const Light*> p;
        for (const auto& l : owned) p.push_back(l.get());
        return p;
    };
    // Bir dörtgenin iki üçgeni (ortak kenar) ve yanında bir komşu (ortak köşe): örtüşme yok.
    owned = {tri({0, 0, 0}, {1, 0, 0}, {1, 1, 0}), tri({0, 0, 0}, {1, 1, 0}, {0, 1, 0}), tri({1, 0, 0}, {2, 0, 0}, {2, 1, 0})};
    EXPECT_EQ(countOverlappingEmitters(ptrs()), 0u);
    // Aynı üçgenin kopyası: bir çift.
    owned.push_back(tri({0, 0, 0}, {1, 0, 0}, {1, 1, 0}));
    EXPECT_EQ(countOverlappingEmitters(ptrs()), 1u);
    // Kısmen örtüşen, ters sarımlı üçgen de sayılır (yüzün yönü önemsiz).
    owned.push_back(tri({1.5f, 0.2f, 0}, {1.9f, 0.9f, 0}, {1.9f, 0.2f, 0}));
    EXPECT_EQ(countOverlappingEmitters(ptrs()), 2u);
    // Aynı yerde ama biraz yukarıda (paralel düzlem): örtüşme değil.
    owned = {tri({0, 0, 0}, {1, 0, 0}, {1, 1, 0}), tri({0, 0, 0.05f}, {1, 0, 0.05f}, {1, 1, 0.05f})};
    EXPECT_EQ(countOverlappingEmitters(ptrs()), 0u);
    // Mum alevi: ucunda yarıçapı onda bir milimetrenin altına inen 192 dilim. Yüzey tektir; uçtaki mikronluk
    // üçgenlerin yuvarlama payı kadar örtüşmesi uyarı sayılmaz.
    owned.clear();
    const float profile[][2] = {{0.0f, 0.0f}, {1e-4f, 2e-6f}, {3e-4f, 2e-5f}, {3e-3f, 2e-3f}, {5e-3f, 8e-3f}, {2.4e-3f, 0.02f}, {8e-4f, 0.027f}, {5e-5f, 0.0299f}, {0.0f, 0.03f}};
    const auto point = [&](const float (&p)[2], int s) {
        const float a = 6.2831853f * static_cast<float>(s % 192) / 192.0f;
        return Vec3f(-0.0792f + p[0] * std::cos(a), 0.153f + p[1], -0.0581f + p[0] * std::sin(a));
    };
    for (size_t r = 0; r + 1 < std::size(profile); ++r)
        for (int s = 0; s < 192; ++s) {
            owned.push_back(tri(point(profile[r], s), point(profile[r + 1], s), point(profile[r + 1], s + 1)));
            owned.push_back(tri(point(profile[r], s), point(profile[r + 1], s + 1), point(profile[r], s + 1)));
        }
    owned.push_back(tri({-1.3f, 0.9f, 0.5f}, {-1.0f, 0.9f, 0.9f}, {-1.3f, 1.6f, 0.5f})); // uzaktaki pencere
    EXPECT_EQ(countOverlappingEmitters(ptrs()), 0u);
    // Emisyon dokusu siyah olan yüzeyin kopyası ışık kaybettirmez; dokusu ışıyanınki sayılır.
    for (const bool glows : {false, true}) {
        auto tex = std::make_shared<Image>(4, 4);
        for (int i = 0; i < 16; ++i) tex->setPixel(i % 4, i / 4, glows ? Color3f(1.0f) : Color3f::black());
        DisneyMaterial mat(Color3f(0.5f), 0.0f, 0.5f, 0.5f);
        mat.setEmission(Color3f(1.0f));
        mat.setEmissionImage(tex);
        owned.clear();
        for (int i = 0; i < 2; ++i)
            owned.push_back(std::make_shared<TriangleLight>(Vec3f(0, 0, 0), Vec3f(1, 0, 0), Vec3f(1, 1, 0), Color3f(1.0f), Vec2f(0, 0), Vec2f(1, 0), Vec2f(1, 1), &mat));
        EXPECT_EQ(countOverlappingEmitters(ptrs()), glows ? 1u : 0u);
    }
    // Kesişen ama eş düzlemli olmayan üçgenler: örtüşme değil.
    owned = {tri({0, 0, 0}, {1, 0, 0}, {1, 1, 0}), tri({0.5f, 0.2f, -1}, {0.5f, 0.2f, 1}, {0.5f, 0.9f, 0})};
    EXPECT_EQ(countOverlappingEmitters(ptrs()), 0u);
}

TEST(EmitterOverlap, DuplicatedAreaLightRaisesSceneWarning) {
    Scene scene;
    for (int i = 0; i < 2; ++i)
        scene.addLight(std::make_shared<AreaLight>(Vec3f(-0.5f, 2.0f, -0.5f), Vec3f(1, 0, 0), Vec3f(0, 0, 1), Color3f(10.0f)));
    scene.buildAccelerator();
    ASSERT_EQ(scene.warnings().size(), 1u);
    EXPECT_NE(scene.warnings()[0].find("üst üste"), std::string::npos);

    Scene clean;
    clean.addLight(std::make_shared<AreaLight>(Vec3f(-0.5f, 2.0f, -0.5f), Vec3f(1, 0, 0), Vec3f(0, 0, 1), Color3f(10.0f)));
    clean.addLight(std::make_shared<AreaLight>(Vec3f(1.0f, 2.0f, -0.5f), Vec3f(1, 0, 0), Vec3f(0, 0, 1), Color3f(10.0f)));
    clean.buildAccelerator();
    EXPECT_TRUE(clean.warnings().empty());
}
