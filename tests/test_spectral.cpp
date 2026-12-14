// test_spectral.cpp — Tam spektral render (4 kanallı hero dalga boyu örneklemesi) doğrulama testleri:
// 1. Jakob & Hanika 2019 RGB ↔ Spektrum gidiş-dönüş doğruluğu (beyaz tam, renkler < %1)
// 2. Planck kara cisim ve ölçülmüş metal (Au, Ag, Cu) spektral özellikleri
// 3. Spektral beyaz fırın testi (Lambertian, Disney, Dielectric, ince film sabun köpüğü ≈ 1.00)
// 4. Spektral ince film girişimi renk kayması (450 nm vs 620 nm)
// 5. Dispersif prizma gökkuşağı ayrımı (kırmızı vs mavi farklı çıkış açılarında)
// 6. Dispersiyonsuz Cornell sahnesinde Spektral ↔ RGB uyumu
#include <gtest/gtest.h>
#include "core/color/spectral.h"
#include "engine/renderer.h"
#include "engine/scene.h"
#include "geometry/mesh.h"
#include "geometry/sphere.h"
#include "integrators/path_tracer.h"
#include "lights/area_light.h"
#include "lights/directional_light.h"
#include "lights/environment_light.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/lambertian.h"
#include "samplers/independent_sampler.h"
#include "camera/perspective_camera.h"

#include <cmath>
#include <memory>
#include <vector>

using namespace photon;

TEST(Spectral, RgbToSpectrumRoundTripAccuracy) {
    constexpr int N = 4096;
    auto roundTrip = [&](const Color3f& target, bool illuminant) -> Color3f {
        Color3f sum(0.0f);
        for (int i = 0; i < N; ++i) {
            const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(N);
            const SampledWavelengths swl = sampleHeroWavelengths(u);
            const SampledSpectrum sp = illuminant ? rgbToIlluminantSpectrum(target, swl)
                                                  : rgbToAlbedoSpectrum(target, swl);
            if (!illuminant) {
                for (int k = 0; k < 4; ++k) {
                    EXPECT_GE(sp.v[k], 0.0f);
                    EXPECT_LE(sp.v[k], 1.0001f);
                }
            }
            sum += spectrumToRGB(sp, swl);
        }
        return sum / static_cast<float>(N);
    };

    // Beyaz ve gri tam eşleşmeli
    const Color3f w = roundTrip(Color3f(1.0f, 1.0f, 1.0f), false);
    EXPECT_NEAR(w.r, 1.0f, 2e-3f);
    EXPECT_NEAR(w.g, 1.0f, 2e-3f);
    EXPECT_NEAR(w.b, 1.0f, 2e-3f);

    // İç yansıtma renkleri (albedo)
    const Color3f tests[] = {
        {0.8f, 0.2f, 0.15f},
        {0.15f, 0.75f, 0.25f},
        {0.2f, 0.35f, 0.85f},
        {0.85f, 0.75f, 0.2f},
        {0.2f, 0.75f, 0.8f},
    };
    for (const Color3f& t : tests) {
        const Color3f rt = roundTrip(t, false);
        EXPECT_NEAR(rt.r, t.r, 0.015f);
        EXPECT_NEAR(rt.g, t.g, 0.015f);
        EXPECT_NEAR(rt.b, t.b, 0.015f);
    }

    // HDR ışık kaynağı (illuminant)
    const Color3f hdr(8.0f, 3.0f, 1.0f);
    const Color3f rtHdr = roundTrip(hdr, true);
    EXPECT_NEAR(rtHdr.r, hdr.r, 0.15f);
    EXPECT_NEAR(rtHdr.g, hdr.g, 0.15f);
    EXPECT_NEAR(rtHdr.b, hdr.b, 0.15f);
}

TEST(Spectral, BlackbodyAndMeasuredConductorsArePhysical) {
    SampledWavelengths fixed;
    fixed.lambda[0] = 650.0f;
    fixed.lambda[1] = 550.0f;
    fixed.lambda[2] = 450.0f;
    fixed.lambda[3] = 400.0f;

    const SampledSpectrum warm = blackbodySpectrum(2200.0f, fixed);
    const SampledSpectrum cool = blackbodySpectrum(12000.0f, fixed);
    EXPECT_GT(warm.v[0], warm.v[2] * 3.0f); // 2200K: kırmızı >> mavi
    EXPECT_GT(cool.v[2], cool.v[0] * 1.5f); // 12000K: mavi > kırmızı

    // Altın kırmızıda çok yüksek yansıtır, mavide düşük; gümüş her dalga boyunda çok yüksek
    auto [auNR, auKR] = measuredConductorIor(ConductorPreset::Gold, 650.0f);
    auto [auNB, auKB] = measuredConductorIor(ConductorPreset::Gold, 430.0f);
    const float auReflR = conductorFresnelSpectral(1.0f, auNR, auKR);
    const float auReflB = conductorFresnelSpectral(1.0f, auNB, auKB);
    EXPECT_GT(auReflR, 0.90f);
    EXPECT_LT(auReflB, 0.45f);

    auto [agNR, agKR] = measuredConductorIor(ConductorPreset::Silver, 650.0f);
    auto [agNB, agKB] = measuredConductorIor(ConductorPreset::Silver, 430.0f);
    EXPECT_GT(conductorFresnelSpectral(1.0f, agNR, agKR), 0.95f);
    EXPECT_GT(conductorFresnelSpectral(1.0f, agNB, agKB), 0.92f);
}

TEST(Spectral, WhiteFurnaceConservesEnergyAcrossMaterials) {
    auto testFurnace = [](const std::shared_ptr<Material>& mat, const char* label) {
        Scene sc;
        sc.retainMaterial(mat);
        sc.addShape(std::make_shared<Sphere>(Vec3f(0.0f), 1.0f, mat.get()));
        sc.setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 2.0f));
        sc.buildAccelerator();

        PathTracer pt(12, 10);
        pt.setSpectralMode(true);
        IndependentSampler rng(5150);
        const Ray r(Vec3f(0.0f, 0.0f, 3.0f), Vec3f(0.0f, 0.0f, -1.0f));
        constexpr int N = 2048;
        Color3f sum(0.0f);
        for (int i = 0; i < N; ++i) sum += pt.Li(r, sc, rng);
        const Color3f avg = sum / static_cast<float>(N);
        EXPECT_NEAR(avg.r, 1.0f, 0.03f) << label;
        EXPECT_NEAR(avg.g, 1.0f, 0.03f) << label;
        EXPECT_NEAR(avg.b, 1.0f, 0.03f) << label;
    };

    testFurnace(std::make_shared<Lambertian>(Color3f(1.0f)), "Lambertian");
    testFurnace(std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, 0.35f, 0.5f), "Disney");
    auto dispGlass = std::make_shared<Dielectric>(1.55f, Color3f(1.0f), 0.0f);
    dispGlass->setAbbe(30.0f);
    testFurnace(dispGlass, "DispersiveDielectric");
    auto bubble = std::make_shared<Dielectric>(1.33f, Color3f(1.0f), 0.0f);
    bubble->setThinWalled(true);
    bubble->setThinFilm(480.0f);
    testFurnace(bubble, "ThinFilmBubble");
}

TEST(Spectral, ThinFilmBubbleShowsChromaticIridescence) {
    auto evalThickness = [](float nm) -> Color3f {
        auto bubble = std::make_shared<Dielectric>(1.45f, Color3f(1.0f), 0.0f);
        bubble->setThinWalled(true);
        bubble->setThinFilm(nm);
        Scene sc;
        sc.retainMaterial(bubble);
        sc.addShape(std::make_shared<Sphere>(Vec3f(0.0f), 1.0f, bubble.get()));
        // Üst yarı küre beyaz, alt yarı küre siyah: yalnız yansıyan kol görünsün (girişim rengi saf)
        sc.addLight(std::make_shared<AreaLight>(Vec3f(-4.0f, 0.0f, 2.5f), Vec3f(8.0f, 0.0f, 0.0f),
                                                Vec3f(0.0f, 8.0f, 0.0f), Color3f(5.0f), true));
        sc.buildAccelerator();

        PathTracer pt(4, 8);
        pt.setSpectralMode(true);
        IndependentSampler rng(77);
        const Ray r(Vec3f(0.0f, 0.0f, 2.2f), Vec3f(0.0f, 0.0f, -1.0f));
        Color3f sum(0.0f);
        for (int i = 0; i < 1024; ++i) sum += pt.Li(r, sc, rng);
        return sum / 1024.0f;
    };

    const Color3f c1 = evalThickness(220.0f);
    const Color3f c2 = evalThickness(320.0f);
    // İki farklı kalınlık belirgin biçimde farklı R/B oranları üretmeli (girişim renkleri)
    const float rb1 = c1.r / std::max(c1.b, 1e-4f);
    const float rb2 = c2.r / std::max(c2.b, 1e-4f);
    EXPECT_GT(std::abs(rb1 - rb2), 0.35f) << "c1=(" << c1.r << "," << c1.g << "," << c1.b
                                          << ") c2=(" << c2.r << "," << c2.g << "," << c2.b << ")";
}

TEST(Spectral, DispersiveGlassSeparatesRedAndBlueByAngle) {
    // 25° eğimli düz üst yüzlü kama prizma: alttan dik giren beyaz ışın üst yüzünden kırılıp çıkar.
    // Mavi (n yüksek) kırmızıdan (n düşük) daha büyük açıyla +x yönüne bükülür.
    auto prismMat = std::make_shared<Dielectric>(1.7f, Color3f(1.0f), 0.0f);
    prismMat->setAbbe(20.0f); // Güçlü flint cam dispersiyonu

    const float nRed = cauchyIor(1.7f, 20.0f, 650.0f);
    const float nBlue = cauchyIor(1.7f, 20.0f, 440.0f);
    EXPECT_GT(nBlue, nRed + 0.02f);

    const float slope = std::tan(25.0f * DEG_TO_RAD);
    std::vector<Vec3f> pos;
    std::vector<Vec3f> nrm;
    std::vector<uint32_t> idx;
    auto addFace = [&](Vec3f a, Vec3f b, Vec3f c, Vec3f d) {
        const uint32_t base = static_cast<uint32_t>(pos.size());
        const Vec3f n = (b - a).cross(c - a).normalized();
        pos.insert(pos.end(), {a, b, c, d});
        nrm.insert(nrm.end(), {n, n, n, n});
        idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    };
    const Vec3f b0(-1.0f, 0.0f, -1.0f), b1(1.0f, 0.0f, -1.0f), b2(1.0f, 0.0f, 1.0f), b3(-1.0f, 0.0f, 1.0f);
    const Vec3f t0(-1.0f, 1.0f - slope, -1.0f), t1(1.0f, 1.0f + slope, -1.0f),
                t2(1.0f, 1.0f + slope, 1.0f), t3(-1.0f, 1.0f - slope, 1.0f);
    addFace(b0, b1, b2, b3); // alt (-y)
    addFace(t0, t3, t2, t1); // üst (dış normal (-sin 25°, cos 25°, 0))
    addFace(b0, t0, t1, b1); // arka (-z)
    addFace(b3, b2, t2, t3); // ön (+z)
    addFace(b0, b3, t3, t0); // sol (-x)
    addFace(b1, t1, t2, b2); // sağ (+x)

    auto prism = std::make_shared<TriangleMesh>(pos, nrm, std::vector<Vec2f>{}, idx, prismMat.get());

    Scene sc;
    sc.retainMaterial(prismMat);
    sc.addShape(prism);
    // 25° kamadan y=4 düzlemine çıkış: kırmızı x≈x0+1.10, mavi x≈x0+1.27 → dar şerit ışık [1.18, 1.32]
    sc.addLight(std::make_shared<AreaLight>(Vec3f(1.18f, 4.0f, -2.0f), Vec3f(0.14f, 0.0f, 0.0f),
                                            Vec3f(0.0f, 0.0f, 4.0f), Color3f(20.0f), true));
    sc.buildAccelerator();

    PathTracer pt(8, 8);
    pt.setSpectralMode(true);
    float maxRedDom = 0.0f, maxBlueDom = 0.0f;
    for (int step = 0; step < 16; ++step) {
        const float x0 = -0.30f + static_cast<float>(step) * 0.04f;
        const Ray r(Vec3f(x0, -0.5f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f));
        IndependentSampler rng(300 + static_cast<uint64_t>(step));
        Color3f sum(0.0f);
        for (int s = 0; s < 512; ++s) sum += pt.Li(r, sc, rng);
        const Color3f c = sum / 512.0f;
        if (c.r + c.b > 0.5f) {
            maxRedDom = std::max(maxRedDom, c.r / std::max(c.b, 1e-3f));
            maxBlueDom = std::max(maxBlueDom, c.b / std::max(c.r, 1e-3f));
        }
    }
    EXPECT_GT(maxRedDom, 2.0f);
    EXPECT_GT(maxBlueDom, 2.0f);
}

TEST(Spectral, MatchesRgbOnNonDispersiveColoredBox) {
    auto redMat = std::make_shared<Lambertian>(Color3f(0.75f, 0.15f, 0.12f));
    auto greenMat = std::make_shared<Lambertian>(Color3f(0.15f, 0.7f, 0.2f));
    auto whiteMat = std::make_shared<Lambertian>(Color3f(0.75f, 0.75f, 0.75f));

    auto quad = [](Vec3f a, Vec3f b, Vec3f c, Vec3f d, const Material* m) {
        Vec3f n = (b - a).cross(c - a).normalized();
        std::vector<Vec3f> p = {a, b, c, d};
        std::vector<Vec3f> nn(4, n);
        std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
        return std::make_shared<TriangleMesh>(p, nn, std::vector<Vec2f>{}, idx, m);
    };

    Scene sc;
    sc.retainMaterial(redMat);
    sc.retainMaterial(greenMat);
    sc.retainMaterial(whiteMat);
    sc.addShape(quad({-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}, whiteMat.get()));   // zemin
    sc.addShape(quad({-1, 2, -1}, {-1, 2, 1}, {1, 2, 1}, {1, 2, -1}, whiteMat.get()));   // tavan
    sc.addShape(quad({-1, 0, -1}, {-1, 2, -1}, {1, 2, -1}, {1, 0, -1}, whiteMat.get())); // arka
    sc.addShape(quad({-1, 0, 1}, {-1, 2, 1}, {-1, 2, -1}, {-1, 0, -1}, redMat.get()));   // sol kırmızı
    sc.addShape(quad({1, 0, -1}, {1, 2, -1}, {1, 2, 1}, {1, 0, 1}, greenMat.get()));     // sağ yeşil
    sc.addLight(std::make_shared<AreaLight>(Vec3f(-0.35f, 1.98f, -0.35f), Vec3f(0.7f, 0, 0),
                                            Vec3f(0, 0, 0.7f), Color3f(8.0f), true));
    sc.buildAccelerator();

    PerspectiveCamera cam(Vec3f(0.0f, 1.0f, 2.8f), Vec3f(0.0f, 1.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 45.0f, 1.0f);
    RenderSettings rs;
    rs.width = 32;
    rs.height = 32;
    rs.samplesPerPixel = 64;
    rs.maxBounces = 5;

    Renderer renderer;
    rs.spectralMode = false;
    const Image imgRgb = renderer.render(sc, cam, rs);
    rs.spectralMode = true;
    const Image imgSpec = renderer.render(sc, cam, rs);

    auto meanColor = [](const Image& img) {
        Color3f s(0.0f);
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) s += img.getPixel(x, y);
        return s / static_cast<float>(img.width() * img.height());
    };
    const Color3f mRgb = meanColor(imgRgb);
    const Color3f mSpec = meanColor(imgSpec);
    EXPECT_GT(mRgb.luminance(), 0.1f);
    EXPECT_NEAR(mSpec.r, mRgb.r, mRgb.r * 0.05f);
    EXPECT_NEAR(mSpec.g, mRgb.g, mRgb.g * 0.05f);
    EXPECT_NEAR(mSpec.b, mRgb.b, mRgb.b * 0.05f);
}
