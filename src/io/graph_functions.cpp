// graph_functions.cpp — Döşenebilir desenler ve renk işlemleri. Bütün ızgaralar tam sayı adımlıdır ve hücre
// numaraları karo boyunca sarılır; rastgelelik hücre numarasından gelir, çözünürlükten ve sıradan bağımsızdır.
#include "io/graph_functions.h"

#include "core/math/constants.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace photon::mtlx {

namespace {

uint32_t hash(int x, int y, int seed) {
    uint32_t v = static_cast<uint32_t>(x) * 0x8da6b343u ^ static_cast<uint32_t>(y) * 0xd8163841u ^ static_cast<uint32_t>(seed) * 0xcb1ab31fu;
    v ^= v >> 16;
    v *= 0x7feb352du;
    v ^= v >> 15;
    v *= 0x846ca68bu;
    return v ^ (v >> 16);
}
float unit(uint32_t h) { return static_cast<float>(h >> 8) * (1.0f / 16777216.0f); } // [0, 1)
float rnd(int x, int y, int seed) { return unit(hash(x, y, seed)); }

int wrap(int i, int n) { return ((i % n) + n) % n; }
int count1(float v, int most = 4096) { return std::clamp(static_cast<int>(std::lround(std::isfinite(v) ? v : 1.0f)), 1, most); }
int seedOf(float v) { return static_cast<int>(std::lround(std::clamp(std::isfinite(v) ? v : 0.0f, -1e6f, 1e6f))); }
float sat(float v) { return std::clamp(v, 0.0f, 1.0f); }
/// hi <= lo: basamak.
float smooth(float lo, float hi, float x) {
    if (hi - lo < 1e-7f) return x >= hi ? 1.0f : 0.0f;
    const float t = sat((x - lo) / (hi - lo));
    return t * t * (3.0f - 2.0f * t);
}
float mixf(float a, float b, float t) { return a + (b - a) * t; }

/// Karoda px × py ızgara adımıyla tekrarlanan Perlin gürültüsü, yaklaşık [-1, 1].
float perlin(float x, float y, int px, int py, int seed) {
    static constexpr float kDirs[16][2] = {{1, 0}, {0.92388f, 0.38268f}, {0.70711f, 0.70711f}, {0.38268f, 0.92388f},
                                           {0, 1}, {-0.38268f, 0.92388f}, {-0.70711f, 0.70711f}, {-0.92388f, 0.38268f},
                                           {-1, 0}, {-0.92388f, -0.38268f}, {-0.70711f, -0.70711f}, {-0.38268f, -0.92388f},
                                           {0, -1}, {0.38268f, -0.92388f}, {0.70711f, -0.70711f}, {0.92388f, -0.38268f}};
    const float fx = std::floor(x), fy = std::floor(y), tx = x - fx, ty = y - fy;
    const int ix = static_cast<int>(fx), iy = static_cast<int>(fy);
    auto corner = [&](int dx, int dy) {
        const float* d = kDirs[hash(wrap(ix + dx, px), wrap(iy + dy, py), seed) & 15u];
        return d[0] * (tx - static_cast<float>(dx)) + d[1] * (ty - static_cast<float>(dy));
    };
    auto fade = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float u = fade(tx), v = fade(ty);
    return 1.41421f * mixf(mixf(corner(0, 0), corner(1, 0), u), mixf(corner(0, 1), corner(1, 1), u), v);
}

Value noise(const Value* in) {
    const int sx = count1(in[1][0]), sy = count1(in[2][0]), octaves = std::clamp(count1(in[3][0]), 1, 10), seed = seedOf(in[6][0]), kind = count1(in[7][0] + 1.0f) - 1;
    const float gain = std::clamp(in[4][0], 0.0f, 1.0f), warp = in[5][0];
    float x = in[0][0] * static_cast<float>(sx), y = in[0][1] * static_cast<float>(sy);
    if (warp != 0.0f) {
        const float wx = perlin(x, y, sx, sy, seed + 7919), wy = perlin(x, y, sx, sy, seed + 104729);
        x += warp * wx;
        y += warp * wy;
    }
    float sum = 0.0f, norm = 0.0f, amp = 1.0f;
    int px = sx, py = sy;
    for (int o = 0; o < octaves; ++o) {
        float n = perlin(x, y, px, py, seed + o * 131);
        if (kind == 1) n = std::abs(n) * 2.0f - 1.0f;
        else if (kind == 2) n = 1.0f - 2.0f * std::sqrt(std::abs(n));
        sum += amp * n;
        norm += amp;
        amp *= gain;
        x *= 2.0f;
        y *= 2.0f;
        px *= 2;
        py *= 2;
        if (px > (1 << 20) || py > (1 << 20)) break;
    }
    // Oktavların toplamı ortada yığılır: orta bölge aralığa yayılır, uçlar kırpılır.
    return Value::splat(sat(0.5f + 0.75f * sum / std::max(norm, 1e-6f)));
}

Value cells(const Value* in) {
    const int n = count1(in[1][0]), seed = seedOf(in[3][0]);
    const float jitter = sat(in[2][0]);
    const float x = in[0][0] * static_cast<float>(n), y = in[0][1] * static_cast<float>(n);
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
    auto point = [&](int cx, int cy, float& px, float& py) {
        const int wx = wrap(cx, n), wy = wrap(cy, n);
        px = static_cast<float>(cx) + 0.5f + jitter * (rnd(wx, wy, seed) - 0.5f);
        py = static_cast<float>(cy) + 0.5f + jitter * (rnd(wx, wy, seed + 5113) - 0.5f);
    };
    float best = 1e9f, bx = 0.0f, by = 0.0f;
    int cx = ix, cy = iy;
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            float px, py;
            point(ix + i, iy + j, px, py);
            const float d = (px - x) * (px - x) + (py - y) * (py - y);
            if (d < best) best = d, bx = px, by = py, cx = ix + i, cy = iy + j;
        }
    float edge = 1e9f; // en yakın iki merkezin orta dikmesine uzaklık
    for (int j = -2; j <= 2; ++j)
        for (int i = -2; i <= 2; ++i) {
            if (cx + i == cx && cy + j == cy) continue;
            float px, py;
            point(cx + i, cy + j, px, py);
            const float dx = px - bx, dy = py - by, len = std::sqrt(dx * dx + dy * dy);
            if (len < 1e-5f) continue;
            edge = std::min(edge, ((0.5f * (bx + px) - x) * dx + (0.5f * (by + py) - y) * dy) / len);
        }
    return Value{{sat(std::sqrt(best)), sat(edge * 2.0f), rnd(wrap(cx, n), wrap(cy, n), seed + 9241), 0.0f}};
}

Value bricks(const Value* in) {
    const int cols = count1(in[1][0]), rows = count1(in[2][0]), seed = seedOf(in[6][0]);
    const float side = 1.0f / static_cast<float>(std::max(cols, rows)); // tuğlanın kısa kenarı (UV)
    const float y = in[0][1] * static_cast<float>(rows);
    const int r = static_cast<int>(std::floor(y));
    const float x = in[0][0] * static_cast<float>(cols) + (wrap(r, rows) % 2 ? in[3][0] : 0.0f);
    const int c = static_cast<int>(std::floor(x));
    const float fx = x - static_cast<float>(c), fy = y - static_cast<float>(r);
    const float d = std::min(std::min(fx, 1.0f - fx) / static_cast<float>(cols), std::min(fy, 1.0f - fy) / static_cast<float>(rows)) / side;
    const float gap = 0.5f * sat(in[4][0]), soft = 0.5f * sat(in[5][0]);
    return Value{{gap <= 0.0f && soft <= 0.0f ? 1.0f : smooth(gap, gap + soft, d), rnd(wrap(c, cols), wrap(r, rows), seed), sat((d - gap) / std::max(0.5f - gap, 1e-4f)), 0.0f}};
}

Value stripes(const Value* in) {
    const int n = count1(in[1][0]), seed = seedOf(in[5][0]);
    const float x = in[0][in[4][0] >= 0.5f ? 1 : 0] * static_cast<float>(n);
    const float f = x - std::floor(x), d = std::abs(f - 0.5f) * 2.0f, w = sat(in[2][0]), s = 0.5f * sat(in[3][0]);
    const float line = w >= 1.0f ? 1.0f : w <= 0.0f ? 0.0f : 1.0f - smooth(w - s, w + s, d);
    return Value{{line, rnd(wrap(static_cast<int>(std::floor(x)), n), 0, seed), 0.5f - 0.5f * std::cos(2.0f * PI * f), 0.0f}};
}

Value dots(const Value* in) {
    const int cols = count1(in[1][0]), rows = count1(in[2][0]), seed = seedOf(in[7][0]), shape = seedOf(in[6][0]);
    const float x = in[0][0], y = in[0][1], cell = 1.0f / static_cast<float>(std::max(cols, rows)); // birim: kısa kenar
    const int row = static_cast<int>(std::floor(y * static_cast<float>(rows)));
    float best = 1e9f, id = 0.0f;
    for (int j = -1; j <= 1; ++j) {
        const int r = row + j;
        const float shift = wrap(r, rows) % 2 ? in[5][0] : 0.0f;
        const int c0 = static_cast<int>(std::floor(x * static_cast<float>(cols) - shift));
        for (int i = -1; i <= 1; ++i) {
            const int c = c0 + i;
            const float dx = std::abs(x - (static_cast<float>(c) + 0.5f + shift) / static_cast<float>(cols)) / cell;
            const float dy = std::abs(y - (static_cast<float>(r) + 0.5f) / static_cast<float>(rows)) / cell;
            const float d = shape == 1 ? std::max(dx, dy) : shape == 2 ? dx + dy : std::sqrt(dx * dx + dy * dy);
            if (d < best) best = d, id = rnd(wrap(c, cols), wrap(r, rows), seed);
        }
    }
    const float size = 0.5f * std::max(in[3][0], 0.0f), s = 0.25f * sat(in[4][0]);
    return Value{{size <= 0.0f ? 0.0f : 1.0f - smooth(size - s, size + s, best), id, sat(best * 2.0f), 0.0f}};
}

Value scratches(const Value* in) {
    const int n = count1(in[1][0], 256), seed = seedOf(in[6][0]);
    const float reach = 0.98f * sat(in[2][0]), width = std::max(in[3][0], 0.0f) * 0.001f * static_cast<float>(n);
    if (width <= 0.0f || reach <= 0.0f) return Value::splat(0.0f);
    float best = 0.0f;
    // İki kat: kesişen çizikler. Yarı uzunluk bir hücreyi aşmadığı için komşu hücreler yeter.
    for (int layer = 0; layer < 2; ++layer) {
        const int s = seed + layer * 7001;
        const float x = in[0][0] * static_cast<float>(n) + 0.5f * static_cast<float>(layer), y = in[0][1] * static_cast<float>(n);
        const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) {
                const int wx = wrap(ix + i, n), wy = wrap(iy + j, n);
                const float cx = static_cast<float>(ix + i) + rnd(wx, wy, s), cy = static_cast<float>(iy + j) + rnd(wx, wy, s + 11);
                const float a = (in[4][0] + (rnd(wx, wy, s + 23) - 0.5f) * in[5][0]) * DEG_TO_RAD, half = reach * (0.35f + 0.65f * rnd(wx, wy, s + 37));
                const float dx = x - cx, dy = y - cy, ca = std::cos(a), sa = std::sin(a);
                const float along = std::abs(dx * ca + dy * sa) / half;
                if (along >= 1.0f) continue;
                const float w = width * (0.4f + 0.6f * rnd(wx, wy, s + 41)) * (1.0f - along * along); // uçlara doğru incelir
                const float line = 1.0f - smooth(0.0f, std::max(w, 1e-6f), std::abs(dy * ca - dx * sa));
                best = std::max(best, line * (0.35f + 0.65f * rnd(wx, wy, s + 53)));
            }
    }
    return Value::splat(best);
}

Value weave(const Value* in) {
    const int kind = std::clamp(seedOf(in[2][0]), 0, 2), repeat = kind == 0 ? 2 : kind == 1 ? 4 : 5, seed = seedOf(in[3][0]);
    const int n = (count1(in[1][0]) + repeat - 1) / repeat * repeat; // örgü raporu karoya tam sığar
    const float x = in[0][0] * static_cast<float>(n), y = in[0][1] * static_cast<float>(n);
    const int i = static_cast<int>(std::floor(x)), j = static_cast<int>(std::floor(y));
    const float fx = x - static_cast<float>(i), fy = y - static_cast<float>(j);
    auto warpOver = [&](int a, int b) { // dikey iplik üstte mi
        a = wrap(a, repeat);
        b = wrap(b, repeat);
        return kind == 0 ? (a + b) % 2 == 0 : kind == 1 ? wrap(a - b, 4) < 2 : wrap(a * 2 - b, 5) != 0;
    };
    const bool v = warpOver(i, j);
    const float across = v ? fx : fy, along = v ? fy : fx;
    const bool before = v ? warpOver(i, j - 1) : !warpOver(i - 1, j), after = v ? warpOver(i, j + 1) : !warpOver(i + 1, j);
    const float side = 2.0f * across - 1.0f, round = std::sqrt(std::max(0.0f, 1.0f - side * side));
    float lift = 1.0f; // iplik ötekinin altına girerken alçalır
    if (!before) lift = std::min(lift, smooth(0.0f, 0.5f, along));
    if (!after) lift = std::min(lift, smooth(0.0f, 0.5f, 1.0f - along));
    return Value{{round * (0.35f + 0.65f * lift), v ? 1.0f : 0.0f, v ? rnd(wrap(i, n), 0, seed) : rnd(wrap(j, n), 1, seed), 0.0f}};
}

Value gradient(const Value* in) {
    const float u = in[0][0] - std::floor(in[0][0]), v = in[0][1] - std::floor(in[0][1]);
    switch (seedOf(in[1][0])) {
        case 1: return Value::splat(v);
        case 2: return Value::splat(sat(2.0f * std::sqrt((u - 0.5f) * (u - 0.5f) + (v - 0.5f) * (v - 0.5f))));
        case 3: return Value::splat(sat(0.5f + std::atan2(v - 0.5f, u - 0.5f) / (2.0f * PI)));
        default: return Value::splat(u);
    }
}

Value blend(const Value* in) {
    const auto mode = static_cast<BlendMode>(std::clamp(seedOf(in[3][0]), 0, static_cast<int>(BlendMode::Count) - 1));
    const float t = sat(in[2][0]);
    Value r;
    for (int k = 0; k < 3; ++k) {
        const float a = in[0][k], b = in[1][k];
        float m = b;
        switch (mode) {
            case BlendMode::Multiply: m = a * b; break;
            case BlendMode::Add: m = a + b; break;
            case BlendMode::Subtract: m = std::max(a - b, 0.0f); break;
            case BlendMode::Screen: m = 1.0f - (1.0f - a) * (1.0f - b); break;
            case BlendMode::Overlay: m = a < 0.5f ? 2.0f * a * b : 1.0f - 2.0f * (1.0f - a) * (1.0f - b); break;
            case BlendMode::Darken: m = std::min(a, b); break;
            case BlendMode::Lighten: m = std::max(a, b); break;
            case BlendMode::Difference: m = std::abs(a - b); break;
            default: break;
        }
        r[k] = mixf(a, m, t);
    }
    return r;
}

Value adjust(const Value* in) {
    float c[3] = {in[0][0], in[0][1], in[0][2]};
    // Ton: gri eksen çevresinde döndürme (parlaklık korunur, doygun renkler kırpılmaz).
    if (const float a = in[1][0] * DEG_TO_RAD; a != 0.0f) {
        const float ca = std::cos(a), sa = std::sin(a), k = (1.0f - ca) / 3.0f, q = sa * 0.57735027f;
        const float r = c[0], g = c[1], b = c[2];
        c[0] = (ca + k) * r + (k - q) * g + (k + q) * b;
        c[1] = (k + q) * r + (ca + k) * g + (k - q) * b;
        c[2] = (k - q) * r + (k + q) * g + (ca + k) * b;
    }
    const float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
    Value r;
    for (int k = 0; k < 3; ++k) {
        const float v = mixf(l, c[k], std::max(in[2][0], 0.0f)) * std::max(in[3][0], 0.0f);
        r[k] = std::max(0.0f, (v - 0.5f) * in[4][0] + 0.5f);
    }
    return r;
}

Value ramp(const Value* in, int count) {
    const int stops = std::min({count1(in[2][0]), kMaxRampStops, (count - 3) / 2}), mode = seedOf(in[1][0]);
    const float t = in[0][0];
    Value r = in[4];
    for (int i = 1; i < stops; ++i) {
        const float a = in[3 + (i - 1) * 2][0], b = in[3 + i * 2][0];
        float k = b - a > 1e-6f ? sat((t - a) / (b - a)) : (t >= b ? 1.0f : 0.0f);
        if (mode == 1) k = k * k * (3.0f - 2.0f * k);
        else if (mode == 2) k = t >= b ? 1.0f : 0.0f;
        for (int c = 0; c < 3; ++c) r[c] = mixf(r[c], in[4 + i * 2][c], k);
    }
    return r;
}

} // namespace

Value evalFunction(Fn f, const Value* in, int count) {
    switch (f) {
        case Fn::Noise: return noise(in);
        case Fn::Cells: return cells(in);
        case Fn::Bricks: return bricks(in);
        case Fn::Checker: {
            // Tek sayıda kare karo sınırında aynı rengi yan yana getirirdi: çifte yuvarlanır.
            auto even = [](float v) { return static_cast<float>((count1(v) + 1) / 2 * 2); };
            const int x = static_cast<int>(std::floor(in[0][0] * even(in[1][0]))), y = static_cast<int>(std::floor(in[0][1] * even(in[2][0])));
            return Value::splat(wrap(x + y, 2) == 1 ? 1.0f : 0.0f);
        }
        case Fn::Stripes: return stripes(in);
        case Fn::Dots: return dots(in);
        case Fn::Scratches: return scratches(in);
        case Fn::Weave: return weave(in);
        case Fn::Gradient: return gradient(in);
        case Fn::Blend: return blend(in);
        case Fn::Adjust: return adjust(in);
        case Fn::Ramp: return ramp(in, count);
        case Fn::Count: break;
    }
    return {};
}

} // namespace photon::mtlx
