// hair_bsdf.cpp — Chiang et al. 2016 / PBRT-v4 fiziksel saç ve kürk BSDF uygulaması.
#include "materials/hair_bsdf.h"
#include "core/math/constants.h"
#include "core/math/utils.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace photon {

namespace {

constexpr int kPMax = 3;
constexpr float kSqrtPiOver8 = 0.626657069f;

inline float sqr(float x) { return x * x; }

inline float safeSqrt(float x) { return std::sqrt(std::max(0.0f, x)); }

inline float safeAsin(float x) { return std::asin(std::clamp(x, -1.0f, 1.0f)); }

/// Değiştirilmiş Bessel fonksiyonu I_0(x) (PBRT-v4 seri açılımı).
float besselI0(float x) {
    double val = 0.0;
    double x2i = 1.0;
    int64_t ifact = 1;
    int i4 = 1;
    for (int i = 0; i < 10; ++i) {
        if (i > 1) ifact *= i;
        val += x2i / (static_cast<double>(i4) * static_cast<double>(ifact) * static_cast<double>(ifact));
        x2i *= static_cast<double>(x) * static_cast<double>(x);
        i4 *= 4;
    }
    return static_cast<float>(val);
}

/// log(I_0(x)) büyük x için taşmasız asimptotik yaklaşım (PBRT-v4 LogI0).
float logBesselI0(float x) {
    if (x > 12.0f) {
        return x + 0.5f * (-std::log(TWO_PI) + std::log(1.0f / x) + 1.0f / (8.0f * x));
    }
    return std::log(std::max(besselI0(x), 1e-30f));
}

/// Boyuna saçılma fonksiyonu M_p (PBRT-v4 §9.5.2): ∫_{-π/2}^{π/2} M_p(θ_i) cos θ_i dθ_i = 1.
float evalMp(float cosThetaI, float cosThetaO, float sinThetaI, float sinThetaO, float v) {
    const float a = cosThetaI * cosThetaO / v;
    const float b = sinThetaI * sinThetaO / v;
    if (v <= 0.1f) {
        return std::exp(logBesselI0(a) - b - 1.0f / v + 0.69314718f + std::log(1.0f / (2.0f * v)));
    }
    return (std::exp(-b) * besselI0(a)) / (std::sinh(1.0f / v) * 2.0f * v);
}

/// Lojistik dağılım yoğunluğu ve kümülatifi.
float logistic(float x, float s) {
    x = std::abs(x);
    const float e = std::exp(-x / s);
    return e / (s * sqr(1.0f + e));
}

float logisticCDF(float x, float s) {
    return 1.0f / (1.0f + std::exp(-x / s));
}

float trimmedLogistic(float x, float s, float a, float b) {
    const float denom = logisticCDF(b, s) - logisticCDF(a, s);
    return denom > 1e-12f ? logistic(x, s) / denom : 0.0f;
}

float sampleTrimmedLogistic(float u, float s, float a, float b) {
    const float k = logisticCDF(b, s) - logisticCDF(a, s);
    const float x = -s * std::log(1.0f / std::max(u * k + logisticCDF(a, s), 1e-12f) - 1.0f);
    return std::clamp(x, a, b);
}

/// Azimutal sapma açısı Φ(p, γ_o, γ_t) = 2 p γ_t − 2 γ_o + p π.
float phiDeflection(int p, float gammaO, float gammaT) {
    return 2.0f * static_cast<float>(p) * gammaT - 2.0f * gammaO + static_cast<float>(p) * PI;
}

/// Azimutal saçılma N_p (PBRT-v4): ∫_{-π}^{π} N_p(φ) dφ = 1.
float evalNp(float phi, int p, float s, float gammaO, float gammaT) {
    if (p == kPMax) return 1.0f / TWO_PI;
    float dphi = phi - phiDeflection(p, gammaO, gammaT);
    while (dphi > PI) dphi -= TWO_PI;
    while (dphi < -PI) dphi += TWO_PI;
    return trimmedLogistic(dphi, s, -PI, PI);
}

/// Zayıflama A_p (p = 0..3): σ_a = 0 iken Σ A_p = 1.000000.
std::array<Color3f, kPMax + 1> computeAp(float cosThetaO, float eta, float h, const Color3f& T) {
    std::array<Color3f, kPMax + 1> ap;
    const float cosGammaO = safeSqrt(1.0f - h * h);
    const float cosTheta = cosThetaO * cosGammaO;
    const float f = fresnelDielectric(cosTheta, 1.0f, eta);
    ap[0] = Color3f(f);
    ap[1] = T * sqr(1.0f - f);
    for (int p = 2; p < kPMax; ++p) {
        ap[static_cast<size_t>(p)] = ap[static_cast<size_t>(p - 1)] * T * f;
    }
    // p ≥ 3 geometrik serisi: A_2 · (f·T) / (1 − f·T)
    Color3f denom = Color3f(1.0f) - T * f;
    Color3f tail(0.0f);
    for (int c = 0; c < 3; ++c) {
        tail[c] = denom[c] > 1e-6f ? (ap[kPMax - 1][c] * f * T[c]) / denom[c] : 0.0f;
    }
    ap[kPMax] = tail;
    return ap;
}

std::array<float, kPMax + 1> computeApPdf(const std::array<Color3f, kPMax + 1>& ap) {
    std::array<float, kPMax + 1> w{};
    float sum = 0.0f;
    for (int p = 0; p <= kPMax; ++p) {
        w[static_cast<size_t>(p)] = std::max(0.0f, ap[static_cast<size_t>(p)].luminance());
        sum += w[static_cast<size_t>(p)];
    }
    if (sum > 0.0f) {
        for (int p = 0; p <= kPMax; ++p) w[static_cast<size_t>(p)] /= sum;
    } else {
        for (int p = 0; p <= kPMax; ++p) w[static_cast<size_t>(p)] = 1.0f / static_cast<float>(kPMax + 1);
    }
    return w;
}

/// Yerel saç çerçevesi: +x = tel teğeti T, +z = dış normal N, +y = N × T.
struct HairFrame {
    Vec3f x, y, z;
    explicit HairFrame(const SurfaceInteraction& si) {
        x = si.tangent.lengthSquared() > 1e-12f ? si.tangent.normalized() : Vec3f(1.0f, 0.0f, 0.0f);
        Vec3f n = si.normal.lengthSquared() > 1e-12f ? si.normal.normalized() : Vec3f(0.0f, 0.0f, 1.0f);
        z = n - x * n.dot(x);
        if (z.lengthSquared() < 1e-10f) {
            const Vec3f ref = std::abs(x.z) < 0.9f ? Vec3f(0.0f, 0.0f, 1.0f) : Vec3f(0.0f, 1.0f, 0.0f);
            z = (ref - x * ref.dot(x)).normalized();
        } else {
            z = z.normalized();
        }
        y = z.cross(x);
    }
    Vec3f toLocal(const Vec3f& v) const { return Vec3f(v.dot(x), v.dot(y), v.dot(z)); }
    Vec3f toWorld(const Vec3f& v) const { return x * v.x + y * v.y + z * v.z; }
};

/// Kütikül eğimi (α) uygulanmış boyuna (sin θ_o', cos θ_o') çifti.
void applyCuticleTilt(int p, float sinThetaO, float cosThetaO,
                      const float sin2k[3], const float cos2k[3],
                      float& sinOut, float& cosOut) {
    if (p == 0) {
        sinOut = sinThetaO * cos2k[1] - cosThetaO * sin2k[1];
        cosOut = cosThetaO * cos2k[1] + sinThetaO * sin2k[1];
    } else if (p == 1) {
        sinOut = sinThetaO * cos2k[0] + cosThetaO * sin2k[0];
        cosOut = cosThetaO * cos2k[0] - sinThetaO * sin2k[0];
    } else if (p == 2) {
        sinOut = sinThetaO * cos2k[2] + cosThetaO * sin2k[2];
        cosOut = cosThetaO * cos2k[2] - sinThetaO * sin2k[2];
    } else {
        sinOut = sinThetaO;
        cosOut = cosThetaO;
    }
    cosOut = std::abs(cosOut);
}

} // namespace

HairMaterial::HairMaterial(const Color3f& sigmaA, float betaM, float betaN, float alphaDeg, float ior)
    : m_sigmaA(std::max(0.0f, sigmaA.r), std::max(0.0f, sigmaA.g), std::max(0.0f, sigmaA.b)),
      m_betaM(std::clamp(betaM, 0.05f, 1.0f)),
      m_betaN(std::clamp(betaN, 0.05f, 1.0f)),
      m_alphaDeg(std::clamp(alphaDeg, -10.0f, 10.0f)),
      m_ior(std::clamp(ior, 1.01f, 2.5f)) {
    rebuildParams();
}

void HairMaterial::rebuildParams() {
    const float bm = m_betaM;
    const float v0 = sqr(0.726f * bm + 0.812f * sqr(bm) + 3.7f * std::pow(bm, 20.0f));
    m_v[0] = std::max(v0, 1e-4f);
    m_v[1] = std::max(0.25f * v0, 1e-4f);
    m_v[2] = std::max(4.0f * v0, 1e-4f);
    m_v[3] = m_v[2];

    const float bn = m_betaN;
    m_s = std::max(kSqrtPiOver8 * (0.265f * bn + 1.194f * sqr(bn) + 5.372f * std::pow(bn, 22.0f)), 1e-3f);

    const float alpha = m_alphaDeg * DEG_TO_RAD;
    m_sin2kAlpha[0] = std::sin(alpha);
    m_cos2kAlpha[0] = safeSqrt(1.0f - sqr(m_sin2kAlpha[0]));
    for (int i = 1; i < 3; ++i) {
        m_sin2kAlpha[i] = 2.0f * m_cos2kAlpha[i - 1] * m_sin2kAlpha[i - 1];
        m_cos2kAlpha[i] = sqr(m_cos2kAlpha[i - 1]) - sqr(m_sin2kAlpha[i - 1]);
    }
}

Color3f HairMaterial::sigmaAFromMelanin(float eumelanin, float pheomelanin) {
    const float ce = std::max(0.0f, eumelanin);
    const float cp = std::max(0.0f, pheomelanin);
    const Color3f eu(0.419f, 0.697f, 1.37f);
    const Color3f pheo(0.187f, 0.4f, 1.05f);
    return eu * ce + pheo * cp;
}

Color3f HairMaterial::sigmaAFromReflectance(const Color3f& color, float betaN) {
    const float bn = std::clamp(betaN, 0.05f, 1.0f);
    const float denom = 5.969f - 0.215f * bn + 2.532f * sqr(bn) - 10.73f * std::pow(bn, 3.0f) +
                        5.574f * std::pow(bn, 4.0f) + 0.245f * std::pow(bn, 5.0f);
    Color3f out;
    for (int c = 0; c < 3; ++c) {
        const float v = std::clamp(color[c], 1e-4f, 1.0f);
        out[c] = sqr(std::log(v) / denom);
    }
    return out;
}

HairMaterial HairMaterial::fromColor(const Color3f& color, float betaM, float betaN, float alphaDeg, float ior) {
    return HairMaterial(sigmaAFromReflectance(color, betaN), betaM, betaN, alphaDeg, ior);
}

HairMaterial HairMaterial::fromMelanin(float eumelanin, float pheomelanin, float betaM, float betaN,
                                       float alphaDeg, float ior) {
    return HairMaterial(sigmaAFromMelanin(eumelanin, pheomelanin), betaM, betaN, alphaDeg, ior);
}

Color3f HairMaterial::evalPdf(const Vec3f& woWorld, const Vec3f& wiWorld, const SurfaceInteraction& si,
                              float& pdfOut) const {
    const HairFrame fr(si);
    const Vec3f wo = fr.toLocal(woWorld);
    const Vec3f wi = fr.toLocal(wiWorld);

    const float sinThetaO = std::clamp(wo.x, -1.0f, 1.0f);
    const float cosThetaO = safeSqrt(1.0f - sqr(sinThetaO));
    const float phiO = std::atan2(wo.y, wo.z);

    const float sinThetaI = std::clamp(wi.x, -1.0f, 1.0f);
    const float cosThetaI = safeSqrt(1.0f - sqr(sinThetaI));
    const float phiI = std::atan2(wi.y, wi.z);

    const float h = std::clamp(2.0f * si.uv.y - 1.0f, -0.9999f, 0.9999f);
    const float gammaO = safeAsin(h);

    const float sinThetaT = sinThetaO / m_ior;
    const float cosThetaT = safeSqrt(1.0f - sqr(sinThetaT));
    const float etap = safeSqrt(m_ior * m_ior - sqr(sinThetaO)) / std::max(cosThetaO, 1e-6f);
    const float sinGammaT = std::clamp(h / etap, -1.0f, 1.0f);
    const float cosGammaT = safeSqrt(1.0f - sqr(sinGammaT));
    const float gammaT = safeAsin(sinGammaT);

    const float pathLen = 2.0f * cosGammaT / std::max(cosThetaT, 1e-6f);
    const Color3f T(std::exp(-m_sigmaA.r * pathLen), std::exp(-m_sigmaA.g * pathLen),
                    std::exp(-m_sigmaA.b * pathLen));

    const auto ap = computeAp(cosThetaO, m_ior, h, T);
    const auto apPdf = computeApPdf(ap);

    const float phi = phiI - phiO;
    Color3f fsum(0.0f);
    float pdfSum = 0.0f;
    for (int p = 0; p <= kPMax; ++p) {
        float sinOp = 0.0f, cosOp = 0.0f;
        applyCuticleTilt(p, sinThetaO, cosThetaO, m_sin2kAlpha, m_cos2kAlpha, sinOp, cosOp);
        const float mp = evalMp(cosThetaI, cosOp, sinThetaI, sinOp, m_v[p]);
        const float np = evalNp(phi, p, m_s, gammaO, gammaT);
        fsum += ap[static_cast<size_t>(p)] * (mp * np);
        pdfSum += apPdf[static_cast<size_t>(p)] * mp * np;
    }

    pdfOut = pdfSum;
    const float absCosI = std::abs(wiWorld.dot(si.normal));
    if (absCosI > 1e-6f) fsum /= absCosI;
    else fsum = Color3f::black();
    return fsum;
}

Color3f HairMaterial::eval(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    float dummyPdf = 0.0f;
    return evalPdf(wo, wi, si, dummyPdf);
}

float HairMaterial::pdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    float p = 0.0f;
    evalPdf(wo, wi, si, p);
    return p;
}

LobeSplit HairMaterial::evalSplit(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    LobeSplit s;
    const Color3f f = eval(wo, wi, si);
    const Vec3f& n = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
    if (wo.dot(n) * wi.dot(n) >= 0.0f) s.glossy = f;
    else s.transmission = f;
    return s;
}

bool HairMaterial::sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& u,
                          Vec3f& wi, Color3f& brdf, float& pdfOut) const {
    // 2B arayüz: lob seçimi için u.x ikiye bölünür (sampleWithLobe ayrı uc alır).
    const float uc = u.x;
    const float u1 = std::fmod(u.x * 13.713f, 1.0f);
    return sampleWithLobe(wo, si, uc, Vec2f(u1, u.y), wi, brdf, pdfOut);
}

bool HairMaterial::sampleWithLobe(const Vec3f& woWorld, const SurfaceInteraction& si, float uc, const Vec2f& u,
                                  Vec3f& wiWorld, Color3f& brdf, float& pdfOut) const {
    const HairFrame fr(si);
    const Vec3f wo = fr.toLocal(woWorld);
    const float sinThetaO = std::clamp(wo.x, -1.0f, 1.0f);
    const float cosThetaO = safeSqrt(1.0f - sqr(sinThetaO));
    const float phiO = std::atan2(wo.y, wo.z);

    const float h = std::clamp(2.0f * si.uv.y - 1.0f, -0.9999f, 0.9999f);
    const float gammaO = safeAsin(h);

    const float sinThetaT = sinThetaO / m_ior;
    const float cosThetaT = safeSqrt(1.0f - sqr(sinThetaT));
    const float etap = safeSqrt(m_ior * m_ior - sqr(sinThetaO)) / std::max(cosThetaO, 1e-6f);
    const float sinGammaT = std::clamp(h / etap, -1.0f, 1.0f);
    const float cosGammaT = safeSqrt(1.0f - sqr(sinGammaT));
    const float gammaT = safeAsin(sinGammaT);

    const float pathLen = 2.0f * cosGammaT / std::max(cosThetaT, 1e-6f);
    const Color3f T(std::exp(-m_sigmaA.r * pathLen), std::exp(-m_sigmaA.g * pathLen),
                    std::exp(-m_sigmaA.b * pathLen));

    const auto ap = computeAp(cosThetaO, m_ior, h, T);
    const auto apPdf = computeApPdf(ap);

    // 1. Lob p ∈ {0, 1, 2, 3} seç ve kalan uc'yi yeniden ölçekle (bağımsız 3. boyut için).
    int p = 0;
    float uRem = uc;
    for (; p < kPMax; ++p) {
        if (uRem < apPdf[static_cast<size_t>(p)]) break;
        uRem -= apPdf[static_cast<size_t>(p)];
    }
    const float uPhi = std::clamp(uRem / std::max(apPdf[static_cast<size_t>(p)], 1e-8f), 1e-6f, 1.0f - 1e-6f);

    // 2. Boyuna açı θ_i örnekle (M_p'nin kesin ters CDF'i, PBRT-v4).
    float sinOp = 0.0f, cosOp = 0.0f;
    applyCuticleTilt(p, sinThetaO, cosThetaO, m_sin2kAlpha, m_cos2kAlpha, sinOp, cosOp);
    const float u0 = std::max(u.x, 1e-5f);
    const float vp = m_v[p];
    const float cosTheta = 1.0f + vp * std::log(u0 + (1.0f - u0) * std::exp(-2.0f / vp));
    const float sinTheta = safeSqrt(1.0f - sqr(cosTheta));
    const float cosPhiM = std::cos(TWO_PI * u.y);
    const float sinThetaI = std::clamp(-cosTheta * sinOp + sinTheta * cosPhiM * cosOp, -1.0f, 1.0f);
    const float cosThetaI = safeSqrt(1.0f - sqr(sinThetaI));

    // 3. Azimutal açı φ_i örnekle (N_p: kırpılmış lojistik ya da p=3 için düzgün).
    float dphi = 0.0f;
    if (p < kPMax) {
        dphi = phiDeflection(p, gammaO, gammaT) + sampleTrimmedLogistic(uPhi, m_s, -PI, PI);
    } else {
        dphi = TWO_PI * uPhi;
    }
    const float phiI = phiO + dphi;
    const Vec3f wiLocal(sinThetaI, cosThetaI * std::sin(phiI), cosThetaI * std::cos(phiI));
    wiWorld = fr.toWorld(wiLocal).normalized();

    brdf = evalPdf(woWorld, wiWorld, si, pdfOut);
    return pdfOut > 0.0f && !brdf.isBlack();
}

bool HairMaterial::sampleFull(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u,
                              BSDFSample& out) const {
    out.delta = false;
    out.subsurface = false;
    out.passThrough = false;
    out.eta = 1.0f;
    out.shadingNormal = si.normal;
    if (!sampleWithLobe(wo, si, uc, u, out.wi, out.f, out.pdf)) return false;
    const Vec3f& n = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
    out.flags = (wo.dot(n) * out.wi.dot(n) >= 0.0f) ? BsdfGlossy : BsdfTransmission;
    return true;
}

} // namespace photon
