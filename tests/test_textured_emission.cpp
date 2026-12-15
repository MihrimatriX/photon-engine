// test_textured_emission.cpp — Dokulu emisyon (F7.20): emisyon dokusu yüzeyde okunur ve yayıcı
// üçgenler ışık olarak o dokuyla örneklenir. Eskiden doku ortalaması alınıyordu: ekranın parlak
// yarısı ile karanlık yarısı sahneyi aynı aydınlatıyordu.
#include <gtest/gtest.h>
#include "core/image/image.h"
#include "engine/scene.h"
#include "geometry/mesh.h"
#include "integrators/path_tracer.h"
#include "lights/area_light.h"
#include "materials/disney.h"
#include "materials/lambertian.h"
#include "samplers/independent_sampler.h"
#include <memory>
#include <vector>

using namespace photon;

namespace {

/// Sol yarısı (u < 0.5) beyaz, sağ yarısı siyah doku.
std::shared_ptr<Image> halfBrightTexture() {
    auto img = std::make_shared<Image>(64, 64);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) img->setPixel(x, y, x < 32 ? Color3f(1.0f) : Color3f(0.0f));
    return img;
}

std::shared_ptr<TriangleMesh> quad(float x0, float x1, float y, const Material* mat) {
    const std::vector<Vec3f> pos = {{x0, y, -0.5f}, {x1, y, -0.5f}, {x1, y, 0.5f}, {x0, y, 0.5f}};
    const std::vector<Vec2f> uv = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    return std::make_shared<TriangleMesh>(pos, std::vector<Vec3f>(4, Vec3f(0, -1, 0)), uv,
                                          std::vector<uint32_t>{0, 1, 2, 0, 2, 3}, mat);
}

/// Zemindeki (x, 0, 0) noktasından kameraya dönen ışınım (2 sekme, N örnek ortalaması).
float floorRadiance(const Scene& scene, float x, int samples, uint64_t seed) {
    PathTracer tracer(2, 1);
    IndependentSampler sampler(seed);
    double sum = 0.0;
    for (int i = 0; i < samples; ++i) {
        Ray ray(Vec3f(x, 0.5f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f));
        sum += tracer.Li(ray, scene, sampler).g;
    }
    return static_cast<float>(sum / samples);
}

struct Rig {
    std::shared_ptr<Material> emitter, floorMat;
    Scene scene;
};

void addFloor(Rig& r) {
    r.floorMat = std::make_shared<Lambertian>(Color3f(0.8f));
    const std::vector<Vec3f> pos = {{-4, 0, -4}, {4, 0, -4}, {4, 0, 4}, {-4, 0, 4}};
    r.scene.addShape(std::make_shared<TriangleMesh>(pos, std::vector<Vec3f>(4, Vec3f(0, 1, 0)), std::vector<Vec2f>{},
                                                    std::vector<uint32_t>{0, 1, 2, 0, 2, 3}, r.floorMat.get()));
}

} // namespace

TEST(TexturedEmission, MaterialReadsTextureAndReportsAverage) {
    DisneyMaterial mat(Color3f(0.0f), 0.0f, 1.0f, 0.0f);
    mat.setEmission(Color3f(8.0f, 4.0f, 2.0f));
    EXPECT_FALSE(mat.hasTexturedEmission());
    mat.setEmissionImage(halfBrightTexture());
    ASSERT_TRUE(mat.hasTexturedEmission());
    EXPECT_NEAR(mat.averageEmission().r, 4.0f, 1e-3f);
    EXPECT_NEAR(mat.emission().r, 8.0f, 1e-6f);

    SurfaceInteraction si;
    si.normal = si.ng = Vec3f(0, 1, 0);
    si.uv = Vec2f(0.25f, 0.5f);
    EXPECT_NEAR(mat.emitted(si).r, 8.0f, 1e-3f);
    EXPECT_NEAR(mat.emitted(si).b, 2.0f, 1e-3f);
    si.uv = Vec2f(0.75f, 0.5f);
    EXPECT_TRUE(mat.emitted(si).isBlack());
}

TEST(TexturedEmission, TriangleLightSamplesTextureAtThePoint) {
    DisneyMaterial mat(Color3f(0.0f), 0.0f, 1.0f, 0.0f);
    mat.setEmission(Color3f(8.0f));
    mat.setEmissionImage(halfBrightTexture());
    // u = x ekseninde 0…1: üçgenin x < 0.5 kısmı parlak.
    TriangleLight light(Vec3f(0, 2, 0), Vec3f(1, 2, 0), Vec3f(0, 2, 1), mat.averageEmission(), Vec2f(0, 0), Vec2f(1, 0),
                        Vec2f(0, 1), &mat);
    // Üçgende u < 0.5 bölgesinin alan oranı 3/4.
    EXPECT_NEAR(light.radiance().g, 6.0f, 0.35f);

    SurfaceInteraction ref;
    ref.point = Vec3f(0.3f, 0.0f, 0.3f);
    ref.normal = ref.ng = Vec3f(0, 1, 0);
    IndependentSampler sampler(3);
    int bright = 0, dark = 0;
    for (int i = 0; i < 2000; ++i) {
        const LightSample ls = light.sampleLi(ref, sampler.get2D());
        // Siyah bölgeye düşen örnek katkısızdır: Li = 0 ve pdf = 0 döner (yön ve uzaklık yine doludur).
        if (!(ls.distance > 0.0f)) continue;
        const Vec3f p = ref.point + ls.wi * ls.distance;
        // Doku kenarlarında çift doğrusal süzme (ve u = 0'da sarma) geçiş verir; kenarlar ölçülmez.
        if (p.x > 0.03f && p.x < 0.47f) {
            EXPECT_GT(ls.pdf, 0.0f);
            EXPECT_NEAR(ls.Li.g, 8.0f, 1e-3f);
            ++bright;
        } else if (p.x > 0.53f && p.x < 0.97f) {
            EXPECT_TRUE(ls.Li.isBlack());
            ++dark;
        }
    }
    EXPECT_GT(bright, 900);
    EXPECT_GT(dark, 250);
}

// Yarısı parlak dokulu 2×1 panel, aynı yerdeki 1×1 sabit yayıcıyla aynı aydınlatmayı verir
// (NEE + BSDF çarpması + MIS birlikte); doku ortalaması alınsaydı panelin altı simetrik olurdu.
TEST(TexturedEmission, HalfBrightPanelMatchesHalfSizeConstantEmitter) {
    Rig textured;
    {
        auto d = std::make_shared<DisneyMaterial>(Color3f(0.0f), 0.0f, 1.0f, 0.0f);
        d->setEmission(Color3f(8.0f));
        d->setEmissionImage(halfBrightTexture());
        textured.emitter = d;
        textured.scene.addShape(quad(-1.0f, 1.0f, 1.0f, d.get()));
        addFloor(textured);
        textured.scene.buildAccelerator();
    }
    Rig reference;
    {
        auto d = std::make_shared<DisneyMaterial>(Color3f(0.0f), 0.0f, 1.0f, 0.0f);
        d->setEmission(Color3f(8.0f));
        reference.emitter = d;
        reference.scene.addShape(quad(-1.0f, 0.0f, 1.0f, d.get()));
        addFloor(reference);
        reference.scene.buildAccelerator();
    }
    ASSERT_GT(textured.scene.lights().size(), 0u);

    const int N = 20000;
    const float tl = floorRadiance(textured.scene, -0.6f, N, 11), tr = floorRadiance(textured.scene, 0.6f, N, 12);
    const float rl = floorRadiance(reference.scene, -0.6f, N, 13), rr = floorRadiance(reference.scene, 0.6f, N, 14);
    EXPECT_NEAR(tl / rl, 1.0f, 0.04f);
    EXPECT_NEAR(tr / rr, 1.0f, 0.05f);
    EXPECT_GT(tl, 2.0f * tr); // parlak yarının altı belirgin aydınlık
}
