// light.h — Tüm ışık kaynaklarının ortak arayüzü (Light) ve örnek sonucu (LightSample).
// Path tracer her yüzey noktasında bir ışık seçip sampleLi ile ona doğru bir yön örnekler
// (next-event estimation, NEE). Tahminci: f · Li · |cos θ| / pdf. Bu yüzden pdf'in KATI AÇI
// (solid angle, sr⁻¹) cinsinden olması şart; alan ışıkları kendi alan pdf'lerini çevirip verir.
#pragma once

/// @file light.h
/// @brief Abstract Light base class and LightSample structure in PhotonEngine.

#include "core/color/spectrum.h"
#include "core/math/vec.h"
#include "geometry/surface_interaction.h"
#include "lights/light_bounds.h"

#include <cstdint>
#include <string>
#include <vector>

namespace photon {

/// Işık bağlama (Light Linking & Shadow Linking) kuralı: bir ışığın hangi sahne düğümlerini
/// aydınlatacağı ve hangi düğümlerin o ışıktan gölge düşüreceği.
struct LightLinkSet {
    enum class Mode : uint8_t { All = 0, Include = 1, Exclude = 2 };
    Mode mode = Mode::All;
    std::vector<uint64_t> nodeUids;
    Mode shadowMode = Mode::All;
    std::vector<uint64_t> shadowNodeUids;

    bool isDefault() const { return mode == Mode::All && shadowMode == Mode::All; }
    bool operator==(const LightLinkSet&) const = default;
};

/// @brief Result of sampling a light source from a shading point.
struct LightSample {
    Vec3f wi;          ///< Incident direction from shading point to light source (normalized)
    Color3f Li;        ///< Radiance arriving from the light source at the shading point
    float pdf = 0.0f;  ///< PDF with respect to solid angle
    float distance = 0.0f; ///< Distance from shading point to light source (infinity for directional lights)
    Vec3f lightNormal{0.0f}; ///< Alan/şekil ışığı yüzey normali (MNEE alan ölçüsü için; delta ışıkta 0)
    bool twoSided = true;    ///< Alan/şekil ışığı iki yüzlü mü (MNEE görünürlük kontrolü için)

    bool isValid() const { return pdf > 0.0f && !Li.isBlack(); }
};

/// @brief Abstract interface for all light sources.
class Light {
public:
    virtual ~Light() = default;

    /// @brief Sample the light source from a shading point.
    ///
    /// @param[in] si Shading point details.
    /// @param[in] sample 2D random sample in [0, 1)².
    /// @return The light sample.
    virtual LightSample sampleLi(const SurfaceInteraction& si, const Vec2f& sample) const = 0;

    /// @brief Return true if this light is a delta distribution (point, directional).
    /// Delta lights cannot be intersected by rays directly, and require special handling in MIS.
    /// Delta ışık (nokta/yönlü) sıfır alan kaplar: rastgele bir ışının ona çarpma olasılığı 0,
    /// ancak sampleLi ile bulunabilir. pdf = 1 bir yoğunluk değil "olasılık kütlesi"dir; BSDF
    /// örneklemesi bu ışığı asla bulamayacağı için MIS uygulanmaz, NEE katkısı tam ağırlık alır.
    virtual bool isDelta() const = 0;

    /// @brief Approximate total power emitted by the light source.
    virtual Color3f power() const = 0;

    /// p noktasına (gölgeleme normali n) bu ışıktan gelen ışınımın kaba tahmini; gölge
    /// hesaba katılmaz. Integratör ışık seçme olasılığını buna orantılı yapar (yakındaki
    /// güçlü softbox'a çok, arkada kalan kontur ışığına az örnek). Kesinlik gerekmez:
    /// seçim olasılığına düzgün bir taban eklendiği için tahmin yalnız gürültüyü etkiler.
    virtual float importance(const Vec3f& /*p*/, const Vec3f& /*n*/) const { return 1.0f; }

    /// Bir BSDF ışını bu ışığın geometrisine @p hit noktasında çarptığında, @p ref'ten
    /// sampleLi'nin aynı noktayı üretme pdf'i (katı açı). MIS ağırlığı için.
    virtual float pdfLiHit(const Vec3f& /*ref*/, const SurfaceInteraction& /*hit*/) const { return 0.0f; }

    /// Işık BVH'si için uzaysal/yönsel sınırlar. Sonsuz uzaktaki ışıklar (ortam, güneş/yönlü)
    /// sınırsızdır ve false döner; onlar BVH'nin dışında ayrıca seçilir.
    virtual bool bounds(LightBounds& /*out*/) const { return false; }

    /// Işık bağlama ve gölge bağlama kümesi (varsayılan: tüm nesneler).
    void setLightLink(LightLinkSet link) { m_lightLink = std::move(link); }
    const LightLinkSet& lightLink() const { return m_lightLink; }

    /// EXR ışık grubu adı (boş = varsayılan grup; doluysa LG_<ad> katmanına yazılır).
    void setLightGroup(std::string group) { m_lightGroup = std::move(group); }
    const std::string& lightGroup() const { return m_lightGroup; }

private:
    LightLinkSet m_lightLink;
    std::string m_lightGroup;
};

/// Alıcı tarafı kosinüsü: ışık normalin arkasındaysa bile küçük bir pay bırakılır
/// (geçirgen yüzeyler, büyük ışığın görünen kenarı).
inline float receiverCosine(const Vec3f& n, const Vec3f& toLight) {
    const float c = n.dot(toLight);
    return c > 0.05f ? c : 0.05f;
}

} // namespace photon
