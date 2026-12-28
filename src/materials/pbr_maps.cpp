// pbr_maps.cpp — Kanal ayırma ve yükseklikten normal üretme.
#include "materials/pbr_maps.h"

#include "core/math/vec.h"

namespace photon {

namespace {
constexpr const char* kChannelKeys[kMapChannelCount] = {"auto", "r", "g", "b", "a", "gray"};

float pick(const Color3f& c, MapChannel ch) {
    switch (ch) {
        case MapChannel::G: return c.g;
        case MapChannel::B: return c.b;
        case MapChannel::Gray: return (c.r + c.g + c.b) / 3.0f;
        default: return c.r;
    }
}

int wrap(int i, int n) { return (i % n + n) % n; }

} // namespace

const char* mapChannelKey(MapChannel c) { return kChannelKeys[static_cast<int>(c)]; }

MapChannel mapChannelFromKey(const std::string& key) {
    for (int i = 0; i < kMapChannelCount; ++i)
        if (key == kChannelKeys[i]) return static_cast<MapChannel>(i);
    return MapChannel::Auto;
}

Image extractChannel(const Image& src, MapChannel channel, bool invert) {
    const int w = src.width(), h = src.height();
    auto value = [&](int x, int y) {
        const float v = pick(src.getPixel(x, y), channel);
        return invert ? 1.0f - v : v;
    };
    if (!src.isCompact8()) {
        Image out(w, h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) out.setPixel(x, y, Color3f(value(x, y)));
        return out;
    }
    std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
    size_t i = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x, i += 3)
            px[i] = px[i + 1] = px[i + 2] = static_cast<uint8_t>(std::lround(std::clamp(value(x, y), 0.0f, 1.0f) * 255.0f));
    return Image::createCompact8(w, h, px.data(), Image::StorageFormat::U8Linear);
}

Image heightToNormal(const Image& height) {
    const int w = height.width(), h = height.height();
    constexpr float kAmplitude = 0.02f; // karo boyuna göre siyah–beyaz yükseklik farkı
    auto at = [&](int x, int y) { return height.getPixel(wrap(x, w), wrap(y, h)).r; };
    std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
    size_t i = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x, i += 3) {
            // Sobel: 8 bit yükseklikteki basamakları komşu satırlarla yumuşatır.
            const float dx = (at(x + 1, y - 1) + 2.0f * at(x + 1, y) + at(x + 1, y + 1) - at(x - 1, y - 1) - 2.0f * at(x - 1, y) - at(x - 1, y + 1)) / 8.0f;
            const float dy = (at(x - 1, y + 1) + 2.0f * at(x, y + 1) + at(x + 1, y + 1) - at(x - 1, y - 1) - 2.0f * at(x, y - 1) - at(x + 1, y - 1)) / 8.0f;
            // Görüntüde y aşağı artar; OpenGL yeşili yukarı bakar: +dy eğimi normali yukarı yatırır.
            const Vec3f n = Vec3f(-dx * static_cast<float>(w) * kAmplitude, dy * static_cast<float>(h) * kAmplitude, 1.0f).normalized();
            const float c[3] = {n.x, n.y, n.z};
            for (int k = 0; k < 3; ++k) px[i + static_cast<size_t>(k)] = static_cast<uint8_t>(std::lround((c[k] * 0.5f + 0.5f) * 255.0f));
        }
    return Image::createCompact8(w, h, px.data(), Image::StorageFormat::U8Linear);
}

} // namespace photon
