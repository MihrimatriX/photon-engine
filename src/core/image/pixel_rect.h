// pixel_rect.h — Görüntü içinde piksel dikdörtgeni ve onunla çalışan küçük yardımcılar (bölge render).
#pragma once

#include "core/image/image.h"

#include <algorithm>
#include <cmath>

namespace photon {

/// Sol üst köşe (x, y), boyut w × h; satır 0 üsttedir.
struct PixelRect {
    int x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w <= 0 || h <= 0; }
    bool operator==(const PixelRect&) const = default;
};

/// @p src'yi @p dst'nin (x, y) köşesine kopyalar; taşan kısım atılır.
inline void pasteImage(Image& dst, const Image& src, int x, int y) {
    const int x0 = std::max(0, x), x1 = std::min(dst.width(), x + src.width());
    for (int yy = std::max(0, y); yy < std::min(dst.height(), y + src.height()); ++yy)
        for (int xx = x0; xx < x1; ++xx) dst.setPixel(xx, yy, src.getPixel(xx - x, yy - y));
}

/// Çift doğrusal yeniden boyutlandırma (kenarlar uzatılır, sarmaz).
inline Image resizeImage(const Image& src, int w, int h) {
    Image out(w, h);
    if (src.width() <= 0 || src.height() <= 0) return out;
    const float sx = static_cast<float>(src.width()) / static_cast<float>(w);
    const float sy = static_cast<float>(src.height()) / static_cast<float>(h);
    for (int y = 0; y < h; ++y) {
        const float fy = std::clamp((static_cast<float>(y) + 0.5f) * sy - 0.5f, 0.0f, static_cast<float>(src.height() - 1));
        const int y0 = static_cast<int>(fy), y1 = std::min(y0 + 1, src.height() - 1);
        const float ty = fy - static_cast<float>(y0);
        for (int x = 0; x < w; ++x) {
            const float fx = std::clamp((static_cast<float>(x) + 0.5f) * sx - 0.5f, 0.0f, static_cast<float>(src.width() - 1));
            const int x0 = static_cast<int>(fx), x1 = std::min(x0 + 1, src.width() - 1);
            const float tx = fx - static_cast<float>(x0);
            const Color3f top = src.getPixel(x0, y0) * (1.0f - tx) + src.getPixel(x1, y0) * tx;
            const Color3f bottom = src.getPixel(x0, y1) * (1.0f - tx) + src.getPixel(x1, y1) * tx;
            out.setPixel(x, y, top * (1.0f - ty) + bottom * ty);
        }
    }
    return out;
}

} // namespace photon
