// histogram.h — Ekrandaki (ton eşlenmiş, sRGB) görüntünün parlaklık dağılımı ve kırpılma ölçüsü.
#pragma once

#include "core/image/image.h"
#include "core/image/tone_mapping.h"

#include <array>
#include <cstdint>

namespace photon {

/// Kırpılma eşikleri (0-1, ekran değeri): bunun üstü beyaza, altı siyaha dayanmış sayılır.
/// Ekran gölgelendiricisindeki (raster_view.cpp) işaretleme aynı değerleri kullanır.
constexpr float kClipHigh = 253.5f / 255.0f;
constexpr float kClipLow = 1.5f / 255.0f;

struct ImageHistogram {
    static constexpr int kBins = 256;
    std::array<uint32_t, kBins> r{}, g{}, b{}, luma{};
    uint64_t pixels = 0;     ///< sayılan piksel
    uint64_t highlights = 0; ///< en az bir kanalı beyaza dayanan
    uint64_t shadows = 0;    ///< bütün kanalları siyaha dayanan

    float highlightRatio() const { return pixels ? static_cast<float>(static_cast<double>(highlights) / static_cast<double>(pixels)) : 0.0f; }
    float shadowRatio() const { return pixels ? static_cast<float>(static_cast<double>(shadows) / static_cast<double>(pixels)) : 0.0f; }
    /// Parlaklığın @p fraction (0-1) yüzdeliğinin düştüğü kutu; 0.5 = ortanca.
    int percentile(float fraction) const;
};

/// @p hdr doğrusal görüntü, @p tmo ve @p ev ekranla aynı dönüşüm. @p alpha verilirse (önceden çarpılmış
/// renk, kapsama r kanalında) tümüyle saydam pikseller sayılmaz. Büyük görüntüde pikseller eşit
/// aralıklı atlanır: en çok yaklaşık @p maxSamples piksel okunur.
ImageHistogram computeHistogram(const Image& hdr, const Image* alpha, ToneMapOperator tmo, float ev,
                                int maxSamples = 400000);

} // namespace photon
