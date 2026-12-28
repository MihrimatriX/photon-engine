// quality_preset.h — Son render'ın dört kalite basamağı. Sayılar elle değiştirilince "Özel" olur.
#pragma once

#include "engine/render_settings.h"

#include <array>
#include <cmath>

namespace photon {

struct QualityPreset {
    const char* name;
    const char* hint;
    int spp;
    int maxBounces;
    bool adaptive;          ///< temizlenen pikseller erken durur (yalnız CPU)
    float noiseThreshold;
};

inline constexpr std::array<QualityPreset, 4> kQualityPresets = {{
    {"Taslak", "Kadraj ve ışığa hızlı bakış", 32, 4, false, 0.02f},
    {"Standart", "Çoğu ürün görseli", 256, 8, false, 0.02f},
    {"Yüksek", "Baskı, cam ve iç mekân", 1024, 12, true, 0.015f},
    {"En yüksek", "Kostikler ve çok az gürültü", 4096, 16, true, 0.007f},
}};

/// Ayarlar hangi basamağa uyuyor? -1 = özel. Uyarlamalı örnekleme kapalıyken eşiğe bakılmaz.
inline int findQualityPreset(const RenderSettings& rs, int spp) {
    for (int i = 0; i < static_cast<int>(kQualityPresets.size()); ++i) {
        const QualityPreset& q = kQualityPresets[static_cast<size_t>(i)];
        if (q.spp == spp && q.maxBounces == rs.maxBounces && q.adaptive == rs.adaptiveSampling &&
            (!q.adaptive || std::abs(q.noiseThreshold - rs.noiseThreshold) < 1e-5f))
            return i;
    }
    return -1;
}

inline void applyQualityPreset(int index, RenderSettings& rs, int& spp) {
    if (index < 0 || index >= static_cast<int>(kQualityPresets.size())) return;
    const QualityPreset& q = kQualityPresets[static_cast<size_t>(index)];
    spp = q.spp;
    rs.maxBounces = q.maxBounces;
    rs.adaptiveSampling = q.adaptive;
    rs.noiseThreshold = q.noiseThreshold;
}

} // namespace photon
