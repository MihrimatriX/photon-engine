// Malzeme (BSDF) arayüzü: sample / eval / pdf / emitted. Tüm malzemeler bunu uygular.
// Yön kuralı PBRT ile aynı: wo ve wi yüzeyden DIŞARI bakar, birim uzunluktadır.
#pragma once

/// @file material.h
/// @brief Abstract Material base class in PhotonEngine.

#include "core/color/spectrum.h"
#include "core/math/vec.h"
#include "geometry/surface_interaction.h"
#include "materials/label.h"

#include <vector>

namespace photon {

struct SurfaceDirt; // pbr_maps.h

/// Homojen katılımcı ortam (participating medium): bir cismin İÇİNİ dolduran madde.
/// σa soğurma, σs saçılma katsayısıdır (1/sahne birimi); toplam sönüm σt = σa + σs.
/// Işın ortamda d kadar yol alınca enerjisinin exp(−σt·d)'si kalır (Beer–Lambert).
/// g: Henyey–Greenstein anizotropisi (0 = her yöne, > 0 = ileri saçılma).
struct Medium {
    Color3f sigmaA;
    Color3f sigmaS;
    float g = 0.0f;

    Color3f sigmaT() const { return sigmaA + sigmaS; }
    bool scatters() const { return !sigmaS.isBlack(); }
    bool empty() const { return sigmaA.isBlack() && sigmaS.isBlack(); }
    bool operator==(const Medium&) const = default;
};

/// Rastgele yürüyüş yüzey altı saçılımının (SSS) bir yüzey noktasındaki katsayıları
/// (dokular çözülmüş). albedo = tek saçılma albedosu σs/σt.
struct SubsurfaceCoeffs {
    Color3f sigmaT;
    Color3f albedo;
    float g = 0.0f;
};

/// BSDF lob bayrakları (F5.2): integratör örneklenen lobun türünü ekstra evalSplit() çağırmadan bilir.
enum BsdfFlags : uint8_t {
    BsdfNone         = 0,
    BsdfDiffuse      = 1u << 0,
    BsdfGlossy       = 1u << 1,
    BsdfTransmission = 1u << 2,
    BsdfSpecular     = 1u << 3,
    BsdfSubsurface   = 1u << 4,
};

/// BSDF örneklemesinin sonucu (PBRT-v4 BSDFSample'ın sadeleşmiş hali).
struct BSDFSample {
    Vec3f wi;
    Color3f f;
    float pdf = 0.0f;
    float eta = 1.0f;        ///< Kırılma oranı (η_wi / η_wo); yansıma için 1
    uint8_t flags = BsdfNone;///< Örneklenen lob türü (BsdfFlags)
    Vec3f shadingNormal{0.0f}; ///< Normal haritası/tutarlılık sonrası gölgelendirme normali (0 → si.normal)
    bool delta = false;      ///< Dirac lobu (ayna, pürüzsüz cam): NEE ve MIS yok.
    /// Doğrultu değişmeden geçiş (ince duvarlı cam): integratör MIS durumunu (önceki köşe)
    /// korur; böylece aynı ışığa gölge ışınıyla ve BSDF ışınıyla ulaşan yollar çakışmaz.
    bool passThrough = false;
    /// Yüzey altına giriş: integratör cismin içinde rastgele yürüyüş yapar, ışık başka
    /// bir noktadan çıkar. Bu durumda f/pdf yerine doğrudan 'weight' kullanılır.
    bool subsurface = false;
    Color3f weight;          ///< subsurface = true iken giriş ağırlığı (f·|cos|/pdf)
};

/// Kostik düşüren yüzeyin en yüksek pürüzlülüğü; üstünde parıltı geniştir, yol izleyici yeter (pt_caustics.glsl ile aynı).
constexpr float kCausticRoughness = 0.2f;

/// Bir BSDF değerinin lob gruplarına dağılımı (render geçişleri: difüz / parlak / geçirgen).
/// diffuse + glossy + transmission = eval(wo, wi).
struct LobeSplit {
    Color3f diffuse;
    Color3f glossy;
    Color3f transmission;
};

/// @brief Abstract class representing a surface material/BSDF.
///
/// Uses standard PBRT conventions: all vectors wo and wi are normalized
/// and point AWAY from the surface interaction point in the local coordinate frame.
class Material {
public:
    virtual ~Material() = default;

    /// @brief Sample an incident direction wi given an outgoing direction wo.
    ///
    /// @param[in]  wo       Outgoing direction (points toward viewer, away from surface).
    /// @param[in]  si       Surface interaction details.
    /// @param[in]  sample   2D random sample in [0, 1)².
    /// @param[out] wi       Sampled incident direction (points toward light/next bounce, away from surface).
    /// @param[out] brdf     Evaluated BRDF/BSDF value for (wo, wi).
    /// @param[out] pdf      PDF value of sampling wi.
    /// @return true if sampling succeeded, false if invalid.
    virtual bool sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& sample,
                        Vec3f& wi, Color3f& brdf, float& pdf) const = 0;

    /// @brief sample() ile aynı, ama lob seçimi için ayrı bir 1B örnek @p uc alır.
    ///
    /// Neden: Kaba camda (PBRT-v4 DielectricBxDF) önce mikro-normal h iki boyutlu
    /// @p u ile örneklenir, SONRA yansıma/kırılma kararı F(wo·h) olasılığıyla verilir.
    /// Bu karar için u'dan bağımsız üçüncü bir sayı gerekir; u.x'i yeniden kullanmak
    /// h ile kararı ilişkilendirir. Varsayılan uygulama uc'yi yok sayar, yani bu ek
    /// arayüze ihtiyaç duymayan malzemeler değişmeden çalışır. Integratör bunu çağırır.
    virtual bool sampleWithLobe(const Vec3f& wo, const SurfaceInteraction& si, float /*uc*/,
                                const Vec2f& u, Vec3f& wi, Color3f& brdf, float& pdf) const {
        return sample(wo, si, u, wi, brdf, pdf);
    }

    /// @brief Evaluate the BRDF/BSDF for a given pair of directions (wo, wi).
    virtual Color3f eval(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const = 0;

    /// @brief Evaluate the probability density function for sampling wi.
    virtual float pdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const = 0;

    /// Normal haritası ve yansıma tutarlılığı sonrası gölgelendirme normali (F5.3).
    /// Integratör kosinüsü (|wi·ns|) bu normalle alır ki NEE ve BSDF aynı çerçevede tutarlı olsun.
    virtual Vec3f shadingNormal(const Vec3f& /*wo*/, const SurfaceInteraction& si) const {
        return si.normal;
    }

    /// sampleWithLobe'un zengin hali: lob bayraklarını da döner. Integratör bunu çağırır.
    /// Varsayılan uygulama sampleWithLobe + isDelta()'dır.
    virtual bool sampleFull(const Vec3f& wo, const SurfaceInteraction& si, float uc, const Vec2f& u,
                            BSDFSample& out) const {
        out.delta = isDelta();
        out.subsurface = false;
        out.passThrough = false;
        out.eta = 1.0f;
        out.flags = out.delta ? BsdfSpecular : BsdfDiffuse;
        out.shadingNormal = shadingNormal(wo, si);
        return sampleWithLobe(wo, si, uc, u, out.wi, out.f, out.pdf);
    }

    /// Kapalı bir hacmin sınırı mı (katı cam, sıvı)? Öyleyse içinden geçen (kırılan) ışın
    /// ortam değiştirir ve integratör interiorMedium()'u izler. İnce yüzeyler (difüz
    /// geçirgen yaprak) false döner: ışın geçer ama "içeride" kalınmaz.
    virtual bool isVolumeBoundary() const { return false; }

    /// Yüzeyinin herhangi bir noktası başka bir yüzeye kostik düşürebilir mi (cam, sıvı, ayna, parlak metal)?
    /// Kostik fotonlarının hedefleri bundan çıkar; noktadaki karar pt_caustics.glsl isCausticCaster'dadır ve
    /// bunun dediğinden geniş olamaz.
    virtual bool mayCastCaustics() const { return false; }

    /// Kırıcı sınırın bağıl indisi (iç / dış); kırılma lobu yoksa 0. Kırılan yolun throughput'u
    /// radyans ölçeklemesiyle (L/η² korunur) geçici olarak 1/η² küçülür ve çıkışta geri gelir;
    /// integratör Rus ruletinde bu çarpanı yok saymak için indisi buradan okur.
    virtual float refractiveIndex(const SurfaceInteraction&) const { return 0.0f; }

    /// Cismin içindeki ortam (renkli cam soğurması, bulanık sıvı). nullptr = boşluk.
    virtual const Medium* interiorMedium() const { return nullptr; }

    /// Kırılma indisi dalga boyuna bağlı mı (dispersiyon)? Öyleyse integratör yol için
    /// bir dalga boyu seçer ve SurfaceInteraction::wavelength'i doldurur.
    virtual bool isDispersive() const { return false; }

    /// sampleFull 'subsurface' döndürdüğünde rastgele yürüyüşün katsayıları.
    virtual bool subsurfaceCoeffs(const SurfaceInteraction&, SubsurfaceCoeffs&) const { return false; }

    /// Gölge ışını bu yüzeyden doğrultusu değişmeden geçebilir mi (ince duvarlı cam)?
    virtual bool transmitsShadows() const { return false; }
    /// Geçen ışığın oranı (transmitsShadows true iken).
    virtual Color3f shadowTransmittance(const SurfaceInteraction&, const Vec3f& /*dir*/) const {
        return Color3f::black();
    }

    /// Yüzeyin bu noktadaki kapsaması (alfa): 1 = tam yüzey, 0 = burada yüzey yok (yaprak
    /// kartı, file, etiket kesiği). Bir saçılma lobu değil "yüzey burada var mı?" sorusudur:
    /// kapsamayan ışın için yüzey hiç yoktur. Yayıcı yüzeylerde NEE bunu görmez (ışık seçimi
    /// üçgen başına); opak olmayan yayıcıda doğrudan ışık biraz fazla çıkar.
    virtual float opacity(const SurfaceInteraction&) const { return 1.0f; }

    /// Yuvarlatılmış kenarlar (KeyShot "Round edges", Cycles "Bevel"): keskin model
    /// kenarları gölgelendirmede bu yarıçapla (sahne birimi) yuvarlanır; geometri değişmez.
    void setRoundEdgeRadius(float r) { m_roundEdges = r > 0.0f ? r : 0.0f; }
    float roundEdgeRadius() const { return m_roundEdges; }

    /// Kir ve kenar aşınması katmanı; yoksa nullptr. İntegratör katmanı seçip si.surfaceLayer'a yazar.
    virtual const SurfaceDirt* surfaceDirt() const { return nullptr; }
    /// Kir maskesinin bu noktadaki değeri [0, 1].
    virtual float surfaceDirtMask(const SurfaceInteraction&) const { return 1.0f; }

    /// Yalnız delta (Dirac) lobları varsa true: kusursuz ayna, pürüzsüz cam. Bu yüzeylerde
    /// ışık örneklemesi (NEE) anlamsızdır (BSDF tek bir yön dışında 0) ve bir sonraki
    /// isabetteki ışık yayımı MIS ağırlığı olmadan eklenir. Eskiden integratör bunu
    /// eval() sonucunun siyah olmasından çıkarıyordu: köşe başına iki gereksiz eval.
    virtual bool isDelta() const { return false; }

    /// eval + pdf tek çağrıda. Doku okuma gibi parametre çözümleme işi olan malzemeler
    /// (Disney) bunu bir kez yapmak için üzerine yazar.
    virtual Color3f evalPdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si, float& pdfOut) const {
        pdfOut = pdf(wo, wi, si);
        return eval(wo, wi, si);
    }

    /// eval'in lob gruplarına ayrılmış hali (render geçişleri). Varsayılan: wo ile wi geometrik
    /// yüzeyin aynı tarafındaysa difüz, değilse geçirgen.
    virtual LobeSplit evalSplit(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const {
        LobeSplit s;
        const Color3f f = eval(wo, wi, si);
        const Vec3f& n = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
        if (wo.dot(n) * wi.dot(n) >= 0.0f) s.diffuse = f;
        else s.transmission = f;
        return s;
    }

    /// @brief Returns emitted radiance from the surface (for light sources).
    virtual Color3f emitted(const SurfaceInteraction&) const {
        return Color3f::black();
    }

    /// Malzeme en az bir noktada ışık yayıyor mu? Dokulu emisyonda emitted(defaultSi) 0
    /// dönebilir; sahne derleyicisi üçgen ışıklarını bu bayrakla kaydeder.
    virtual bool hasEmission() const {
        SurfaceInteraction si;
        return !emitted(si).isBlack();
    }

    /// Emisyon yüzey boyunca (dokuyla) değişiyor mu? Öyleyse TriangleLight örneklemede
    /// malzemeyi noktada değerlendirir; değilse sabit radiance hızlı yolu kullanılır.
    virtual bool hasTexturedEmission() const { return false; }

    /// Işık ağacı (LightBVH) güç tahmini ve taban ağırlığı için ortalama ışık yayımı.
    virtual Color3f averageEmission() const {
        SurfaceInteraction si;
        return emitted(si);
    }

    /// Kesişim noktasında gerçekte hangi malzemenin geçerli olduğu. Scene::intersect her isabette
    /// çağırır; etiketli malzeme (LabeledMaterial) noktayı bir etikete ya da alttaki malzemeye atar
    /// ve gerekirse @p si'nin doku koordinatını etiketinkiyle değiştirir. Varsayılan: kendisi.
    virtual const Material* resolveAt(SurfaceInteraction& /*si*/) const { return this; }

    /// Etiketler (label.h): malzemeyle birlikte kopyalanır, kaydedilir, varyasyonlara girer.
    /// Parçanın nesne uzayında tanımlıdır; render derlemesi parçanın dönüşümüyle uygular.
    const std::vector<Label>& labels() const { return m_labels; }
    std::vector<Label>& labels() { return m_labels; }
    bool hasLabels() const { return !m_labels.empty(); }

protected:
    float m_roundEdges = 0.0f;
    std::vector<Label> m_labels;
};

} // namespace photon
