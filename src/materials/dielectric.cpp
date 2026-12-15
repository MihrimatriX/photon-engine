// Cam malzemesinin uygulaması. Pürüzsüz cam: Fresnel olasılığıyla delta yansıma ya da
// Snell kırılması. Pürüzlü cam: PBRT-v4 DielectricBxDF'nin birebir karşılığı
// (genelleştirilmiş yarı vektör, mikro-yüzey TIR, Walter 2007 Jacobian'ı, VNDF örnekleme).
// Hepsi yerel gölgeleme çerçevesinde hesaplanır: +z = dışarı bakan gölgeleme normali.

#include "materials/dielectric.h"
#include "materials/microfacet.h"
#include "core/math/frame.h"
#include "core/math/utils.h"
#include "core/color/spectral.h"
#include "materials/fresnel.h"
#include <algorithm>
#include <cmath>

namespace photon {

namespace {

bool sharp(float roughness) { return roughness <= 1e-3f; }

float alphaOf(float roughness) { return ggxClampAlpha(roughness * roughness); }

struct GlassLocal {
    Frame frame;
    Vec3f wo; ///< wo yerel çerçevede; wo.z > 0 ⇔ ışın dışarıdan geliyor (camera giriyor)
};

/// Cam için yerel çerçeve.
///
/// - ng (geometrik, DIŞA dönük) yalnızca "içeride miyiz, dışarıda mıyız" sorusunu
///   cevaplar; SurfaceInteraction::normal ise ışına doğru çevrildiği için bunu bilemez.
/// - Çerçeve, ng yarıküresine çevrilmiş GÖLGELEME normali ns ile kurulur; böylece
///   yumuşak gölgelenmiş cam modeller yüz yüz (faceted) görünmez (bulgu materials-8)
///   ve integratörün |wi·ns| kosinüsü delta lobun 1/|cosθ| değeriyle tam sadeleşir.
/// - Silüette wo, ns ve ng'ye göre farklı taraflara düşebilir. O zaman "içeride mi"
///   cevabı ile çerçeve çelişir; bu nadir durumda çerçeveyi ng ile kurarız.
GlassLocal glassFrame(const Vec3f& woWorld, const SurfaceInteraction& si) {
    Vec3f outward = si.frontFace ? si.normal : -si.normal;
    Vec3f ng = si.ng.lengthSquared() > 1e-12f ? si.ng.normalized() : outward.normalized();
    Vec3f ns = si.normal.lengthSquared() > 1e-12f ? si.normal.normalized() : ng;
    if (ns.dot(ng) < 0.0f) ns = -ns;
    if (woWorld.dot(ns) * woWorld.dot(ng) <= 0.0f) ns = ng;
    GlassLocal g{Frame(ns), Vec3f(0.0f)};
    g.wo = g.frame.toLocal(woWorld);
    return g;
}

/// Genelleştirilmiş yarı vektör (Walter 2007, PBRT-v4 §9.7.4).
///
/// Yansımada h = normalize(wo + wi). Kırılmada Snell'den  ηo·wo + ηi·wi ∥ h  gelir;
/// wo tarafının kırılma indisine bölünce  h ∝ wo + etap·wi,  etap = ηi/ηo
/// (wo dışarıdaysa etap = ior, içerideyse 1/ior). h'yi +z'ye çeviririz (mikro-normaller
/// hep dışa bakar), sonra wo ya da wi'nin "arkadan gördüğü" mikro-yüzeyleri atarız.
/// false → bu (wo, wi) çifti için BSDF ve pdf sıfır.
bool generalizedHalf(const Vec3f& wo, const Vec3f& wi, float ior, Vec3f& wm, float& etap) {
    float cosO = wo.z;
    float cosI = wi.z;
    if (cosO == 0.0f || cosI == 0.0f) return false;
    bool reflect = cosO * cosI > 0.0f;
    etap = reflect ? 1.0f : (cosO > 0.0f ? ior : 1.0f / ior);
    wm = wi * etap + wo;
    if (wm.lengthSquared() <= 1e-12f) return false;
    wm = wm.normalized();
    if (wm.z < 0.0f) wm = -wm;
    // Arkası dönük mikro-yüzey: h, wo ya da wi'yi kendi yarıküresinin tersinden görüyor.
    if (wm.dot(wi) * cosI <= 0.0f || wm.dot(wo) * cosO <= 0.0f) return false;
    return true;
}

/// Pürüzlü cam BSDF değeri (PBRT-v4 DielectricBxDF::f, radiance modu).
///
///   yansıma:  f_r = D(h)·G·F / |4 cosθi cosθo|
///   kırılma:  f_t = D(h)·G·(1-F) · |(wi·h)(wo·h)| / (|cosθi cosθo| (wi·h + (wo·h)/etap)²)  / etap²
///
/// F = F(wo·h) +z yönlü h ile hesaplanır: wo camın İÇİNDEyse wo·h < 0 olur ve
/// fresnelDielectric indisleri kendisi değiştirir; mikro-yüzey üzerinde tam iç yansıma
/// (TIR) böylece F = 1 olarak doğal biçimde çıkar (bulgu materials-2).
/// Son 1/etap² terimi radyansın n² ile ölçeklenmesidir: L/n² korunur (Veach 1997 §5.2).
Color3f evalRoughLocal(const Vec3f& wo, const Vec3f& wi, float ior, float alpha, const Color3f& tint) {
    const float cosO = wo.z;
    const float cosI = wi.z;
    if (cosO == 0.0f || cosI == 0.0f) return Color3f::black();
    const bool entering = cosO > 0.0f;
    const bool reflect = cosO * cosI > 0.0f;

    Color3f f = Color3f::black();
    Vec3f wm;
    float etap = 1.0f;
    if (generalizedHalf(wo, wi, ior, wm, etap)) {
        const float woDotH = wo.dot(wm);
        const float wiDotH = wi.dot(wm);
        const float F = fresnelDielectric(woDotH, 1.0f, ior);
        const float D = ggxD(wm, alpha, alpha);
        const float G = ggxG(wo, wi, alpha, alpha);
        if (reflect) {
            f += tint * (D * G * F / std::abs(4.0f * cosI * cosO));
        } else {
            const float s = wiDotH + woDotH / etap;
            const float denom = s * s * cosI * cosO;
            if (std::abs(denom) > 1e-12f) {
                const float ft = D * (1.0f - F) * G * std::abs(wiDotH * woDotH / denom);
                f += tint * (ft / (etap * etap));
            }
        }
    }

    // Kulla–Conty 2017 eklemeli çoklu saçılma lobu: tek saçılmanın kaybettiği (1 − E) enerjiyi
    // ekler; çarpımsal 1/E ölçeklemesinin aksine çoklu iç yansımalarda ağırlık sınırlı kalır.
    if (ggxDielectricMsWeight(std::abs(cosO), alpha, ior, entering) > 0.0f) {
        const float fMs = ggxDielectricMsEval(std::abs(cosO), std::abs(cosI), alpha, ior, entering, reflect);
        if (fMs > 0.0f) {
            f += tint * tint * fMs;
        }
    }
    return f;
}

/// Pürüzlü camın kesin örnekleme pdf'i (katı açı), sampleWithLobe ile birebir aynı süreç:
///   (G(wo, wi) / G1(wo)) · pdf_VNDF + (1 − E(wo)) · pdf_MS.
/// Kayıpsız camda pdf = (f_ss + f_ms)·|cosθi|·η'² olduğundan her sekmede ağırlık = 1.000!
float pdfRoughLocal(const Vec3f& wo, const Vec3f& wi, float ior, float alpha) {
    if (wo.z == 0.0f || wi.z == 0.0f) return 0.0f;
    const bool entering = wo.z > 0.0f;
    const bool reflect = wo.z * wi.z > 0.0f;
    const float wMs = ggxDielectricMsWeight(std::abs(wo.z), alpha, ior, entering);

    float pdfSs = 0.0f;
    Vec3f wm;
    float etap = 1.0f;
    if (generalizedHalf(wo, wi, ior, wm, etap)) {
        const float woDotH = wo.dot(wm);
        const float wiDotH = wi.dot(wm);
        const float R = fresnelDielectric(woDotH, 1.0f, ior);
        const float visible = ggxVisiblePdf(wo, wm, alpha, alpha);
        const float accept = wMs > 0.0f ? (ggxG(wo, wi, alpha, alpha) / ggxG1(wo, alpha, alpha)) : 1.0f;
        if (reflect) {
            pdfSs = accept * visible / (4.0f * std::abs(woDotH)) * R;
        } else {
            const float s = wiDotH + woDotH / etap;
            if (s * s > 1e-12f) {
                pdfSs = accept * visible * std::abs(wiDotH) / (s * s) * (1.0f - R);
            }
        }
    }

    float pdfMs = 0.0f;
    if (wMs > 0.0f) {
        pdfMs = wMs * ggxDielectricMsPdf(std::abs(wi.z), alpha, ior, entering, reflect);
    }
    return pdfSs + pdfMs;
}

} // namespace

void Dielectric::setAbsorption(const Color3f& color, float distance) {
    m_absorbColor = color.clamp(0.0f, 1.0f);
    m_absorbDistance = std::max(distance, 1e-5f);
    rebuildMedium();
}

void Dielectric::setScattering(float density, const Color3f& color, float anisotropy) {
    m_scatterDensity = std::max(density, 0.0f);
    m_scatterColor = color.clamp(0.0f, 1.0f);
    m_scatterAniso = std::clamp(anisotropy, -0.95f, 0.95f);
    rebuildMedium();
}

void Dielectric::rebuildMedium() {
    // σa = −ln(T)/d: T rengine d mesafede ulaşan Beer–Lambert katsayısı. T = 0'da sonsuz
    // olmasın diye 1e-4'e kenetlenir (~9.2/d, pratikte opak).
    Color3f sa;
    for (int c = 0; c < 3; ++c) sa[c] = -std::log(std::max(m_absorbColor[c], 1e-4f)) / m_absorbDistance;
    const Color3f ss = m_scatterColor * m_scatterDensity;
    sa += (Color3f(1.0f) - m_scatterColor) * m_scatterDensity;
    m_medium = Medium{sa, ss, m_scatterAniso};
}

// İnce duvar:
//  - Film varsa duvarın kendisi film: hava | film (n, d) | hava, Airy toplamı (sabun köpüğü).
//  - Yoksa iki yüzlü düz levha, iç yansımalar tutarsız (incoherent) toplanır:
//      R_levha = R + T²R/(1 − R²) = 2R / (1 + R)        (T = 1 − R)
Color3f Dielectric::thinWallReflectance(float cosTheta) const {
    cosTheta = std::clamp(std::abs(cosTheta), 0.0f, 1.0f);
    if (m_filmThickness > 0.0f) {
        const cfloat air[3] = {cfloat(1.0f), cfloat(1.0f), cfloat(1.0f)};
        return thinFilmRGB(cosTheta, m_ior, air, m_filmThickness);
    }
    const float R = fresnelDielectric(cosTheta, 1.0f, m_ior);
    return Color3f(2.0f * R / (1.0f + R));
}

Color3f Dielectric::shadowTransmittance(const SurfaceInteraction& si, const Vec3f& dir) const {
    if (!m_thinWalled) return Color3f::black();
    const Vec3f n = si.ng.lengthSquared() > 0.0f ? si.ng.normalized() : si.normal;
    return (Color3f(1.0f) - thinWallReflectance(dir.dot(n))) * m_tint;
}

bool Dielectric::sampleFull(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u,
                            BSDFSample& out) const {
    out.subsurface = false;
    out.passThrough = false;
    out.eta = 1.0f;
    out.shadingNormal = si.normal;
    if (!m_thinWalled) {
        out.delta = isDelta();
        if (!sampleWithLobe(wo, si, uc, u, out.wi, out.f, out.pdf)) return false;
        const Vec3f ng = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
        const bool refracted = wo.dot(ng) * out.wi.dot(ng) < 0.0f;
        const float ior = iorAt(si);
        if (refracted) {
            out.flags = static_cast<uint8_t>(BsdfTransmission | (out.delta ? BsdfSpecular : BsdfGlossy));
            out.eta = (wo.dot(ng) > 0.0f) ? ior : (1.0f / ior);
        } else {
            out.flags = static_cast<uint8_t>(out.delta ? (BsdfSpecular | BsdfGlossy) : BsdfGlossy);
            out.eta = 1.0f;
        }
        return true;
    }
    // İnce duvar: olasılık ortalama R ile yansı, yoksa doğrultu değişmeden geç.
    out.delta = true;
    const Vec3f n = si.normal;
    const float cosO = wo.dot(n);
    if (cosO == 0.0f) return false;
    const Color3f R = thinWallReflectance(cosO);
    const float pr = std::clamp((R.r + R.g + R.b) / 3.0f, 1e-4f, 1.0f - 1e-4f);
    const float c = std::abs(cosO);
    if (uc < pr) {
        out.wi = (n * (2.0f * cosO) - wo).normalized();
        out.pdf = pr;
        out.f = m_tint * R / c; // f·|cos|/pdf = tint·R/pr
        out.flags = static_cast<uint8_t>(BsdfSpecular | BsdfGlossy);
    } else {
        out.wi = -wo;
        out.pdf = 1.0f - pr;
        out.f = m_tint * (Color3f(1.0f) - R) / c;
        out.passThrough = true;
        out.flags = static_cast<uint8_t>(BsdfSpecular | BsdfTransmission);
    }
    return true;
}

float Dielectric::iorAt(const SurfaceInteraction& si) const {
    if (m_abbe <= 0.0f || si.wavelength <= 0.0f) return m_ior;
    return std::max(1.0001f, cauchyIor(m_ior, m_abbe, si.wavelength));
}

bool Dielectric::sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& sample,
                        Vec3f& wi, Color3f& brdf, float& pdf) const {
    // ponytail: eski çağıranlar için uc = u.x; pürüzlü camda h ile lob kararı ilişkili olur.
    // Integratör sampleWithLobe'u ayrı bir uc ile çağırır.
    return sampleWithLobe(wo, si, sample.x, sample, wi, brdf, pdf);
}

bool Dielectric::sampleWithLobe(const Vec3f& woWorld, const SurfaceInteraction& si, float uc,
                                const Vec2f& u, Vec3f& wi, Color3f& brdf, float& pdf) const {
    GlassLocal g = glassFrame(woWorld, si);
    const Vec3f& wo = g.wo;
    if (wo.z == 0.0f) return false;
    const bool entering = wo.z > 0.0f;
    const float ior = iorAt(si);
    // refractVec kuralı: eta = ηi/ηt, ηi = wo'nun bulunduğu ortam.
    const float eta = entering ? (1.0f / ior) : ior;

    if (sharp(m_roughness)) {
        // Delta cam: olasılık F ile yansıma, 1-F ile kırılma. Değerler "ağırlık" olarak
        // döner: brdf·|cosθ|/pdf = F/F = 1 (yansıma) veya (1-F)·eta²/(1-F) (kırılma).
        float F = fresnelDielectric(wo.z, 1.0f, ior);
        Vec3f wiLocal(-wo.x, -wo.y, wo.z);
        Color3f weight; // f·|cos|/pdf ile pdf'in çarpımı (lobun enerji payı)
        if (uc < F) {
            pdf = F;
            weight = m_tint * F;
        } else {
            Vec3f n(0.0f, 0.0f, entering ? 1.0f : -1.0f);
            // wo yüzeyden DIŞARI bakar ve n ile aynı taraftadır (core-1 düzeltmesi:
            // eskiden -wo veriliyordu ve kırılma teğet düzlemde aynalanıyordu).
            if (!refractVec(wo, n, eta, wiLocal)) {
                // TIR'de F = 1 olduğundan buraya yalnızca yuvarlama ile düşülür.
                wiLocal = Vec3f(-wo.x, -wo.y, wo.z);
                pdf = 1.0f;
                weight = m_tint;
            } else {
                pdf = 1.0f - F;
                // Radyans ölçeklemesi (materials-4): sınırda L/η² korunur, yani
                // L(wo) = (1-F)·L(wi)·(η_wo/η_wi)² = (1-F)·L(wi)·eta². Kamera ışını
                // cama girerken (wo havada) eta = 1/ior → 1/ior² (eskiden ior² idi).
                weight = m_tint * ((1.0f - F) * eta * eta);
            }
        }
        wi = g.frame.toWorld(wiLocal).normalized();
        // Delta değer, integratörün çarptığı kosinüse (si.normal) göre yazılır: çerçeve
        // gölgelendirme normalinden geometrik normale düştüğünde (silüet) |wi·n| farklıdır;
        // yerel cosθ'ya bölmek her böyle sekmede throughput'u |wi·ns|/|wi·ng| kadar şişirirdi
        // (yumuşak normalli camın içindeki saçan ortamda patlıyordu).
        brdf = weight / std::max(std::abs(wi.dot(si.normal)), 1e-6f);
        return true;
    }

    // Pürüzlü cam: kesin (G/G1) kabul-red + Kulla–Conty çoklu saçılma devamlılığı.
    // Tek saçılma önerisi maskelenirse (1 − G/G1 olasılıkla, toplam = 1 − E) çoklu saçılma lobuna geçilir;
    // pdf = (G/G1)·pdf_SS + (1 − E)·pdf_MS olduğundan kayıpsız camda her sekmenin ağırlığı tam 1.000!
    const float alpha = alphaOf(m_roughness);
    const float wMs = ggxDielectricMsWeight(std::abs(wo.z), alpha, ior, entering);
    const Vec3f wm = ggxSampleVisibleNormal(wo, alpha, alpha, u.x, u.y);
    const float R = fresnelDielectric(wo.dot(wm), 1.0f, ior);
    Vec3f wiLocal;
    bool valid = false;
    float uAccept = 0.0f;
    if (uc < R) {
        uAccept = std::min(uc / R, 0.99999994f);
        wiLocal = reflectVec(wo, wm);
        valid = (wiLocal.z * wo.z > 0.0f);
    } else {
        uAccept = std::min((uc - R) / std::max(1.0f - R, 1e-7f), 0.99999994f);
        const Vec3f n = entering ? wm : -wm;
        if (refractVec(wo, n, eta, wiLocal)) {
            valid = (wiLocal.z * wo.z < 0.0f);
        }
    }
    if (wMs > 0.0f) {
        const float a = valid ? std::clamp(ggxG(wo, wiLocal, alpha, alpha) / ggxG1(wo, alpha, alpha), 0.0f, 1.0f) : 0.0f;
        if (uAccept >= a) {
            const float uRem = (uAccept - a) / std::max(1.0f - a, 1e-7f);
            bool isReflect = false;
            wiLocal = ggxDielectricMsSampleResidual(alpha, ior, entering, uRem, u.x, u.y, isReflect);
            if (!entering) wiLocal.z = -wiLocal.z;
            valid = true;
        }
    }
    if (!valid) return false;
    // f ve pdf'i aynı fonksiyonlardan almak eval()/pdf() ile tutarlılığı garanti eder.
    brdf = evalRoughLocal(wo, wiLocal, ior, alpha, m_tint);
    pdf = pdfRoughLocal(wo, wiLocal, ior, alpha);
    wi = g.frame.toWorld(wiLocal).normalized();
    return pdf > 0.0f && !brdf.isBlack();
}

Color3f Dielectric::eval(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    if (sharp(m_roughness)) return Color3f::black();
    GlassLocal g = glassFrame(wo, si);
    return evalRoughLocal(g.wo, g.frame.toLocal(wi), iorAt(si), alphaOf(m_roughness), m_tint);
}

LobeSplit Dielectric::evalSplit(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    LobeSplit s;
    const Color3f f = eval(wo, wi, si);
    const Vec3f& n = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
    if (wo.dot(n) * wi.dot(n) >= 0.0f) s.glossy = f;
    else s.transmission = f;
    return s;
}

float Dielectric::pdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    if (sharp(m_roughness)) return 0.0f;
    GlassLocal g = glassFrame(wo, si);
    return pdfRoughLocal(g.wo, g.frame.toLocal(wi), iorAt(si), alphaOf(m_roughness));
}

} // namespace photon
