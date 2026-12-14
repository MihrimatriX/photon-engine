// grid_volume.h — Sahnedeki heterojen hacim (duman, bulut, ateş): VDB ızgaraları + malzeme
// parametreleri + dünya dönüşümü. Render bununla iki soru sorar:
//   1. Bu ışın aralığında ilk gerçek çarpışma nerede? (delta izleme, analog: hayatta kalma
//      olasılığı tam geçirgenliktir) — yol köşesi ve hacim emisyonu.
//   2. Bu gölge ışınının geçirgenliği ne? (oran izleme, yansız tahmin)
//
// İkisi de "majorant" ızgarasında yürür: hacmin indis uzayı C³ voksellik hücrelere bölünür, her
// hücre içindeki en büyük yoğunluğu (trilineer karışımın komşu voksellerini de kapsayarak) tutar.
// Işın hücreden hücreye 3B DDA ile ilerler; her hücrede sabit σ̄ ile üstel adımlar atılır, adım
// noktasında gerçek σt(x)/σ̄ olasılıkla kabul edilir (boş çarpışma yöntemi, Woodcock 1965;
// Novák et al. 2014/2018; PBRT-v4 §14.2). Boş hücreler (σ̄ = 0) tek adımda atlanır.
//
// Parametreler Cycles "Principled Volume" anlamındadır:
//   σt = density · max(0, yoğunluk ızgarası)            (1 / dünya birimi; σt griyi korur)
//   σs = albedo · σt, σa = (1 − albedo) · σt              (renkli saçılma, gri sönüm)
//   ε  = emissionStrength · emissionColor · e(x)          e = emisyon ızgarası, yoksa yoğunluk
//      + blackbodyIntensity · tint · B̂(T) · σ_SB·10⁻⁶/π · T⁴,  T = offset + scale · sıcaklık
// B̂(T) kara cisim rengidir (parlaklığı 1); T⁴ terimi Stefan–Boltzmann yasasıdır, Cycles ile aynı
// ölçek (temperatureScale = 1000 → Blender'ın "Temperature" girişi).
#pragma once

#include "core/color/spectrum.h"
#include "core/math/aabb.h"
#include "core/math/transform.h"
#include "core/random/rng.h"
#include "volumes/volume_grid.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace photon {

struct VolumeParams {
    std::string densityGrid = "density"; ///< sönüm (boşsa hacim yalnız ışık yayar)
    std::string temperatureGrid;         ///< kara cisim sıcaklığı (boş = yok)
    std::string emissionGrid;            ///< emisyon gücü (boş = yoğunluk)
    float density = 1.0f;                ///< yoğunluk çarpanı (σt, 1/dünya birimi)
    Color3f albedo{0.8f};                ///< saçılma rengi σs/σt
    float anisotropy = 0.0f;             ///< Henyey–Greenstein g ∈ (−1, 1)
    float emissionStrength = 0.0f;
    Color3f emissionColor{1.0f};
    float blackbodyIntensity = 0.0f;     ///< 1 = fiziksel (Stefan–Boltzmann) şiddet
    Color3f blackbodyTint{1.0f};
    float temperatureScale = 1000.0f;    ///< T = offset + scale · ızgara (K)
    float temperatureOffset = 0.0f;
};

/// Dosyadaki ızgara adlarından varsayılan parametreler: yoğunluk "density" (yoksa ilk ızgara);
/// sıcaklık "temperature"/"temp"/"heat"; emisyon "flame"/"flames"/"fire"/"emission". Sıcaklık
/// ızgarası varsa kara cisim açılır (şiddet 1).
VolumeParams defaultVolumeParams(const VolumeAsset& asset);
/// Aynı seçim, yalnız adlardan (ör. USD hacminin alan adları: density, temperature, flame).
VolumeParams defaultVolumeParams(const std::vector<std::string>& gridNames);

/// Hacmin nesne uzayındaki sınırları (seçili ızgaraların etkin kutuları, trilineer desteğiyle);
/// majorant kurmadan, ucuz. Boş hacimde ters (boş) kutu.
AABB volumeObjectBounds(const VolumeAsset& asset, const VolumeParams& params);

/// Doğrusal sRGB kara cisim rengi, parlaklığı 1 (800–12000 K, dışı kırpılır). Negatif bileşen yok.
Color3f blackbodyColor(float kelvin);

/// Majorant ızgarası (indis uzayında; dosyaya ve ızgara/emisyon seçimine bağlı, dönüşüme değil).
struct VolumeMajorant {
    Vec3f lo;
    float cell = 4.0f;
    int res[3] = {0, 0, 0};
    std::vector<float> maj;      ///< hücrede en büyük ham yoğunluk (≥ 0)
    std::vector<uint8_t> emits;  ///< hücrede emisyon olabilir mi
    bool anyDensity = false;
    bool emissive = false;
};

class GridVolume {
public:
    GridVolume(std::shared_ptr<const VolumeAsset> asset, const VolumeParams& params,
               const Transform& objectToWorld, uint64_t nodeUid = 0);

    /// Söndürecek ya da yayacak bir şey var mı?
    bool valid() const { return m_valid; }
    const AABB& worldBounds() const { return m_worldBounds; }
    const VolumeParams& params() const { return m_params; }
    uint64_t nodeUid() const { return m_nodeUid; }
    bool emissive() const { return m_emissive; }
    const Color3f& albedo() const { return m_params.albedo; }
    float anisotropy() const { return m_params.anisotropy; }

    /// Dünya noktasında sönüm katsayısı σt (1/dünya birimi).
    float sigmaT(const Vec3f& p) const;
    /// Dünya noktasında emisyon katsayısı ε (birim uzunluk başına radyans).
    Color3f emission(const Vec3f& p) const;

    /// Delta izleme: o + t·d (d birim) ışınında t ∈ (0, tMax) içinde ilk gerçek çarpışmanın t'si;
    /// yoksa INFINITY_F. @p emission doluysa her deneme noktasında (t ≤ @p emitStop) ε·e^{−σh·t}/σ̄
    /// eklenir: beklenen değeri ∫ T(t) ε(t) dt'dir (σh: ışının içinde olduğu homojen ortam).
    /// Yayan hacim @p emission doluyken emisyon tabanlı majorantla yürür; aynı tohumla iki yürüyüş
    /// aynı deneme noktalarını verir. @p emitStop < 0: hiç emisyon eklenmez (yalnız çarpışma);
    /// ≥ 0: t* = emitStop'tan sonra yürüyüş durur (çok hacimli tekrar, bkz. VolumeSet).
    float sampleCollision(const Vec3f& o, const Vec3f& d, float tMax, RNG& rng, Color3f* emission = nullptr,
                          const Color3f& homogeneousSigmaT = Color3f(0.0f), float emitStop = INFINITY_F) const;

    /// Oran izleme: [0, tMax] geçirgenliğinin yansız tahmini (Rus ruletli).
    float transmittance(const Vec3f& o, const Vec3f& d, float tMax, RNG& rng) const;

    /// Majorant hücre sayısı (testler ve istatistik).
    int majorantCells() const { return m_res[0] * m_res[1] * m_res[2]; }

    /// Vulkan GPU hacim yüklemesi için yoğun voksel + majorant verisi (F7.22).
    struct GpuVolumeExport {
        Mat4f worldToRefIndex;
        Vec3f majLo;
        float majCell = 4.0f;
        int majRes[3] = {0, 0, 0};
        /// Majorant hücreleri: >= 0 → yalnız yoğunluk, < 0 → yayan hücre (gerçek maj = -v - 1).
        std::vector<float> majPacked;
        float emitFloor = 0.0f;
        Vec3f voxOrigin;      ///< referans indis uzayında voksel (0,0,0) konumu
        Vec3f voxScale{1.0f}; ///< (pRef - voxOrigin) * voxScale ∈ [0, voxRes - 1]
        int voxRes[3] = {0, 0, 0};
        std::vector<float> density;
        std::vector<float> temperature;
        std::vector<float> emission;
        bool hasDensity = false;
        bool hasTemperature = false;
        bool hasEmissionGrid = false;
    };
    GpuVolumeExport exportGpuData(int maxAxisRes = 96) const;

private:
    struct GridRef {
        const VolumeGrid* grid = nullptr;
        Transform fromRef;      ///< referans indis → bu ızgaranın indisi
        bool sameSpace = false; ///< referans ızgarayla aynı indis uzayı (fromRef ≈ birim)
    };

    template<typename Fn>
    void march(const Vec3f& o, const Vec3f& d, float tMax, bool emitFloor, RNG& rng, Fn&& step) const;
    float sampleRef(const GridRef& g, const Vec3f& pRefIndex) const;
    float sigmaTAt(const Vec3f& pRefIndex) const;
    Color3f emissionAt(const Vec3f& pRefIndex) const;
    void buildMajorant();
    std::shared_ptr<const VolumeMajorant> buildMajorantData() const;

    std::shared_ptr<const VolumeAsset> m_asset;
    VolumeParams m_params;
    uint64_t m_nodeUid = 0;
    bool m_valid = false;
    bool m_emissive = false;

    GridRef m_density, m_temperature, m_emission;
    const VolumeGrid* m_ref = nullptr; ///< majorant ızgarasının indis uzayı (yoğunluk, yoksa emisyon/sıcaklık)
    Transform m_refWorldToIndex;
    Transform m_refIndexToWorld;
    AABB m_worldBounds;

    // Majorant: m_lo'dan başlayan C voksellik hücreler (referans indis uzayında, VolumeAsset önbelleğinde).
    std::shared_ptr<const VolumeMajorant> m_majorant;
    Vec3f m_lo;
    float m_cell = 4.0f;
    int m_res[3] = {0, 0, 0};
    const float* m_maj = nullptr;     ///< hücrede en büyük ham yoğunluk (≥ 0)
    const uint8_t* m_emits = nullptr; ///< hücrede emisyon olabilir mi
    float m_emitFloor = 0.0f;         ///< yayan hücrelerde en küçük σ̄ (emisyon tahmini için deneme sıklığı)
};

} // namespace photon
