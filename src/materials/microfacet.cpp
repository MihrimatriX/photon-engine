// microfacet.cpp — Ön hesaplı enerji tabloları: GGX yönlü albedosu E(μ, α) (çoklu saçılma
// telafisi), Schlick Fresnel'li ayrıştırması E_a / E_b ve ortalamaları (katman enerji
// korunumu), Charlie sheen albedosu E_sh(μ, r). Hepsi ilk kullanımda bir kez, deterministik
// tabakalı integrasyonla kurulur (birkaç on ms).
#include "materials/microfacet.h"
#include "core/math/utils.h"

#include <array>
#include <cstdint>
#include <cstring>

namespace photon {

namespace {

constexpr int kN = 32; // μ ve α (ya da r) ekseninde düğüm sayısı

using Table2D = std::array<float, kN * kN>;
using Table1D = std::array<float, kN>;

/// Düğümler i/(N−1) (uç noktalar dahil); μ satır içi (x), α satırlar (y). Çift doğrusal okuma.
float lookup2D(const Table2D& t, float mu, float alpha) {
    const float x = std::clamp(mu, 0.0f, 1.0f) * (kN - 1);
    const float y = std::clamp(alpha, 0.0f, 1.0f) * (kN - 1);
    const int x0 = std::clamp(static_cast<int>(std::floor(x)), 0, kN - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, kN - 1);
    const int x1 = std::min(x0 + 1, kN - 1), y1 = std::min(y0 + 1, kN - 1);
    const float fx = std::clamp(x - static_cast<float>(x0), 0.0f, 1.0f);
    const float fy = std::clamp(y - static_cast<float>(y0), 0.0f, 1.0f);
    auto at = [&](int ix, int iy) { return t[static_cast<size_t>(iy * kN + ix)]; };
    const float a = at(x0, y0) * (1.0f - fx) + at(x1, y0) * fx;
    const float b = at(x0, y1) * (1.0f - fx) + at(x1, y1) * fx;
    return a * (1.0f - fy) + b * fy;
}

float lookup1D(const Table1D& t, float alpha) {
    const float y = std::clamp(alpha, 0.0f, 1.0f) * (kN - 1);
    const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, kN - 1);
    const int y1 = std::min(y0 + 1, kN - 1);
    const float fy = std::clamp(y - static_cast<float>(y0), 0.0f, 1.0f);
    return t[static_cast<size_t>(y0)] * (1.0f - fy) + t[static_cast<size_t>(y1)] * fy;
}

float nodeMu(int im) { return std::max(static_cast<float>(im) / (kN - 1), 1e-3f); }

/// E(μo, α) = ∫ f_ss(wo, wi) cosθi dωi, F = 1 ile (tek saçılmalı GGX'in yansıttığı oran).
/// VNDF örneklemesiyle tahminci çok basitleşir: f·cos/pdf = G2(wo, wi) / G1(wo).
/// Aynı örneklerle Schlick ayrıştırması: c = wo·h için F = F0·(1 − (1−c)⁵) + (1−c)⁵.
struct GgxTables {
    Table2D e{}, ea{}, eb{};
    Table1D avg0{}, avg1{}, avg2{}; ///< E_avg(α, F0) = avg0 + F0·avg1 + F0²·avg2

    GgxTables() {
        constexpr int kS = 24;
        for (int ia = 0; ia < kN; ++ia) {
            const float alpha = static_cast<float>(ia) / (kN - 1);
            for (int im = 0; im < kN; ++im) {
                const float mu = nodeMu(im);
                const Vec3f wo(std::sqrt(std::max(0.0f, 1.0f - mu * mu)), 0.0f, mu);
                const float g1 = ggxG1(wo, alpha, alpha);
                double sum = 0.0, sumA = 0.0, sumB = 0.0;
                for (int sy = 0; sy < kS; ++sy) {
                    for (int sx = 0; sx < kS; ++sx) {
                        const float u1 = (static_cast<float>(sx) + 0.5f) / kS;
                        const float u2 = (static_cast<float>(sy) + 0.5f) / kS;
                        const Vec3f h = ggxSampleVisibleNormal(wo, alpha, alpha, u1, u2);
                        const float c = wo.dot(h);
                        const Vec3f wi = h * (2.0f * c) - wo;
                        if (wi.z <= 0.0f) continue;
                        const double w = ggxG(wo, wi, alpha, alpha) / g1;
                        const double s5 = pow5(1.0f - std::clamp(c, 0.0f, 1.0f));
                        sum += w;
                        sumA += w * (1.0 - s5);
                        sumB += w * s5;
                    }
                }
                const size_t k = static_cast<size_t>(ia * kN + im);
                e[k] = static_cast<float>(sum / (kS * kS));
                ea[k] = static_cast<float>(sumA / (kS * kS));
                eb[k] = static_cast<float>(sumB / (kS * kS));
            }
        }
        // Ortalamalar: 2∫ g(μ) μ dμ, orta nokta kuralıyla tablodan.
        constexpr int kM = 256;
        for (int ia = 0; ia < kN; ++ia) {
            const float alpha = static_cast<float>(ia) / (kN - 1);
            double a0 = 0.0, a1 = 0.0, a2 = 0.0;
            for (int i = 0; i < kM; ++i) {
                const float mu = (static_cast<float>(i) + 0.5f) / kM;
                const float E = std::clamp(lookup2D(e, mu, alpha), 1e-3f, 1.0f);
                const float m = 1.0f / E - 1.0f;
                const float A = lookup2D(ea, mu, alpha), B = lookup2D(eb, mu, alpha);
                const double w = 2.0 * mu / kM;
                a0 += w * B;
                a1 += w * (A + B * m);
                a2 += w * (A * m);
            }
            avg0[static_cast<size_t>(ia)] = static_cast<float>(a0);
            avg1[static_cast<size_t>(ia)] = static_cast<float>(a1);
            avg2[static_cast<size_t>(ia)] = static_cast<float>(a2);
        }
    }
};

const GgxTables& ggxTables() {
    static const GgxTables t;
    return t;
}

/// E_sh(μ, r) = ∫ D_charlie(h)·V(μi, μo)·cosθi dωi; (cosθ, φ) ızgarasında orta nokta kuralı.
struct SheenTable {
    Table2D e{};
    SheenTable() {
        constexpr int kC = 96, kP = 48;
        for (int ir = 0; ir < kN; ++ir) {
            const float r = std::max(static_cast<float>(ir) / (kN - 1), 0.02f);
            for (int im = 0; im < kN; ++im) {
                const float mu = nodeMu(im);
                const Vec3f wo(std::sqrt(std::max(0.0f, 1.0f - mu * mu)), 0.0f, mu);
                double sum = 0.0;
                for (int i = 0; i < kC; ++i) {
                    const float cz = (static_cast<float>(i) + 0.5f) / kC;
                    const float s = std::sqrt(std::max(0.0f, 1.0f - cz * cz));
                    for (int j = 0; j < kP; ++j) {
                        // φ simetrik: yalnız [0, π] taranır, iki katı alınır.
                        const float phi = PI * (static_cast<float>(j) + 0.5f) / kP;
                        const Vec3f wi(s * std::cos(phi), s * std::sin(phi), cz);
                        const Vec3f h = (wo + wi).normalized();
                        sum += charlieD(h.z, r) * charlieV(cz, mu) * cz;
                    }
                }
                e[static_cast<size_t>(ir * kN + im)] = static_cast<float>(sum * (1.0 / kC) * (TWO_PI / kP));
            }
        }
    }
};

const SheenTable& sheenTable() {
    static const SheenTable t;
    return t;
}

/// Pürüzlü dielektrik (cam) tek saçılma yönlü akı albedosu E_diel(μ, α, ior, entering) ve
/// Kulla–Conty 2017 eklemeli çoklu saçılma lobu.
/// 3B tablo: μ orta nokta kutuları (24), r = √α ∈ [0,1] (21, 0.05 adımlı), t_ior = √((ior − 1) / 2) (17, ior ∈ [1, 3]).
constexpr int kDMu = 24;
constexpr int kDRough = 21;
constexpr int kDIor = 17;

struct DielectricTables {
    std::array<float, kDIor * kDRough * kDMu> enter{};
    std::array<float, kDIor * kDRough * kDMu> exit{};
    std::array<float, kDIor * kDRough> oneMinusAvgEnter{};
    std::array<float, kDIor * kDRough> oneMinusAvgExit{};
    std::array<float, kDIor> fAvgEnter{}; ///< 2∫ F(μ, 1, ior) μ dμ (hava → cam)

    static float iorFromT(float t) { return 1.0f + 2.0f * t * t; }
    static float tFromIor(float ior) {
        return std::sqrt(std::clamp((ior - 1.0f) * 0.5f, 0.0f, 1.0f));
    }

    static size_t idx(int ii, int ir, int im) {
        return static_cast<size_t>((ii * kDRough + ir) * kDMu + im);
    }

    static size_t avgIdx(int ii, int ir) {
        return static_cast<size_t>(ii * kDRough + ir);
    }

    static float integrate(float mu, float alpha, float ior, bool entering) {
        if (alpha <= GGX_MIN_ALPHA) return 1.0f;
        const float sinT = std::sqrt(std::max(0.0f, 1.0f - mu * mu));
        const Vec3f wo(sinT, 0.0f, entering ? mu : -mu);
        const float g1 = ggxG1(wo, alpha, alpha);
        const float eta = entering ? (1.0f / ior) : ior;
        // R2 düşük tutarsızlıklı dizi (Martin Roberts 2018): 256 noktada ~O(1/N) yakınsama.
        constexpr int kSamples = 256;
        constexpr double kA1 = 0.7548776662466927;
        constexpr double kA2 = 0.5698402909980532;
        double sum = 0.0;
        for (int i = 0; i < kSamples; ++i) {
            const double d1 = 0.5 + kA1 * (i + 1);
            const double d2 = 0.5 + kA2 * (i + 1);
            const float u1 = static_cast<float>(d1 - std::floor(d1));
            const float u2 = static_cast<float>(d2 - std::floor(d2));
            const Vec3f wm = ggxSampleVisibleNormal(wo, alpha, alpha, u1, u2);
            const float woDotH = wo.dot(wm);
            const float F = fresnelDielectric(woDotH, 1.0f, ior);
            const Vec3f wr = reflectVec(wo, wm);
            if (wr.z * wo.z > 0.0f) {
                sum += static_cast<double>(F) * (ggxG(wo, wr, alpha, alpha) / g1);
            }
            if (F < 1.0f) {
                Vec3f wt;
                const Vec3f n = entering ? wm : -wm;
                if (refractVec(wo, n, eta, wt) && wt.z * wo.z < 0.0f) {
                    sum += static_cast<double>(1.0f - F) * (ggxG(wo, wt, alpha, alpha) / g1);
                }
            }
        }
        return std::clamp(static_cast<float>(sum / kSamples), 1e-3f, 1.0f);
    }

    DielectricTables() {
        constexpr float invN = 1.0f / static_cast<float>(kDMu);
        for (int ii = 0; ii < kDIor; ++ii) {
            const float ior = std::max(1.0001f, iorFromT(static_cast<float>(ii) / (kDIor - 1)));
            // Yarıküre ortalama Fresnel: 2∫_0^1 F(μ, 1, ior) μ dμ
            double fSum = 0.0;
            constexpr int kF = 256;
            for (int k = 0; k < kF; ++k) {
                const float mu = (static_cast<float>(k) + 0.5f) / kF;
                fSum += 2.0 * static_cast<double>(fresnelDielectric(mu, 1.0f, ior)) * mu / kF;
            }
            fAvgEnter[static_cast<size_t>(ii)] = std::clamp(static_cast<float>(fSum), 0.0f, 1.0f);

            for (int ir = 0; ir < kDRough; ++ir) {
                const float r = static_cast<float>(ir) / (kDRough - 1);
                const float alpha = r * r;
                float avgEn = 0.0f, avgEx = 0.0f;
                for (int im = 0; im < kDMu; ++im) {
                    const float mu = (static_cast<float>(im) + 0.5f) / kDMu;
                    const size_t k = idx(ii, ir, im);
                    enter[k] = integrate(mu, alpha, ior, true);
                    exit[k] = integrate(mu, alpha, ior, false);
                    const float mu0 = static_cast<float>(im) * invN;
                    const float mu1 = static_cast<float>(im + 1) * invN;
                    const float w = mu1 * mu1 - mu0 * mu0;
                    avgEn += std::max(0.0f, 1.0f - enter[k]) * w;
                    avgEx += std::max(0.0f, 1.0f - exit[k]) * w;
                }
                oneMinusAvgEnter[avgIdx(ii, ir)] = avgEn;
                oneMinusAvgExit[avgIdx(ii, ir)] = avgEx;
            }
        }
    }

    float avgFresnel(float ior, bool entering) const {
        const float z = tFromIor(ior) * (kDIor - 1);
        const int z0 = std::clamp(static_cast<int>(std::floor(z)), 0, kDIor - 1);
        const int z1 = std::min(z0 + 1, kDIor - 1);
        const float fz = std::clamp(z - static_cast<float>(z0), 0.0f, 1.0f);
        const float fOut = fAvgEnter[static_cast<size_t>(z0)] * (1.0f - fz) +
                           fAvgEnter[static_cast<size_t>(z1)] * fz;
        if (entering) return fOut;
        // İçeriden ortalama Fresnel (kesin karşılıklılık): 1 − F_in = (1 − F_out) / ior².
        return std::clamp(1.0f - (1.0f - fOut) / (ior * ior), 0.0f, 1.0f);
    }

    /// O(1) ön hesaplı (1 − E_avg): enter/exit kutularıyla doğrusal olarak birebir tutarlıdır.
    float lookupOneMinusAvg(float alpha, float ior, bool entering) const {
        const auto& tbl = entering ? oneMinusAvgEnter : oneMinusAvgExit;
        const float r = std::sqrt(std::clamp(alpha, 0.0f, 1.0f));
        const float y = r * (kDRough - 1);
        const float z = tFromIor(ior) * (kDIor - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, kDRough - 1);
        const int z0 = std::clamp(static_cast<int>(std::floor(z)), 0, kDIor - 1);
        const int y1 = std::min(y0 + 1, kDRough - 1);
        const int z1 = std::min(z0 + 1, kDIor - 1);
        const float fy = std::clamp(y - static_cast<float>(y0), 0.0f, 1.0f);
        const float fz = std::clamp(z - static_cast<float>(z0), 0.0f, 1.0f);
        const float a = tbl[avgIdx(z0, y0)] * (1.0f - fy) + tbl[avgIdx(z0, y1)] * fy;
        const float b = tbl[avgIdx(z1, y0)] * (1.0f - fy) + tbl[avgIdx(z1, y1)] * fy;
        return std::max(0.0f, a * (1.0f - fz) + b * fz);
    }

    /// Tek bir μ-kutusu için (1 − E_b), O(1) (dizi ve döngü yok).
    float lookupMissingBin(int bin, float alpha, float ior, bool entering) const {
        const auto& tbl = entering ? enter : exit;
        const float r = std::sqrt(std::clamp(alpha, 0.0f, 1.0f));
        const float y = r * (kDRough - 1);
        const float z = tFromIor(ior) * (kDIor - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, kDRough - 1);
        const int z0 = std::clamp(static_cast<int>(std::floor(z)), 0, kDIor - 1);
        const int y1 = std::min(y0 + 1, kDRough - 1);
        const int z1 = std::min(z0 + 1, kDIor - 1);
        const float fy = std::clamp(y - static_cast<float>(y0), 0.0f, 1.0f);
        const float fz = std::clamp(z - static_cast<float>(z0), 0.0f, 1.0f);
        const float a = tbl[idx(z0, y0, bin)] * (1.0f - fy) + tbl[idx(z0, y1, bin)] * fy;
        const float b = tbl[idx(z1, y0, bin)] * (1.0f - fy) + tbl[idx(z1, y1, bin)] * fy;
        return std::max(0.0f, 1.0f - std::clamp(a * (1.0f - fz) + b * fz, 1e-3f, 1.0f));
    }

    /// (alpha, ior, entering) için μ-kutularının (1 − E_b) değerlerini ve 1 − E_avg'yi doldurur.
    void fillMissingRow(float alpha, float ior, bool entering, float oneMinusE[kDMu], float& oneMinusEavg) const {
        const auto& tbl = entering ? enter : exit;
        const float r = std::sqrt(std::clamp(alpha, 0.0f, 1.0f));
        const float y = r * (kDRough - 1);
        const float z = tFromIor(ior) * (kDIor - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, kDRough - 1);
        const int z0 = std::clamp(static_cast<int>(std::floor(z)), 0, kDIor - 1);
        const int y1 = std::min(y0 + 1, kDRough - 1);
        const int z1 = std::min(z0 + 1, kDIor - 1);
        const float fy = std::clamp(y - static_cast<float>(y0), 0.0f, 1.0f);
        const float fz = std::clamp(z - static_cast<float>(z0), 0.0f, 1.0f);
        const float w00 = (1.0f - fy) * (1.0f - fz);
        const float w10 = fy * (1.0f - fz);
        const float w01 = (1.0f - fy) * fz;
        const float w11 = fy * fz;
        const float* r00 = &tbl[idx(z0, y0, 0)];
        const float* r10 = &tbl[idx(z0, y1, 0)];
        const float* r01 = &tbl[idx(z1, y0, 0)];
        const float* r11 = &tbl[idx(z1, y1, 0)];
        constexpr float invN = 1.0f / static_cast<float>(kDMu);
        float avg = 0.0f;
        for (int b = 0; b < kDMu; ++b) {
            const float E = std::clamp(w00 * r00[b] + w10 * r10[b] + w01 * r01[b] + w11 * r11[b], 1e-3f, 1.0f);
            const float m = std::max(0.0f, 1.0f - E);
            oneMinusE[b] = m;
            const float mu0 = static_cast<float>(b) * invN;
            const float mu1 = static_cast<float>(b + 1) * invN;
            avg += m * (mu1 * mu1 - mu0 * mu0);
        }
        oneMinusEavg = avg;
    }

    float lookup(float mu, float alpha, float ior, bool entering) const {
        const auto& tbl = entering ? enter : exit;
        const float r = std::sqrt(std::clamp(alpha, 0.0f, 1.0f));
        const float x = std::clamp(mu, 0.0f, 1.0f) * kDMu - 0.5f;
        const float y = r * (kDRough - 1);
        const float z = tFromIor(ior) * (kDIor - 1);
        const int x0 = std::clamp(static_cast<int>(std::floor(x)), 0, kDMu - 1);
        const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, kDRough - 1);
        const int z0 = std::clamp(static_cast<int>(std::floor(z)), 0, kDIor - 1);
        const int x1 = std::min(x0 + 1, kDMu - 1);
        const int y1 = std::min(y0 + 1, kDRough - 1);
        const int z1 = std::min(z0 + 1, kDIor - 1);
        const float fx = std::clamp(x - static_cast<float>(x0), 0.0f, 1.0f);
        const float fy = std::clamp(y - static_cast<float>(y0), 0.0f, 1.0f);
        const float fz = std::clamp(z - static_cast<float>(z0), 0.0f, 1.0f);
        auto sampleSlice = [&](int iz) {
            const float c00 = tbl[idx(iz, y0, x0)];
            const float c10 = tbl[idx(iz, y0, x1)];
            const float c01 = tbl[idx(iz, y1, x0)];
            const float c11 = tbl[idx(iz, y1, x1)];
            const float a = c00 * (1.0f - fx) + c10 * fx;
            const float b = c01 * (1.0f - fx) + c11 * fx;
            return a * (1.0f - fy) + b * fy;
        };
        return std::clamp(sampleSlice(z0) * (1.0f - fz) + sampleSlice(z1) * fz, 1e-3f, 1.0f);
    }
};

const DielectricTables& dielectricTables() {
    static const DielectricTables t;
    return t;
}

} // namespace

float ggxDirectionalAlbedo(float cosTheta, float alpha) {
    return std::clamp(lookup2D(ggxTables().e, cosTheta, alpha), 1e-3f, 1.0f);
}

float ggxSchlickAlbedo(float cosTheta, float alpha, float f0) {
    const GgxTables& t = ggxTables();
    const float E = std::clamp(lookup2D(t.e, cosTheta, alpha), 1e-3f, 1.0f);
    const float ss = f0 * lookup2D(t.ea, cosTheta, alpha) + lookup2D(t.eb, cosTheta, alpha);
    return std::clamp(ss * (1.0f + f0 * (1.0f / E - 1.0f)), 0.0f, 1.0f);
}

float ggxSchlickAverageAlbedo(float alpha, float f0) {
    const GgxTables& t = ggxTables();
    const float v = lookup1D(t.avg0, alpha) + f0 * lookup1D(t.avg1, alpha) + f0 * f0 * lookup1D(t.avg2, alpha);
    return std::clamp(v, 0.0f, 1.0f);
}

float charlieSheenAlbedo(float cosTheta, float roughness) {
    return std::max(lookup2D(sheenTable().e, cosTheta, roughness), 0.0f);
}

float ggxDielectricAlbedo(float cosTheta, float alpha, float ior, bool entering) {
    return dielectricTables().lookup(cosTheta, alpha, ior, entering);
}

float ggxDielectricAvgFresnel(float ior, bool entering) {
    return dielectricTables().avgFresnel(ior, entering);
}

float ggxDielectricMsWeight(float cosTheta, float alpha, float ior, bool entering) {
    if (alpha <= 1e-3f) return 0.0f;
    const DielectricTables& t = dielectricTables();
    const float E = t.lookup(cosTheta, alpha, ior, entering);
    const float missing = 1.0f - E;
    if (missing <= 1e-4f) return 0.0f;
    if (t.lookupOneMinusAvg(alpha, ior, true) <= 1e-5f || t.lookupOneMinusAvg(alpha, ior, false) <= 1e-5f)
        return 0.0f;
    // Kesin kabul-red (G/G1) + MS devamlılık örnekleyicisi: MS olasılığı tam (1 − E).
    return missing;
}

float ggxDielectricMsEval(float cosO, float cosI, float alpha, float ior, bool entering, bool reflect) {
    if (alpha <= 1e-3f || cosO <= 0.0f || cosI <= 0.0f) return 0.0f;
    const DielectricTables& t = dielectricTables();
    const float Eo = t.lookup(cosO, alpha, ior, entering);
    const float missingO = 1.0f - Eo;
    if (missingO <= 1e-4f) return 0.0f;
    const bool targetSide = reflect ? entering : !entering;
    const float oneMinusEavg = t.lookupOneMinusAvg(alpha, ior, targetSide);
    if (oneMinusEavg <= 1e-5f) return 0.0f;
    const int bin = std::clamp(static_cast<int>(std::clamp(cosI, 0.0f, 1.0f) * kDMu), 0, kDMu - 1);
    const float missingI = t.lookupMissingBin(bin, alpha, ior, targetSide);
    if (missingI <= 0.0f) return 0.0f;
    const float fAvg = t.avgFresnel(ior, entering);
    const float branch = reflect ? fAvg : (1.0f - fAvg);
    const float etap = reflect ? 1.0f : (entering ? ior : (1.0f / ior));
    return branch * missingO * missingI / (PI * oneMinusEavg * etap * etap);
}

float ggxDielectricMsPdf(float cosI, float alpha, float ior, bool entering, bool reflect) {
    if (alpha <= 1e-3f || cosI <= 0.0f) return 0.0f;
    const DielectricTables& t = dielectricTables();
    const bool targetSide = reflect ? entering : !entering;
    const float oneMinusEavg = t.lookupOneMinusAvg(alpha, ior, targetSide);
    if (oneMinusEavg <= 1e-5f) return 0.0f;
    const int bin = std::clamp(static_cast<int>(std::clamp(cosI, 0.0f, 1.0f) * kDMu), 0, kDMu - 1);
    const float missingI = t.lookupMissingBin(bin, alpha, ior, targetSide);
    if (missingI <= 0.0f) return 0.0f;
    const float fAvg = t.avgFresnel(ior, entering);
    const float branch = reflect ? fAvg : (1.0f - fAvg);
    return branch * missingI * cosI / (PI * oneMinusEavg);
}

Vec3f ggxDielectricMsSample(float alpha, float ior, bool entering, float uc, float u1, float u2, bool& outReflect) {
    const DielectricTables& t = dielectricTables();
    const float fAvg = t.avgFresnel(ior, entering);
    outReflect = (uc < fAvg);
    const bool targetSide = outReflect ? entering : !entering;
    float row[kDMu];
    float oneMinusEavg = 0.0f;
    t.fillMissingRow(alpha, ior, targetSide, row, oneMinusEavg);

    constexpr float invN = 1.0f / static_cast<float>(kDMu);
    float target = std::clamp(u1, 0.0f, 0.99999994f) * oneMinusEavg;
    int chosen = -1;
    int lastPos = 0;
    float rem = 0.5f;
    float acc = 0.0f;
    for (int b = 0; b < kDMu; ++b) {
        const float mu0 = static_cast<float>(b) * invN;
        const float mu1 = static_cast<float>(b + 1) * invN;
        const float w = row[b] * (mu1 * mu1 - mu0 * mu0);
        if (w > 0.0f) {
            lastPos = b;
            if (acc + w >= target) {
                chosen = b;
                rem = std::clamp((target - acc) / w, 0.0f, 1.0f);
                break;
            }
            acc += w;
        }
    }
    if (chosen < 0) {
        chosen = lastPos;
        rem = 1.0f;
    }
    const float mu0 = static_cast<float>(chosen) * invN;
    const float mu1 = static_cast<float>(chosen + 1) * invN;
    // Kutu içinde p(μ) ∝ μ: μ = sqrt(mu0² + rem · (mu1² − mu0²)) → pdf = (1−E_b)·μ / (π·(1−E_avg)).
    const float cosT = std::clamp(std::sqrt(mu0 * mu0 + rem * (mu1 * mu1 - mu0 * mu0)), 1e-6f, 1.0f);
    const float sinT = std::sqrt(std::max(0.0f, 1.0f - cosT * cosT));
    const float phi = TWO_PI * u2;
    return Vec3f(sinT * std::cos(phi), sinT * std::sin(phi), outReflect ? cosT : -cosT);
}

Vec3f ggxDielectricMsSampleResidual(float alpha, float ior, bool entering, float uRem, float u1Prev, float u2Prev,
                                    bool& outReflect) {
    const float fAvg = dielectricTables().avgFresnel(ior, entering);
    const float u = std::clamp(uRem, 0.0f, 0.99999994f);
    const bool refl = (u < fAvg);
    const float uPolar = refl ? std::clamp(u / std::max(fAvg, 1e-6f), 0.0f, 0.99999994f)
                              : std::clamp((u - fAvg) / std::max(1.0f - fAvg, 1e-6f), 0.0f, 0.99999994f);
    auto hash32 = [](uint32_t x) {
        x ^= x >> 16;
        x *= 0x7feb352du;
        x ^= x >> 15;
        x *= 0x846ca68bu;
        x ^= x >> 16;
        return x;
    };
    uint32_t bRem = 0, b1 = 0, b2 = 0;
    std::memcpy(&bRem, &uPolar, sizeof(bRem));
    std::memcpy(&b1, &u1Prev, sizeof(b1));
    std::memcpy(&b2, &u2Prev, sizeof(b2));
    const uint32_t h = hash32(bRem ^ hash32(b1 * 0x9e3779b9u) ^ hash32(b2 * 0x85ebca6bu));
    const float uPhi = static_cast<float>(h >> 8) * 0x1p-24f;
    return ggxDielectricMsSample(alpha, ior, entering, u, uPolar, uPhi, outReflect);
}

std::vector<float> microfacetEnergyTables() {
    static_assert(MICROFACET_LUT_N == kN, "GPU tablo düzeni CPU düğüm sayısıyla aynı olmalı");
    const GgxTables& g = ggxTables();
    const SheenTable& sh = sheenTable();
    const DielectricTables& d = dielectricTables();
    std::vector<float> out;
    out.reserve(4 * kN * kN + 3 * kN + d.enter.size() + d.exit.size() + d.fAvgEnter.size() +
                d.oneMinusAvgEnter.size() + d.oneMinusAvgExit.size());
    for (const Table2D* t : {&g.e, &g.ea, &g.eb}) out.insert(out.end(), t->begin(), t->end());
    for (const Table1D* t : {&g.avg0, &g.avg1, &g.avg2}) out.insert(out.end(), t->begin(), t->end());
    out.insert(out.end(), sh.e.begin(), sh.e.end());
    out.insert(out.end(), d.enter.begin(), d.enter.end());
    out.insert(out.end(), d.exit.begin(), d.exit.end());
    out.insert(out.end(), d.fAvgEnter.begin(), d.fAvgEnter.end());
    out.insert(out.end(), d.oneMinusAvgEnter.begin(), d.oneMinusAvgEnter.end());
    out.insert(out.end(), d.oneMinusAvgExit.begin(), d.oneMinusAvgExit.end());
    return out;
}

} // namespace photon
