// pbr_maps.h — PBR iş akışları: dokuların nasıl okunacağı (kanal, aralık, normal biçimi), Specular/Glossiness
// ve taban dışındaki haritalar (AO, kabartma, vernik, geçirgenlik...). DisneyMaterial ve MaterialPreset aynı
// yapıyı taşır; CPU, Vulkan ve gerçek zamanlı görünüm aynı değerleri okur.
#pragma once

#include "core/color/spectrum.h"
#include "core/image/image.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>

namespace photon {

/// Paketli dokuda okunacak kanal. Auto: yuvanın alışılmış kanalı (glTF/ORM: R AO, G pürüzlülük, B metalik;
/// öteki yuvalarda R, opaklıkta alfa ya da gri).
enum class MapChannel : uint8_t { Auto, R, G, B, A, Gray };
inline constexpr int kMapChannelCount = 6;
const char* mapChannelKey(MapChannel c);              ///< JSON: "auto", "r", "g", "b", "a", "gray"
MapChannel mapChannelFromKey(const std::string& key); ///< bilinmeyen → Auto

/// Tek değerli harita: malzemedeki kaydırıcıyla çarpılır.
struct ScalarMap {
    std::string path;
    MapChannel channel = MapChannel::Auto;
    bool invert = false; ///< 1 − değer (parlaklık → pürüzlülük, boşluk → AO)
    bool operator==(const ScalarMap&) const = default;
};

/// Kir ve kenar aşınması (V-Ray "Dirt", Corona "Ambient occlusion" karşılığı): malzemenin üstünde opak bir katman.
/// Kir köşelerde, temas yerlerinde ve oluklarda birikir; aşınma dışbükey kenarlarda alttaki yüzeyi açar. İsabet
/// başına rastgele seçilir (ağırlık = kapsama), komşuluk kısa ışınlarla ölçülür: UV ya da pişirme gerekmez.
struct SurfaceDirt {
    Color3f color{0.11f, 0.085f, 0.06f};
    float amount = 0.0f;      ///< 0 = kapalı
    float roughness = 0.85f;
    float radius = 0.02f;     ///< köşenin etki uzaklığı (sahne birimi); 0 = komşuluğa bakma, yalnız maske
    float settle = 0.0f;      ///< 1 = yalnız yukarı bakan yüzeyler (çöken toz)

    Color3f wearColor{0.75f, 0.72f, 0.68f};
    float wearAmount = 0.0f;  ///< 0 = kapalı
    float wearRoughness = 0.35f;
    float wearRadius = 0.003f;
    float wearMetallic = 1.0f;

    bool any() const { return amount > 0.0f || wearAmount > 0.0f; }
    bool operator==(const SurfaceDirt&) const = default;
};

struct PbrMaps {
    // ── Taban haritalarının okunuşu ──
    Color3f tint{1.0f};                                ///< taban rengi dokusuyla çarpılır
    MapChannel roughnessChannel = MapChannel::Auto;
    MapChannel metalnessChannel = MapChannel::Auto;
    MapChannel opacityChannel = MapChannel::Auto;
    float roughnessMin = 0.0f, roughnessMax = 1.0f;    ///< dokudaki 0..1 bu aralığa taşınır; min > max = parlaklık haritası
    float metalnessMin = 0.0f, metalnessMax = 1.0f;
    float normalStrength = 1.0f;
    bool normalDirectX = false;                        ///< yeşil kanal aşağı bakar (Unreal, 3ds Max); kapalı = OpenGL

    // ── Specular/Glossiness ──
    /// Açıkken taban rengi difüz renktir, metalik kullanılmaz; yansıma rengi aşağıdan gelir. Parlaklık,
    /// pürüzlülük yuvasında ters aralıkla (1 → 0) okunur.
    bool specGloss = false;
    Color3f specularFactor{0.04f};                     ///< doğrusal F0; harita varsa onunla çarpılır
    std::string specularColorMap;                      ///< sRGB

    // ── Yüzey ayrıntısı ──
    ScalarMap bump;                                    ///< yükseklik (gri); yüklenirken normale çevrilir
    float bumpStrength = 1.0f;
    ScalarMap ao;                                      ///< ortam gölgesi, taban rengini karartır
    float aoStrength = 1.0f;

    // ── Katmanlar ──
    ScalarMap coat, coatRoughness, transmission, specular, subsurface, anisotropy;
    std::string sheenColorMap;                         ///< sRGB; kumaş rengiyle çarpılır
    SurfaceDirt dirt;
    ScalarMap dirtMask;                                ///< kirin miktarıyla çarpılır (parmak izi, leke, toz)

    bool operator==(const PbrMaps&) const = default;
};

/// PbrMaps yollarının yüklü hâli.
struct PbrImages {
    std::shared_ptr<const Image> specularColor, bumpNormal, ao, coat, coatRoughness, transmission, specular, subsurface,
        anisotropy, sheenColor, dirtMask;
    bool any() const {
        return bumpNormal || ao || coat || coatRoughness || transmission || specular || subsurface || anisotropy || sheenColor;
    }
};

/// Görüntünün seçilen kanalını gri 8 bit (kaynak kayan noktalıysa kayan noktalı) görüntüye çıkarır. Alfa bu
/// sınıfta taşınmaz; A kanalı dosyadan okunur (bkz. DisneyMaterial::loadMap).
Image extractChannel(const Image& src, MapChannel channel, bool invert);

/// Yükseklik görüntüsü → teğet uzayı normal haritası (OpenGL yönü). Eğim fiziksel yüksekliğe değil karoya
/// göredir: 1 gücünde siyah–beyaz fark, karonun %2'si kadar yüksekliktir; çözünürlük değişince görünüm değişmez.
Image heightToNormal(const Image& height);

/// Difüz + yansıma rengi → taban rengi + metal payı (Khronos'un KHR_materials_pbrSpecularGlossiness dönüştürücüsü).
/// GLSL eşi: pathtracer_common.glsl ve raster_view.cpp içindeki specGlossToMetalRough.
inline void specGlossToMetalRough(const Color3f& diffuse, const Color3f& specular, Color3f& base, float& metallic) {
    constexpr float kDielectric = 0.04f;
    auto perceived = [](const Color3f& c) { return std::sqrt(0.299f * c.r * c.r + 0.587f * c.g * c.g + 0.114f * c.b * c.b); };
    const float specStrength = std::max({specular.r, specular.g, specular.b});
    const float oneMinusSpec = 1.0f - specStrength;
    const float d = perceived(diffuse), s = perceived(specular);
    metallic = 0.0f;
    if (s >= kDielectric) {
        const float a = kDielectric;
        const float b = d * oneMinusSpec / (1.0f - kDielectric) + s - 2.0f * kDielectric;
        const float c = kDielectric - s;
        const float disc = std::max(b * b - 4.0f * a * c, 0.0f);
        metallic = std::clamp((-b + std::sqrt(disc)) / (2.0f * a), 0.0f, 1.0f);
    }
    const Color3f fromDiffuse = diffuse * (oneMinusSpec / (1.0f - kDielectric) / std::max(1.0f - metallic, 1e-4f));
    const Color3f fromSpec = (specular - Color3f(kDielectric * (1.0f - metallic))) / std::max(metallic, 1e-4f);
    const float t = metallic * metallic;
    base = (fromDiffuse * (1.0f - t) + fromSpec * t).clamp(0.0f, 1.0f);
}

} // namespace photon
