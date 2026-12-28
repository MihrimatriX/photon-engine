// render_region.h — Bölge render'ın dikdörtgeni.
//
// Kamera dikey görüş açısını korur: ekran ile son render'ın en-boy oranı farklı olsa da yükseklikleri
// ortaktır. Bu yüzden bölge, yüksekliği 1 olan bir düzlemde saklanır: x merkezden sağa (birim: kare
// yüksekliği), y üstten aşağı. Ekranda çizilen bölge çıktıda aynı nesneleri gösterir.
#pragma once

#include "core/image/pixel_rect.h"

namespace photon {

struct RenderRegion {
    bool on = false;
    float x0 = -0.25f, y0 = 0.25f, x1 = 0.25f, y1 = 0.75f;
    bool operator==(const RenderRegion&) const = default;
};

/// Kare w × h pikselken bölgenin pikselleri, kareye kırpılmış. Bölge kapalıysa, karenin dışındaysa ya
/// da 8 pikselden darsa boş döner (tam kare render edilir).
inline PixelRect regionPixels(const RenderRegion& r, int w, int h) {
    if (!r.on || w <= 0 || h <= 0) return {};
    const float fw = static_cast<float>(w), fh = static_cast<float>(h);
    const int x0 = std::clamp(static_cast<int>(std::lround(fw * 0.5f + r.x0 * fh)), 0, w);
    const int x1 = std::clamp(static_cast<int>(std::lround(fw * 0.5f + r.x1 * fh)), 0, w);
    const int y0 = std::clamp(static_cast<int>(std::lround(r.y0 * fh)), 0, h);
    const int y1 = std::clamp(static_cast<int>(std::lround(r.y1 * fh)), 0, h);
    if (x1 - x0 < 8 || y1 - y0 < 8) return {};
    return {x0, y0, x1 - x0, y1 - y0};
}

} // namespace photon
