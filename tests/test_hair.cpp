// test_hair.cpp — Saç ve kürk geometrisi (HairCurves) + Chiang 2016 BSDF (HairMaterial) doğrulama testleri:
// 1. Kayıpsız beyaz fırın testi (σ_a = 0 → enerji korunumu ≈ 1.00)
// 2. Pearson Ki-kare testi (sampleWithLobe dağılımı pdf ile birebir eşleşir)
// 3. Melanin ve renk ters çevirmesi (sarı / kestane / siyah / kızıl)
// 4. Embree 4 ROUND_LINEAR_CURVE ve CPU segment BVH kesişim + render eşleşmesi
// 5. Proje JSON gidiş-dönüşü (SceneNodeType::Hair + HairMaterial)
#include <gtest/gtest.h>
#include "core/math/constants.h"
#include "engine/renderer.h"
#include "engine/scene.h"
#include "geometry/hair_curves.h"
#include "lights/environment_light.h"
#include "materials/hair_bsdf.h"
#include "samplers/independent_sampler.h"
#include "camera/perspective_camera.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <cmath>
#include <filesystem>
#include <memory>
#include <vector>

using namespace photon;

TEST(Hair, WhiteFurnaceLosslessEnergyConservation) {
    // σ_a = (0, 0, 0) → hiç soğurma yok; tüm yönlere integral Σ A_p · M_p · N_p = 1.0000 olmalı.
    const float betaMs[] = {0.18f, 0.35f, 0.65f};
    const float hs[] = {-0.6f, 0.0f, 0.45f};
    const float thetaDegs[] = {0.0f, 35.0f, 65.0f};

    for (float bm : betaMs) {
        HairMaterial hair(Color3f(0.0f), bm, bm, 2.0f, 1.55f);
        for (float h : hs) {
            for (float deg : thetaDegs) {
                SurfaceInteraction si;
                si.tangent = Vec3f(1.0f, 0.0f, 0.0f);
                si.normal = Vec3f(0.0f, 0.0f, 1.0f);
                si.ng = si.normal;
                si.uv = Vec2f(0.5f, 0.5f * (h + 1.0f));

                const float th = deg * DEG_TO_RAD;
                const Vec3f wo(std::sin(th), 0.0f, std::cos(th));

                IndependentSampler rng(1001 + static_cast<uint64_t>(deg * 10));
                constexpr int N = 16000;
                double sumR = 0.0, sumG = 0.0, sumB = 0.0;
                for (int i = 0; i < N; ++i) {
                    Vec3f wi;
                    Color3f f;
                    float pdf = 0.0f;
                    if (hair.sampleWithLobe(wo, si, rng.get1D(), rng.get2D(), wi, f, pdf) && pdf > 0.0f) {
                        const float cosI = std::abs(wi.dot(si.normal));
                        const Color3f w = f * (cosI / pdf);
                        if (w.isFinite()) {
                            sumR += w.r;
                            sumG += w.g;
                            sumB += w.b;
                        }
                    }
                }
                EXPECT_NEAR(sumR / N, 1.0, 0.025) << "bm=" << bm << " h=" << h << " deg=" << deg;
                EXPECT_NEAR(sumG / N, 1.0, 0.025) << "bm=" << bm << " h=" << h << " deg=" << deg;
                EXPECT_NEAR(sumB / N, 1.0, 0.025) << "bm=" << bm << " h=" << h << " deg=" << deg;
            }
        }
    }
}

TEST(Hair, ChiSquareSamplingMatchesPdf) {
    // 2B küresel kutulama (sin θ_i ∈ [-1, 1] × φ_i ∈ [-π, π]): dω = d(sin θ_i) dφ_i (alan eşit!).
    HairMaterial hair = HairMaterial::fromMelanin(1.2f, 0.4f, 0.3f, 0.35f, 2.5f, 1.55f);
    SurfaceInteraction si;
    si.tangent = Vec3f(1.0f, 0.0f, 0.0f);
    si.normal = Vec3f(0.0f, 0.0f, 1.0f);
    si.ng = si.normal;
    si.uv = Vec2f(0.5f, 0.65f); // h = 0.3
    const Vec3f wo = Vec3f(0.4f, 0.2f, 0.894427f).normalized();

    constexpr int kSinBins = 12;
    constexpr int kPhiBins = 24;
    constexpr int kTotalBins = kSinBins * kPhiBins;
    constexpr int kSamples = 180000;

    std::vector<double> obs(kTotalBins, 0.0);
    IndependentSampler rng(4242);
    for (int i = 0; i < kSamples; ++i) {
        Vec3f wi;
        Color3f f;
        float pdf = 0.0f;
        if (!hair.sampleWithLobe(wo, si, rng.get1D(), rng.get2D(), wi, f, pdf)) continue;
        const float sinT = std::clamp(wi.x, -0.99999f, 0.99999f);
        const float phi = std::atan2(wi.y, wi.z);
        const int sb = std::clamp(static_cast<int>((sinT + 1.0f) * 0.5f * kSinBins), 0, kSinBins - 1);
        const int pb = std::clamp(static_cast<int>((phi + PI) / TWO_PI * kPhiBins), 0, kPhiBins - 1);
        obs[static_cast<size_t>(sb * kPhiBins + pb)] += 1.0;
    }

    // Beklenen sayılar: her kutu üzerinde 4×4 orta nokta integrali ile ∫ pdf d(sin θ) dφ
    double chi2 = 0.0;
    int dof = 0;
    const double dSin = 2.0 / kSinBins;
    const double dPhi = TWO_PI / kPhiBins;
    constexpr int kSub = 4;
    for (int sb = 0; sb < kSinBins; ++sb) {
        for (int pb = 0; pb < kPhiBins; ++pb) {
            double prob = 0.0;
            for (int sy = 0; sy < kSub; ++sy) {
                const double sinT = -1.0 + (sb + (sy + 0.5) / kSub) * dSin;
                const double cosT = std::sqrt(std::max(0.0, 1.0 - sinT * sinT));
                for (int sx = 0; sx < kSub; ++sx) {
                    const double phi = -PI + (pb + (sx + 0.5) / kSub) * dPhi;
                    const Vec3f wi(static_cast<float>(sinT),
                                   static_cast<float>(cosT * std::sin(phi)),
                                   static_cast<float>(cosT * std::cos(phi)));
                    prob += static_cast<double>(hair.pdf(wo, wi, si)) * (dSin / kSub) * (dPhi / kSub);
                }
            }
            const double expCnt = prob * kSamples;
            if (expCnt >= 10.0) {
                const double diff = obs[static_cast<size_t>(sb * kPhiBins + pb)] - expCnt;
                chi2 += (diff * diff) / expCnt;
                ++dof;
            }
        }
    }
    ASSERT_GT(dof, 50);
    // Ki-kare / serbestlik derecesi 1.0 civarında olmalı (< 1.5 güvenle eşleşmeyi kanıtlar)
    EXPECT_LT(chi2 / static_cast<double>(dof), 1.5) << "chi2=" << chi2 << " dof=" << dof;
}

TEST(Hair, MelaninAndColorInversionBehavePhysically) {
    const Color3f blonde = HairMaterial::sigmaAFromMelanin(0.3f, 0.1f);
    const Color3f black = HairMaterial::sigmaAFromMelanin(8.0f, 0.0f);
    const Color3f ginger = HairMaterial::sigmaAFromMelanin(0.2f, 1.2f);
    // Siyah saç sarıdan çok daha fazla soğurur; kızılda mavi soğurma kırmızıdan yüksektir
    EXPECT_GT(black.r, blonde.r * 5.0f);
    EXPECT_GT(ginger.b, ginger.r * 2.0f);

    const Color3f darkCol = HairMaterial::sigmaAFromReflectance(Color3f(0.1f, 0.05f, 0.02f), 0.3f);
    const Color3f brightCol = HairMaterial::sigmaAFromReflectance(Color3f(0.8f, 0.7f, 0.5f), 0.3f);
    EXPECT_GT(darkCol.r, brightCol.r * 5.0f);
}

TEST(Hair, CurveIntersectionAndRenderMatchEmbreeAndOwnBvh) {
    auto hairMat = std::make_shared<HairMaterial>(HairMaterial::fromMelanin(0.8f, 0.3f, 0.25f, 0.3f, 2.0f));
    auto hair = std::make_shared<HairCurves>(hairMat.get());
    for (int i = -6; i <= 6; ++i) {
        const float x = static_cast<float>(i) * 0.08f;
        hair->addStrand({{x, -0.6f, 0.0f}, {x * 1.05f, 0.0f, 0.04f}, {x * 1.1f, 0.6f, -0.02f}}, 0.025f, 0.008f);
    }
    hair->build();

    // 1. Doğrudan ışın kesişimi: Embree 4 ROUND_LINEAR_CURVE vs yerleşik BVH
    auto runSingleRay = [&](bool ownBvh, SurfaceInteraction& outSi) -> bool {
        Scene::setPreferOwnBvh(ownBvh);
        Scene sc;
        sc.retainMaterial(hairMat);
        sc.addShape(hair);
        sc.buildAccelerator();
        Ray r(Vec3f(0.0f, 0.25f, 2.0f), Vec3f(0.0f, 0.0f, -1.0f));
        const bool ok = sc.intersect(r, outSi);
        Scene::setPreferOwnBvh(false);
        return ok;
    };

    SurfaceInteraction siEmbree, siOwn;
    ASSERT_TRUE(runSingleRay(false, siEmbree));
    ASSERT_TRUE(runSingleRay(true, siOwn));
    EXPECT_NEAR(siEmbree.t, siOwn.t, 2e-3f);
    EXPECT_GT(siEmbree.normal.dot(siOwn.normal), 0.99f);
    EXPECT_GT(siEmbree.tangent.dot(siOwn.tangent), 0.999f);

    // 2. Kürk tutamı render testi (Embree ve CPU BVH ortalama parlaklığı eşleşmeli)
    auto renderPatch = [&](bool ownBvh) -> Color3f {
        Scene::setPreferOwnBvh(ownBvh);
        Scene sc;
        sc.retainMaterial(hairMat);
        sc.addShape(hair);
        sc.setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 2.0f));
        sc.setBackground(Background{Background::Mode::Color, Color3f(0.0f)});
        sc.buildAccelerator();
        PerspectiveCamera cam(Vec3f(0.0f, 0.0f, 1.5f), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 40.0f, 1.0f);
        RenderSettings rs;
        rs.width = 32;
        rs.height = 32;
        rs.samplesPerPixel = 16;
        rs.maxBounces = 4;
        Renderer renderer;
        Image img = renderer.render(sc, cam, rs);
        Scene::setPreferOwnBvh(false);
        Color3f sum(0.0f);
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) sum += img.getPixel(x, y);
        return sum / static_cast<float>(img.width() * img.height());
    };

    const Color3f avgEmbree = renderPatch(false);
    const Color3f avgOwn = renderPatch(true);
    EXPECT_GT(avgEmbree.luminance(), 0.05f);
    EXPECT_NEAR(avgEmbree.r, avgOwn.r, avgEmbree.r * 0.08f);
    EXPECT_NEAR(avgEmbree.g, avgOwn.g, avgEmbree.g * 0.08f);
    EXPECT_NEAR(avgEmbree.b, avgOwn.b, avgEmbree.b * 0.08f);
}

TEST(Hair, ProjectIoRoundTripsHairNodeAndMaterial) {
    namespace fs = std::filesystem;
    const fs::path projPath = fs::temp_directory_path() / "photon_test_hair.photon";
    std::error_code ec;

    auto mat = std::make_shared<HairMaterial>(Color3f(0.4f, 0.7f, 1.2f), 0.25f, 0.4f, 3.0f, 1.55f);
    auto hair = std::make_shared<HairCurves>(mat.get());
    hair->addStrand({{0, 0, 0}, {0, 0.5f, 0.1f}, {0, 1.0f, 0.0f}}, 0.02f, 0.005f);
    hair->addStrand({{0.1f, 0, 0}, {0.1f, 0.6f, -0.05f}}, 0.015f, 0.004f);
    hair->build();

    SceneGraph graph;
    auto node = std::make_unique<SceneNode>("FurPatch", SceneNodeType::Hair);
    node->hair = hair;
    node->material = mat;
    graph.root()->addChild(std::move(node));

    std::string err;
    ASSERT_TRUE(saveProject(projPath.string(), graph, ProjectData{}, &err)) << err;
    SceneGraph loadedGraph;
    ProjectData loadedData;
    ASSERT_TRUE(loadProject(projPath.string(), loadedGraph, loadedData, &err)) << err;
    fs::remove(projPath, ec);

    ASSERT_EQ(loadedGraph.root()->children.size(), 1u);
    const SceneNode& rn = *loadedGraph.root()->children[0];
    EXPECT_EQ(rn.type, SceneNodeType::Hair);
    ASSERT_NE(rn.hair, nullptr);
    EXPECT_EQ(rn.hair->strandCount(), 2u);
    EXPECT_EQ(rn.hair->segmentCount(), 3u);
    const auto* rm = dynamic_cast<const HairMaterial*>(rn.material.get());
    ASSERT_NE(rm, nullptr);
    EXPECT_NEAR(rm->sigmaA().r, 0.4f, 1e-4f);
    EXPECT_NEAR(rm->betaM(), 0.25f, 1e-4f);
    EXPECT_NEAR(rm->alphaDeg(), 3.0f, 1e-4f);
}
