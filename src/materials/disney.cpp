// Principled BSDF (Disney 2012/2015 parametreleri, OpenPBR tarzı enerji korunumlu katmanlar):
// EON difüz (Portsmouth 2025), GGX speküler (anizotrop olabilir), Charlie sheen, ince-yüzey
// difüz geçirgenlik ve clearcoat. Örnekleme Heitz 2018 görünür normalleri (VNDF) ile.
// Katmanlar albedo ölçeklemeyle birleşir (Kulla–Conty 2017): üstteki lob ne kadar yansıtırsa
// alttaki o kadar az ışık alır; beyaz plastik fırın testinde ≈ 1 yansıtır (Burley difüzü yatay
// açıda %50'ye varan enerji yaratıyordu).
// Üretim eklemeleri: metal kenar tonu (F82), çoklu saçılma enerji telafisi (Turquin
// 2019), ince film girişimi, metalik boya pulları ve rastgele yürüyüş SSS lobu.

#include "materials/disney.h"
#include "materials/eon.h"
#include "materials/microfacet.h"
#include "materials/fresnel.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/math/frame.h"
#include "core/platform/path.h"
#include "core/math/utils.h"
#include "core/sampling/sampling.h"
#include <atomic>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace photon {

namespace {

/// Kırılma indisinden dik açı Fresnel yansıtması: F0 = ((n − 1)/(n + 1))². n = 1.5 → 0.04.
inline float f0FromIor(float ior) {
    const float r = (ior - 1.0f) / (ior + 1.0f);
    return r * r;
}

/// Yalıtkan speküler lobunun ağırlığı w = min(1, 2·specular). specular ≤ 0.5'te tüm Fresnel eğrisi
/// (dik gelişteki F0 ve sıyırma F90) w ile ölçeklenir: specular = 0 speküleri tamamen kapatır.
/// glTF KHR_materials_specular'ın (F0·w, F90 = w) ve OpenPBR specular_weight / Blender "IOR Level"
/// davranışının Schlick karşılığı. specular ≥ 0.5'te w = 1: eski Disney ile birebir.
inline float dielectricWeight(const DisneyMaterial::ShadingParams& p) {
    return std::clamp(2.0f * p.specular, 0.0f, 1.0f);
}

/// Ağırlıktan önceki Schlick F0: specular ≤ 0.5'te f0(ior), üstünde f0(ior)·2·specular. Dik gelişte
/// yansıma w·F0 = f0(ior)·2·specular (varsayılan IOR 1.5'te 0.08 · specular, eski Disney ile aynı).
inline float dielectricF0(const DisneyMaterial::ShadingParams& p) {
    return std::clamp(f0FromIor(p.ior) * std::max(1.0f, 2.0f * p.specular), 0.0f, 1.0f);
}

inline float coatF0(const DisneyMaterial::ShadingParams& p) {
    return std::clamp(f0FromIor(p.coatIor), 0.0f, 1.0f);
}

float schlick(float f0, float cosTheta) {
    return f0 + (1.0f - f0) * pow5(1.0f - std::clamp(cosTheta, 0.0f, 1.0f));
}

/// Burley'nin anizotropi eşlemesi: aspect = sqrt(1 - 0.9·aniso),
/// ax = r²/aspect, ay = r²·aspect. aniso = 0 → ax = ay = r² (izotrop GGX).
/// Alt sınır (1e-4) microfacet.h içinde uygulanır.
void anisoAlpha(float roughness, float anisotropy, float& ax, float& ay) {
    float aspect = std::sqrt(std::max(0.1f, 1.0f - 0.9f * std::clamp(anisotropy, 0.0f, 1.0f)));
    float a = roughness * roughness;
    ax = a / aspect;
    ay = a * aspect;
}

Frame shadingFrame(const Vec3f& nIn, const Vec3f& tangentIn, float tangentSign = 1.0f) {
    Vec3f n = nIn.lengthSquared() > 0.0f ? nIn.normalized() : Vec3f(0, 1, 0);
    Vec3f t = tangentIn - n * tangentIn.dot(n);
    if (t.lengthSquared() < 1e-8f) return Frame(n);
    t = t.normalized();
    Vec3f b = n.cross(t);
    if (b.lengthSquared() < 1e-8f) return Frame(n);
    const float sign = tangentSign < 0.0f ? -1.0f : 1.0f;
    b = b.normalized() * sign;
    return Frame(t, b, n);
}

/// Normal haritasında gölgelendirme normali tutarlılığı (F5.3, Cycles ensure_valid_reflection):
/// Etkili normal ns, wo yönüne göre yansıma vektörü R'yi geometrik yüzeyin altına itiyorsa
/// (veya wo·ns ≤ 0 ise), R geometrik ufkun hemen üstüne kaldırılır ve normal normalize(wo + R')
/// olarak bükülür. Böylece sıyırma açılarında siyah lekeler oluşmaz ve normal geçişi süreklidir.
Vec3f ensureValidReflection(const Vec3f& ngFacingWo, const Vec3f& wo, const Vec3f& ns) {
    const float nDotWo = ns.dot(wo);
    const Vec3f R = ns * (2.0f * nDotWo) - wo;
    const float ngDotWo = ngFacingWo.dot(wo);
    const float threshold = std::min(0.9f * ngDotWo, 0.01f);
    if (ngFacingWo.dot(R) >= threshold && nDotWo > 1e-4f) return ns;

    const float nDotR = ngFacingWo.dot(R);
    const Vec3f rTan = R - ngFacingWo * nDotR;
    const float rTanLenSq = rTan.lengthSquared();
    if (rTanLenSq < 1e-12f) return ngFacingWo;
    const float sinT = std::sqrt(std::max(0.0f, 1.0f - threshold * threshold));
    const Vec3f rNew = rTan * (sinT / std::sqrt(rTanLenSq)) + ngFacingWo * threshold;
    const Vec3f nNew = wo + rNew;
    return nNew.lengthSquared() > 1e-12f ? nNew.normalized() : ngFacingWo;
}

/// Pulların mikro-yüzey pürüzlülüğü: her pul neredeyse ayna gibi parlak bir levhadır.
constexpr float FLAKE_ALPHA = 0.06f;

/// Taban speküler lobunun Fresnel'i (yalıtkan ve metal paylarının karışımı).
Color3f specularFresnel(const DisneyMaterial::ShadingParams& p, float cosD) {
    const float f0d = dielectricF0(p);
    const float w = dielectricWeight(p);
    if (p.thinFilmThickness <= 0.0f) {
        const Color3f fd(w * schlickF(f0d, cosD));
        if (p.metallic <= 0.0f) return fd;
        return lerp(fd, fresnelF82Tint(p.baseColor, p.edgeTint, cosD), p.metallic);
    }
    const float sd = std::sqrt(std::clamp(f0d, 0.0f, 0.99f));
    const cfloat nd((1.0f + sd) / (1.0f - sd), 0.0f);
    const cfloat dielectric[3] = {nd, nd, nd};
    Color3f fd = thinFilmRGB(cosD, p.thinFilmIor, dielectric, p.thinFilmThickness) * w;
    if (p.metallic <= 0.0f) return fd;
    cfloat metal[3];
    for (int c = 0; c < 3; ++c) metal[c] = gulbrandsenIor(p.baseColor[c], p.edgeTint[c]);
    return lerp(fd, thinFilmRGB(cosD, p.thinFilmIor, metal, p.thinFilmThickness), p.metallic);
}

/// Çoklu saçılma telafisi (Turquin 2019).
Color3f multiScatterFactor(const DisneyMaterial::ShadingParams& p, float cosO, float ax, float ay) {
    const float E = ggxDirectionalAlbedo(cosO, std::sqrt(ax * ay));
    const Color3f f0 = lerp(Color3f(dielectricF0(p)), p.baseColor, p.metallic);
    return Color3f(1.0f) + f0 * (1.0f / E - 1.0f);
}

/// Pul lobu: pulun kendi normali etrafında dar GGX, renkli Schlick (metal pul).
Color3f evalFlake(const Vec3f& wo, const Vec3f& wi, const DisneyMaterial::ShadingParams& p) {
    const Frame ff(p.flakeNormal);
    const Vec3f o = ff.toLocal(wo), i = ff.toLocal(wi);
    if (o.z <= 0.0f || i.z <= 0.0f) return Color3f::black();
    const Vec3f h = (o + i).normalized();
    const float D = ggxD(h, FLAKE_ALPHA, FLAKE_ALPHA);
    const float G = ggxG(o, i, FLAKE_ALPHA, FLAKE_ALPHA);
    const float c = o.dot(h);
    Color3f F;
    for (int k = 0; k < 3; ++k) F[k] = schlickF(p.flakeColor[k], c);
    return F * (D * G / (4.0f * o.z * i.z));
}

float pdfFlake(const Vec3f& wo, const Vec3f& wi, const DisneyMaterial::ShadingParams& p) {
    const Frame ff(p.flakeNormal);
    const Vec3f o = ff.toLocal(wo), i = ff.toLocal(wi);
    if (o.z <= 0.0f || i.z <= 0.0f) return 0.0f;
    const Vec3f h = (o + i).normalized();
    const float c = o.dot(h);
    if (c <= 0.0f) return 0.0f;
    return ggxVisiblePdf(o, h, FLAKE_ALPHA, FLAKE_ALPHA) / (4.0f * c);
}

/// Yalıtkan speküler katmanın tabana bıraktığı pay (Kulla–Conty 2017).
struct DielectricLayer {
    float alpha = 0.0f;
    float f0 = 0.0f;
    float weight = 1.0f;
    float invOneMinusAvg = 1.0f;

    explicit DielectricLayer(const DisneyMaterial::ShadingParams& p) {
        float ax, ay;
        anisoAlpha(p.roughness, p.anisotropy, ax, ay);
        alpha = std::sqrt(ax * ay);
        f0 = dielectricF0(p);
        weight = dielectricWeight(p);
        invOneMinusAvg = 1.0f / std::max(1e-4f, 1.0f - weight * ggxSchlickAverageAlbedo(alpha, f0));
    }
    float transmit(float mu) const { return std::max(0.0f, 1.0f - weight * ggxSchlickAlbedo(mu, alpha, f0)); }
    float factor(float muO, float muI) const { return transmit(muO) * transmit(muI) * invOneMinusAvg; }
};

/// Clearcoat'un altına geçen pay: 1 − cc·E_c(μ).
float coatTransmit(const DisneyMaterial::ShadingParams& p, float mu) {
    if (p.clearCoat <= 0.0f) return 1.0f;
    const float alphaC = p.clearCoatRoughness * p.clearCoatRoughness;
    return 1.0f - p.clearCoat * ggxSchlickAlbedo(mu, alphaC, coatF0(p));
}

Color3f coatTintFactor(const DisneyMaterial::ShadingParams& p) {
    return p.clearCoat > 0.0f ? lerp(Color3f(1.0f), p.coatTint, p.clearCoat) : Color3f(1.0f);
}

/// Sheen katmanının rengi: OpenPBR açık sheen rengi varsa o, yoksa Disney yarı tonlu sheen.
Color3f resolvedSheenColor(const DisneyMaterial::ShadingParams& p) {
    if (p.sheen <= 0.0f || p.metallic >= 1.0f) return Color3f::black();
    if (p.hasCustomSheenColor) return p.sheenColor * (p.sheen * (1.0f - p.metallic));
    const float lum = p.baseColor.luminance();
    const Color3f tint = lum > 1e-6f ? p.baseColor * (1.0f / lum) : Color3f(1.0f);
    return (Color3f(0.5f) + tint.clamp(0.0f, 1.0f) * 0.5f) * (p.sheen * (1.0f - p.metallic));
}

/// Sheen altındaki katmanların payı (glTF KHR_materials_sheen albedo ölçeklemesi).
float sheenScale(const DisneyMaterial::ShadingParams& p, float s, float muO, float muI) {
    if (s <= 0.0f) return 1.0f;
    const float eo = std::min(1.0f, charlieSheenAlbedo(muO, p.sheenRoughness));
    const float ei = std::min(1.0f, charlieSheenAlbedo(muI, p.sheenRoughness));
    return std::max(0.0f, std::min(1.0f - s * eo, 1.0f - s * ei));
}

/// Charlie sheen lobu.
Color3f evalSheen(const Color3f& color, const DisneyMaterial::ShadingParams& p, float cosO, float cosI, float cosH) {
    const float norm = std::max({1.0f, charlieSheenAlbedo(cosO, p.sheenRoughness),
                                 charlieSheenAlbedo(cosI, p.sheenRoughness)});
    return color * (charlieD(cosH, p.sheenRoughness) * charlieV(cosI, cosO) / norm);
}

/// OpenPBR birleşik speküler geçirgenlik (Walter 2007 GGX kırılma + Kulla–Conty çoklu saçılma; wo.z > 0, wi.z < 0).
/// @p frontFace: dışarıdan girişte etap = ior, içeriden çıkışta etap = 1/ior.
Color3f evalSpecTransmission(const Vec3f& woLocal, const Vec3f& wiLocal, const DisneyMaterial::ShadingParams& p) {
    const float stW = p.inFlake ? 0.0f : std::clamp(p.specularTransmission, 0.0f, 1.0f) * (1.0f - p.metallic);
    if (stW <= 0.0f || woLocal.z <= 0.0f || wiLocal.z >= 0.0f) return Color3f::black();
    const float alpha = ggxClampAlpha(p.roughness * p.roughness);
    const float etap = p.frontFace ? p.ior : (1.0f / p.ior);

    Color3f f = Color3f::black();
    Vec3f wm = wiLocal * etap + woLocal;
    if (wm.lengthSquared() > 1e-12f) {
        wm = wm.normalized();
        if (wm.z < 0.0f) wm = -wm;
        const float woDotH = woLocal.dot(wm);
        const float wiDotH = wiLocal.dot(wm);
        if (woDotH > 0.0f && wiDotH < 0.0f) {
            const float F = fresnelDielectric(p.frontFace ? woDotH : -woDotH, 1.0f, p.ior);
            const float D = ggxD(wm, alpha, alpha);
            const float G = ggxG(woLocal, Vec3f(wiLocal.x, wiLocal.y, -wiLocal.z), alpha, alpha);
            const float s = wiDotH + woDotH / etap;
            const float denom = s * s * std::abs(wiLocal.z * woLocal.z);
            if (denom > 1e-12f) {
                const float ft = D * (1.0f - F) * G * std::abs(wiDotH * woDotH) / (denom * etap * etap);
                f += p.baseColor * (stW * ft);
            }
        }
    }
    if (ggxDielectricMsWeight(woLocal.z, alpha, p.ior, p.frontFace) > 0.0f) {
        const float fMs = ggxDielectricMsEval(woLocal.z, -wiLocal.z, alpha, p.ior, p.frontFace, false);
        if (fMs > 0.0f) {
            f += p.baseColor * p.baseColor * (stW * fMs);
        }
    }
    return f;
}

float pdfSpecTransmission(const Vec3f& woLocal, const Vec3f& wiLocal, const DisneyMaterial::ShadingParams& p) {
    if (woLocal.z <= 0.0f || wiLocal.z >= 0.0f) return 0.0f;
    const float etap = p.frontFace ? p.ior : (1.0f / p.ior);
    Vec3f wm = wiLocal * etap + woLocal;
    if (wm.lengthSquared() <= 1e-12f) return 0.0f;
    wm = wm.normalized();
    if (wm.z < 0.0f) wm = -wm;
    const float woDotH = woLocal.dot(wm);
    const float wiDotH = wiLocal.dot(wm);
    if (woDotH <= 0.0f || wiDotH >= 0.0f) return 0.0f;
    const float alpha = ggxClampAlpha(p.roughness * p.roughness);
    const float visible = ggxVisiblePdf(woLocal, wm, alpha, alpha);
    const float s = wiDotH + woDotH / etap;
    if (s * s <= 1e-12f) return 0.0f;
    return visible * std::abs(wiDotH) / (s * s);
}

/// Cam arayüzünün kesin (polarize olmayan) Fresnel yansıtması; içeriden bakışta tam iç yansıma 1 verir.
float glassFresnel(const DisneyMaterial::ShadingParams& p, float woDotH) {
    return fresnelDielectric(p.frontFace ? woDotH : -woDotH, 1.0f, p.ior);
}

/// Cam bütçesinin kırılma kolunun kesin pdf'i: (G/G1)·(1 − F)·pdf_VNDF + (1 − E)·pdf_MS.
float pdfGlassTransmission(const Vec3f& woLocal, const Vec3f& wiLocal, const DisneyMaterial::ShadingParams& p) {
    if (woLocal.z <= 0.0f || wiLocal.z >= 0.0f) return 0.0f;
    const float alpha = ggxClampAlpha(p.roughness * p.roughness);
    const float wMs = ggxDielectricMsWeight(woLocal.z, alpha, p.ior, p.frontFace);

    float pdfSs = 0.0f;
    const float etap = p.frontFace ? p.ior : (1.0f / p.ior);
    Vec3f wm = wiLocal * etap + woLocal;
    if (wm.lengthSquared() > 1e-12f) {
        wm = wm.normalized();
        if (wm.z < 0.0f) wm = -wm;
        const float woDotH = woLocal.dot(wm);
        if (woDotH > 0.0f) {
            const float accept = wMs > 0.0f
                                     ? (ggxG(woLocal, Vec3f(wiLocal.x, wiLocal.y, -wiLocal.z), alpha, alpha) /
                                        ggxG1(woLocal, alpha, alpha))
                                     : 1.0f;
            pdfSs = accept * (1.0f - glassFresnel(p, woDotH)) * pdfSpecTransmission(woLocal, wiLocal, p);
        }
    }
    const float pdfMs = wMs > 0.0f ? wMs * ggxDielectricMsPdf(-wiLocal.z, alpha, p.ior, p.frontFace, false) : 0.0f;
    return pdfSs + pdfMs;
}

/// Tüm lobların toplamı f(wo, wi), yerel çerçevede.
Color3f evalLobes(const Vec3f& wo, const Vec3f& wi, const DisneyMaterial::ShadingParams& p,
                  LobeSplit* split = nullptr) {
    Frame frame = shadingFrame(p.normal, p.tangent, p.tangentSign);
    Vec3f woLocal = frame.toLocal(wo);
    Vec3f wiLocal = frame.toLocal(wi);

    if (woLocal.z <= 0.0f) return Color3f::black();

    const float cosThetaO = woLocal.z;
    const float coatO = coatTransmit(p, cosThetaO);
    const Color3f cTint = coatTintFactor(p);

    const float stW = p.inFlake ? 0.0f : std::clamp(p.specularTransmission, 0.0f, 1.0f) * (1.0f - p.metallic);
    const float opaqueDielectric = (1.0f - p.metallic) * (1.0f - std::clamp(p.specularTransmission, 0.0f, 1.0f));
    const float trans = p.inFlake ? 0.0f : std::clamp(p.diffuseTransmission, 0.0f, 1.0f) * opaqueDielectric;
    if (wiLocal.z <= 0.0f) {
        Color3f ft = Color3f::black();
        if (trans > 0.0f) {
            const float muI = -wiLocal.z;
            const DielectricLayer dl(p);
            const Color3f sc = resolvedSheenColor(p);
            const float sh = sheenScale(p, std::max({sc.r, sc.g, sc.b}), cosThetaO, muI);
            ft += p.baseColor * (trans * INV_PI * coatO * dl.factor(cosThetaO, muI) * sh) * cTint;
        }
        if (stW > 0.0f) {
            ft += evalSpecTransmission(woLocal, wiLocal, p) * coatO * cTint;
        }
        if (split) split->transmission = ft;
        return ft;
    }

    Vec3f hLocal = (woLocal + wiLocal).normalized();
    const float cosThetaI = wiLocal.z;
    const float cosThetaD = woLocal.dot(hLocal);

    Color3f base;
    Color3f baseDiffuse;
    if (p.inFlake) {
        base = evalFlake(wo, wi, p);
    } else {
        const DielectricLayer dl(p);
        const float diffW = opaqueDielectric * (1.0f - std::clamp(p.diffuseTransmission, 0.0f, 1.0f)) * (1.0f - p.subsurface);
        Color3f fDiffuse = diffW > 0.0f ? eonEval(p.baseColor, p.diffuseRoughness, wiLocal, woLocal) *
                                              (diffW * dl.factor(cosThetaO, cosThetaI))
                                        : Color3f::black();

        float ax, ay;
        anisoAlpha(p.roughness, p.anisotropy, ax, ay);
        float D = ggxD(hLocal, ax, ay);
        float G = ggxG(woLocal, wiLocal, ax, ay);
        Color3f F = specularFresnel(p, cosThetaD);
        Color3f ms = multiScatterFactor(p, cosThetaO, ax, ay);
        // Geçirgen (cam) payda yansıma kesin Fresnel ve Kulla–Conty eklemeli çoklu saçılma kullanır.
        if (stW > 0.0f) {
            if (p.thinFilmThickness <= 0.0f || !p.frontFace) {
                F = lerp(F, Color3f(glassFresnel(p, cosThetaD)), stW);
            }
            ms = lerp(ms, Color3f(1.0f), stW);
        }
        Color3f fSpecular = (F * D * G) / (4.0f * cosThetaO * cosThetaI) * ms;
        if (stW > 0.0f) {
            const float alphaG = ggxClampAlpha(p.roughness * p.roughness);
            if (ggxDielectricMsWeight(cosThetaO, alphaG, p.ior, p.frontFace) > 0.0f) {
                const float fMs = ggxDielectricMsEval(cosThetaO, cosThetaI, alphaG, p.ior, p.frontFace, true);
                if (fMs > 0.0f) {
                    fSpecular += p.baseColor * p.baseColor * (stW * fMs);
                }
            }
        }

        base = fDiffuse + fSpecular;
        baseDiffuse = fDiffuse;
        const Color3f sc = resolvedSheenColor(p);
        if (!sc.isBlack()) {
            const float s = sheenScale(p, std::max({sc.r, sc.g, sc.b}), cosThetaO, cosThetaI);
            base = base * s + evalSheen(sc, p, cosThetaO, cosThetaI, hLocal.z);
            baseDiffuse = baseDiffuse * s;
        }
    }
    if (p.clearCoat <= 0.0f) {
        if (split) {
            split->diffuse = baseDiffuse;
            split->glossy = base - baseDiffuse;
        }
        return base;
    }

    float alphaC = p.clearCoatRoughness * p.clearCoatRoughness;
    float Dc = ggxD(hLocal, alphaC, alphaC);
    float Gc = ggxG(woLocal, wiLocal, alphaC, alphaC);
    const float f0c = coatF0(p);
    float Fc = schlick(f0c, cosThetaD);
    const float msC = 1.0f + f0c * (1.0f / ggxDirectionalAlbedo(cosThetaO, alphaC) - 1.0f);
    Color3f fCoat(p.clearCoat * Fc * Dc * Gc / (4.0f * cosThetaO * cosThetaI) * msC);
    const Color3f coatAtt = cTint * (coatO * coatTransmit(p, cosThetaI));
    if (split) {
        split->diffuse = baseDiffuse * coatAtt;
        split->glossy = (base - baseDiffuse) * coatAtt + fCoat;
    }
    return base * coatAtt + fCoat;
}

/// Albedoya göre lob seçim olasılıkları (F5.12): her lobun olasılığı wo açısındaki tahmini
/// yönlü albedosuna orantılıdır (sabit %50/%50 yerine). Örn. dik gelişte beyaz plastikte
/// speküler ~%4, difüz ~%96 pay alır; sıyırma açısında Fresnel yükseldikçe speküler artar.
/// Hem sample()/sampleFull() hem pdfLobes() aynı cosThetaO ile çağırır → chi-kare tam uyumlu.
void lobeWeights(const DisneyMaterial::ShadingParams& p, float cosThetaO, float& pCoat, float& pSpec,
                 float& pDiffRefl, float& pTrans, float* pSssOut = nullptr, float* pSpecTransOut = nullptr) {
    const float mu = std::clamp(cosThetaO, 1e-3f, 1.0f);
    const float coatO = coatTransmit(p, mu);
    float wCoat = p.clearCoat > 0.0f ? std::max(1e-3f, 1.0f - coatO) : 0.0f;

    if (p.inFlake) {
        const float wFlake = coatO * std::max(0.05f, p.flakeColor.luminance());
        const float sum = wCoat + wFlake;
        pCoat = sum > 0.0f ? wCoat / sum : 0.0f;
        pSpec = 1.0f - pCoat;
        pDiffRefl = pTrans = 0.0f;
        if (pSssOut) *pSssOut = 0.0f;
        if (pSpecTransOut) *pSpecTransOut = 0.0f;
        return;
    }

    const float st = std::clamp(p.specularTransmission, 0.0f, 1.0f) * (1.0f - p.metallic);
    const float opaqueDielectric = (1.0f - p.metallic) * (1.0f - std::clamp(p.specularTransmission, 0.0f, 1.0f));
    const float dTrans = std::clamp(p.diffuseTransmission, 0.0f, 1.0f);

    float ax, ay;
    anisoAlpha(p.roughness, p.anisotropy, ax, ay);
    const float alpha = std::sqrt(ax * ay);
    const float f0d = dielectricF0(p);
    const float wd = dielectricWeight(p);
    const float specDielAlb = wd * ggxSchlickAlbedo(mu, alpha, f0d);
    const float baseLum = std::max(0.0f, p.baseColor.luminance());
    const float metalAlb = p.metallic * std::max(0.05f, baseLum);
    const float opaqueSpecAlb = opaqueDielectric * specDielAlb;

    float wSpec = coatO * (metalAlb + opaqueSpecAlb);
    if ((p.metallic > 0.0f || (opaqueDielectric > 0.0f && wd > 0.0f)) && wSpec < 1e-3f) {
        wSpec = 1e-3f;
    }

    // Cam (speküler geçirgenlik) bütçesi: yansıma + kırılma birlikte sampleGlassLobe ile örneklenir.
    float wSt = st > 0.0f ? coatO * st * std::max(0.05f, lerp(baseLum, 1.0f, 0.25f)) : 0.0f;

    const float dlTrans = std::max(0.0f, 1.0f - specDielAlb);
    const Color3f sc = resolvedSheenColor(p);
    const float sheenMax = std::max({sc.r, sc.g, sc.b});
    const float sheenAlb = sheenMax > 0.0f ? sheenMax * std::min(1.0f, charlieSheenAlbedo(mu, p.sheenRoughness)) : 0.0f;
    const float diffEnergy = coatO * opaqueDielectric * dlTrans * std::max(0.02f, baseLum);

    float wTrans = dTrans > 0.0f && opaqueDielectric > 0.0f ? std::max(1e-3f, diffEnergy * dTrans) : 0.0f;
    float wSss = (p.subsurface > 0.0f && opaqueDielectric > 0.0f && dTrans < 1.0f)
                     ? std::max(1e-3f, diffEnergy * (1.0f - dTrans) * p.subsurface)
                     : 0.0f;
    const bool hasDiff = opaqueDielectric > 0.0f && dTrans < 1.0f && p.subsurface < 1.0f;
    float wDiff = (hasDiff ? diffEnergy * (1.0f - dTrans) * (1.0f - p.subsurface) : 0.0f) + coatO * sheenAlb;
    if ((hasDiff || sheenMax > 0.0f) && wDiff < 1e-3f) wDiff = 1e-3f;

    const float total = wCoat + wSpec + wSt + wDiff + wSss + wTrans;
    if (!(total > 0.0f)) {
        pCoat = pSpec = pTrans = 0.0f;
        pDiffRefl = 1.0f;
        if (pSssOut) *pSssOut = 0.0f;
        if (pSpecTransOut) *pSpecTransOut = 0.0f;
        return;
    }
    const float invTotal = 1.0f / total;
    pCoat = wCoat * invTotal;
    pSpec = wSpec * invTotal;
    pDiffRefl = wDiff * invTotal;
    pTrans = wTrans * invTotal;
    if (pSssOut) *pSssOut = wSss * invTotal;
    if (pSpecTransOut) *pSpecTransOut = wSt * invTotal;
}

float pdfLobes(const Vec3f& wo, const Vec3f& wi, const DisneyMaterial::ShadingParams& p) {
    Frame frame = shadingFrame(p.normal, p.tangent, p.tangentSign);
    Vec3f woLocal = frame.toLocal(wo);
    Vec3f wiLocal = frame.toLocal(wi);

    if (woLocal.z <= 0.0f) return 0.0f;

    float pCoat, pSpec, pDiffRefl, pTrans, pSss, pSpecTrans;
    lobeWeights(p, woLocal.z, pCoat, pSpec, pDiffRefl, pTrans, &pSss, &pSpecTrans);

    if (wiLocal.z <= 0.0f) {
        float pdf = 0.0f;
        if (pTrans > 0.0f) pdf += pTrans * cosineHemispherePdf(-wiLocal.z);
        if (pSpecTrans > 0.0f) pdf += pSpecTrans * pdfGlassTransmission(woLocal, wiLocal, p);
        return pdf;
    }

    Vec3f hLocal = (woLocal + wiLocal).normalized();
    float cosThetaD = woLocal.dot(hLocal);
    if (cosThetaD <= 0.0f) return 0.0f;

    float pdfDiffuse = cosineHemispherePdf(wiLocal.z);
    float pdfSpecular;
    if (p.inFlake) {
        pdfSpecular = pdfFlake(wo, wi, p);
    } else {
        float ax, ay;
        anisoAlpha(p.roughness, p.anisotropy, ax, ay);
        pdfSpecular = ggxVisiblePdf(woLocal, hLocal, ax, ay) / (4.0f * cosThetaD);
    }

    float pdfCoat = 0.0f;
    if (pCoat > 0.0f) {
        float alphaC = p.clearCoatRoughness * p.clearCoatRoughness;
        pdfCoat = ggxVisiblePdf(woLocal, hLocal, alphaC, alphaC) / (4.0f * cosThetaD);
    }

    // Camın yansıma kolu: (G/G1)·F(wo·h)·pdf_VNDF + (1 − E)·pdf_MS (sampleGlassLobe).
    float pdfGlass = 0.0f;
    if (pSpecTrans > 0.0f) {
        const float alpha = ggxClampAlpha(p.roughness * p.roughness);
        const float wMs = ggxDielectricMsWeight(woLocal.z, alpha, p.ior, p.frontFace);
        const float accept = wMs > 0.0f ? (ggxG(woLocal, wiLocal, alpha, alpha) / ggxG1(woLocal, alpha, alpha)) : 1.0f;
        const float pdfSs =
            accept * glassFresnel(p, cosThetaD) * ggxVisiblePdf(woLocal, hLocal, alpha, alpha) / (4.0f * cosThetaD);
        const float pdfMs = wMs > 0.0f ? wMs * ggxDielectricMsPdf(wiLocal.z, alpha, p.ior, p.frontFace, true) : 0.0f;
        pdfGlass = pdfSs + pdfMs;
    }

    return pDiffRefl * pdfDiffuse + pSpec * pdfSpecular + pCoat * pdfCoat + pSpecTrans * pdfGlass;
}

/// Taban speküler lobundan (ya da pul lobundan) VNDF ile yön; sonuç makro yerel çerçevede.
bool sampleSpecularLobe(const DisneyMaterial::ShadingParams& p, const Frame& frame, const Vec3f& wo,
                        const Vec3f& woLocal, float u1, float u2, Vec3f& wiLocal) {
    if (p.inFlake) {
        const Frame ff(p.flakeNormal);
        const Vec3f o = ff.toLocal(wo);
        if (o.z <= 0.0f) return false;
        const Vec3f i = reflectVec(o, ggxSampleVisibleNormal(o, FLAKE_ALPHA, FLAKE_ALPHA, u1, u2));
        if (i.z <= 0.0f) return false;
        wiLocal = frame.toLocal(ff.toWorld(i));
    } else {
        float ax, ay;
        anisoAlpha(p.roughness, p.anisotropy, ax, ay);
        wiLocal = reflectVec(woLocal, ggxSampleVisibleNormal(woLocal, ax, ay, u1, u2));
    }
    return wiLocal.z > 0.0f;
}

/// Cam bütçesinden yön: kesin (G/G1) kabul-red + Kulla–Conty çoklu saçılma devamlılığı.
/// Tek saçılma önerisi maskelenirse (1 − G/G1 olasılıkla) çoklu saçılma lobuna geçilir; kayıpsız
/// camda her sekme ağırlığı tam 1.000 olduğundan çoklu iç yansımalarda ağırlık büyümez.
bool sampleGlassLobe(const DisneyMaterial::ShadingParams& p, const Vec3f& woLocal, float ug, float u1, float u2,
                     Vec3f& wiLocal) {
    const float alpha = ggxClampAlpha(p.roughness * p.roughness);
    const float wMs = ggxDielectricMsWeight(woLocal.z, alpha, p.ior, p.frontFace);
    const Vec3f wm = ggxSampleVisibleNormal(woLocal, alpha, alpha, u1, u2);
    const float woDotH = woLocal.dot(wm);
    if (woDotH <= 0.0f) return false;
    const float R = glassFresnel(p, woDotH);
    bool valid = false;
    float uAccept = 0.0f;
    if (ug < R) {
        uAccept = std::min(ug / R, 0.99999994f);
        wiLocal = reflectVec(woLocal, wm);
        valid = (wiLocal.z > 0.0f);
    } else {
        uAccept = std::min((ug - R) / std::max(1.0f - R, 1e-7f), 0.99999994f);
        const float eta = p.frontFace ? (1.0f / p.ior) : p.ior;
        if (refractVec(woLocal, wm, eta, wiLocal)) {
            valid = (wiLocal.z < 0.0f);
        }
    }
    if (wMs > 0.0f) {
        const Vec3f wiForG(wiLocal.x, wiLocal.y, std::abs(wiLocal.z));
        const float a = valid ? std::clamp(ggxG(woLocal, wiForG, alpha, alpha) / ggxG1(woLocal, alpha, alpha), 0.0f, 1.0f)
                              : 0.0f;
        if (uAccept >= a) {
            const float uRem = (uAccept - a) / std::max(1.0f - a, 1e-7f);
            bool isReflect = false;
            wiLocal = ggxDielectricMsSampleResidual(alpha, p.ior, p.frontFace, uRem, u1, u2, isReflect);
            return isReflect ? (wiLocal.z > 0.0f) : (wiLocal.z < 0.0f);
        }
    }
    return valid;
}

/// Tamsayı karması (lowbias32) ve [0,1) dönüşümü: pul hücreleri için.
uint32_t hashU32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

uint32_t hashCell(int x, int y, int z) {
    return hashU32(static_cast<uint32_t>(x) * 0x8da6b343u ^ hashU32(static_cast<uint32_t>(y) * 0xd8163841u ^
                   hashU32(static_cast<uint32_t>(z) * 0xcb1ab31fu)));
}

float unitFloat(uint32_t h) { return static_cast<float>(h >> 8) * 0x1p-24f; }

/// Metalik pullar: uzay pul boyutunda hücrelere bölünür, her hücrede rastgele bir
/// "çekirdek" (3B Voronoi). Nokta en yakın çekirdeğin pulunda sayılır; pulun var olup
/// olmadığı (yoğunluk) ve eğimi o çekirdeğin karmasından gelir. Eğim GGX eğim dağılımı
/// gibi: tan²θ = r²·u/(1−u); r = 0 → tüm pullar yüzeye paralel (yalnız kaplama gibi
/// parlar), r büyüdükçe her yönde ışıltı. ponytail: dünya uzayında; nesne hareket edince
/// pullar kayar (kutu eşlemeyle aynı sınırlama).
void resolveFlake(const Vec3f& point, float size, float density, float rough, DisneyMaterial::ShadingParams& p) {
    const Vec3f q = point / size;
    const int cx = static_cast<int>(std::floor(q.x));
    const int cy = static_cast<int>(std::floor(q.y));
    const int cz = static_cast<int>(std::floor(q.z));
    float best = 1e30f;
    uint32_t bestHash = 0;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const uint32_t h = hashCell(cx + dx, cy + dy, cz + dz);
                const Vec3f f(static_cast<float>(cx + dx) + unitFloat(h),
                              static_cast<float>(cy + dy) + unitFloat(hashU32(h ^ 0x68e31da4u)),
                              static_cast<float>(cz + dz) + unitFloat(hashU32(h ^ 0xb5297a4du)));
                const float d2 = (q - f).lengthSquared();
                if (d2 < best) {
                    best = d2;
                    bestHash = h;
                }
            }
    if (unitFloat(hashU32(bestHash ^ 0x1b56c4e9u)) >= density) return;
    const float u1 = std::min(unitFloat(hashU32(bestHash ^ 0x2c1b3c6du)), 0.999f);
    const float u2 = unitFloat(hashU32(bestHash ^ 0x297a2d39u));
    const float tan2 = rough * rough * u1 / (1.0f - u1);
    const float cosT = 1.0f / std::sqrt(1.0f + tan2);
    const float sinT = std::sqrt(std::max(0.0f, 1.0f - cosT * cosT));
    const float phi = TWO_PI * u2;
    const Frame f(p.normal);
    p.inFlake = true;
    p.flakeNormal = f.toWorld(Vec3f(sinT * std::cos(phi), sinT * std::sin(phi), cosT)).normalized();
}

} // namespace

namespace {

std::shared_ptr<Image> readMapFile(const std::string& path, TextureEncoding encoding) {
    // Uzantıya göre doğru okuyucu önce (diğerleri başarısızlıkta hata yazdırır); uzantı yanlışsa sırayla.
    std::string ext = path.size() >= 4 ? path.substr(path.size() - 4) : std::string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".exr") {
        if (auto exr = loadImageEXR(path)) return std::make_shared<Image>(std::move(*exr));
    } else if (ext == ".hdr") {
        if (auto hdr = loadImageHDR(path)) return std::make_shared<Image>(std::move(*hdr));
    }
    if (auto ldr = loadImageLDR(path, encoding)) {
        return std::make_shared<Image>(std::move(*ldr));
    }
    if (auto hdr = loadImageHDR(path)) {
        return std::make_shared<Image>(std::move(*hdr));
    }
    if (auto exr = loadImageEXR(path)) {
        return std::make_shared<Image>(std::move(*exr));
    }
    return nullptr;
}

/// UDIM seti: karolar koşut okunur (her biri kendi önbelleğinden), set görüntüsü karolar aynı kaldıkça paylaşılır.
std::shared_ptr<Image> loadUdim(const std::string& pattern, const std::function<std::shared_ptr<Image>(const std::string&)>& loadTile) {
    const std::vector<UdimFile> files = udimFiles(pattern);
    if (files.empty()) return nullptr;
    std::vector<std::pair<int, std::shared_ptr<const Image>>> tiles(files.size());
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; (i = next.fetch_add(1)) < files.size();) tiles[i] = {files[i].number, loadTile(files[i].path)};
    };
    // Karo başına çözme belleği (4K: 64 MB) yüzünden iş parçacığı sayısı sınırlı.
    const size_t count = std::min<size_t>({files.size(), 6, std::max(1u, std::thread::hardware_concurrency() / 2)});
    std::vector<std::thread> pool;
    for (size_t i = 1; i < count; ++i) pool.emplace_back(work);
    work();
    for (std::thread& t : pool) t.join();

    static std::mutex mutex;
    static std::map<std::vector<std::pair<int, const Image*>>, std::weak_ptr<Image>> sets;
    std::vector<std::pair<int, const Image*>> key;
    for (const auto& [number, img] : tiles) key.emplace_back(number, img.get());
    std::lock_guard<std::mutex> lock(mutex);
    // Karolar yaşadığı sürece adresleri değişmez; set de karoları tuttuğundan canlı girişin anahtarı geçerlidir.
    std::weak_ptr<Image>& slot = sets[key];
    if (auto have = slot.lock()) return have;
    Image image = Image::fromUdim(tiles);
    if (image.width() <= 0) return nullptr;
    auto made = std::make_shared<Image>(std::move(image));
    slot = made;
    for (auto it = sets.begin(); it != sets.end();) it = it->second.expired() ? sets.erase(it) : std::next(it);
    return made;
}

} // namespace

// Aynı dosyayı kullanan malzemeler görüntüyü paylaşır (yükleme bir kez, bellek bir kez). Görüntü
// yüklendikten sonra değişmez; önbellek zayıf işaretçi tutar, son malzeme gidince bellek boşalır.
// Anahtarda değişiklik zamanı ve boyut var: dosya değişince yeniden okunur.
std::shared_ptr<Image> DisneyMaterial::loadMap(const std::string& path, TextureEncoding encoding, const MapRecipe& recipe) {
    if (path.empty()) return nullptr;
    if (isUdimPattern(path)) return loadUdim(path, [&](const std::string& tile) { return loadMap(tile, encoding, recipe); });
    // Türetilmiş görüntü (kanal, ters, kabartma) kaynağından kurulur ve onun gibi önbelleklenir.
    auto read = [&]() -> std::shared_ptr<Image> {
        if (recipe.plain()) return readMapFile(path, encoding);
        std::shared_ptr<Image> src;
        if (recipe.channel == MapChannel::A) {
            std::vector<uint8_t> px;
            int w = 0, h = 0;
            if (!loadRGBA8(path, px, w, h)) return nullptr;
            std::vector<uint8_t> gray(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
            for (size_t i = 0; i < gray.size() / 3; ++i) gray[i * 3] = gray[i * 3 + 1] = gray[i * 3 + 2] = px[i * 4 + 3];
            src = std::make_shared<Image>(Image::createCompact8(w, h, gray.data(), Image::StorageFormat::U8Linear));
        } else {
            src = loadMap(path, encoding);
        }
        if (!src) return nullptr;
        Image out = extractChannel(*src, recipe.channel == MapChannel::A ? MapChannel::R : recipe.channel, recipe.invert);
        if (recipe.toNormal) out = heightToNormal(out);
        out.buildMipmaps();
        return std::make_shared<Image>(std::move(out));
    };
    static std::mutex mutex;
    static std::unordered_map<std::string, std::weak_ptr<Image>> cache;
    std::error_code ec;
    const std::filesystem::path file = pathFromUtf8(path);
    const auto mtime = std::filesystem::last_write_time(file, ec).time_since_epoch().count();
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return read(); // dosya değil (ya da okunamıyor): önbelleksiz
    const std::string key = path + "|" + std::to_string(static_cast<int>(encoding)) + "|" +
                            std::to_string(static_cast<long long>(mtime)) + "|" + std::to_string(size) + "|" +
                            mapChannelKey(recipe.channel) + (recipe.invert ? "-" : "+") + (recipe.toNormal ? "n" : "");
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (auto it = cache.find(key); it != cache.end()) {
            if (auto img = it->second.lock()) return img;
            cache.erase(it);
        }
    }
    std::shared_ptr<Image> img = read();
    if (!img) return nullptr;
    std::lock_guard<std::mutex> lock(mutex);
    std::weak_ptr<Image>& slot = cache[key];
    if (auto other = slot.lock()) return other; // başka iş parçacığı aynı anda yükledi
    slot = img;
    if (cache.size() > 4096) // süresi dolmuş girişleri ara sıra temizle
        for (auto it = cache.begin(); it != cache.end();) it = it->second.expired() ? cache.erase(it) : std::next(it);
    return img;
}

std::shared_ptr<Image> DisneyMaterial::loadScalar(const std::string& path, MapChannel channel, bool invert, MapChannel natural) {
    if (!invert && (channel == MapChannel::Auto || channel == natural)) return loadMap(path, TextureEncoding::Linear);
    return loadMap(path, TextureEncoding::Linear, MapRecipe{channel == MapChannel::Auto ? natural : channel, invert, false});
}

void DisneyMaterial::setPbrMaps(const PbrMaps& maps) {
    const PbrMaps old = std::exchange(m_pbr, maps);
    if (old.roughnessChannel != maps.roughnessChannel && !m_roughnessMap.empty()) setRoughnessMap(m_roughnessMap);
    if (old.metalnessChannel != maps.metalnessChannel && !m_metalnessMap.empty()) setMetalnessMap(m_metalnessMap);
    if (old.opacityChannel != maps.opacityChannel && !m_opacityMap.empty()) setOpacityMap(m_opacityMap);
    if (old.specularColorMap != maps.specularColorMap) m_pbrImg.specularColor = loadMap(maps.specularColorMap, TextureEncoding::SRGB);
    if (old.sheenColorMap != maps.sheenColorMap) m_pbrImg.sheenColor = loadMap(maps.sheenColorMap, TextureEncoding::SRGB);
    if (old.bump != maps.bump)
        m_pbrImg.bumpNormal = loadMap(maps.bump.path, TextureEncoding::Linear,
                                      MapRecipe{maps.bump.channel == MapChannel::Auto ? MapChannel::R : maps.bump.channel, maps.bump.invert, true});
    auto scalar = [&](ScalarMap PbrMaps::*slot, std::shared_ptr<const Image>& img) {
        const ScalarMap& m = maps.*slot;
        if (old.*slot != m) img = loadScalar(m.path, m.channel, m.invert, MapChannel::R);
    };
    scalar(&PbrMaps::ao, m_pbrImg.ao);
    scalar(&PbrMaps::coat, m_pbrImg.coat);
    scalar(&PbrMaps::coatRoughness, m_pbrImg.coatRoughness);
    scalar(&PbrMaps::transmission, m_pbrImg.transmission);
    scalar(&PbrMaps::specular, m_pbrImg.specular);
    scalar(&PbrMaps::subsurface, m_pbrImg.subsurface);
    scalar(&PbrMaps::anisotropy, m_pbrImg.anisotropy);
    scalar(&PbrMaps::dirtMask, m_pbrImg.dirtMask);
}

void DisneyMaterial::setAlbedoMap(const std::string& p) {
    m_albedoMap = p;
    m_albedoTex = loadMap(p, TextureEncoding::SRGB);
}

void DisneyMaterial::setNormalMap(const std::string& p) {
    m_normalMap = p;
    m_normalTex = loadMap(p, TextureEncoding::Linear);
}

void DisneyMaterial::setRoughnessMap(const std::string& p) {
    m_roughnessMap = p;
    m_roughnessTex = loadScalar(p, m_pbr.roughnessChannel, false, MapChannel::G);
}

void DisneyMaterial::setMetalnessMap(const std::string& p) {
    m_metalnessMap = p;
    m_metalnessTex = loadScalar(p, m_pbr.metalnessChannel, false, MapChannel::B);
}

void DisneyMaterial::setDisplacementMap(const std::string& p) {
    m_displacementMap = p;
    m_displacementTex = loadMap(p, TextureEncoding::Linear);
}

void DisneyMaterial::setOpacityMap(const std::string& p) {
    m_opacityMap = p;
    m_opacityTex.reset();
    if (p.empty()) return;
    if (m_pbr.opacityChannel != MapChannel::Auto) {
        m_opacityTex = loadScalar(p, m_pbr.opacityChannel, false, MapChannel::R);
        return;
    }
    auto load = [](const std::string& file) -> std::shared_ptr<Image> {
        auto mask = loadOpacityImage(file);
        return mask ? std::make_shared<Image>(std::move(*mask)) : nullptr;
    };
    m_opacityTex = isUdimPattern(p) ? loadUdim(p, load) : load(p);
}

namespace {

Color3f computeTextureAverage(const Image* img) {
    if (!img || img->width() <= 0 || img->height() <= 0) return Color3f(1.0f);
    double sr = 0.0, sg = 0.0, sb = 0.0;
    const int w = img->width(), h = img->height();
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const Color3f c = img->getPixel(x, y);
            if (std::isfinite(c.r) && c.r > 0.0f) sr += c.r;
            if (std::isfinite(c.g) && c.g > 0.0f) sg += c.g;
            if (std::isfinite(c.b) && c.b > 0.0f) sb += c.b;
        }
    }
    const double inv = 1.0 / (static_cast<double>(w) * static_cast<double>(h));
    return Color3f(static_cast<float>(sr * inv), static_cast<float>(sg * inv), static_cast<float>(sb * inv));
}

} // namespace

void DisneyMaterial::setEmissionMap(const std::string& p) {
    m_emissionMap = p;
    m_emissionTex = loadMap(p, TextureEncoding::SRGB);
    m_emissionTexAvg = computeTextureAverage(m_emissionTex.get());
}

void DisneyMaterial::setEmissionImage(std::shared_ptr<Image> image) {
    m_emissionTex = std::move(image);
    m_emissionTexAvg = computeTextureAverage(m_emissionTex.get());
}

float DisneyMaterial::opacity(const SurfaceInteraction& si) const {
    if (!m_opacityTex) return m_opacity;
    const Vec2f uv = textureCoord(si);
    return m_opacity * std::clamp(m_opacityTex->sampleBilinear(uv.x, uv.y).r, 0.0f, 1.0f);
}

Color3f DisneyMaterial::shadowTransmittance(const SurfaceInteraction& si, const Vec3f&) const {
    return Color3f(1.0f - opacity(si));
}

// Doku koordinatı. Kutu eşleme (triplanar'ın en basit hali): geometrik normalin
// mutlak değerce en büyük bileşeni hangi eksense, nokta o eksene dik düzleme
// izdüşürülür (ör. yukarı bakan yüzeyde (x, z)). Dünya uzayında: nesne taşınınca doku kayar.
// Nesneye yapışan kutu için geometri/uv_projection.h köşelere gerçek UV yazar.
Vec2f DisneyMaterial::textureCoord(const SurfaceInteraction& si) const {
    if (m_mapping == TextureMapping::UV) return m_texMatrix.apply(si.uv);
    return m_texMatrix.apply(boxMapCoord(si.point, si.ng.lengthSquared() > 0.0f ? si.ng : si.normal));
}

namespace {

Color3f sampleTex(const Image& img, const Vec2f& uv, const SurfaceInteraction& si, float texScale) {
    if (si.rayFootprint > 0.0f && img.hasMipmaps()) {
        const float density = si.uvDensity > 0.0f ? si.uvDensity : 1.0f;
        const float footprintTexels = si.rayFootprint * density * texScale * img.texelExtent();
        const float lod = footprintTexels > 1.0f ? std::log2(footprintTexels) : 0.0f;
        return img.sampleMip(uv.x, uv.y, lod);
    }
    return img.sampleBilinear(uv.x, uv.y);
}

} // namespace

Color3f DisneyMaterial::emitted(const SurfaceInteraction& si) const {
    if (m_emission.isBlack()) return Color3f::black();
    if (!m_emissionTex) return m_emission;
    const Vec2f uv = textureCoord(si);
    return m_emission * sampleTex(*m_emissionTex, uv, si, m_texMatrix.meanScale());
}

float DisneyMaterial::surfaceDirtMask(const SurfaceInteraction& si) const {
    return m_pbrImg.dirtMask ? sampleTex(*m_pbrImg.dirtMask, textureCoord(si), si, m_texMatrix.meanScale()).r : 1.0f;
}

DisneyMaterial::ShadingParams DisneyMaterial::resolve(const SurfaceInteraction& si, const Vec3f* wo) const {
    ShadingParams p;
    p.baseColor = m_baseColor;
    p.metallic = m_metallic;
    p.roughness = m_roughness;
    p.specular = m_specular;
    p.clearCoat = m_clearCoat;
    p.clearCoatRoughness = m_clearCoatRoughness;
    p.ior = m_ior;
    p.specularTransmission = m_specularTransmission;
    p.coatIor = m_coatIor;
    p.coatTint = m_coatTint;
    p.sheenColor = m_sheenColor;
    p.hasCustomSheenColor = m_hasSheenColor;
    p.anisotropy = m_anisotropy;
    p.sheen = m_sheen;
    p.sheenRoughness = m_sheenRoughness;
    p.diffuseRoughness = m_diffuseRoughness;
    p.diffuseTransmission = m_diffuseTransmission;
    p.subsurface = m_subsurface;
    p.normal = si.normal;
    p.tangent = si.tangent;
    p.tangentSign = si.tangentSign < 0.0f ? -1.0f : 1.0f;
    p.frontFace = si.frontFace;
    const bool bent = m_normalTex || m_pbrImg.bumpNormal;
    if (m_albedoTex || m_roughnessTex || m_metalnessTex || bent || m_pbr.specGloss || m_pbrImg.any()) {
        const Vec2f uv = textureCoord(si);
        const float texScale = m_texMatrix.meanScale();
        auto tex = [&](const std::shared_ptr<const Image>& img) { return sampleTex(*img, uv, si, texScale); };
        if (m_albedoTex) p.baseColor = tex(m_albedoTex) * m_pbr.tint;
        if (m_roughnessTex)
            p.roughness = std::max(0.001f, m_pbr.roughnessMin + (m_pbr.roughnessMax - m_pbr.roughnessMin) * tex(m_roughnessTex).g);
        if (m_metalnessTex)
            p.metallic = std::clamp(m_pbr.metalnessMin + (m_pbr.metalnessMax - m_pbr.metalnessMin) * tex(m_metalnessTex).b, 0.0f, 1.0f);
        if (m_pbr.specGloss) {
            const Color3f spec = m_pbrImg.specularColor ? tex(m_pbrImg.specularColor) * m_pbr.specularFactor : m_pbr.specularFactor;
            specGlossToMetalRough(p.baseColor, spec, p.baseColor, p.metallic);
            p.specular = 0.5f; // yalıtkan payın F0'ı dönüşümde 0.04 sayıldı
        }
        // Tek değerli ek haritalar kaydırıcıyla çarpılır (glTF kuralı).
        if (m_pbrImg.ao && m_pbr.aoStrength > 0.0f) p.baseColor = p.baseColor * (1.0f - m_pbr.aoStrength * (1.0f - tex(m_pbrImg.ao).r));
        if (m_pbrImg.coat) p.clearCoat *= tex(m_pbrImg.coat).r;
        if (m_pbrImg.coatRoughness) p.clearCoatRoughness = std::max(0.001f, p.clearCoatRoughness * tex(m_pbrImg.coatRoughness).r);
        if (m_pbrImg.transmission) p.specularTransmission *= tex(m_pbrImg.transmission).r;
        if (m_pbrImg.specular) p.specular *= tex(m_pbrImg.specular).r;
        if (m_pbrImg.subsurface) p.subsurface *= tex(m_pbrImg.subsurface).r;
        if (m_pbrImg.anisotropy) p.anisotropy *= tex(m_pbrImg.anisotropy).r;
        if (m_pbrImg.sheenColor) {
            p.sheenColor = (p.hasCustomSheenColor ? p.sheenColor : Color3f(1.0f)) * tex(m_pbrImg.sheenColor);
            p.hasCustomSheenColor = true;
        }
        if (bent) {
            Vec3f nTs(0.0f, 0.0f, 1.0f);
            if (m_normalTex) {
                const Color3f c = tex(m_normalTex);
                const float s = m_pbr.normalStrength;
                nTs = Vec3f((c.r * 2.0f - 1.0f) * s, (c.g * 2.0f - 1.0f) * (m_pbr.normalDirectX ? -s : s), c.b * 2.0f - 1.0f);
            }
            if (m_pbrImg.bumpNormal) {
                // Kabartma eğimi normal haritasının eğimine eklenir.
                const Color3f c = tex(m_pbrImg.bumpNormal);
                const float k = m_pbr.bumpStrength * nTs.z / std::max(c.b * 2.0f - 1.0f, 0.05f);
                nTs.x += (c.r * 2.0f - 1.0f) * k;
                nTs.y += (c.g * 2.0f - 1.0f) * k;
            }
            m_texMatrix.rotateNormal(nTs.x, nTs.y);
            // Kutu eşlemede teğet UV'den değil izdüşüm ekseninden gelir.
            const bool box = m_mapping == TextureMapping::Box;
            const Vec3f along = box ? boxMapTangent(si.ng.lengthSquared() > 0.0f ? si.ng : si.normal) : si.tangent;
            const float sign = box ? (si.frontFace ? 1.0f : -1.0f) : p.tangentSign;
            Vec3f T = along - si.normal * along.dot(si.normal);
            Vec3f B;
            if (T.lengthSquared() < 1e-8f) {
                Frame f(si.normal);
                T = f.s;
                B = f.t * sign;
            } else {
                T = T.normalized();
                B = si.normal.cross(T);
                if (B.lengthSquared() < 1e-8f) {
                    Frame f(si.normal);
                    T = f.s;
                    B = f.t * sign;
                } else {
                    B = B.normalized() * sign;
                }
            }
            const Vec3f mapped = T * nTs.x + B * nTs.y + si.normal * nTs.z;
            p.normal = mapped.lengthSquared() > 1e-12f ? mapped.normalized() : si.normal;
            if (p.normal.dot(si.normal) < 0.0f) p.normal = -p.normal;
            if (wo) {
                Vec3f ngRef = si.ng.lengthSquared() > 1e-12f ? si.ng.normalized() : si.normal;
                if (ngRef.dot(si.normal) < 0.0f) ngRef = -ngRef;
                if (ngRef.dot(*wo) <= 1e-4f) ngRef = si.normal;
                p.normal = ensureValidReflection(ngRef, *wo, p.normal);
            }
        }
    }
    p.edgeTint = m_edgeTint;
    p.thinFilmThickness = m_thinFilmThickness;
    p.thinFilmIor = m_thinFilmIor;
    p.flakeColor = m_flakeColor;
    if (m_flakeDensity > 0.0f) resolveFlake(si.point, m_flakeSize, m_flakeDensity, m_flakeRoughness, p);
    if (si.surfaceLayer != 0 && m_pbr.dirt.any()) {
        // Üstteki katman opaktır: kir mat bir yalıtkan, aşınma boyanın altındaki yüzeydir.
        const SurfaceDirt& d = m_pbr.dirt;
        const bool dirt = si.surfaceLayer == 1;
        p.baseColor = dirt ? d.color : d.wearColor;
        p.roughness = std::max(0.001f, dirt ? d.roughness : d.wearRoughness);
        p.metallic = dirt ? 0.0f : d.wearMetallic;
        p.specular = 0.5f;
        p.specularTransmission = p.clearCoat = p.sheen = p.anisotropy = p.thinFilmThickness = p.subsurface = p.diffuseTransmission = 0.0f;
        p.edgeTint = Color3f(1.0f);
        p.inFlake = false;
    }
    return p;
}

bool DisneyMaterial::mayCastCaustics() const {
    const SurfaceDirt& d = m_pbr.dirt;
    if (d.wearAmount > 0.0f && d.wearMetallic >= 0.5f && d.wearRoughness <= kCausticRoughness) return true;
    const bool metal = m_metallic >= 0.5f || m_metalnessTex || m_pbrImg.specularColor;
    const float rough = m_roughnessTex ? std::min(m_pbr.roughnessMin, m_pbr.roughnessMax) : m_flakeDensity > 0.0f ? 0.0f : m_roughness;
    return m_subsurface <= 0.0f && (metal || m_specularTransmission >= 0.5f) && rough <= kCausticRoughness;
}

Vec3f DisneyMaterial::shadingNormal(const Vec3f& wo, const SurfaceInteraction& si) const {
    if (!m_normalTex && !m_pbrImg.bumpNormal) return si.normal;
    return resolve(si, &wo).normal;
}

bool DisneyMaterial::sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& sample,
                            Vec3f& wi, Color3f& brdf, float& pdf) const {
    ShadingParams p = resolve(si, &wo);
    Frame frame = shadingFrame(p.normal, p.tangent, p.tangentSign);
    Vec3f woLocal = frame.toLocal(wo);

    if (woLocal.z <= 0.0f) {
        return false;
    }

    float pCoat, pSpec, pDiffRefl, pTrans, pSss, pSpecTrans;
    lobeWeights(p, woLocal.z, pCoat, pSpec, pDiffRefl, pTrans, &pSss, &pSpecTrans);

    Vec3f wiLocal;
    float xi = sample.x;

    if (pCoat > 0.0f && xi < pCoat) {
        float scaledX = std::min(xi / pCoat, 0.99999994f);
        float alphaC = p.clearCoatRoughness * p.clearCoatRoughness;
        Vec3f hLocal = ggxSampleVisibleNormal(woLocal, alphaC, alphaC, scaledX, sample.y);
        wiLocal = reflectVec(woLocal, hLocal);
        if (wiLocal.z <= 0.0f) return false;
    } else if (xi < pCoat + pSpec) {
        float scaledX = std::min((xi - pCoat) / std::max(pSpec, 1e-6f), 0.99999994f);
        if (!sampleSpecularLobe(p, frame, wo, woLocal, scaledX, sample.y, wiLocal)) return false;
    } else if (xi < pCoat + pSpec + pSpecTrans) {
        float scaledX = std::min((xi - pCoat - pSpec) / std::max(pSpecTrans, 1e-6f), 0.99999994f);
        // İki sayılı eski arayüz: yansıma/kırılma kararı için üçüncü sayı u1'in alt bitlerinden alınır.
        const float ug = scaledX * 4096.0f - std::floor(scaledX * 4096.0f);
        if (!sampleGlassLobe(p, woLocal, ug, scaledX, sample.y, wiLocal)) return false;
    } else if (xi < pCoat + pSpec + pSpecTrans + pDiffRefl) {
        float scaledX = std::min((xi - pCoat - pSpec - pSpecTrans) / std::max(pDiffRefl, 1e-6f), 0.99999994f);
        wiLocal = cosineSampleHemisphere(Vec2f(scaledX, sample.y));
    } else if (xi < pCoat + pSpec + pSpecTrans + pDiffRefl + pSss) {
        return false;
    } else {
        float scaledX = std::min((xi - pCoat - pSpec - pSpecTrans - pDiffRefl - pSss) / std::max(pTrans, 1e-6f), 0.99999994f);
        wiLocal = cosineSampleHemisphere(Vec2f(scaledX, sample.y));
        wiLocal.z = -wiLocal.z;
    }

    wi = frame.toWorld(wiLocal).normalized();
    brdf = evalLobes(wo, wi, p);
    pdf = pdfLobes(wo, wi, p);
    return pdf > 0.0f;
}

Color3f DisneyMaterial::eval(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    return evalLobes(wo, wi, resolve(si, &wo));
}

LobeSplit DisneyMaterial::evalSplit(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    LobeSplit split;
    evalLobes(wo, wi, resolve(si, &wo), &split);
    return split;
}

float DisneyMaterial::pdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
    return pdfLobes(wo, wi, resolve(si, &wo));
}

} // namespace photon

namespace photon {

// NEE için: parametreler (dokular dahil) bir kez çözülür, eval ve pdf ikisi de kullanır.
Color3f DisneyMaterial::evalPdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si,
                                float& pdfOut) const {
    const ShadingParams p = resolve(si, &wo);
    pdfOut = pdfLobes(wo, wi, p);
    return evalLobes(wo, wi, p);
}

} // namespace photon

namespace photon {

bool DisneyMaterial::sampleFull(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u,
                                BSDFSample& out) const {
    out.delta = false;
    out.subsurface = false;
    out.passThrough = false;
    out.eta = 1.0f;
    out.flags = BsdfNone;
    const ShadingParams p = resolve(si, &wo);
    out.shadingNormal = p.normal;
    const Frame frame = shadingFrame(p.normal, p.tangent, p.tangentSign);
    const Vec3f woLocal = frame.toLocal(wo);
    if (woLocal.z <= 0.0f) return false;

    float pCoat, pSpec, pDiffRefl, pTrans, pSss, pSpecTrans;
    lobeWeights(p, woLocal.z, pCoat, pSpec, pDiffRefl, pTrans, &pSss, &pSpecTrans);

    Vec3f wiLocal;
    if (uc < pCoat) {
        const float alphaC = p.clearCoatRoughness * p.clearCoatRoughness;
        wiLocal = reflectVec(woLocal, ggxSampleVisibleNormal(woLocal, alphaC, alphaC, u.x, u.y));
        if (wiLocal.z <= 0.0f) return false;
        out.flags = BsdfGlossy;
    } else if (uc < pCoat + pSpec) {
        if (!sampleSpecularLobe(p, frame, wo, woLocal, u.x, u.y, wiLocal)) return false;
        out.flags = BsdfGlossy;
    } else if (uc < pCoat + pSpec + pSpecTrans) {
        const float ug = std::min((uc - pCoat - pSpec) / pSpecTrans, 0.99999994f); // lob içinde yeniden düzgün
        if (!sampleGlassLobe(p, woLocal, ug, u.x, u.y, wiLocal)) return false;
        if (wiLocal.z < 0.0f) {
            out.flags = static_cast<uint8_t>(BsdfTransmission | BsdfGlossy);
            out.eta = p.frontFace ? p.ior : (1.0f / p.ior);
        } else {
            out.flags = BsdfGlossy;
        }
    } else if (uc < pCoat + pSpec + pSpecTrans + pDiffRefl) {
        wiLocal = cosineSampleHemisphere(u);
        out.flags = BsdfDiffuse;
    } else if (uc < pCoat + pSpec + pSpecTrans + pDiffRefl + pSss) {
        wiLocal = cosineSampleHemisphere(u);
        wiLocal.z = -wiLocal.z;
        const float opaqueDielectric = (1.0f - p.metallic) * (1.0f - std::clamp(p.specularTransmission, 0.0f, 1.0f));
        const float trans = std::clamp(p.diffuseTransmission, 0.0f, 1.0f);
        const float coatO = coatTransmit(p, woLocal.z);
        const Color3f sc = resolvedSheenColor(p);
        const float sheenO = sheenScale(p, std::max({sc.r, sc.g, sc.b}), woLocal.z, 1.0f);
        const float layerO = DielectricLayer(p).transmit(woLocal.z);
        const float w = p.subsurface * opaqueDielectric * (1.0f - trans) * coatO * sheenO * layerO /
                        std::max(pSss, 1e-6f);
        out.wi = frame.toWorld(wiLocal).normalized();
        out.subsurface = true;
        out.flags = BsdfSubsurface;
        out.weight = coatTintFactor(p) * w;
        out.pdf = pSss * cosineHemispherePdf(-wiLocal.z);
        out.f = out.weight * out.pdf / std::max(-wiLocal.z, 1e-6f);
        return out.pdf > 0.0f;
    } else {
        wiLocal = cosineSampleHemisphere(u);
        wiLocal.z = -wiLocal.z;
        out.flags = static_cast<uint8_t>(BsdfTransmission | BsdfDiffuse);
    }
    out.wi = frame.toWorld(wiLocal).normalized();
    out.f = evalLobes(wo, out.wi, p);
    out.pdf = pdfLobes(wo, out.wi, p);
    return out.pdf > 0.0f;
}

// Chiang, Kutz, Burley 2016 "Practical and Controllable Subsurface Scattering for
// Production Path Tracing" (Cycles'ın da kullandığı ters çevirme): istenen çoklu saçılma
// rengi A'yı verecek tek saçılma albedosu α ve sönüm σt. Yarıçap d = ortalama serbest yol.
//   α = 1 − exp(A·(−5.09406 + A·(2.61188 − 4.31805·A)))
//   s = 1.9 − A + 3.5·(A − 0.8)²,   σt = 1 / (d·s)
// Anizotropi (benzerlik teorisi): indirgenmiş saçılma σs' = σs·(1 − g) korunur ki g
// değişince cismin genel rengi/yumuşaklığı aynı kalsın: σs = σs'/(1 − g).
bool DisneyMaterial::subsurfaceCoeffs(const SurfaceInteraction& si, SubsurfaceCoeffs& out) const {
    if (m_subsurface <= 0.0f) return false;
    const ShadingParams p = resolve(si);
    const float g = m_subsurfaceAnisotropy;
    for (int c = 0; c < 3; ++c) {
        const float A = std::clamp(p.baseColor[c], 0.0f, 0.999f);
        const float d = std::max(m_subsurfaceRadius[c] * m_subsurfaceScale, 1e-7f);
        const float alpha = 1.0f - std::exp(A * (-5.09406f + A * (2.61188f - 4.31805f * A)));
        const float sVal = 1.9f - A + 3.5f * (A - 0.8f) * (A - 0.8f);
        float sigmaT = 1.0f / std::max(d * sVal, 1e-12f);
        float sigmaS = alpha * sigmaT;
        const float sigmaA = sigmaT - sigmaS;
        sigmaS /= (1.0f - g);
        sigmaT = sigmaS + sigmaA;
        out.sigmaT[c] = sigmaT;
        out.albedo[c] = sigmaT > 0.0f ? sigmaS / sigmaT : 0.0f;
    }
    out.g = g;
    return true;
}

} // namespace photon
