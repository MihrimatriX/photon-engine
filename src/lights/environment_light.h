// environment_light.h — Sonsuz uzaktaki ortam ışığı (HDRI / gökyüzü).
//
// Equirectangular (enlem-boylam) bir HDR görüntü sahneyi her yönden aydınlatır.
// Önem örnekleme (importance sampling) için görüntünün parlaklık × sin(θ)
// dağılımından 2B bir CDF kurulur: parlak pencereler/güneş daha sık seçilir,
// böylece aynı örnek sayısında çok daha az gürültü olur.
#pragma once

#include "lights/light.h"
#include "core/image/image.h"
#include "core/math/constants.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace photon {

/// Dünya yönünü equirect UV'ye çevirir. phi = atan2(-z, x) (CPU / path tracer kuralı).
/// u yatayda sarılır, v = θ/π ∈ [0, 1] (0 = zenit, 1 = nadir).
inline Vec2f directionToEquirect(const Vec3f& direction, float rotation = 0.0f) {
    Vec3f d = direction.normalized();
    float theta = std::acos(std::clamp(d.y, -1.0f, 1.0f));
    float phi = std::atan2(-d.z, d.x) + PI + rotation;
    phi = std::fmod(phi, TWO_PI);
    if (phi < 0.0f) phi += TWO_PI;
    return Vec2f(phi / TWO_PI, theta / PI);
}

/// directionToEquirect'in tersi: (u, v) → birim dünya yönü.
inline Vec3f equirectDirection(float u, float v, float rotation = 0.0f) {
    const float theta = v * PI;
    const float a = u * TWO_PI - PI - rotation;
    const float st = std::sin(theta);
    return Vec3f(st * std::cos(a), std::cos(theta), -st * std::sin(a));
}

/// Equirect görüntüde bilineer okuma: u sarılır, v kutuplarda kenetlenir.
/// (Image::sampleBilinear v'yi de sardığı için zenit ile nadir karışıyordu.)
Color3f sampleEquirect(const Image& img, float u, float v);

/// @brief Ortam haritasını temsil eden sonsuz alan ışığı. Değişmezdir (immutable):
/// döndürme ya da yoğunluk değişince yenisi kurulur; render thread'i eskisini
/// shared_ptr ile tuttuğu sürece eski nesne yaşar.
class EnvironmentLight : public Light {
public:
    /// @param envMap   Doğrusal (linear) HDR equirect görüntü. nullptr = düz gri.
    /// @param rotation Y ekseni etrafında döndürme (radyan).
    /// @param intensity Parlaklık çarpanı.
    EnvironmentLight(std::shared_ptr<const Image> envMap, float rotation, float intensity);

    /// Güneş diski (fiziksel gök): @p direction güneşe doğru, @p cosMax yarı açının
    /// kosinüsü, @p radiance disk radyansı (yoğunluk çarpanı uygulanır). Görüntüden ayrı
    /// bir koni olarak örneklenir: 0.5°'lik disk bir HDRI pikselinden küçüktür, onu
    /// görüntü dağılımıyla bulmak gürültülü ve bloklu olurdu. Paylaşılmadan önce çağrılır.
    void setSun(const Vec3f& direction, float cosMax, const Color3f& radiance);
    bool hasSun() const { return m_sunPdfWeight > 0.0f; }

    /// Işık örneklemesi (NEE), MIS telafili dağılımdan (Karlík vd. 2019): radyanstan katı açı
    /// ortalaması çıkarılır, max(0, L − L̄)·sinθ. Ortamın düzgün (sönük) kısmını BSDF örneklemesi
    /// zaten iyi bulur; ışık örnekleri parlak bölgelere (pencere, softbox, güneşli gök) gider.
    /// MIS ağırlıkları (pdfLi) aynı dağılımı kullanır, tahmin yansızdır.
    LightSample sampleLi(const SurfaceInteraction& si, const Vec2f& sample) const override;
    /// Telafisiz (tam) dağılımdan örnek: MIS'siz kullanımlar için (gölge yakalayıcının görünürlük
    /// oranı tüm gökyüzü üzerinden ölçülmeli).
    LightSample sampleLiFull(const Vec2f& sample) const;
    /// sampleLiFull'un katı açı pdf'i.
    float pdfLiFull(const Vec3f& wi) const;
    bool isDelta() const override { return false; }
    Color3f power() const override;
    /// Düzgün bir ortamın bir yüzeye verdiği ışınım π·L̄ (yarıküre ∫cos dω = π) + güneş.
    float importance(const Vec3f& p, const Vec3f& n) const override;

    /// Verilen dünya yönündeki arka plan radyansı.
    Color3f eval(const Vec3f& direction) const;
    /// Güneş diski hariç radyans (gerçek zamanlı mod güneşi ayrı, gölgeli bir ışık olarak çizer).
    Color3f evalSky(const Vec3f& direction) const;
    const Vec3f& sunDirection() const { return m_sunDir; }
    /// Disk radyansı (yoğunluk dahil) ve yarı açının kosinüsü.
    const Color3f& sunRadiance() const { return m_sunRadiance; }
    float sunCosMax() const { return m_sunCosMax; }
    /// Örneklemede güneş konisinin seçilme olasılığı (güneş yoksa 0) ve ortalama parlaklık (önem tahmini).
    float sunPdfWeight() const { return m_sunPdfWeight; }
    float meanLuminance() const { return m_meanLuminance; }

    /// sampleLi'nin görüntü dağılımı GPU için: @p pdfUv piksel başına (u,v) pdf'i; @p alias önce satır içi
    /// sütun tabloları (w·h), sonra satır tablosu (h); üst 16 bit eşik, alt 16 bit yedek indeks.
    /// Dağılım yoksa ya da indeks 16 bite sığmıyorsa false.
    bool exportDistribution(std::vector<float>& pdfUv, std::vector<uint32_t>& alias) const;
    /// sampleLiFull'un (MIS telafisiz) dağılımı, aynı düzende @p alias'ın SONUNA eklenir. Piksel pdf'i (u,v) =
    /// parlaklık · sinθ · @p pdfScale. Telafi yoksa exportDistribution zaten bu dağılımdır: false.
    bool exportFullDistribution(std::vector<uint32_t>& alias, float& pdfScale) const;

    /// sampleLi'nin katı açı (solid angle) PDF'i. İki aşırı yükleme de parlaklık
    /// CDF'ini kullanır (normal kullanılmaz).
    float pdfLi(const Vec3f& wi) const;
    float pdfLi(const Vec3f& wi, const Vec3f& normal) const;

    /// Dağılımın toplam enerjisi varsa 1, yoksa 0.
    float distributionIntegral() const {
        return m_full.valid() ? 1.0f : 0.0f;
    }

    /// MIS telafisi açık mı (görüntüde ortalamanın üstünde kalan bölge var)?
    bool misCompensated() const { return m_misCompensated; }
    /// Sonra kurulan ortam ışıklarında telafiyi aç/kapat (karşılaştırma ve testler için; varsayılan açık).
    static void setMisCompensation(bool enabled);

    const std::shared_ptr<const Image>& image() const { return m_envMap; }
    float rotation() const { return m_rotation; }
    float intensity() const { return m_intensity; }

private:
    /// Vose (1991) O(1) takma ad (alias) tablosu girdisi.
    struct AliasEntry {
        float prob = 1.0f; ///< Birincil öğeyi seçme eşiği ∈ [0, 1]
        int alias = 0;     ///< Eşik aşılırsa seçilen yedek indeks
    };

    /// Equirect görüntü üzerinde parçalı sabit 2B dağılım: satır × sütun Vose alias tabloları (O(1)).
    struct Distribution {
        float funcInt = 0.0f;
        std::vector<float> func;              // piksel başına ağırlık (parlaklık · sinθ)
        std::vector<AliasEntry> marginalAlias; // height eleman (satır seçimi)
        std::vector<AliasEntry> condAlias;     // height × width eleman (satır içi sütun seçimi)
        bool valid() const { return funcInt > 0.0f && !marginalAlias.empty(); }
    };

    void buildDistribution();
    void buildAliasTables(Distribution& d) const;
    static void packAlias(const Distribution& d, std::vector<uint32_t>& out);
    LightSample sampleImage(const Distribution& d, const Vec2f& sample) const;
    float solidAnglePdf(const Distribution& d, const Vec3f& wi) const;
    float solidAnglePdf(const Vec3f& wi) const { return solidAnglePdf(m_mis, wi); }

    std::shared_ptr<const Image> m_envMap;
    float m_rotation; // radyan
    float m_intensity;

    float m_meanLuminance = 0.0f;
    // Güneş diski (yoksa m_sunPdfWeight = 0).
    Vec3f m_sunDir{0, 1, 0};
    float m_sunCosMax = 1.0f;
    Color3f m_sunRadiance;
    float m_sunPdfWeight = 0.0f; ///< örneklemede güneş konisinin seçilme olasılığı
    float imagePdf(const Vec3f& wi) const;
    int m_width = 0;
    int m_height = 0;
    Distribution m_full; ///< parlaklık · sinθ
    Distribution m_mis;  ///< max(0, L − L̄)·sinθ; telafi anlamsızsa m_full'un kopyası
    bool m_misCompensated = false;
};

} // namespace photon
