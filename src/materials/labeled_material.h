// labeled_material.h — Etiketli malzemenin render hali: alttaki malzeme + dünya uzayına taşınmış
// etiket izdüşümleri. SceneGraph derlemesi, etiketi olan her parça için bir tane kurar.
//
// Nasıl çalışır: kesişim anında (Scene::intersect → Material::resolveAt) noktanın her etiketteki
// kapsaması hesaplanır ve nokta ya bir etiketin yüzeyine ya alttaki malzemeye atanır. Kısmi
// kapsamada (yumuşak alfa kenarı, yarı saydam etiket) seçim noktanın karmasıyla rastgeledir:
// beklenen değer "üstüne koyma" (over) karışımının kendisidir (PBRT-v4 MixMaterial ile aynı yol).
// Bu yüzden etiket her malzemenin üstüne konabilir (cam şişe, krom, kumaş) ve integratör tek bir
// BSDF görür; delta loblar, ortam takibi ve geçirgen gölgeler alttaki malzemede olduğu gibi kalır.
#pragma once

#include "core/math/transform.h"
#include "materials/disney.h"
#include "materials/label.h"
#include "materials/material.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace photon {

class LabeledMaterial : public Material {
public:
    /// @p base alttaki malzeme, @p labels nesne uzayında, @p objectToWorld parçanın dönüşümü.
    /// Görüntüsü yüklenmemiş etiketler atlanır.
    LabeledMaterial(std::shared_ptr<const Material> base, const std::vector<Label>& labels,
                    const Transform& objectToWorld);

    const Material* resolveAt(SurfaceInteraction& si) const override;

    struct Projection {
        Label::Projection mode = Label::Projection::Planar;
        Vec3f origin;       ///< dünya uzayında etiket merkezi
        Vec3f axisU;        ///< nokta farkıyla iç çarpımı yatay konumu verir (1 / genişlik ölçekli)
        Vec3f axisV;        ///< dikey (1 / yükseklik ölçekli)
        Vec3f normal;       ///< derinlik ve yön testi için (1 / derinlik ölçekli, yönü dış normal)
        Vec3f rightUnit;    ///< dünya birim sağ ekseni (silindirik/küresel sarım)
        Vec3f upUnit;       ///< dünya birim yukarı ekseni
        Vec3f normalUnit;   ///< dünya birim normal ekseni
        float worldWidth = 0.1f;
        float worldHeight = 0.1f;
        float worldRadius = 0.1f; ///< silindir/küre yarıçapı (dünya birimi)
        bool twoSided = false;
        bool flip = false;
        float opacity = 1.0f;
        float roughness = 0.35f;
        float metallic = 0.0f;
        float specular = 0.5f;
        float uvDensity = 1.0f; ///< görüntü birimi / dünya birimi (mipmap LOD)
        float halfTexelU = 0.0f, halfTexelV = 0.0f;
        std::shared_ptr<const Image> color;
        std::shared_ptr<const Image> alpha;
        std::shared_ptr<DisneyMaterial> surface;
    };

    /// Etiketin (yüklenenler arasında sırası @p i) bu noktadaki kapsaması [0, 1] ve görüntü
    /// koordinatı (u sağa, v aşağı; görüntünün sol üstü (0, 0)).
    float coverage(size_t i, const SurfaceInteraction& si, Vec2f* uv = nullptr) const;
    size_t labelCount() const { return m_proj.size(); }
    const Projection& projection(size_t i) const { return m_proj[i]; }
    const Material& base() const { return *m_base; }
    const std::shared_ptr<const Material>& basePtr() const { return m_base; }
    /// i. etiketin yüzey malzemesi (görüntüyü taban rengi dokusu olarak taşır).
    const std::shared_ptr<DisneyMaterial>& labelSurface(size_t i) const { return m_proj[i].surface; }

    // resolveAt'ten geçmeyen sorgular alttaki malzemeye gider.
    bool sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& u, Vec3f& wi, Color3f& f,
                float& pdf) const override {
        return m_base->sample(wo, si, u, wi, f, pdf);
    }
    bool sampleWithLobe(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u, Vec3f& wi,
                        Color3f& f, float& pdf) const override {
        return m_base->sampleWithLobe(wo, si, uc, u, wi, f, pdf);
    }
    bool sampleFull(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u,
                    BSDFSample& out) const override {
        return m_base->sampleFull(wo, si, uc, u, out);
    }
    Color3f eval(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override {
        return m_base->eval(wo, wi, si);
    }
    float pdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override {
        return m_base->pdf(wo, wi, si);
    }
    Color3f evalPdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si, float& pdfOut) const override {
        return m_base->evalPdf(wo, wi, si, pdfOut);
    }
    LobeSplit evalSplit(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override {
        return m_base->evalSplit(wo, wi, si);
    }
    Vec3f shadingNormal(const Vec3f& wo, const SurfaceInteraction& si) const override {
        return m_base->shadingNormal(wo, si);
    }
    bool isVolumeBoundary() const override { return m_base->isVolumeBoundary(); }
    bool mayCastCaustics() const override {
        return m_base->mayCastCaustics() ||
               std::any_of(m_proj.begin(), m_proj.end(), [](const Projection& p) { return p.surface && p.surface->mayCastCaustics(); });
    }
    float refractiveIndex(const SurfaceInteraction& si) const override { return m_base->refractiveIndex(si); }
    const Medium* interiorMedium() const override { return m_base->interiorMedium(); }
    bool isDispersive() const override { return m_base->isDispersive(); }
    bool subsurfaceCoeffs(const SurfaceInteraction& si, SubsurfaceCoeffs& out) const override {
        return m_base->subsurfaceCoeffs(si, out);
    }
    bool transmitsShadows() const override { return m_base->transmitsShadows(); }
    Color3f shadowTransmittance(const SurfaceInteraction& si, const Vec3f& dir) const override {
        return m_base->shadowTransmittance(si, dir);
    }
    float opacity(const SurfaceInteraction& si) const override { return m_base->opacity(si); }
    bool isDelta() const override { return m_base->isDelta(); }
    Color3f emitted(const SurfaceInteraction& si) const override { return m_base->emitted(si); }
    bool hasEmission() const override { return m_base->hasEmission(); }
    bool hasTexturedEmission() const override { return m_base->hasTexturedEmission(); }
    Color3f averageEmission() const override { return m_base->averageEmission(); }

private:
    std::shared_ptr<const Material> m_base;
    std::vector<Projection> m_proj;
};

} // namespace photon
