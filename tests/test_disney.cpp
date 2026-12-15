// Disney malzeme testleri: clearcoat enerji korunumu, Burley F0, küçük pürüzlülükte
// sonlu değerler, VNDF örnekleme ile pdf tutarlılığı ve doku/parametre çözümü.

#include <gtest/gtest.h>
#include "samplers/independent_sampler.h"
#include "materials/disney.h"
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/math/constants.h"
#include "core/random/rng.h"
#include "geometry/surface_interaction.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

using namespace photon;

TEST(ImageSampling, BilinearWrap) {
    Image img(2, 2);
    img.setPixel(0, 0, Color3f(1, 0, 0));
    img.setPixel(1, 0, Color3f(0, 1, 0));
    img.setPixel(0, 1, Color3f(0, 0, 1));
    img.setPixel(1, 1, Color3f(1, 1, 1));

    // Center of 2×2 → blend all four texels
    Color3f c = img.sampleBilinear(0.5f, 0.5f);
    EXPECT_GT(c.r, 0.2f);
    EXPECT_GT(c.g, 0.2f);
    EXPECT_GT(c.b, 0.2f);
    // Wrap: u=1.5 equals u=0.5
    Color3f c2 = img.sampleBilinear(1.5f, 0.5f);
    EXPECT_NEAR(c.r, c2.r, 1e-5f);
    EXPECT_NEAR(c.g, c2.g, 1e-5f);
    EXPECT_NEAR(c.b, c2.b, 1e-5f);
}

namespace {

SurfaceInteraction zUp() {
    SurfaceInteraction si;
    si.normal = Vec3f(0, 0, 1);
    si.ng = si.normal;
    si.tangent = Vec3f(1, 0, 0);
    si.uv = Vec2f(0.5f, 0.5f);
    return si;
}

/// Yönsel albedo A(wo) = ∫ f |cos| dωi, sample() ile Monte Carlo tahmini.
float albedo(const DisneyMaterial& mat, const Vec3f& wo, int n) {
    SurfaceInteraction si = zUp();
    RNG rng(99);
    double sum = 0.0;
    for (int i = 0; i < n; ++i) {
        Vec3f wi;
        Color3f f;
        float pdf = 0.0f;
        if (mat.sample(wo, si, rng.uniformFloat2D(), wi, f, pdf) && pdf > 0.0f) {
            sum += f.r * std::abs(wi.z) / pdf;
        }
    }
    return static_cast<float>(sum / n);
}

} // namespace

// Eski test "ClearCoatAddsEnergy" idi ve kaplamanın HER yönde değeri artırmasını
// bekliyordu. Enerji korunan kaplamada (materials-10) taban (1 - Fc) ile zayıflar,
// bu yüzden aynasal tepe dışında değer azalabilir. Artık iki şeyi test ediyoruz:
// aynasal yönde parlama eklenir ve yatay açıda toplam enerji artmaz.
TEST(DisneyMaterial, ClearCoatAddsHighlightWithoutEnergyGain) {
    DisneyMaterial mat(Color3f(0.8f), 0.0f, 0.3f, 0.5f);
    SurfaceInteraction si = zUp();
    Vec3f wo = Vec3f(0.3f, 0.0f, 0.954f).normalized();
    Vec3f mirror(-wo.x, -wo.y, wo.z);

    Color3f base = mat.eval(wo, mirror, si);
    mat.setClearCoat(1.0f);
    mat.setClearCoatRoughness(0.05f);
    Color3f coated = mat.eval(wo, mirror, si);
    EXPECT_GT(coated.r, base.r);

    DisneyMaterial white(Color3f(1.0f), 0.0f, 0.5f, 0.5f);
    for (float cosO : {0.9f, 0.15f}) {
        Vec3f w(std::sqrt(1.0f - cosO * cosO), 0.0f, cosO);
        white.setClearCoat(0.0f);
        float aBase = albedo(white, w, 200000);
        white.setClearCoat(1.0f);
        white.setClearCoatRoughness(0.1f);
        float aCoat = albedo(white, w, 200000);
        // Kaplama yalnızca (1-Fc) ile tabanı karıştırır: sonuç max(taban, 1)'i aşmamalı.
        EXPECT_LE(aCoat, std::max(aBase, 1.0f) + 0.02f) << "cosO=" << cosO;
        EXPECT_GT(aCoat, 0.5f);
    }
}

// materials-9: dielektrik F0 = 0.08·specular. Siyah taban, dik bakış ve wi = wo'da
// f = F0·D(z)·G / 4, D(z) = 1/(π α²), G = 1 → F0 = 4π α² f.
TEST(DisneyMaterial, SpecularF0IsBurley) {
    DisneyMaterial mat(Color3f(0.0f), 0.0f, 0.2f, 0.5f);
    SurfaceInteraction si = zUp();
    Vec3f n(0, 0, 1);
    float alpha = 0.2f * 0.2f;
    float f = mat.eval(n, n, si).r;
    EXPECT_NEAR(4.0f * PI * alpha * alpha * f, 0.04f, 1e-3f);
}

// materials-7: roughness 0.001 (α = 1e-6) eskiden D = inf → NaN üretiyordu.
TEST(DisneyMaterial, TinyRoughnessStaysFinite) {
    DisneyMaterial mat(Color3f(0.9f), 1.0f, 0.001f, 0.5f);
    SurfaceInteraction si = zUp();
    Vec3f wo = Vec3f(0.3f, 0.2f, 0.93f).normalized();
    Vec3f mirror(-wo.x, -wo.y, wo.z);
    EXPECT_TRUE(mat.eval(wo, mirror, si).isFinite());
    EXPECT_TRUE(std::isfinite(mat.pdf(wo, mirror, si)));
    RNG rng(5);
    for (int i = 0; i < 1000; ++i) {
        Vec3f wi;
        Color3f f;
        float pdf = 0.0f;
        if (!mat.sample(wo, si, rng.uniformFloat2D(), wi, f, pdf)) continue;
        ASSERT_TRUE(std::isfinite(f.r * std::abs(wi.z) / pdf));
    }
}

// VNDF örneklemesi ile pdf() tutarlı mı: pdf'in küre integrali = sample() başarı oranı,
// ve sample()'ın döndürdüğü pdf, pdf() ile aynı.
TEST(DisneyMaterial, SamplePdfMatchesPdf) {
    DisneyMaterial mat(Color3f(0.7f, 0.5f, 0.3f), 0.6f, 0.35f, 0.5f);
    mat.setAnisotropy(0.6f);
    mat.setClearCoat(0.5f);
    mat.setClearCoatRoughness(0.2f);
    SurfaceInteraction si = zUp();
    Vec3f wo = Vec3f(0.5f, 0.3f, 0.81f).normalized();

    RNG rng(17);
    const int nz = 1000;
    const int nphi = 400;
    double integral = 0.0;
    for (int i = 0; i < nz; ++i) {
        for (int j = 0; j < nphi; ++j) {
            float z = (static_cast<float>(i) + rng.uniformFloat()) / nz; // üst yarıküre
            float phi = TWO_PI * (static_cast<float>(j) + rng.uniformFloat()) / nphi;
            float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
            integral += mat.pdf(wo, Vec3f(r * std::cos(phi), r * std::sin(phi), z), si);
        }
    }
    integral *= TWO_PI / (static_cast<double>(nz) * nphi);

    int ok = 0;
    const int n = 100000;
    for (int i = 0; i < n; ++i) {
        Vec3f wi;
        Color3f f;
        float pdf = 0.0f;
        if (!mat.sample(wo, si, rng.uniformFloat2D(), wi, f, pdf)) continue;
        ++ok;
        if (i % 97 == 0) {
            EXPECT_NEAR(pdf, mat.pdf(wo, wi, si), 1e-3f * std::max(1.0f, pdf));
        }
    }
    EXPECT_NEAR(integral, static_cast<double>(ok) / n, 0.02);
}

TEST(DisneyMaterial, AnisotropyFollowsTangent) {
    DisneyMaterial mat(Color3f(1.0f), 1.0f, 0.4f, 0.5f);
    mat.setAnisotropy(0.9f);
    SurfaceInteraction si;
    si.normal = Vec3f(0, 1, 0);
    si.ng = si.normal;
    si.uv = Vec2f(0, 0);
    Vec3f wo(0, 1, 0);
    Vec3f wi = Vec3f(0.6f, 0.8f, 0.0f).normalized();

    si.tangent = Vec3f(1, 0, 0);
    float along = mat.eval(wo, wi, si).luminance();
    si.tangent = Vec3f(0, 0, 1);
    float across = mat.eval(wo, wi, si).luminance();
    EXPECT_GT(std::abs(along - across), 1e-4f);
}

// Kadife/kumaş: sheen koyu kumaşın kenarlarını (yatay bakışta) aydınlatır, dik bakışta
// neredeyse etkisizdir (Charlie sheen; lif dağılımı yatay mikro-normallerde yoğun).
TEST(DisneyMaterial, SheenBrightensGrazingRim) {
    DisneyMaterial mat(Color3f(0.02f, 0.03f, 0.08f), 0.0f, 0.8f, 0.3f);
    SurfaceInteraction si;
    si.normal = si.ng = Vec3f(0, 1, 0);
    si.tangent = Vec3f(1, 0, 0);
    auto albedo = [&](const Vec3f& wo) {
        IndependentSampler rng(5);
        float sum = 0.0f;
        constexpr int n = 40000;
        for (int i = 0; i < n; ++i) {
            BSDFSample bs;
            if (!mat.sampleFull(wo, si, rng.get1D(), rng.get2D(), bs) || bs.pdf <= 0.0f) continue;
            sum += bs.f.luminance() * std::abs(bs.wi.dot(si.normal)) / bs.pdf;
        }
        return sum / n;
    };
    const Vec3f grazing = Vec3f(0.99f, 0.14f, 0.0f).normalized();
    const Vec3f normal(0, 1, 0);
    mat.setSheen(0.0f);
    const float plainRim = albedo(grazing), plainFront = albedo(normal);
    mat.setSheen(1.0f);
    const float clothRim = albedo(grazing), clothFront = albedo(normal);
    EXPECT_GT(clothRim, plainRim + 0.1f);
    EXPECT_LT(clothFront - plainFront, 0.5f * (clothRim - plainRim));
}

TEST(DisneyMaterial, DiffuseTransmissionGoesThrough) {
    DisneyMaterial mat(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    mat.setDiffuseTransmission(1.0f);
    SurfaceInteraction si;
    si.normal = Vec3f(0, 1, 0);
    si.tangent = Vec3f(1, 0, 0);
    Vec3f wo(0, 1, 0);
    Vec3f wi;
    Color3f brdf;
    float pdf = 0.0f;
    ASSERT_TRUE(mat.sample(wo, si, Vec2f(0.8f, 0.3f), wi, brdf, pdf));
    EXPECT_LT(wi.dot(si.normal), 0.0f);
    EXPECT_GT(pdf, 0.0f);
}

TEST(DisneyMaterial, ResolveUsesBaseWithoutMaps) {
    DisneyMaterial mat(Color3f(0.2f, 0.4f, 0.6f), 0.7f, 0.25f, 0.5f);
    SurfaceInteraction si;
    si.normal = Vec3f(0, 1, 0);
    si.uv = Vec2f(0, 0);
    auto p = mat.resolve(si);
    EXPECT_NEAR(p.baseColor.r, 0.2f, 1e-5f);
    EXPECT_NEAR(p.metallic, 0.7f, 1e-5f);
    EXPECT_NEAR(p.roughness, 0.25f, 1e-5f);
    EXPECT_NEAR(p.normal.y, 1.0f, 1e-5f);
}

namespace {

/// Tek renkli normal haritası: teğet uzayında (x, y, z) yönünü gösteren 2×2 doku.
std::shared_ptr<Image> constantNormalMap(const Vec3f& nTs) {
    const Vec3f n = nTs.normalized();
    auto img = std::make_shared<Image>(2, 2);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) img->setPixel(x, y, Color3f(n.x * 0.5f + 0.5f, n.y * 0.5f + 0.5f, n.z * 0.5f + 0.5f));
    return img;
}

SurfaceInteraction yUpWithTangent() {
    SurfaceInteraction si;
    si.normal = si.ng = Vec3f(0, 1, 0);
    si.tangent = Vec3f(1, 0, 0);
    si.uv = Vec2f(0.5f, 0.5f);
    return si;
}

} // namespace

// F5.3: normal haritalı Lambert'te integratörün kosinüsü malzemenin gölgelendirme normalinden
// (shadingNormal: haritanın büktüğü normal) alınır: f·cos = (ρ/π)·cos(bükülmüş normal). Eskiden
// kosinüs bükülmemiş normalden alınıyordu: kabartmanın ışığa dönük yüzü ile arka yüzü aynı parlaklıktaydı.
TEST(DisneyMaterial, NormalMapUsesPerturbedCosine) {
    DisneyMaterial mat(Color3f(0.8f), 0.0f, 1.0f, 0.0f);
    const Vec3f nTs = Vec3f(0.5f, 0.0f, 0.866f).normalized(); // +x'e 30° eğik
    mat.setNormalImage(constantNormalMap(nTs));
    const SurfaceInteraction si = yUpWithTangent();
    const auto p = mat.resolve(si);
    ASSERT_NEAR(p.normal.dot(Vec3f(0, 1, 0)), 0.866f, 0.01f);

    const Vec3f wo = Vec3f(0.0f, 1.0f, 0.0f);
    const Vec3f ns = mat.shadingNormal(wo, si);
    ASSERT_NEAR(ns.dot(p.normal), 1.0f, 1e-4f); // bakış haritanın üstünde: normal düzeltilmez
    const auto shaded = [&](const Vec3f& wi) { return mat.eval(wo, wi, si).g * std::max(0.0f, wi.dot(ns)); };
    for (const Vec3f wiRaw : {Vec3f(0.5f, 0.866f, 0.0f), Vec3f(-0.5f, 0.866f, 0.0f), Vec3f(0.0f, 0.7f, 0.7f)}) {
        const Vec3f wi = wiRaw.normalized();
        const float want = 0.8f / PI * std::max(0.0f, wi.dot(p.normal));
        EXPECT_NEAR(shaded(wi), want, 0.01f) << "wi = " << wi.x << ", " << wi.y << ", " << wi.z;
    }
    // Haritanın yüzü ışığa dönükken (+x) arka yüzünden belirgin parlak.
    const Vec3f toward = Vec3f(0.5f, 0.866f, 0.0f), away = Vec3f(-0.5f, 0.866f, 0.0f);
    EXPECT_GT(shaded(toward), 1.8f * shaded(away));
}

// F5.3: bakış bükülmüş normalin altında kalınca (sıyırma + güçlü harita) piksel siyah kalmaz.
TEST(DisneyMaterial, NormalMapHasNoBlackSpotsAtGrazingView) {
    DisneyMaterial mat(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    mat.setNormalImage(constantNormalMap(Vec3f(0.8f, 0.0f, 0.6f))); // +x'e ~53° eğik
    const SurfaceInteraction si = yUpWithTangent();
    const Vec3f wo = Vec3f(-0.95f, 0.3f, 0.0f).normalized(); // haritanın arka tarafından bakış
    ASSERT_LT(wo.dot(mat.resolve(si).normal), 0.0f);

    RNG rng(7);
    int ok = 0;
    double albedo = 0.0;
    const int N = 4096;
    for (int i = 0; i < N; ++i) {
        BSDFSample bs;
        if (!mat.sampleFull(wo, si, rng.uniformFloat(), Vec2f(rng.uniformFloat(), rng.uniformFloat()), bs)) continue;
        ASSERT_TRUE(std::isfinite(bs.f.g));
        const Vec3f ns = bs.shadingNormal.lengthSquared() > 0.0f ? bs.shadingNormal : si.normal;
        const float w = bs.f.g * std::abs(bs.wi.dot(ns)) / bs.pdf;
        ASSERT_TRUE(std::isfinite(w));
        // Örnekleme ile eval/pdf aynı değerleri verir.
        float pdf = 0.0f;
        const Color3f f = mat.evalPdf(wo, bs.wi, si, pdf);
        EXPECT_NEAR(pdf, bs.pdf, 1e-3f * std::max(1.0f, bs.pdf));
        EXPECT_NEAR(f.g, bs.f.g, 1e-3f * std::max(1.0f, bs.f.g));
        albedo += w;
        ++ok;
    }
    EXPECT_GT(ok, N / 2);
    albedo /= N;
    EXPECT_GT(albedo, 0.15);
    EXPECT_LT(albedo, 1.0);
}

// Yalıtkan speküler ağırlığı (glTF KHR_materials_specular, OpenPBR specular_weight): specular = 0
// speküleri sıyırma açısında da kapatır, kalan saf Lambert'tir (pürüzlülükten bağımsız, ρ/π).
// specular = 0.25 lobu yarıya indirir: dik gelişte F0 ve sıyırmada F90 birlikte.
TEST(DisneyMaterial, ZeroSpecularWeightIsPureLambert) {
    const SurfaceInteraction si = zUp();
    const Color3f rho(0.6f, 0.3f, 0.1f);
    for (float rough : {0.05f, 0.5f, 1.0f}) {
        DisneyMaterial mat(rho, 0.0f, rough, 0.0f);
        for (float co : {1.0f, 0.5f, 0.1f, 0.02f})
            for (float ci : {1.0f, 0.3f, 0.05f}) {
                const Vec3f wo(std::sqrt(1.0f - co * co), 0.0f, co);
                const Vec3f wiMirror(-wo.x, 0.0f, wo.z); // speküler tepe
                const Vec3f wi(std::sqrt(1.0f - ci * ci), 0.0f, ci);
                for (const Vec3f& d : {wiMirror, wi}) {
                    const Color3f f = mat.eval(wo, d, si);
                    EXPECT_NEAR(f.r, rho.r * INV_PI, 1e-5f) << "r=" << rough << " cos_o=" << co;
                    EXPECT_NEAR(f.b, rho.b * INV_PI, 1e-5f);
                }
            }
        // Örnekleme de tutarlı: beyaz Lambert'in yönsel albedosu 1.
        DisneyMaterial white(Color3f(1.0f), 0.0f, rough, 0.0f);
        EXPECT_NEAR(albedo(white, Vec3f(0.6f, 0.0f, 0.8f), 20000), 1.0f, 0.02f);
    }
}

TEST(DisneyMaterial, SpecularWeightScalesGrazingReflection) {
    const SurfaceInteraction si = zUp();
    // Siyah taban: yalnız speküler lob. Sıyırma açısında yansıma ağırlıkla orantılı.
    DisneyMaterial full(Color3f(0.0f), 0.0f, 0.3f, 0.5f), quarter(Color3f(0.0f), 0.0f, 0.3f, 0.25f);
    for (float co : {1.0f, 0.2f, 0.05f}) {
        const Vec3f wo(std::sqrt(1.0f - co * co), 0.0f, co);
        const Vec3f wi(-wo.x, 0.0f, wo.z);
        const float a = full.eval(wo, wi, si).g, b = quarter.eval(wo, wi, si).g;
        ASSERT_GT(a, 0.0f);
        EXPECT_NEAR(b / a, 0.5f, 1e-3f) << "cos_o=" << co;
    }
}

// Aynı dosyayı kullanan malzemeler görüntüyü paylaşır; dosya değişince yeniden okunur.
TEST(DisneyMaterial, MaterialsShareLoadedTextureFiles) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "photon_disney_tex_share";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path file = dir / "albedo.png";
    auto filled = [](int n, float v) {
        Image im(n, n);
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) im.setPixel(x, y, Color3f(v));
        return im;
    };
    const Image img = filled(2, 0.25f);
    ASSERT_TRUE(saveImagePNG(img, file.string(), ToneMapOperator::Linear, 0.0f, false));

    const DisneyMaterial proto(Color3f(0.5f), 0.0f, 0.5f, 0.5f);
    DisneyMaterial a = proto, b = proto;
    a.setAlbedoMap(file.string());
    b.setAlbedoMap(file.string());
    ASSERT_NE(a.albedoImage(), nullptr);
    EXPECT_EQ(a.albedoImage().get(), b.albedoImage().get());

    // Renk (sRGB) ve veri (doğrusal) okuması ayrı görüntüdür.
    DisneyMaterial c = proto;
    c.setRoughnessMap(file.string());
    EXPECT_NE(c.roughnessImage().get(), a.albedoImage().get());

    // Dosya değişti: yeni malzeme yeni içeriği görür, eskisi kendi görüntüsünü korur.
    const Image other = filled(4, 1.0f);
    ASSERT_TRUE(saveImagePNG(other, file.string(), ToneMapOperator::Linear, 0.0f, false));
    fs::last_write_time(file, fs::last_write_time(file) + std::chrono::seconds(2));
    DisneyMaterial d = proto;
    d.setAlbedoMap(file.string());
    ASSERT_NE(d.albedoImage(), nullptr);
    EXPECT_EQ(d.albedoImage()->width(), 4);
    EXPECT_EQ(a.albedoImage()->width(), 2);
    fs::remove_all(dir, ec);
}

// F5.3: Dik eğimli normal haritası sıyırma açısında siyah leke yapmamalı; shadingNormal()
// ve sampleFull().shadingNormal aynı bükülmüş normali vermeli, fırın albedosu korunmalı.
TEST(DisneyMaterial, NormalMapGrazingEnsureValidReflection) {
    auto nmap = std::make_shared<Image>(2, 2);
    // Güçlü +X eğimli normal haritası: tangent space (0.85, 0, 0.527) → RGB (0.925, 0.5, 0.763)
    const Vec3f nTs = Vec3f(0.85f, 0.0f, 0.527f).normalized();
    const Color3f enc(nTs.x * 0.5f + 0.5f, nTs.y * 0.5f + 0.5f, nTs.z * 0.5f + 0.5f);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) nmap->setPixel(x, y, enc);

    DisneyMaterial mat(Color3f(1.0f), 0.0f, 0.25f, 0.5f);
    mat.setNormalImage(nmap);

    SurfaceInteraction si = zUp();
    // -X tarafından sıyırma açısıyla bakış: normal haritası +X'e eğik olduğundan ham normal wo'dan uzağa bakar!
    for (float cosO : {0.08f, 0.25f, 0.6f, 0.95f}) {
        const Vec3f wo(-std::sqrt(1.0f - cosO * cosO), 0.0f, cosO);
        const Vec3f ns = mat.shadingNormal(wo, si);
        EXPECT_GT(ns.dot(wo), 0.0f) << "cosO=" << cosO;
        const Vec3f refl = ns * (2.0f * ns.dot(wo)) - wo;
        EXPECT_GT(si.ng.dot(refl), 0.0f) << "cosO=" << cosO;

        IndependentSampler rng(42);
        double alb = 0.0;
        int ok = 0;
        constexpr int kN = 12000;
        for (int i = 0; i < kN; ++i) {
            BSDFSample bs;
            if (!mat.sampleFull(wo, si, rng.get1D(), rng.get2D(), bs) || bs.pdf <= 0.0f) continue;
            EXPECT_NEAR((bs.shadingNormal - ns).length(), 0.0f, 1e-5f);
            alb += bs.f.g * std::abs(bs.wi.dot(bs.shadingNormal)) / bs.pdf;
            ++ok;
        }
        EXPECT_GT(ok, kN * 9 / 10) << "cosO=" << cosO;
        EXPECT_GT(alb / kN, 0.85) << "cosO=" << cosO;
        EXPECT_LE(alb / kN, 1.04) << "cosO=" << cosO;
    }
}

// F7.7: Aynalanmış UV'lerde tangentSign = -1 bitanjant yönünü ters çevirmeli.
TEST(DisneyMaterial, MirroredTangentSignFlipsBitangent) {
    auto nmap = std::make_shared<Image>(2, 2);
    const Vec3f nTs = Vec3f(0.0f, 0.6f, 0.8f).normalized();
    const Color3f enc(nTs.x * 0.5f + 0.5f, nTs.y * 0.5f + 0.5f, nTs.z * 0.5f + 0.5f);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) nmap->setPixel(x, y, enc);

    DisneyMaterial mat(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    mat.setNormalImage(nmap);

    SurfaceInteraction siPos = zUp();
    siPos.tangentSign = 1.0f;
    SurfaceInteraction siNeg = zUp();
    siNeg.tangentSign = -1.0f;

    const Vec3f wo(0, 0, 1);
    const Vec3f nPos = mat.shadingNormal(wo, siPos);
    const Vec3f nNeg = mat.shadingNormal(wo, siNeg);
    EXPECT_GT(nPos.y, 0.4f);
    EXPECT_LT(nNeg.y, -0.4f);
    EXPECT_NEAR(nPos.y, -nNeg.y, 1e-4f);
}

