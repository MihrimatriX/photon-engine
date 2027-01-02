// Disney Principled BRDF malzemesinin arayüzü: parametreler (metallic, roughness, specular,
// clearcoat, sheen, anizotropi, difüz geçirgenlik) ve doku haritaları. Matematik disney.cpp'de.
#pragma once

/// @file disney.h
/// @brief Simplified Disney Principled BRDF in PhotonEngine.

#include "materials/material.h"
#include "materials/pbr_maps.h"
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/math/texture_placement.h"
#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace photon {

struct MaterialGraph; // scene/material_graph.h

/// @brief Principled BSDF (Disney parametrizasyonu, OpenPBR tarzı enerji korunumlu katmanlar).
///
/// Katmanlar (üstten alta): clearcoat → sheen → yalıtkan GGX speküler → difüz (EON) /
/// yüzey altı / ince geçirgenlik. Metal payı tabanın yerine F82 tonlu iletken GGX koyar.
/// Her katman altındakini kendi yönlü albedosu kadar zayıflatır (albedo ölçekleme, Kulla–Conty
/// 2017), bu yüzden beyaz plastik de beyaz metal gibi fırın testinde ≈ 1 yansıtır.
/// Doku haritaları SurfaceInteraction::uv'de okunur; kanal, aralık ve ek haritalar PbrMaps içindedir.
class DisneyMaterial : public Material {
public:
    DisneyMaterial(const Color3f& baseColor, float metallic, float roughness, float specular)
        : m_baseColor(baseColor), m_metallic(metallic), m_roughness(std::max(0.001f, roughness)), m_specular(specular) {}

    bool sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& sample,
                Vec3f& wi, Color3f& brdf, float& pdf) const override;

    Color3f eval(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override;

    float pdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override;

    Color3f evalPdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si, float& pdfOut) const override;
    /// Difüz (EON, yüzey altı yok) / parlak (speküler, sheen, kaplama, pul) / geçirgen (ince yaprak).
    LobeSplit evalSplit(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override;

    /// Lob seçimi @p uc ile, yön @p u ile. Yüzey altı lobu seçilirse subsurface = true döner.
    bool sampleFull(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u,
                    BSDFSample& out) const override;
    Vec3f shadingNormal(const Vec3f& wo, const SurfaceInteraction& si) const override;
    bool subsurfaceCoeffs(const SurfaceInteraction& si, SubsurfaceCoeffs& out) const override;

    const Color3f& baseColor() const { return m_baseColor; }
    float metallic() const { return m_metallic; }
    float roughness() const { return m_roughness; }
    float specular() const { return m_specular; }
    float clearCoat() const { return m_clearCoat; }
    float clearCoatRoughness() const { return m_clearCoatRoughness; }
    float ior() const { return m_ior; }
    float specularTransmission() const { return m_specularTransmission; }
    float coatIor() const { return m_coatIor; }
    const Color3f& coatTint() const { return m_coatTint; }
    const Color3f& sheenColor() const { return m_sheenColor; }
    bool hasCustomSheenColor() const { return m_hasSheenColor; }

    void setBaseColor(const Color3f& c) { m_baseColor = c; }
    void setMetallic(float v) { m_metallic = v; }
    void setRoughness(float v) { m_roughness = std::max(0.001f, v); }
    void setSpecular(float v) { m_specular = v; }
    void setClearCoat(float v) { m_clearCoat = std::clamp(v, 0.0f, 1.0f); }
    void setClearCoatRoughness(float v) { m_clearCoatRoughness = std::max(0.001f, v); }
    /// Birleşik OpenPBR: taban yalıtkan kırılma indisi (varsayılan 1.5 → F0 = 0.04).
    void setIor(float v) { m_ior = std::clamp(v, 1.0001f, 3.0f); }
    /// Birleşik OpenPBR / glTF KHR_materials_transmission: speküler cam kırılması ağırlığı [0, 1].
    void setSpecularTransmission(float v) { m_specularTransmission = std::clamp(v, 0.0f, 1.0f); }
    /// Birleşik OpenPBR: vernik katmanı kırılma indisi (varsayılan 1.5 → F0 = 0.04).
    void setCoatIor(float v) { m_coatIor = std::clamp(v, 1.0001f, 3.0f); }
    /// Birleşik OpenPBR: vernik katmanının altından geçen ışığa verdiği renk tonu (varsayılan beyaz).
    void setCoatTint(const Color3f& c) { m_coatTint = c.clamp(0.0f, 1.0f); }
    /// Birleşik OpenPBR / glTF KHR_materials_sheen: açık kumaş parlaması rengi.
    void setSheenColor(const Color3f& c) { m_sheenColor = c.clamp(0.0f, 1.0f); m_hasSheenColor = true; }
    void clearCustomSheenColor() { m_sheenColor = Color3f(1.0f); m_hasSheenColor = false; }
    bool isVolumeBoundary() const override { return m_specularTransmission > 0.0f; }
    bool mayCastCaustics() const override;
    const SurfaceDirt* surfaceDirt() const override { return m_pbr.dirt.any() ? &m_pbr.dirt : nullptr; }
    float surfaceDirtMask(const SurfaceInteraction& si) const override;
    float refractiveIndex(const SurfaceInteraction&) const override { return m_specularTransmission > 0.0f ? m_ior : 0.0f; }
    void setAnisotropy(float v) { m_anisotropy = std::clamp(v, 0.0f, 1.0f); }
    void setSheen(float v) { m_sheen = std::clamp(v, 0.0f, 1.0f); }
    /// Kumaş parlamasının (Charlie sheen) lif dağınıklığı: küçük → ince, keskin kenar parlaması
    /// (saten); büyük → geniş, yumuşak hale (kadife, yün).
    void setSheenRoughness(float v) { m_sheenRoughness = std::clamp(v, 0.02f, 1.0f); }
    float sheenRoughness() const { return m_sheenRoughness; }
    /// Difüz pürüzlülüğü (OpenPBR "base_diffuse_roughness", EON modeli): 0 = Lambert; büyüdükçe
    /// yüzey "düzleşir" (kil, beton, kumaş, ay tozu). Speküler pürüzlülükten bağımsızdır.
    void setDiffuseRoughness(float v) { m_diffuseRoughness = std::clamp(v, 0.0f, 1.0f); }
    float diffuseRoughness() const { return m_diffuseRoughness; }
    /// Thin-surface diffuse transmission. Burley random-walk SSS does not fit this BRDF.
    void setDiffuseTransmission(float v) { m_diffuseTransmission = std::clamp(v, 0.0f, 1.0f); }
    void setEmission(const Color3f& e) { m_emission = e; }

    /// Yüzey altı saçılımı (Blender 4 Principled ile aynı anlam): difüz lobun bu oranı
    /// cismin İÇİNDE rastgele yürüyüşle taşınır (mum, yeşim, deri, sabun, süt, meyve).
    /// Renk taban rengidir; yarıçap kanal başına ortalama serbest yol (radius · scale,
    /// sahne birimi). Kırmızı ışık deride en uzağa gider: varsayılan (1, 0.2, 0.1).
    void setSubsurface(float v) { m_subsurface = std::clamp(v, 0.0f, 1.0f); }
    void setSubsurfaceRadius(const Color3f& r) { m_subsurfaceRadius = r.clamp(1e-4f, 1e4f); }
    void setSubsurfaceScale(float s) { m_subsurfaceScale = std::max(s, 1e-6f); }
    void setSubsurfaceAnisotropy(float g) { m_subsurfaceAnisotropy = std::clamp(g, -0.9f, 0.9f); }
    float subsurface() const { return m_subsurface; }
    const Color3f& subsurfaceRadius() const { return m_subsurfaceRadius; }
    float subsurfaceScale() const { return m_subsurfaceScale; }
    float subsurfaceAnisotropy() const { return m_subsurfaceAnisotropy; }

    /// Metal kenar tonu (F82-tint, OpenPBR "specular_color"): sıyırma açısında yansımanın
    /// rengi. Beyaz = Schlick; altın/bakırda gerçek ölçülmüş metallerin kenar renkleri.
    void setEdgeTint(const Color3f& c) { m_edgeTint = c.clamp(0.0f, 1.0f); }
    const Color3f& edgeTint() const { return m_edgeTint; }

    /// İnce film girişimi (sabun köpüğü, yağ tabakası, ısıl renk almış titanyum, mercek
    /// kaplaması): kalınlık nm cinsinden (0 = kapalı), filmin kırılma indisi.
    void setThinFilm(float thicknessNm, float ior) {
        m_thinFilmThickness = std::clamp(thicknessNm, 0.0f, 2000.0f);
        m_thinFilmIor = std::clamp(ior, 1.0f, 3.0f);
    }
    float thinFilmThickness() const { return m_thinFilmThickness; }
    float thinFilmIor() const { return m_thinFilmIor; }

    /// Metalik boya pulları (araç boyası): yoğunluk (0 = yok, 1 = her yer pul), pul boyu
    /// (sahne birimi), yön dağınıklığı (0 = hepsi yüzeye paralel) ve pul rengi.
    void setFlakes(float density, float size, float roughness, const Color3f& color) {
        m_flakeDensity = std::clamp(density, 0.0f, 1.0f);
        m_flakeSize = std::max(size, 1e-6f);
        m_flakeRoughness = std::clamp(roughness, 0.0f, 1.0f);
        m_flakeColor = color.clamp(0.0f, 1.0f);
    }
    float flakeDensity() const { return m_flakeDensity; }
    float flakeSize() const { return m_flakeSize; }
    float flakeRoughness() const { return m_flakeRoughness; }
    const Color3f& flakeColor() const { return m_flakeColor; }

    /// Doku koordinatı kaynağı. Box: UV'si olmayan modeller için dünya uzayında
    /// üç eksenden izdüşüm (yüzey normalinin baskın eksenine göre).
    enum class TextureMapping { UV, Box };
    void setTextureMapping(TextureMapping m) { m_mapping = m; updateTextureMatrix(); }
    TextureMapping textureMapping() const { return m_mapping; }
    /// Doku tekrarı: UV'de çarpan, kutu eşlemede 1 dünya biriminde kaç tekrar.
    void setTextureScale(float s) { m_texScale = s > 1e-4f ? s : 1e-4f; updateTextureMatrix(); }
    float textureScale() const { return m_texScale; }
    /// Dokunun yeri: kaydırma, döndürme ve U/V tekrar oranı (bütün haritalara birlikte uygulanır).
    void setTexturePlacement(TexturePlacement p) {
        p.stretch = std::clamp(p.stretch, 1e-3f, 1e3f);
        m_texPlacement = p;
        updateTextureMatrix();
    }
    const TexturePlacement& texturePlacement() const { return m_texPlacement; }
    /// Yüzey UV'si (ya da kutu koordinatı) → doku koordinatı.
    const TextureMatrix& textureTransform() const { return m_texMatrix; }
    float anisotropy() const { return m_anisotropy; }
    float sheen() const { return m_sheen; }
    float diffuseTransmission() const { return m_diffuseTransmission; }
    void setAlbedoImage(std::shared_ptr<Image> image) { m_albedoTex = std::move(image); }
    void setNormalImage(std::shared_ptr<Image> image) { m_normalTex = std::move(image); }
    void setRoughnessImage(std::shared_ptr<Image> image) { m_roughnessTex = std::move(image); }
    void setMetalnessImage(std::shared_ptr<Image> image) { m_metalnessTex = std::move(image); }

    /// Opaklık çarpanı (doku varsa onunla çarpılır). opacity(si) noktadaki sonucu verir.
    void setOpacity(float v) { m_opacity = std::clamp(v, 0.0f, 1.0f); }
    float baseOpacity() const { return m_opacity; }
    /// Maske dosyası: dosyanın alfası doluysa o, değilse gri değer (bkz. loadOpacityImage).
    void setOpacityMap(const std::string& p);
    void setOpacityImage(std::shared_ptr<Image> image) { m_opacityTex = std::move(image); }
    const std::string& opacityMap() const { return m_opacityMap; }
    std::shared_ptr<const Image> opacityImage() const { return m_opacityTex; }
    float opacity(const SurfaceInteraction& si) const override;
    // ponytail: gölge ışını kesik yüzeyde tam kesişimle yürür; yapraklı sahnede yavaşlarsa Embree
    // filtre fonksiyonu (any-hit) ekle. Sahnede kesik yoksa hızlı intersectAny kalır.
    bool transmitsShadows() const override { return m_opacity < 1.0f || m_opacityTex != nullptr; }
    Color3f shadowTransmittance(const SurfaceInteraction& si, const Vec3f& dir) const override;

    /// Yayım rengi × gücü (dokusuz değer; doku varsa onunla çarpılır, glTF'teki gibi).
    const Color3f& emission() const { return m_emission; }
    Color3f emitted(const SurfaceInteraction& si) const override;
    bool hasEmission() const override {
        return !m_emission.isBlack() && (!m_emissionTex || !m_emissionTexAvg.isBlack());
    }
    bool hasTexturedEmission() const override {
        return !m_emission.isBlack() && m_emissionTex != nullptr && !m_emissionTexAvg.isBlack();
    }
    Color3f averageEmission() const override {
        if (m_emission.isBlack()) return Color3f::black();
        return m_emissionTex ? (m_emission * m_emissionTexAvg) : m_emission;
    }

    /// Yüklü doku görüntüleri (gerçek zamanlı mod GPU'ya yükler); yoksa nullptr.
    std::shared_ptr<const Image> albedoImage() const { return m_albedoTex; }
    std::shared_ptr<const Image> normalImage() const { return m_normalTex; }
    std::shared_ptr<const Image> roughnessImage() const { return m_roughnessTex; }
    std::shared_ptr<const Image> metalnessImage() const { return m_metalnessTex; }
    std::shared_ptr<const Image> emissionImage() const { return m_emissionTex; }
    std::shared_ptr<const Image> displacementImage() const { return m_displacementTex; }

    const std::string& albedoMap() const { return m_albedoMap; }
    const std::string& normalMap() const { return m_normalMap; }
    const std::string& roughnessMap() const { return m_roughnessMap; }
    const std::string& metalnessMap() const { return m_metalnessMap; }
    const std::string& emissionMap() const { return m_emissionMap; }
    const std::string& displacementMap() const { return m_displacementMap; }
    void setAlbedoMap(const std::string& p);
    void setNormalMap(const std::string& p);
    void setRoughnessMap(const std::string& p);
    void setMetalnessMap(const std::string& p);
    void setEmissionMap(const std::string& p);
    void setEmissionImage(std::shared_ptr<Image> image);
    void setDisplacementMap(const std::string& p);
    void setDisplacementImage(std::shared_ptr<Image> image) { m_displacementTex = std::move(image); }

    /// PBR iş akışı ayarları ve ek haritalar. Yalnız değişen dosyalar yeniden okunur; kaydırıcı sürüklerken
    /// her karede çağrılabilir.
    void setPbrMaps(const PbrMaps& maps);
    const PbrMaps& pbrMaps() const { return m_pbr; }
    const PbrImages& pbrImages() const { return m_pbrImg; }
    /// Dosyasız görüntüler (düğüm grafiğinin önizlemesi); yolu değişen yuva setPbrMaps ile yeniden dosyadan okunur.
    void setPbrImages(PbrImages images) { m_pbrImg = std::move(images); }

    /// Dokuları üreten düğüm grafiği (varsa). Malzeme yalnız taşır: render dokuları okur.
    const std::shared_ptr<const MaterialGraph>& graph() const { return m_graph; }
    void setGraph(std::shared_ptr<const MaterialGraph> g) { m_graph = std::move(g); }
    /// UV'ye bağlı herhangi bir harita var mı (UV üretimi ve doku yerleşimi paneli için).
    bool hasTextures() const {
        return m_albedoTex || m_normalTex || m_roughnessTex || m_metalnessTex || m_opacityTex || m_emissionTex || m_displacementTex ||
               m_pbrImg.specularColor || m_pbrImg.any();
    }

    float displacementScale() const { return m_displacementScale; }
    float displacementMidlevel() const { return m_displacementMidlevel; }
    int displacementSubdivLevel() const { return m_displacementSubdivLevel; }
    bool displacementVector() const { return m_displacementVector; }
    void setDisplacementScale(float v) { m_displacementScale = v; }
    void setDisplacementMidlevel(float v) { m_displacementMidlevel = v; }
    void setDisplacementSubdivLevel(int lvl) { m_displacementSubdivLevel = std::clamp(lvl, 0, 6); }
    void setDisplacementVector(bool v) { m_displacementVector = v; }

    /// Resolved scalar/texture parameters at a shading point (for tests / debug).
    struct ShadingParams {
        Color3f baseColor;
        float metallic = 0.0f;
        float roughness = 0.5f;
        float specular = 0.5f;
        float clearCoat = 0.0f;
        float clearCoatRoughness = 0.03f;
        float ior = 1.5f;
        float specularTransmission = 0.0f;
        float coatIor = 1.5f;
        Color3f coatTint{1.0f};
        Color3f sheenColor{1.0f};
        bool hasCustomSheenColor = false;
        float anisotropy = 0.0f;
        float sheen = 0.0f;
        float sheenRoughness = 0.3f;
        float diffuseRoughness = 0.0f;
        float diffuseTransmission = 0.0f;
        float subsurface = 0.0f;
        Color3f edgeTint{1.0f};
        float thinFilmThickness = 0.0f;
        float thinFilmIor = 1.4f;
        bool inFlake = false;         ///< nokta bir metalik pulun üstünde mi
        Vec3f flakeNormal{0, 1, 0};   ///< o pulun eğik normali
        Color3f flakeColor{0.9f};
        Vec3f normal{0, 1, 0};
        Vec3f tangent{1, 0, 0};
        float tangentSign = 1.0f;
        bool frontFace = true;
    };
    ShadingParams resolve(const SurfaceInteraction& si, const Vec3f* wo = nullptr) const;

private:
    /// Dosyadan türetilen görüntü: seçilen kanal, tersi, kabartmadan normal. Varsayılan: dosyanın kendisi.
    struct MapRecipe {
        MapChannel channel = MapChannel::Auto; ///< Auto = bütün kanallar
        bool invert = false;
        bool toNormal = false;
        bool plain() const { return channel == MapChannel::Auto && !invert && !toNormal; }
    };
    static std::shared_ptr<Image> loadMap(const std::string& path, TextureEncoding encoding, const MapRecipe& recipe);
    // Varsayılan argüman olamaz: iç yapının üye başlatıcıları sınıf bitmeden okunamaz (clang, gcc).
    static std::shared_ptr<Image> loadMap(const std::string& path, TextureEncoding encoding) { return loadMap(path, encoding, MapRecipe{}); }
    /// @p natural kanalı motorun o yuvada zaten okuduğu kanaldır: seçim onunla aynıysa dosya olduğu gibi paylaşılır.
    static std::shared_ptr<Image> loadScalar(const std::string& path, MapChannel channel, bool invert, MapChannel natural);

    Color3f m_baseColor;
    float m_metallic;
    float m_roughness;
    float m_specular;
    float m_clearCoat = 0.0f;
    float m_clearCoatRoughness = 0.03f;
    float m_ior = 1.5f;
    float m_specularTransmission = 0.0f;
    float m_coatIor = 1.5f;
    Color3f m_coatTint{1.0f};
    Color3f m_sheenColor{1.0f};
    bool m_hasSheenColor = false;
    float m_anisotropy = 0.0f;
    float m_sheen = 0.0f;
    float m_sheenRoughness = 0.3f;
    float m_diffuseRoughness = 0.0f;
    float m_diffuseTransmission = 0.0f;
    float m_subsurface = 0.0f;
    Color3f m_subsurfaceRadius{1.0f, 0.2f, 0.1f};
    float m_subsurfaceScale = 0.05f;
    float m_subsurfaceAnisotropy = 0.0f;
    Color3f m_edgeTint{1.0f};
    float m_thinFilmThickness = 0.0f;
    float m_thinFilmIor = 1.4f;
    float m_flakeDensity = 0.0f;
    float m_flakeSize = 0.004f;
    float m_flakeRoughness = 0.3f;
    Color3f m_flakeColor{0.9f};
    Color3f m_emission = Color3f::black();
    std::string m_albedoMap;
    std::string m_normalMap;
    std::string m_roughnessMap;
    std::string m_metalnessMap;
    std::string m_opacityMap;
    std::string m_emissionMap;
    std::string m_displacementMap;
    PbrMaps m_pbr;
    PbrImages m_pbrImg;
    std::shared_ptr<const MaterialGraph> m_graph;
    std::shared_ptr<Image> m_albedoTex;
    std::shared_ptr<Image> m_normalTex;
    std::shared_ptr<Image> m_roughnessTex;
    std::shared_ptr<Image> m_metalnessTex;
    std::shared_ptr<Image> m_opacityTex;
    std::shared_ptr<Image> m_emissionTex;
    std::shared_ptr<Image> m_displacementTex;
    float m_displacementScale = 0.0f;
    float m_displacementMidlevel = 0.5f;
    int m_displacementSubdivLevel = 2;
    bool m_displacementVector = false;
    Color3f m_emissionTexAvg{1.0f};
    float m_opacity = 1.0f;
    TextureMapping m_mapping = TextureMapping::UV;
    float m_texScale = 1.0f;
    TexturePlacement m_texPlacement;
    TextureMatrix m_texMatrix; ///< m_texScale + m_texPlacement'ten türetilir

    void updateTextureMatrix() {
        m_texMatrix = textureMatrix(m_texPlacement, m_texScale, m_mapping == TextureMapping::UV);
    }
    Vec2f textureCoord(const SurfaceInteraction& si) const;
};

} // namespace photon
