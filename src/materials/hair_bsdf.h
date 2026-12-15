// hair_bsdf.h — Chiang et al. 2016 / PBRT-v4 fiziksel saç ve kürk BSDF'i (HairMaterial).
//
// R (yansıma), TT (geçirme), TRT (iç yansıma + geçirme) ve TRRT+ (sonsuz geometrik seri)
// loblarını boyuna M_p (değiştirilmiş Bessel I_0) ve azimutal N_p (kırpılmış lojistik dağılım)
// ile enerji korunumlu biçimde modeller. Melanin, doğrudan renk (Chiang ters çevirmesi) veya
// ham soğurma katsayısı σ_a ile parametrelendirilebilir.
#pragma once

/// @file hair_bsdf.h
/// @brief Physically based hair and fur BSDF (Chiang et al. 2016 / PBRT-v4) in PhotonEngine.

#include "materials/material.h"

#include <algorithm>
#include <cmath>

namespace photon {

/// Chiang et al. 2016 saç ve kürk malzemesi (R, TT, TRT, TRRT+ lobları).
class HairMaterial : public Material {
public:
    /// Doğrudan soğurma katsayısı σ_a ile kurulum (σ_a = (0,0,0) → kayıpsız beyaz fırın testi).
    HairMaterial(const Color3f& sigmaA = Color3f(0.2f, 0.35f, 0.7f),
                 float betaM = 0.3f, float betaN = 0.3f, float alphaDeg = 2.0f, float ior = 1.55f);

    /// Melanin yoğunluklarından fiziksel saç rengi (Chiang 2016 denklem 11):
    /// eumelanin (kahverengi-siyah: 0.3 sarı, 1.3 kestane, 8.0 siyah),
    /// pheomelanin (kızıl-turuncu: 0..2).
    static Color3f sigmaAFromMelanin(float eumelanin, float pheomelanin);

    /// Sanatçı dostu yansıtma renginden σ_a ters çevirmesi (Chiang 2016 denklem 12).
    static Color3f sigmaAFromReflectance(const Color3f& color, float betaN);

    /// Doğrudan RGB renkten saç malzemesi oluşturur.
    static HairMaterial fromColor(const Color3f& color, float betaM = 0.3f, float betaN = 0.3f,
                                  float alphaDeg = 2.0f, float ior = 1.55f);

    /// Melanin yoğunluğundan saç malzemesi oluşturur.
    static HairMaterial fromMelanin(float eumelanin, float pheomelanin = 0.0f, float betaM = 0.3f,
                                    float betaN = 0.3f, float alphaDeg = 2.0f, float ior = 1.55f);

    bool sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& sample,
                Vec3f& wi, Color3f& brdf, float& pdf) const override;
    bool sampleWithLobe(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u,
                        Vec3f& wi, Color3f& brdf, float& pdf) const override;
    bool sampleFull(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u,
                    BSDFSample& out) const override;
    Color3f eval(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override;
    float pdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override;
    Color3f evalPdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si, float& pdfOut) const override;
    LobeSplit evalSplit(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override;

    const Color3f& sigmaA() const { return m_sigmaA; }
    float betaM() const { return m_betaM; }
    float betaN() const { return m_betaN; }
    float alphaDeg() const { return m_alphaDeg; }
    float ior() const { return m_ior; }

    void setSigmaA(const Color3f& s) { m_sigmaA = Color3f(std::max(0.0f, s.r), std::max(0.0f, s.g), std::max(0.0f, s.b)); }
    void setColor(const Color3f& c) { m_sigmaA = sigmaAFromReflectance(c, m_betaN); }
    void setMelanin(float eumelanin, float pheomelanin) { m_sigmaA = sigmaAFromMelanin(eumelanin, pheomelanin); }
    void setBetaM(float v) { m_betaM = std::clamp(v, 0.05f, 1.0f); rebuildParams(); }
    void setBetaN(float v) { m_betaN = std::clamp(v, 0.05f, 1.0f); rebuildParams(); }
    void setAlphaDeg(float deg) { m_alphaDeg = std::clamp(deg, -10.0f, 10.0f); rebuildParams(); }
    void setIor(float v) { m_ior = std::clamp(v, 1.01f, 2.5f); }

private:
    static constexpr int kPMax = 3; // R(0), TT(1), TRT(2), TRRT+(3)

    void rebuildParams();

    Color3f m_sigmaA{0.2f, 0.35f, 0.7f};
    float m_betaM = 0.3f;
    float m_betaN = 0.3f;
    float m_alphaDeg = 2.0f;
    float m_ior = 1.55f;

    float m_v[kPMax + 1]{};
    float m_s = 0.3f;
    float m_sin2kAlpha[3]{};
    float m_cos2kAlpha[3]{};
};

} // namespace photon
