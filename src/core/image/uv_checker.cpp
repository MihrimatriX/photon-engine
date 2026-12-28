// uv_checker.cpp — UV kontrol deseninin çizimi (bkz. uv_checker.h).
#include "core/image/uv_checker.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace photon {

namespace {

// 5×7 bit eşlem harfler; her satır soldan sağa 5 bit.
constexpr uint8_t kLetters[8][7] = {
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // A
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}, // B
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}, // C
    {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}, // D
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}, // E
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}, // F
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}, // G
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}, // H
};
constexpr uint8_t kDigits[8][7] = {
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}, // 1
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}, // 2
    {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}, // 3
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}, // 4
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}, // 5
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}, // 6
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}, // 7
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}, // 8
};

} // namespace

std::shared_ptr<Image> makeUvChecker(int size) {
    size = std::clamp(size, 64, 4096);
    const int cell = size / 8;
    size = cell * 8;
    std::vector<uint8_t> px(static_cast<size_t>(size) * static_cast<size_t>(size) * 3);
    const int glyph = std::max(1, cell / 16); // harfin bir noktası
    const int border = std::max(1, cell / 24);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            const int cx = x / cell, cy = y / cell, lx = x % cell, ly = y % cell;
            // Ton sütuna göre döner, açıklık satıra göre: her karenin rengi kendine özgü.
            const float h = static_cast<float>(cx) / 8.0f * 6.0f;
            const bool light = ((cx + cy) & 1) == 0;
            const float v = light ? 0.86f : 0.56f, s = (light ? 0.22f : 0.42f) + 0.03f * static_cast<float>(cy);
            auto channel = [&](float shift) {
                const float k = std::fmod(shift + h, 6.0f);
                return v * (1.0f - s * std::clamp(std::min(k, 4.0f - k), 0.0f, 1.0f));
            };
            float c[3] = {channel(5.0f), channel(3.0f), channel(1.0f)};
            const auto dot = [&](const uint8_t (&g)[7], int ox) {
                const int gx = (lx - ox) / glyph, gy = (ly - (cell - 7 * glyph) / 2) / glyph;
                return lx >= ox && ly >= (cell - 7 * glyph) / 2 && gx < 5 && gy < 7 && ((g[gy] >> (4 - gx)) & 1);
            };
            const int left = (cell - 11 * glyph) / 2;
            if (dot(kLetters[cx], left) || dot(kDigits[cy], left + 6 * glyph))
                for (float& f : c) f = light ? 0.12f : 0.97f;
            const int e = std::min({x, y, size - 1 - x, size - 1 - y});
            if (e < border * 2) c[0] = 1.0f, c[1] = 0.45f, c[2] = 0.1f; // karonun sınırı
            for (int k = 0; k < 3; ++k)
                px[(static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 3 + static_cast<size_t>(k)] =
                    static_cast<uint8_t>(std::lround(c[k] * 255.0f));
        }
    return std::make_shared<Image>(Image::createCompact8(size, size, px.data(), Image::StorageFormat::U8Srgb));
}

} // namespace photon
