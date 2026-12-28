// histogram.cpp — Ekran görüntüsünün histogramı.
#include "core/image/histogram.h"

#include "core/color/transfer.h"

#include <algorithm>
#include <cmath>

namespace photon {

int ImageHistogram::percentile(float fraction) const {
    const double want = std::clamp(static_cast<double>(fraction), 0.0, 1.0) * static_cast<double>(pixels);
    uint64_t sum = 0;
    for (int i = 0; i < kBins; ++i) {
        sum += luma[static_cast<size_t>(i)];
        if (sum > 0 && static_cast<double>(sum) >= want) return i;
    }
    return kBins - 1;
}

ImageHistogram computeHistogram(const Image& hdr, const Image* alpha, ToneMapOperator tmo, float ev, int maxSamples) {
    ImageHistogram h;
    const int w = hdr.width(), ht = hdr.height();
    if (w <= 0 || ht <= 0) return h;
    if (alpha && (alpha->width() != w || alpha->height() != ht)) alpha = nullptr;
    // Adım iki eksende eşit: seyreltilmiş ızgara görüntünün oranını korur.
    const double ratio = static_cast<double>(w) * static_cast<double>(ht) / std::max(1, maxSamples);
    const int step = std::max(1, static_cast<int>(std::ceil(std::sqrt(ratio))));
    const auto bin = [](float v) { return static_cast<size_t>(std::clamp(static_cast<int>(v * 255.0f + 0.5f), 0, 255)); };
    for (int y = step / 2; y < ht; y += step) {
        for (int x = step / 2; x < w; x += step) {
            Color3f c = hdr.getPixel(x, y);
            if (alpha) {
                const float a = alpha->getPixel(x, y).r;
                if (a <= 1e-4f) continue;
                c = c / std::min(a, 1.0f);
            }
            const Color3f d = toneMap(c, tmo, ev);
            ++h.r[bin(d.r)];
            ++h.g[bin(d.g)];
            ++h.b[bin(d.b)];
            ++h.luma[bin(0.2126f * d.r + 0.7152f * d.g + 0.0722f * d.b)];
            ++h.pixels;
            if (std::max({d.r, d.g, d.b}) >= kClipHigh) ++h.highlights;
            if (std::max({d.r, d.g, d.b}) <= kClipLow) ++h.shadows;
        }
    }
    return h;
}

} // namespace photon
