// label.cpp — Etiket görüntüsü yükleme ve nesne uzayındaki etiket ekseni. Bkz. label.h.
#include "materials/label.h"

#include "core/image/image_io.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace photon {

namespace {

constexpr float kDegToRad = 3.14159265358979f / 180.0f;

/// Tam saydam piksellere opak komşularının ortalama rengini yayar (birkaç geçiş); kalanlar opak
/// piksellerin ortalamasını alır. Alfa değişmez; yalnız görünmeyen piksellerin rengi.
void padTransparentColors(std::vector<uint8_t>& rgba, int w, int h) {
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<uint8_t> known(n);
    double sum[3] = {0, 0, 0};
    size_t opaque = 0;
    for (size_t i = 0; i < n; ++i) {
        known[i] = rgba[i * 4 + 3] > 0 ? 1 : 0;
        if (!known[i]) continue;
        for (int c = 0; c < 3; ++c) sum[c] += rgba[i * 4 + c];
        ++opaque;
    }
    if (opaque == 0 || opaque == n) return;
    std::vector<uint8_t> next;
    for (int pass = 0; pass < 16; ++pass) {
        next = known;
        bool changed = false;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
                if (known[i]) continue;
                int acc[3] = {0, 0, 0}, cnt = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx, yy = y + dy;
                        if ((dx == 0 && dy == 0) || xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                        const size_t j = static_cast<size_t>(yy) * static_cast<size_t>(w) + static_cast<size_t>(xx);
                        if (!known[j]) continue;
                        for (int c = 0; c < 3; ++c) acc[c] += rgba[j * 4 + c];
                        ++cnt;
                    }
                if (cnt == 0) continue;
                for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = static_cast<uint8_t>((acc[c] + cnt / 2) / cnt);
                next[i] = 1;
                changed = true;
            }
        known.swap(next);
        if (!changed) break;
    }
    for (size_t i = 0; i < n; ++i)
        if (!known[i])
            for (int c = 0; c < 3; ++c) rgba[i * 4 + c] = static_cast<uint8_t>(sum[c] / static_cast<double>(opaque) + 0.5);
}

} // namespace

std::shared_ptr<const LabelImage> loadLabelImage(const std::string& path) {
    if (path.empty()) return nullptr;
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
    if (!loadRGBA8(path, rgba, w, h) || w <= 0 || h <= 0) return nullptr;
    auto out = std::make_shared<LabelImage>();
    out->width = w;
    out->height = h;
    if (auto a = alphaImageFromRGBA8(rgba.data(), w, h)) out->alpha = std::make_shared<Image>(std::move(*a));
    if (out->alpha) padTransparentColors(rgba, w, h);
    std::vector<uint8_t> rgb(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
    for (size_t i = 0, n = static_cast<size_t>(w) * static_cast<size_t>(h); i < n; ++i)
        for (int c = 0; c < 3; ++c) rgb[i * 3 + static_cast<size_t>(c)] = rgba[i * 4 + static_cast<size_t>(c)];
    out->color = std::make_shared<Image>(Image::createCompact8(w, h, rgb.data(), Image::StorageFormat::U8Srgb));
    out->color->buildMipmaps();
    return out;
}

bool Label::loadImage(const std::string& path) {
    image = path;
    pixels = loadLabelImage(path);
    return pixels != nullptr;
}

float Label::aspect() const {
    if (!pixels || pixels->width <= 0) return 1.0f;
    return static_cast<float>(pixels->height) / static_cast<float>(pixels->width);
}

float Label::effectiveDepth() const {
    if (depth > 0.0f) return depth;
    return 0.5f * std::max(width, height());
}

void Label::frame(Vec3f& right, Vec3f& upAxis, Vec3f& n) const {
    n = normal.lengthSquared() > 0.0f ? normal.normalized() : Vec3f(0.0f, 0.0f, 1.0f);
    // Yukarı yön normale paralelse (tepeden bakan etiket) dünyanın başka bir eksenini dene.
    Vec3f u = up - n * up.dot(n);
    if (u.lengthSquared() < 1e-8f) {
        const Vec3f alt = std::abs(n.z) < 0.9f ? Vec3f(0.0f, 0.0f, 1.0f) : Vec3f(1.0f, 0.0f, 0.0f);
        u = alt - n * alt.dot(n);
    }
    u = u.normalized();
    const Vec3f r = u.cross(n); // görüntünün sağı (normale bakan gözlemci için)
    const float a = rotation * kDegToRad;
    const float c = std::cos(a), s = std::sin(a);
    right = r * c + u * s;
    upAxis = n.cross(right);
}

} // namespace photon
