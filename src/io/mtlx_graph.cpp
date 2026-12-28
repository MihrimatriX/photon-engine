// mtlx_graph.cpp — MaterialX düğüm grafiği IR'si: değerlendirme, pişirme ve MaterialX gürültüleri.
//
// Gürültü fonksiyonları MaterialX'in mx_noise.glsl dosyasının (Apache-2.0) C++ karşılığıdır; o dosya
// Open Shading Language'in oslnoise.h'sinden uyarlanmıştır (Copyright (c) 2009-2010 Sony Pictures
// Imageworks Inc., et al., BSD-3). Aynı tamsayı karması ve gradyanlarla birebir aynı değerleri verir.
// HSV dönüşümleri mx_hsv.glsl'den (yine OSL opcolor.cpp kökenli).
#include "io/mtlx_graph.h"

#include "io/graph_functions.h"

#include "core/image/udim.h"
#include "core/math/constants.h"
#include "core/platform/path.h"
#include "core/threading/parallel.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <sstream>

namespace photon {

// ─────────────────────────────── Affine2 ───────────────────────────────

bool Affine2::identity() const {
    return std::abs(m[0] - 1) < 1e-6f && std::abs(m[1]) < 1e-6f && std::abs(m[2]) < 1e-6f && std::abs(m[3]) < 1e-6f &&
           std::abs(m[4] - 1) < 1e-6f && std::abs(m[5]) < 1e-6f;
}

Affine2 Affine2::after(const Affine2& o) const {
    Affine2 r;
    r.m[0] = m[0] * o.m[0] + m[1] * o.m[3];
    r.m[1] = m[0] * o.m[1] + m[1] * o.m[4];
    r.m[2] = m[0] * o.m[2] + m[1] * o.m[5] + m[2];
    r.m[3] = m[3] * o.m[0] + m[4] * o.m[3];
    r.m[4] = m[3] * o.m[1] + m[4] * o.m[4];
    r.m[5] = m[3] * o.m[2] + m[4] * o.m[5] + m[5];
    return r;
}

bool Affine2::operator==(const Affine2& o) const {
    for (int i = 0; i < 6; ++i)
        if (std::abs(m[i] - o.m[i]) > 1e-5f) return false;
    return true;
}

Affine2 Affine2::scale(float sx, float sy) {
    Affine2 a;
    a.m[0] = sx;
    a.m[4] = sy;
    return a;
}

Affine2 Affine2::translate(float tx, float ty) {
    Affine2 a;
    a.m[2] = tx;
    a.m[5] = ty;
    return a;
}

Affine2 Affine2::rotate(float deg) {
    const float r = deg * DEG_TO_RAD, c = std::cos(r), s = std::sin(r);
    Affine2 a;
    a.m[0] = c;
    a.m[1] = -s;
    a.m[3] = s;
    a.m[4] = c;
    return a;
}

namespace mtlx {

int componentsOf(const std::string& type) {
    if (type == "float" || type == "integer" || type == "boolean") return 1;
    if (type == "vector2") return 2;
    if (type == "vector3" || type == "color3") return 3;
    if (type == "vector4" || type == "color4") return 4;
    return 0;
}

Value parseValue(const std::string& s) {
    Value v;
    if (s == "true") return Value::splat(1.0f);
    if (s == "false") return Value::splat(0.0f);
    std::stringstream ss(s);
    std::string item;
    int i = 0;
    while (i < 4 && std::getline(ss, item, ',')) v[i++] = std::strtof(item.c_str(), nullptr);
    if (i == 1) v = Value::splat(v[0]);
    return v;
}

// ─────────────────────────────── Gürültü (mx_noise.glsl) ───────────────────────────────

namespace {

inline uint32_t rotl32(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }

inline void bjmix(uint32_t& a, uint32_t& b, uint32_t& c) {
    a -= c; a ^= rotl32(c, 4); c += b;
    b -= a; b ^= rotl32(a, 6); a += c;
    c -= b; c ^= rotl32(b, 8); b += a;
    a -= c; a ^= rotl32(c, 16); c += b;
    b -= a; b ^= rotl32(a, 19); a += c;
    c -= b; c ^= rotl32(b, 4); b += a;
}

inline uint32_t bjfinal(uint32_t a, uint32_t b, uint32_t c) {
    c ^= b; c -= rotl32(b, 14);
    a ^= c; a -= rotl32(c, 11);
    b ^= a; b -= rotl32(a, 25);
    c ^= b; c -= rotl32(b, 16);
    a ^= c; a -= rotl32(c, 4);
    b ^= a; b -= rotl32(a, 14);
    c ^= b; c -= rotl32(b, 24);
    return c;
}

inline uint32_t hashInt(int x, int y) {
    uint32_t a = 0xdeadbeefu + (2u << 2u) + 13u, b = a, c = a;
    a += static_cast<uint32_t>(x);
    b += static_cast<uint32_t>(y);
    return bjfinal(a, b, c);
}

inline uint32_t hashInt(int x, int y, int z) {
    uint32_t a = 0xdeadbeefu + (3u << 2u) + 13u, b = a, c = a;
    a += static_cast<uint32_t>(x);
    b += static_cast<uint32_t>(y);
    c += static_cast<uint32_t>(z);
    return bjfinal(a, b, c);
}

inline float bitsTo01(uint32_t bits) { return static_cast<float>(bits) / static_cast<float>(0xffffffffu); }

inline float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

inline float floorfrac(float x, int& i) {
    i = static_cast<int>(std::floor(x));
    return x - static_cast<float>(i);
}

inline float bilerp(float v0, float v1, float v2, float v3, float s, float t) {
    const float s1 = 1.0f - s;
    return (1.0f - t) * (v0 * s1 + v1 * s) + t * (v2 * s1 + v3 * s);
}

inline float gradient(uint32_t hash, float x, float y) {
    const uint32_t h = hash & 7u;
    const float u = h < 4u ? x : y;
    const float v = 2.0f * (h < 4u ? y : x);
    return ((h & 1u) ? -u : u) + ((h & 2u) ? -v : v);
}

inline void hashVec3(int x, int y, uint32_t out[3]) {
    const uint32_t h = hashInt(x, y);
    out[0] = h & 0xFFu;
    out[1] = (h >> 8) & 0xFFu;
    out[2] = (h >> 16) & 0xFFu;
}

} // namespace

float perlinNoise2d(float px, float py) {
    int X, Y;
    const float fx = floorfrac(px, X), fy = floorfrac(py, Y);
    const float u = fade(fx), v = fade(fy);
    const float r = bilerp(gradient(hashInt(X, Y), fx, fy), gradient(hashInt(X + 1, Y), fx - 1.0f, fy),
                           gradient(hashInt(X, Y + 1), fx, fy - 1.0f),
                           gradient(hashInt(X + 1, Y + 1), fx - 1.0f, fy - 1.0f), u, v);
    return 0.6616f * r;
}

Value perlinNoise2dVec3(float px, float py) {
    int X, Y;
    const float fx = floorfrac(px, X), fy = floorfrac(py, Y);
    const float u = fade(fx), v = fade(fy);
    uint32_t h00[3], h10[3], h01[3], h11[3];
    hashVec3(X, Y, h00);
    hashVec3(X + 1, Y, h10);
    hashVec3(X, Y + 1, h01);
    hashVec3(X + 1, Y + 1, h11);
    Value out;
    for (int k = 0; k < 3; ++k)
        out[k] = 0.6616f * bilerp(gradient(h00[k], fx, fy), gradient(h10[k], fx - 1.0f, fy),
                                  gradient(h01[k], fx, fy - 1.0f), gradient(h11[k], fx - 1.0f, fy - 1.0f), u, v);
    return out;
}

float cellNoise2d(float x, float y) {
    return bitsTo01(hashInt(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(y))));
}

Value cellNoise2dVec3(float x, float y) {
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
    Value v;
    for (int k = 0; k < 3; ++k) v[k] = bitsTo01(hashInt(ix, iy, k));
    return v;
}

namespace {

inline Vec2f worleyCell(int x, int y, int xoff, int yoff, float jitter) {
    const Value t = cellNoise2dVec3(static_cast<float>(x + xoff), static_cast<float>(y + yoff));
    return Vec2f(static_cast<float>(x) + (t[0] - 0.5f) * jitter + 0.5f, static_cast<float>(y) + (t[1] - 0.5f) * jitter + 0.5f);
}

} // namespace

Value worleyNoise2d(float px, float py, float jitter, int style, int components) {
    int X, Y;
    const Vec2f local(floorfrac(px, X), floorfrac(py, Y));
    float d[3] = {1e6f, 1e6f, 1e6f};
    Vec2f minpos(0.0f);
    for (int x = -1; x <= 1; ++x)
        for (int y = -1; y <= 1; ++y) {
            const Vec2f cell = worleyCell(x, y, X, Y, jitter);
            const Vec2f diff = cell - local;
            const float dist = diff.x * diff.x + diff.y * diff.y;
            if (dist < d[0]) {
                d[2] = d[1];
                d[1] = d[0];
                d[0] = dist;
                minpos = diff;
            } else if (dist < d[1]) {
                d[2] = d[1];
                d[1] = dist;
            } else if (dist < d[2]) {
                d[2] = dist;
            }
        }
    Value out;
    if (style == 1) {
        if (components == 1) return Value::splat(cellNoise2d(minpos.x + px, minpos.y + py));
        out = cellNoise2dVec3(minpos.x + px, minpos.y + py);
        if (components == 2) out[2] = 0.0f;
        return out;
    }
    for (int k = 0; k < 3; ++k) out[k] = std::sqrt(d[k]);
    if (components == 1) return Value::splat(out[0]);
    if (components == 2) out[2] = 0.0f;
    return out;
}

namespace {

inline float grad3(uint32_t hash, float x, float y, float z) {
    const uint32_t h = hash & 15u;
    const float u = h < 8u ? x : y;
    const float v = h < 4u ? y : (h == 12u || h == 14u ? x : z);
    return ((h & 1u) ? -u : u) + ((h & 2u) ? -v : v);
}

inline float lerp1(float a, float b, float t) { return a + (b - a) * t; }

} // namespace

float perlinNoise3d(Vec3f p) {
    int X = 0, Y = 0, Z = 0;
    const float fx = floorfrac(p.x, X), fy = floorfrac(p.y, Y), fz = floorfrac(p.z, Z);
    const float u = fade(fx), v = fade(fy), w = fade(fz);
    const float n000 = grad3(hashInt(X, Y, Z), fx, fy, fz);
    const float n100 = grad3(hashInt(X + 1, Y, Z), fx - 1.0f, fy, fz);
    const float n010 = grad3(hashInt(X, Y + 1, Z), fx, fy - 1.0f, fz);
    const float n110 = grad3(hashInt(X + 1, Y + 1, Z), fx - 1.0f, fy - 1.0f, fz);
    const float n001 = grad3(hashInt(X, Y, Z + 1), fx, fy, fz - 1.0f);
    const float n101 = grad3(hashInt(X + 1, Y, Z + 1), fx - 1.0f, fy, fz - 1.0f);
    const float n011 = grad3(hashInt(X, Y + 1, Z + 1), fx, fy - 1.0f, fz - 1.0f);
    const float n111 = grad3(hashInt(X + 1, Y + 1, Z + 1), fx - 1.0f, fy - 1.0f, fz - 1.0f);
    const float nx00 = lerp1(n000, n100, u);
    const float nx10 = lerp1(n010, n110, u);
    const float nx01 = lerp1(n001, n101, u);
    const float nx11 = lerp1(n011, n111, u);
    return lerp1(lerp1(nx00, nx10, v), lerp1(nx01, nx11, v), w) * 0.9820f;
}

Value perlinNoise3dVec3(Vec3f p) {
    return Value{{perlinNoise3d(p),
                  perlinNoise3d(p + Vec3f(19.0f, 193.0f, 17.0f)),
                  perlinNoise3d(p + Vec3f(73.0f, 31.0f, 151.0f)),
                  0.0f}};
}

float cellNoise3d(Vec3f p) {
    const int ix = static_cast<int>(std::floor(p.x));
    const int iy = static_cast<int>(std::floor(p.y));
    const int iz = static_cast<int>(std::floor(p.z));
    return bitsTo01(hashInt(ix, iy, iz));
}

Value cellNoise3dVec3(Vec3f p) {
    const int ix = static_cast<int>(std::floor(p.x));
    const int iy = static_cast<int>(std::floor(p.y));
    const int iz = static_cast<int>(std::floor(p.z));
    return Value{{bitsTo01(hashInt(ix, iy, iz)),
                  bitsTo01(hashInt(ix + 19, iy + 193, iz + 17)),
                  bitsTo01(hashInt(ix + 73, iy + 31, iz + 151)),
                  0.0f}};
}

Value worleyNoise3d(Vec3f p, float jitter, int style, int components) {
    const int cx = static_cast<int>(std::floor(p.x));
    const int cy = static_cast<int>(std::floor(p.y));
    const int cz = static_cast<int>(std::floor(p.z));
    const float fx = p.x - static_cast<float>(cx);
    const float fy = p.y - static_cast<float>(cy);
    const float fz = p.z - static_cast<float>(cz);
    const float jit = std::clamp(jitter, 0.0f, 1.0f);
    float d[3] = {1e6f, 1e6f, 1e6f};
    Vec3f minCell(0.0f);
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const int nx = cx + dx, ny = cy + dy, nz = cz + dz;
                const float ox = static_cast<float>(dx) + 0.5f + jit * (bitsTo01(hashInt(nx, ny, nz)) - 0.5f);
                const float oy = static_cast<float>(dy) + 0.5f + jit * (bitsTo01(hashInt(nx + 19, ny + 73, nz + 37)) - 0.5f);
                const float oz = static_cast<float>(dz) + 0.5f + jit * (bitsTo01(hashInt(nx + 53, ny + 11, nz + 109)) - 0.5f);
                const float vx = ox - fx, vy = oy - fy, vz = oz - fz;
                const float dist2 = vx * vx + vy * vy + vz * vz;
                if (dist2 < d[0]) {
                    d[2] = d[1]; d[1] = d[0]; d[0] = dist2;
                    minCell = Vec3f(static_cast<float>(nx), static_cast<float>(ny), static_cast<float>(nz));
                } else if (dist2 < d[1]) {
                    d[2] = d[1]; d[1] = dist2;
                } else if (dist2 < d[2]) {
                    d[2] = dist2;
                }
            }
        }
    }
    Value out;
    if (style == 1) {
        if (components == 1) return Value::splat(cellNoise3d(minCell));
        out = cellNoise3dVec3(minCell);
        if (components == 2) out[2] = 0.0f;
        return out;
    }
    for (int k = 0; k < 3; ++k) out[k] = std::sqrt(d[k]);
    if (components == 1) return Value::splat(out[0]);
    if (components == 2) out[2] = 0.0f;
    return out;
}

// ─────────────────────────────── Görüntü & UDIM ───────────────────────────────

std::vector<std::pair<int, std::string>> resolveUdimTiles(const std::string& pattern) {
    std::vector<std::pair<int, std::string>> out;
    for (UdimFile& f : udimFiles(pattern)) out.emplace_back(f.number, std::move(f.path));
    return out;
}

namespace {

/// Adres kipi: dışarıdaysa false (constant kip), değilse koordinatı [0, 1)'e getirir.
bool address(float& x, int mode) {
    switch (mode) {
    case 0:
        return x >= 0.0f && x <= 1.0f;
    case 1:
        x = std::clamp(x, 0.0f, 1.0f);
        return true;
    case 3: {
        const float f = x - 2.0f * std::floor(x * 0.5f); // [0, 2)
        x = f <= 1.0f ? f : 2.0f - f;
        return true;
    }
    default:
        return true;
    }
}

int wrap(int i, int n) {
    i %= n;
    return i < 0 ? i + n : i;
}

Value sampleImagePtr(const Image& img, const std::vector<float>* alpha, float s, float t, int uMode, int vMode) {
    float v = 1.0f - t; // MaterialX: t = 0 altta; görüntü satırları üstten başlar
    if (uMode == 1) s = std::clamp(s, 0.5f / static_cast<float>(img.width()), 1.0f - 0.5f / static_cast<float>(img.width()));
    if (vMode == 1) v = std::clamp(v, 0.5f / static_cast<float>(img.height()), 1.0f - 0.5f / static_cast<float>(img.height()));
    const Color3f c = img.sampleBilinear(s, v);
    Value out{{c.r, c.g, c.b, 1.0f}};
    if (alpha && !alpha->empty()) {
        const int w = img.width(), h = img.height();
        const float x = (s - std::floor(s)) * static_cast<float>(w) - 0.5f;
        const float y = (v - std::floor(v)) * static_cast<float>(h) - 0.5f;
        const int x0 = static_cast<int>(std::floor(x)), y0 = static_cast<int>(std::floor(y));
        const float fx = x - static_cast<float>(x0), fy = y - static_cast<float>(y0);
        auto at = [&](int ix, int iy) {
            return (*alpha)[static_cast<size_t>(wrap(iy, h)) * static_cast<size_t>(w) + static_cast<size_t>(wrap(ix, w))];
        };
        out[3] = (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
    }
    return out;
}

} // namespace

Value GraphImage::sample(float s, float t) const {
    if (!udimTiles.empty()) {
        const int uT = static_cast<int>(std::floor(s));
        const int vT = static_cast<int>(std::floor(t));
        for (const UdimTile& tile : udimTiles) {
            if (tile.uTile == uT && tile.vTile == vT && tile.rgb && tile.rgb->width() > 0) {
                return sampleImagePtr(*tile.rgb, tile.alpha.get(),
                                      s - static_cast<float>(uT), t - static_cast<float>(vT), 1, 1);
            }
        }
        return fallback;
    }
    if (!rgb || rgb->width() <= 0) return fallback;
    if (!address(s, uMode) || !address(t, vMode)) return fallback;
    return sampleImagePtr(*rgb, alpha.get(), s, t, uMode, vMode);
}

// ─────────────────────────────── Grafik ───────────────────────────────

int Graph::constant(const Value& v, int n) { return add(Op::Constant, n, {}, 0, v); }

int Graph::add(Op op, int n, std::vector<int> in, int ip, const Value& c) {
    Node node;
    node.op = op;
    node.n = static_cast<uint8_t>(std::clamp(n, 1, 4));
    node.in = std::move(in);
    node.ip = ip;
    node.c = c;
    m_nodes.push_back(std::move(node));
    return static_cast<int>(m_nodes.size()) - 1;
}

int Graph::addImage(GraphImage img) {
    m_images.push_back(std::move(img));
    return static_cast<int>(m_images.size()) - 1;
}

std::vector<int> Graph::schedule(int out) const {
    std::vector<char> mark(m_nodes.size(), 0);
    std::vector<int> stack{out};
    while (!stack.empty()) {
        const int i = stack.back();
        stack.pop_back();
        if (i < 0 || mark[static_cast<size_t>(i)]) continue;
        mark[static_cast<size_t>(i)] = 1;
        for (int j : m_nodes[static_cast<size_t>(i)].in) stack.push_back(j);
    }
    std::vector<int> order;
    for (int i = 0; i <= out; ++i)
        if (mark[static_cast<size_t>(i)]) order.push_back(i);
    return order;
}

uint64_t Graph::hash(int out) const {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void* data, size_t size) {
        const auto* p = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            h ^= p[i];
            h *= 1099511628211ull;
        }
    };
    auto mixInt = [&mix](int64_t v) { mix(&v, sizeof(v)); };
    for (int i : schedule(out)) {
        const Node& n = m_nodes[static_cast<size_t>(i)];
        mixInt(i);
        mixInt(static_cast<int>(n.op));
        mixInt(n.n);
        mix(n.c.v.data(), sizeof(float) * 4);
        mixInt(static_cast<int64_t>(n.in.size()));
        for (int j : n.in) mixInt(j);
        if (n.op == Op::Image) {
            const GraphImage& img = m_images[static_cast<size_t>(n.ip)];
            mix(img.key.data(), img.key.size());
            mixInt(img.width());
            mixInt(img.height());
            mixInt(img.uMode);
            mixInt(img.vMode);
            mix(img.fallback.v.data(), sizeof(float) * 4);
        } else {
            mixInt(n.ip);
        }
    }
    return h;
}

bool Graph::varying(int out) const {
    for (int i : schedule(out)) {
        const Op op = m_nodes[static_cast<size_t>(i)].op;
        if (op == Op::TexCoord || op == Op::Image || op == Op::Position || op == Op::Normal || op == Op::Triplanar)
            return true;
    }
    return false;
}

bool Graph::uses3D(int out) const {
    for (int i : schedule(out)) {
        const Op op = m_nodes[static_cast<size_t>(i)].op;
        if (op == Op::Position || op == Op::Normal || op == Op::Noise3d || op == Op::Fractal3d ||
            op == Op::CellNoise3d || op == Op::WorleyNoise3d || op == Op::Triplanar)
            return true;
    }
    return false;
}

namespace {

inline float safeDiv(float a, float b) { return b != 0.0f ? a / b : 0.0f; }

float lum3(const Value& c, const Value& k) { return c[0] * k[0] + c[1] * k[1] + c[2] * k[2]; }

Value rgbToHsv(const Value& c) {
    const float r = c[0], g = c[1], b = c[2];
    const float mn = std::min({r, g, b}), mx = std::max({r, g, b}), delta = mx - mn;
    float h = 0.0f;
    const float s = mx > 0.0f ? delta / mx : 0.0f;
    if (s > 0.0f) {
        if (r >= mx) h = (g - b) / delta;
        else if (g >= mx) h = 2.0f + (b - r) / delta;
        else h = 4.0f + (r - g) / delta;
        h *= 1.0f / 6.0f;
        if (h < 0.0f) h += 1.0f;
    }
    return Value{{h, s, mx, c[3]}};
}

Value hsvToRgb(const Value& c) {
    const float s = c[1], v = c[2];
    if (s < 0.0001f) return Value{{v, v, v, c[3]}};
    const float h = 6.0f * (c[0] - std::floor(c[0]));
    const int hi = static_cast<int>(std::trunc(h));
    const float f = h - static_cast<float>(hi);
    const float p = v * (1.0f - s), q = v * (1.0f - s * f), t = v * (1.0f - s * (1.0f - f));
    switch (hi) {
    case 0: return Value{{v, t, p, c[3]}};
    case 1: return Value{{q, v, p, c[3]}};
    case 2: return Value{{p, v, t, c[3]}};
    case 3: return Value{{p, q, v, c[3]}};
    case 4: return Value{{t, p, v, c[3]}};
    default: return Value{{v, p, q, c[3]}};
    }
}

} // namespace

/// Tek noktada, zamanlanmış sırayla değerlendirme. @p texSpace: doku uzayı kipinde görüntüler
/// texcoord girişini yok sayıp doğrudan @p st'de okunur.
struct Evaluator {
    const Graph& g;
    const std::vector<int>& order;
    std::vector<Value> val;
    bool texSpace = false;
    const std::vector<char>* skip = nullptr;
    Vec3f pos3{0.0f};
    Vec3f norm3{0.0f, 1.0f, 0.0f};

    Evaluator(const Graph& graph, const std::vector<int>& o) : g(graph), order(o), val(graph.m_nodes.size()) {}

    float get(int node, int k) const {
        const Node& n = g.m_nodes[static_cast<size_t>(node)];
        return n.n == 1 ? val[static_cast<size_t>(node)][0] : val[static_cast<size_t>(node)][k];
    }

    Value run(int out, Vec2f st) {
        for (int i : order) {
            if (skip && (*skip)[static_cast<size_t>(i)]) continue;
            val[static_cast<size_t>(i)] = evalNode(g.m_nodes[static_cast<size_t>(i)], st);
        }
        return val[static_cast<size_t>(out)];
    }

    Value evalNode(const Node& n, Vec2f st) const {
        Value r;
        const int N = n.n;
        auto in = [&](size_t j, int k) { return get(n.in[j], k); };
        auto each = [&](auto f) {
            for (int k = 0; k < N; ++k) r[k] = f(k);
        };
        switch (n.op) {
        case Op::Constant: return n.c;
        case Op::Function: {
            Value args[kMaxFunctionInputs];
            const int count = std::min(static_cast<int>(n.in.size()), kMaxFunctionInputs);
            for (int j = 0; j < count; ++j) args[j] = val[static_cast<size_t>(n.in[static_cast<size_t>(j)])];
            return evalFunction(static_cast<Fn>(n.ip), args, count);
        }
        case Op::TexCoord: return Value{{st.x, st.y, 0.0f, 0.0f}};
        case Op::Position: return Value{{pos3.x, pos3.y, pos3.z, 0.0f}};
        case Op::Normal: return Value{{norm3.x, norm3.y, norm3.z, 0.0f}};
        case Op::Image: {
            const GraphImage& img = g.m_images[static_cast<size_t>(n.ip)];
            Value s = texSpace ? Value{{st.x, st.y, 0, 0}} : Value{{in(0, 0), in(0, 1), 0, 0}};
            Value c = img.sample(s[0], s[1]);
            if (N == 1) return Value::splat(c[0]);
            return c;
        }
        case Op::Add: each([&](int k) { return in(0, k) + in(1, k); }); break;
        case Op::Subtract: each([&](int k) { return in(0, k) - in(1, k); }); break;
        case Op::Multiply: each([&](int k) { return in(0, k) * in(1, k); }); break;
        case Op::Divide: each([&](int k) { return safeDiv(in(0, k), in(1, k)); }); break;
        case Op::Modulo: each([&](int k) { const float y = in(1, k); return y != 0.0f ? in(0, k) - y * std::floor(in(0, k) / y) : 0.0f; }); break;
        case Op::Power: each([&](int k) { return std::pow(in(0, k), in(1, k)); }); break;
        case Op::Min: each([&](int k) { return std::min(in(0, k), in(1, k)); }); break;
        case Op::Max: each([&](int k) { return std::max(in(0, k), in(1, k)); }); break;
        case Op::Atan2: each([&](int k) { return std::atan2(in(0, k), in(1, k)); }); break;
        case Op::Abs: each([&](int k) { return std::abs(in(0, k)); }); break;
        case Op::Floor: each([&](int k) { return std::floor(in(0, k)); }); break;
        case Op::Ceil: each([&](int k) { return std::ceil(in(0, k)); }); break;
        case Op::Round: each([&](int k) { return std::round(in(0, k)); }); break;
        case Op::Fract: each([&](int k) { const float x = in(0, k); return x - std::floor(x); }); break;
        case Op::Sign: each([&](int k) { const float x = in(0, k); return x > 0.0f ? 1.0f : (x < 0.0f ? -1.0f : 0.0f); }); break;
        case Op::Sqrt: each([&](int k) { return std::sqrt(std::max(0.0f, in(0, k))); }); break;
        case Op::Exp: each([&](int k) { return std::exp(in(0, k)); }); break;
        case Op::Ln: each([&](int k) { return std::log(in(0, k)); }); break;
        case Op::Sin: each([&](int k) { return std::sin(in(0, k)); }); break;
        case Op::Cos: each([&](int k) { return std::cos(in(0, k)); }); break;
        case Op::Tan: each([&](int k) { return std::tan(in(0, k)); }); break;
        case Op::Asin: each([&](int k) { return std::asin(std::clamp(in(0, k), -1.0f, 1.0f)); }); break;
        case Op::Acos: each([&](int k) { return std::acos(std::clamp(in(0, k), -1.0f, 1.0f)); }); break;
        case Op::Invert: each([&](int k) { return in(1, k) - in(0, k); }); break;
        case Op::Clamp: each([&](int k) { return std::min(std::max(in(0, k), in(1, k)), in(2, k)); }); break;
        case Op::Mix: each([&](int k) { const float m = in(2, k); return in(1, k) * (1.0f - m) + in(0, k) * m; }); break;
        case Op::Remap:
            each([&](int k) { return in(3, k) + (in(0, k) - in(1, k)) * safeDiv(in(4, k) - in(3, k), in(2, k) - in(1, k)); });
            break;
        case Op::Smoothstep:
            each([&](int k) {
                const float x = in(0, k), lo = in(1, k), hi = in(2, k);
                if (x >= hi) return 1.0f;
                if (x <= lo) return 0.0f;
                const float t = std::clamp((x - lo) / (hi - lo), 0.0f, 1.0f);
                return t * t * (3.0f - 2.0f * t);
            });
            break;
        case Op::IfGreater:
        case Op::IfGreaterEq:
        case Op::IfEqual: {
            const float a = in(0, 0), b = in(1, 0);
            const bool c = n.op == Op::IfGreater ? a > b : (n.op == Op::IfGreaterEq ? a >= b : a == b);
            if (n.in.size() < 4) return Value::splat(c ? 1.0f : 0.0f);
            each([&](int k) { return c ? in(2, k) : in(3, k); });
            break;
        }
        case Op::And: return Value::splat((in(0, 0) != 0.0f && in(1, 0) != 0.0f) ? 1.0f : 0.0f);
        case Op::Or: return Value::splat((in(0, 0) != 0.0f || in(1, 0) != 0.0f) ? 1.0f : 0.0f);
        case Op::Not: return Value::splat(in(0, 0) != 0.0f ? 0.0f : 1.0f);
        case Op::DotProduct: {
            const int m = g.m_nodes[static_cast<size_t>(n.in[0])].n;
            float s = 0.0f;
            for (int k = 0; k < m; ++k) s += in(0, k) * in(1, k);
            return Value::splat(s);
        }
        case Op::CrossProduct:
            r[0] = in(0, 1) * in(1, 2) - in(0, 2) * in(1, 1);
            r[1] = in(0, 2) * in(1, 0) - in(0, 0) * in(1, 2);
            r[2] = in(0, 0) * in(1, 1) - in(0, 1) * in(1, 0);
            break;
        case Op::Magnitude:
        case Op::Normalize: {
            const int m = g.m_nodes[static_cast<size_t>(n.in[0])].n;
            float s = 0.0f;
            for (int k = 0; k < m; ++k) s += in(0, k) * in(0, k);
            const float len = std::sqrt(s);
            if (n.op == Op::Magnitude) return Value::splat(len);
            each([&](int k) { return safeDiv(in(0, k), len); });
            break;
        }
        case Op::Rotate2d: {
            const float a = in(1, 0) * DEG_TO_RAD, sa = std::sin(a), ca = std::cos(a);
            const float x = in(0, 0), y = in(0, 1);
            r[0] = ca * x + sa * y;
            r[1] = -sa * x + ca * y;
            break;
        }
        case Op::Combine: {
            int k = 0;
            for (size_t j = 0; j < n.in.size() && k < 4; ++j) {
                const int m = g.m_nodes[static_cast<size_t>(n.in[j])].n;
                for (int c = 0; c < m && k < 4; ++c) r[k++] = get(n.in[j], c);
            }
            break;
        }
        case Op::Extract: return Value::splat(in(0, std::clamp(n.ip, 0, 3)));
        case Op::Convert: {
            const int m = g.m_nodes[static_cast<size_t>(n.in[0])].n;
            each([&](int k) { return m == 1 ? in(0, 0) : (k < m ? in(0, k) : (k == 3 ? 1.0f : 0.0f)); });
            break;
        }
        case Op::Luminance: {
            Value c{{in(0, 0), in(0, 1), in(0, 2), N == 4 ? in(0, 3) : 1.0f}};
            Value k{{in(1, 0), in(1, 1), in(1, 2), 0.0f}};
            const float l = lum3(c, k);
            return Value{{l, l, l, c[3]}};
        }
        case Op::RgbToHsv: return rgbToHsv(Value{{in(0, 0), in(0, 1), in(0, 2), N == 4 ? in(0, 3) : 1.0f}});
        case Op::HsvToRgb: return hsvToRgb(Value{{in(0, 0), in(0, 1), in(0, 2), N == 4 ? in(0, 3) : 1.0f}});
        case Op::RampLR: { const float t = std::clamp(in(2, 0), 0.0f, 1.0f); each([&](int k) { return in(0, k) * (1 - t) + in(1, k) * t; }); break; }
        case Op::RampTB: { const float t = std::clamp(in(2, 1), 0.0f, 1.0f); each([&](int k) { return in(1, k) * (1 - t) + in(0, k) * t; }); break; }
        case Op::SplitLR: { const bool right = in(3, 0) >= in(2, 0); each([&](int k) { return right ? in(1, k) : in(0, k); }); break; }
        case Op::SplitTB: { const bool top = in(3, 1) >= in(2, 0); each([&](int k) { return top ? in(0, k) : in(1, k); }); break; }
        case Op::Noise2d: {
            const float x = in(2, 0), y = in(2, 1);
            Value nv;
            if (N == 1) nv = Value::splat(perlinNoise2d(x, y));
            else {
                nv = perlinNoise2dVec3(x, y);
                if (N == 4) nv[3] = perlinNoise2d(x + 19.0f, y + 73.0f);
            }
            each([&](int k) { return nv[k] * in(0, k) + in(1, 0); });
            break;
        }
        case Op::Fractal2d: {
            float x = in(3, 0), y = in(3, 1);
            const float lac = in(1, 0), dim = in(2, 0);
            Value sum;
            float amp = 1.0f;
            for (int o = 0; o < n.ip; ++o) {
                if (N == 1) sum[0] += amp * perlinNoise2d(x, y);
                else {
                    const Value v3 = perlinNoise2dVec3(x, y);
                    for (int k = 0; k < 3; ++k) sum[k] += amp * v3[k];
                    if (N == 4) sum[3] += amp * perlinNoise2d(x + 19.0f, y + 73.0f);
                }
                amp *= dim;
                x *= lac;
                y *= lac;
            }
            if (N == 1) sum = Value::splat(sum[0]);
            each([&](int k) { return sum[k] * in(0, k); });
            break;
        }
        case Op::CellNoise2d: {
            const float x = in(0, 0), y = in(0, 1);
            if (N == 1) return Value::splat(cellNoise2d(x, y));
            return cellNoise2dVec3(x, y);
        }
        case Op::WorleyNoise2d: return worleyNoise2d(in(0, 0), in(0, 1), in(1, 0), n.ip, N);
        case Op::Noise3d: {
            // girişler: amplitude, pivot, position
            const Vec3f p(in(2, 0), in(2, 1), in(2, 2));
            Value nv = (N == 1) ? Value::splat(perlinNoise3d(p)) : perlinNoise3dVec3(p);
            if (N == 4) nv[3] = perlinNoise3d(p + Vec3f(31.0f, 59.0f, 83.0f));
            each([&](int k) { return nv[k] * in(0, k) + in(1, 0); });
            break;
        }
        case Op::Fractal3d: {
            // girişler: amplitude, lacunarity, diminish, position; ip = oktav
            Vec3f p(in(3, 0), in(3, 1), in(3, 2));
            const float lac = in(1, 0), dim = in(2, 0);
            Value sum;
            float amp = 1.0f;
            for (int o = 0; o < n.ip; ++o) {
                if (N == 1) sum[0] += amp * perlinNoise3d(p);
                else {
                    const Value v3 = perlinNoise3dVec3(p);
                    for (int k = 0; k < 3; ++k) sum[k] += amp * v3[k];
                    if (N == 4) sum[3] += amp * perlinNoise3d(p + Vec3f(31.0f, 59.0f, 83.0f));
                }
                amp *= dim;
                p = p * lac;
            }
            if (N == 1) sum = Value::splat(sum[0]);
            each([&](int k) { return sum[k] * in(0, k); });
            break;
        }
        case Op::CellNoise3d: {
            const Vec3f p(in(0, 0), in(0, 1), in(0, 2));
            return (N == 1) ? Value::splat(cellNoise3d(p)) : cellNoise3dVec3(p);
        }
        case Op::WorleyNoise3d:
            return worleyNoise3d(Vec3f(in(0, 0), in(0, 1), in(0, 2)), in(1, 0), n.ip, N);
        case Op::Triplanar: {
            // ip = imageIdx (veya 3 ayrı görüntü yerine tek görüntü 3 eksene izdüşürülür); girişler: position, normal, blend
            const Vec3f p(in(0, 0), in(0, 1), in(0, 2));
            const Vec3f nn(std::abs(in(1, 0)), std::abs(in(1, 1)), std::abs(in(1, 2)));
            const float sharp = std::max(0.1f, in(2, 0));
            const float wx = std::pow(nn.x, sharp);
            const float wy = std::pow(nn.y, sharp);
            const float wz = std::pow(nn.z, sharp);
            const float wsum = std::max(wx + wy + wz, 1e-6f);
            const GraphImage& img = g.m_images[static_cast<size_t>(n.ip)];
            const Value cx = img.sample(p.z, p.y);
            const Value cy = img.sample(p.x, p.z);
            const Value cz = img.sample(p.x, p.y);
            each([&](int k) { return (cx[k] * wx + cy[k] * wy + cz[k] * wz) / wsum; });
            break;
        }
        // Birleştirme düğümleri: girişler fg, bg, mix (Inside/Outside: in, mask)
        case Op::Plus: each([&](int k) { const float m = in(2, 0); return m * (in(1, k) + in(0, k)) + (1 - m) * in(1, k); }); break;
        case Op::Minus: each([&](int k) { const float m = in(2, 0); return m * (in(1, k) - in(0, k)) + (1 - m) * in(1, k); }); break;
        case Op::Difference: each([&](int k) { const float m = in(2, 0); return m * std::abs(in(1, k) - in(0, k)) + (1 - m) * in(1, k); }); break;
        case Op::Screen:
            each([&](int k) { const float m = in(2, 0); return m * (1 - (1 - in(0, k)) * (1 - in(1, k))) + (1 - m) * in(1, k); });
            break;
        case Op::Burn:
            each([&](int k) {
                const float fg = in(0, k), bg = in(1, k), m = in(2, 0);
                if (std::abs(fg) < 1e-6f) return 0.0f;
                return m * (1 - (1 - bg) / fg) + (1 - m) * bg;
            });
            break;
        case Op::Dodge:
            each([&](int k) {
                const float fg = in(0, k), bg = in(1, k), m = in(2, 0);
                if (std::abs(1 - fg) < 1e-6f) return 0.0f;
                return m * (bg / (1 - fg)) + (1 - m) * bg;
            });
            break;
        case Op::Inside: each([&](int k) { return in(0, k) * in(1, 0); }); break;
        case Op::Outside: each([&](int k) { return in(0, k) * (1 - in(1, 0)); }); break;
        case Op::Premult: r = Value{{in(0, 0) * in(0, 3), in(0, 1) * in(0, 3), in(0, 2) * in(0, 3), in(0, 3)}}; break;
        case Op::Unpremult: {
            const float a = in(0, 3);
            r = Value{{safeDiv(in(0, 0), a), safeDiv(in(0, 1), a), safeDiv(in(0, 2), a), a}};
            break;
        }
        // Porter-Duff alfa birleştirme operatörleri (fg, bg, mix; önceden çarpılmış RGBA)
        case Op::Over: {
            const float fa = in(0, 3), m = n.in.size() > 2 ? in(2, 0) : 1.0f;
            each([&](int k) {
                const float res = in(0, k) + in(1, k) * (1.0f - fa);
                return m * res + (1.0f - m) * in(1, k);
            });
            break;
        }
        case Op::In: {
            const float ba = in(1, 3), m = n.in.size() > 2 ? in(2, 0) : 1.0f;
            each([&](int k) { return m * (in(0, k) * ba) + (1.0f - m) * in(1, k); });
            break;
        }
        case Op::Out: {
            const float ba = in(1, 3), m = n.in.size() > 2 ? in(2, 0) : 1.0f;
            each([&](int k) { return m * (in(0, k) * (1.0f - ba)) + (1.0f - m) * in(1, k); });
            break;
        }
        case Op::Mask: {
            const float fa = in(0, 3), m = n.in.size() > 2 ? in(2, 0) : 1.0f;
            each([&](int k) { return m * (in(1, k) * fa) + (1.0f - m) * in(1, k); });
            break;
        }
        case Op::Matte: {
            const float fa = in(0, 3), m = n.in.size() > 2 ? in(2, 0) : 1.0f;
            each([&](int k) {
                const float res = (k < 3) ? (in(0, k) * fa + in(1, k) * (1.0f - fa)) : (fa + in(1, 3) * (1.0f - fa));
                return m * res + (1.0f - m) * in(1, k);
            });
            break;
        }
        }
        return r;
    }
};

Value Graph::eval(int out, Vec2f st) const {
    const std::vector<int> order = schedule(out);
    Evaluator e(*this, order);
    return e.run(out, st);
}

Value Graph::eval3D(int out, Vec3f pos, Vec3f normal, Vec2f st) const {
    const std::vector<int> order = schedule(out);
    Evaluator e(*this, order);
    e.pos3 = pos;
    e.norm3 = normal;
    return e.run(out, st);
}

// ─────────────────────────────── Pişirme ───────────────────────────────

std::optional<LinearMap> linearMap(const Graph& g, int i, int depth) {
    if (i < 0 || depth > 64) return std::nullopt;
    const Node& node = g.node(i);
    LinearMap r;
    r.n = node.n;
    if (!g.varying(i)) {
        const Value v = g.eval(i, Vec2f(0.0f));
        for (int k = 0; k < 4; ++k) r.b[k] = v[node.n == 1 ? 0 : k];
        return r;
    }
    if (node.op == Op::Image || node.op == Op::TexCoord) {
        r.source = i;
        for (int k = 0; k < node.n; ++k) r.a[k][k] = 1.0f;
        return r;
    }
    std::vector<LinearMap> in;
    for (int j : node.in) {
        auto m = linearMap(g, j, depth + 1);
        if (!m) return std::nullopt;
        if (m->source >= 0) {
            // Belge birkaç texcoord düğümü taşıyabilir; hepsi aynı UV'dir.
            const bool same = r.source < 0 || r.source == m->source ||
                              (g.node(r.source).op == Op::TexCoord && g.node(m->source).op == Op::TexCoord);
            if (!same) return std::nullopt;
            r.source = m->source;
        }
        in.push_back(*m);
    }
    // Girişin k bileşeni (tek bileşenli giriş yayılır) ve satır işlemleri.
    struct Row { float a[4]; float b; };
    auto row = [&](size_t j, int k) {
        const LinearMap& m = in[j];
        const int s = m.n == 1 ? 0 : k;
        return Row{{m.a[s][0], m.a[s][1], m.a[s][2], m.a[s][3]}, m.b[s]};
    };
    auto isConst = [&](size_t j) { return in[j].source < 0; };
    auto put = [&](int k, const Row& v) { std::copy(std::begin(v.a), std::end(v.a), r.a[k]); r.b[k] = v.b; };
    auto axpy = [](const Row& x, float s, const Row& y, float t) { // s·x + t·y
        Row o{};
        for (int c = 0; c < 4; ++c) o.a[c] = s * x.a[c] + t * y.a[c];
        o.b = s * x.b + t * y.b;
        return o;
    };
    const Row zero{};
    switch (node.op) {
    case Op::Add: for (int k = 0; k < r.n; ++k) put(k, axpy(row(0, k), 1.0f, row(1, k), 1.0f)); return r;
    case Op::Subtract: for (int k = 0; k < r.n; ++k) put(k, axpy(row(0, k), 1.0f, row(1, k), -1.0f)); return r;
    case Op::Invert: for (int k = 0; k < r.n; ++k) put(k, axpy(row(1, k), 1.0f, row(0, k), -1.0f)); return r;
    case Op::Multiply: {
        if (!isConst(0) && !isConst(1)) return std::nullopt;
        const size_t c = isConst(0) ? 0 : 1;
        for (int k = 0; k < r.n; ++k) put(k, axpy(row(1 - c, k), row(c, k).b, zero, 0.0f));
        return r;
    }
    case Op::Divide:
        if (!isConst(1)) return std::nullopt;
        for (int k = 0; k < r.n; ++k) {
            const float d = row(1, k).b;
            if (d == 0.0f) return std::nullopt;
            put(k, axpy(row(0, k), 1.0f / d, zero, 0.0f));
        }
        return r;
    case Op::Mix:
        if (!isConst(2)) return std::nullopt;
        for (int k = 0; k < r.n; ++k) put(k, axpy(row(0, k), row(2, k).b, row(1, k), 1.0f - row(2, k).b));
        return r;
    case Op::Remap:
        for (size_t j = 1; j < in.size(); ++j)
            if (!isConst(j)) return std::nullopt;
        for (int k = 0; k < r.n; ++k) {
            const float il = row(1, k).b, ih = row(2, k).b, ol = row(3, k).b, oh = row(4, k).b;
            if (ih == il) return std::nullopt;
            const float s = (oh - ol) / (ih - il);
            Row v = axpy(row(0, k), s, zero, 0.0f);
            v.b += ol - il * s;
            put(k, v);
        }
        return r;
    case Op::Clamp:
        if (!isConst(1) || !isConst(2)) return std::nullopt;
        for (int k = 0; k < r.n; ++k) { // [0, 1] doku sınırları hiç zorlamıyorsa etkisizdir
            const Row v = row(0, k);
            float lo = v.b, hi = v.b;
            for (float c : v.a) (c < 0.0f ? lo : hi) += c;
            if (lo < row(1, k).b - 1e-5f || hi > row(2, k).b + 1e-5f) return std::nullopt;
            put(k, v);
        }
        return r;
    case Op::DotProduct: {
        if (!isConst(0) && !isConst(1)) return std::nullopt;
        const size_t c = isConst(0) ? 0 : 1;
        Row v{};
        for (int k = 0; k < in[0].n; ++k) v = axpy(v, 1.0f, row(1 - c, k), row(c, k).b);
        put(0, v);
        return r;
    }
    case Op::Combine: {
        int k = 0;
        for (size_t j = 0; j < in.size(); ++j)
            for (int c = 0; c < in[j].n && k < 4; ++c) put(k++, row(j, c));
        return r;
    }
    case Op::Extract: put(0, row(0, std::clamp(node.ip, 0, 3))); return r;
    case Op::Convert:
        for (int k = 0; k < r.n; ++k) {
            if (in[0].n == 1 || k < in[0].n) put(k, row(0, k));
            else r.b[k] = k == 3 ? 1.0f : 0.0f;
        }
        return r;
    case Op::Rotate2d: { // (c·x + s·y, −s·x + c·y): saat yönünde, derece
        if (!isConst(1)) return std::nullopt;
        const float w = row(1, 0).b * DEG_TO_RAD, c = std::cos(w), s = std::sin(w);
        put(0, axpy(row(0, 0), c, row(0, 1), s));
        put(1, axpy(row(0, 0), -s, row(0, 1), c));
        return r;
    }
    default: return std::nullopt;
    }
}

namespace {

/// Düğüm texcoord'un sabit parametreli afin dönüşümü mü? Öyleyse @p chain'de zincirin düğümleri işaretlenir.
std::optional<Affine2> affineOf(const Graph& g, int i, std::vector<char>& chain) {
    const auto m = linearMap(g, i);
    if (!m || m->n != 2 || m->source < 0 || g.node(m->source).op != Op::TexCoord) return std::nullopt;
    for (int j : g.schedule(i))
        if (g.varying(j)) chain[static_cast<size_t>(j)] = 1;
    Affine2 r;
    for (int k = 0; k < 2; ++k) {
        r.m[3 * k] = m->a[k][0];
        r.m[3 * k + 1] = m->a[k][1];
        r.m[3 * k + 2] = m->b[k];
    }
    return r;
}

} // namespace

BakeResult bake(const Graph& g, int out, const BakeOptions& opt) {
    BakeResult res;
    res.components = g.componentsOf(out);
    const std::vector<int> order = g.schedule(out);
    if (!g.varying(out)) {
        res.kind = BakeResult::Kind::Constant;
        res.value = g.eval(out, Vec2f(0.0f));
        if (res.components == 1) res.value = Value::splat(res.value[0]);
        return res;
    }

    // Doku uzayı uygun mu? Her görüntünün texcoord'u afin ve ortak; texcoord başka yerde okunmuyor.
    std::vector<char> chain(static_cast<size_t>(g.size()), 0);
    std::vector<int> images;
    bool texSpace = true;
    std::optional<Affine2> shared;
    int texW = 0, texH = 0;
    float maxScale = 1.0f;
    for (int i : order) {
        const Node& n = g.node(i);
        if (n.op != Op::Image) continue;
        images.push_back(i);
        const GraphImage& img = g.image(n.ip);
        std::optional<Affine2> a = n.in.empty() ? std::optional<Affine2>(Affine2{}) : affineOf(g, n.in[0], chain);
        // Doku uzayında pişmiş görüntü malzemenin UV'siyle döşenir: yalnız döşenen (periodic) görüntüler.
        if (img.uMode != 2 || img.vMode != 2) a.reset();
        if (!a) {
            texSpace = false;
        } else {
            const float sx = std::sqrt(a->m[0] * a->m[0] + a->m[3] * a->m[3]);
            const float sy = std::sqrt(a->m[1] * a->m[1] + a->m[4] * a->m[4]);
            maxScale = std::max({maxScale, sx, sy});
            if (!shared) shared = a;
            else if (!(*shared == *a)) texSpace = false;
        }
        if (img.width() * img.height() > texW * texH) {
            texW = img.width();
            texH = img.height();
        }
    }
    if (images.empty() || !opt.allowTextureSpace) texSpace = false;
    if (texSpace) {
        for (int i : order) {
            const Node& n = g.node(i);
            if (chain[static_cast<size_t>(i)] || n.op == Op::Image) continue;
            if (n.op == Op::TexCoord) texSpace = false;
            for (int j : n.in)
                if (chain[static_cast<size_t>(j)]) texSpace = false;
        }
    }

    int W, H;
    if (opt.fixedResolution > 0 && !texSpace) {
        W = H = std::clamp(opt.fixedResolution, 16, 8192);
    } else if (texSpace) {
        W = std::clamp(texW, 1, opt.maxResolution);
        H = std::clamp(texH, 1, opt.maxResolution);
        res.uv = *shared;
    } else if (!images.empty()) {
        const int side = static_cast<int>(std::ceil(static_cast<float>(std::max(texW, texH)) * maxScale));
        W = H = std::clamp(side, std::min(256, opt.maxResolution), opt.maxResolution);
    } else {
        W = H = std::clamp(opt.proceduralResolution, 16, opt.maxResolution);
    }
    res.textureSpace = texSpace;
    res.kind = BakeResult::Kind::Texture;
    res.width = W;
    res.height = H;
    if (opt.planOnly) return res;
    res.image = Image(W, H);
    const bool wantAlpha = res.components == 4;
    if (wantAlpha) res.alpha.assign(static_cast<size_t>(W) * static_cast<size_t>(H), 1.0f);
    std::vector<char> skip = texSpace ? chain : std::vector<char>();
    const int sub = std::clamp(opt.samples, 1, 4);
    const float weight = 1.0f / static_cast<float>(sub * sub);

    parallelFor2D(W, H, [&](int x0, int x1, int y0, int y1) {
        if (opt.cancel && opt.cancel->load(std::memory_order_relaxed)) return;
        Evaluator e(g, order);
        e.texSpace = texSpace;
        if (texSpace) e.skip = &skip;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                Value v;
                for (int s = 0; s < sub * sub; ++s) {
                    const float ox = (static_cast<float>(s % sub) + 0.5f) / static_cast<float>(sub), oy = (static_cast<float>(s / sub) + 0.5f) / static_cast<float>(sub);
                    const Vec2f st(opt.origin.x + (static_cast<float>(x) + ox) / static_cast<float>(W),
                                   opt.origin.y + 1.0f - (static_cast<float>(y) + oy) / static_cast<float>(H));
                    Value one = e.run(out, st);
                    if (res.components == 1) one = Value::splat(one[0]);
                    for (int k = 0; k < 4; ++k)
                        if (std::isfinite(one[k])) v[k] += one[k] * weight;
                }
                res.image.setPixel(x, y, Color3f(v[0], v[1], v[2]));
                if (wantAlpha) res.alpha[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = v[3];
            }
    }, 32);
    if (opt.cancel && opt.cancel->load()) return res;
    double sum[4] = {0, 0, 0, 0};
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const Color3f c = res.image.getPixel(x, y);
            sum[0] += c.r;
            sum[1] += c.g;
            sum[2] += c.b;
            sum[3] += wantAlpha ? res.alpha[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] : 1.0;
        }
    const double inv = 1.0 / (static_cast<double>(W) * static_cast<double>(H));
    for (int k = 0; k < 4; ++k) res.value[k] = static_cast<float>(sum[k] * inv);
    return res;
}

std::vector<Value> evalGrid(const Graph& g, const std::vector<int>& outs, int w, int h) {
    std::vector<Value> r(outs.size() * static_cast<size_t>(w) * static_cast<size_t>(h));
    // Bütün çıktıların ortak sırası: paylaşılan düğümler bir kez hesaplanır.
    std::vector<char> mark(static_cast<size_t>(g.size()), 0);
    for (int out : outs)
        for (int i : g.schedule(out)) mark[static_cast<size_t>(i)] = 1;
    std::vector<int> order;
    for (int i = 0; i < g.size(); ++i)
        if (mark[static_cast<size_t>(i)]) order.push_back(i);
    if (order.empty()) return r;
    parallelFor2D(w, h, [&](int x0, int x1, int y0, int y1) {
        Evaluator e(g, order);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                e.run(order.back(), Vec2f((static_cast<float>(x) + 0.5f) / static_cast<float>(w), 1.0f - (static_cast<float>(y) + 0.5f) / static_cast<float>(h)));
                for (size_t k = 0; k < outs.size(); ++k) {
                    Value v = e.val[static_cast<size_t>(outs[k])];
                    if (g.componentsOf(outs[k]) == 1) v = Value::splat(v[0]);
                    r[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * outs.size() + k] = v;
                }
            }
    }, 16);
    return r;
}

// ─────────────────────────────── Temel düğümler ───────────────────────────────

namespace {

struct Prim {
    const char* category;
    Op op;
    std::vector<const char*> inputs; ///< sıra Evaluator'ın beklediği sıra
    int fixedN = 0;                  ///< > 0: çıktı bileşeni sabit (dotproduct → 1)
    std::vector<int> inN = {};       ///< girişlerin bileşen sayısı (0: çıktınınki)
};

const std::vector<Prim>& prims() {
    static const std::vector<Prim> p = {
        {"add", Op::Add, {"in1", "in2"}},
        {"subtract", Op::Subtract, {"in1", "in2"}},
        {"multiply", Op::Multiply, {"in1", "in2"}},
        {"divide", Op::Divide, {"in1", "in2"}},
        {"modulo", Op::Modulo, {"in1", "in2"}},
        {"power", Op::Power, {"in1", "in2"}},
        {"min", Op::Min, {"in1", "in2"}},
        {"max", Op::Max, {"in1", "in2"}},
        {"atan2", Op::Atan2, {"iny", "inx"}},
        {"absval", Op::Abs, {"in"}},
        {"floor", Op::Floor, {"in"}},
        {"ceil", Op::Ceil, {"in"}},
        {"round", Op::Round, {"in"}},
        {"fract", Op::Fract, {"in"}},
        {"sign", Op::Sign, {"in"}},
        {"sqrt", Op::Sqrt, {"in"}},
        {"exp", Op::Exp, {"in"}},
        {"ln", Op::Ln, {"in"}},
        {"sin", Op::Sin, {"in"}},
        {"cos", Op::Cos, {"in"}},
        {"tan", Op::Tan, {"in"}},
        {"asin", Op::Asin, {"in"}},
        {"acos", Op::Acos, {"in"}},
        {"invert", Op::Invert, {"in", "amount"}},
        {"clamp", Op::Clamp, {"in", "low", "high"}},
        {"mix", Op::Mix, {"fg", "bg", "mix"}},
        {"remap", Op::Remap, {"in", "inlow", "inhigh", "outlow", "outhigh"}},
        {"smoothstep", Op::Smoothstep, {"in", "low", "high"}},
        {"and", Op::And, {"in1", "in2"}, 1, {1, 1}},
        {"or", Op::Or, {"in1", "in2"}, 1, {1, 1}},
        {"not", Op::Not, {"in"}, 1, {1}},
        {"crossproduct", Op::CrossProduct, {"in1", "in2"}, 3, {3, 3}},
        {"rotate2d", Op::Rotate2d, {"in", "amount"}, 2, {2, 1}},
        {"rgbtohsv", Op::RgbToHsv, {"in"}},
        {"hsvtorgb", Op::HsvToRgb, {"in"}},
        {"luminance", Op::Luminance, {"in", "lumacoeffs"}, 0, {0, 3}},
        {"ramplr", Op::RampLR, {"valuel", "valuer", "texcoord"}, 0, {0, 0, 2}},
        {"ramptb", Op::RampTB, {"valuet", "valueb", "texcoord"}, 0, {0, 0, 2}},
        {"splitlr", Op::SplitLR, {"valuel", "valuer", "center", "texcoord"}, 0, {0, 0, 1, 2}},
        {"splittb", Op::SplitTB, {"valuet", "valueb", "center", "texcoord"}, 0, {0, 0, 1, 2}},
        {"cellnoise2d", Op::CellNoise2d, {"texcoord"}, 0, {2}},
        {"cellnoise3d", Op::CellNoise3d, {"position"}, 0, {3}},
        {"plus", Op::Plus, {"fg", "bg", "mix"}, 0, {0, 0, 1}},
        {"minus", Op::Minus, {"fg", "bg", "mix"}, 0, {0, 0, 1}},
        {"difference", Op::Difference, {"fg", "bg", "mix"}, 0, {0, 0, 1}},
        {"burn", Op::Burn, {"fg", "bg", "mix"}, 0, {0, 0, 1}},
        {"dodge", Op::Dodge, {"fg", "bg", "mix"}, 0, {0, 0, 1}},
        {"screen", Op::Screen, {"fg", "bg", "mix"}, 0, {0, 0, 1}},
        {"over", Op::Over, {"fg", "bg", "mix"}, 4, {4, 4, 1}},
        {"in", Op::In, {"fg", "bg", "mix"}, 4, {4, 4, 1}},
        {"out", Op::Out, {"fg", "bg", "mix"}, 4, {4, 4, 1}},
        {"mask", Op::Mask, {"fg", "bg", "mix"}, 4, {4, 4, 1}},
        {"matte", Op::Matte, {"fg", "bg", "mix"}, 4, {4, 4, 1}},
        {"inside", Op::Inside, {"in", "mask"}, 0, {0, 1}},
        {"outside", Op::Outside, {"in", "mask"}, 0, {0, 1}},
        {"premult", Op::Premult, {"in"}},
        {"unpremult", Op::Unpremult, {"in"}},
    };
    return p;
}

/// Grafiğin UV kümesini kaydeder; başka bir küme zaten okunduysa false.
bool useUvSet(BuildContext& ctx, const std::string& name) {
    if (!ctx.primvarSet) {
        ctx.primvarSet = true;
        ctx.primvar = name;
        return true;
    }
    return ctx.primvar == name;
}

/// MaterialX adres kipi; UsdUVTexture'ın "black" kipi de sabit (varsayılan renk) olarak okunur.
int addressMode(const std::string& s) {
    if (s == "constant" || s == "black") return 0;
    if (s == "clamp") return 1;
    if (s == "mirror") return 3;
    return 2;
}

/// Girişin bileşen sayısı belirsiz olduğunda (in1 color3 ya da float olabilir: "FA" çeşitleri)
/// çözümleyici doğru türü verir; burada istenen bileşen yalnız sabitin genişliği içindir.
int need(InputResolver& in, BuildContext&, const char* name, int n, bool& ok) {
    const int r = in.input(name, n);
    if (r < 0) ok = false;
    return r;
}

} // namespace

int buildPrimitive(BuildContext& ctx, const std::string& category, int n, InputResolver& in) {
    Graph& g = *ctx.graph;
    bool ok = true;
    auto fail = [&]() {
        ctx.unsupported.push_back(category);
        return -1;
    };
    if (category == "constant") {
        const int v = need(in, ctx, "value", n, ok);
        return ok ? v : -1;
    }
    if (category == "dot") {
        const int v = need(in, ctx, "in", n, ok);
        return ok ? v : -1;
    }
    if (category == "position") {
        return g.add(Op::Position, 3, {});
    }
    if (category == "normal") {
        return g.add(Op::Normal, 3, {});
    }
    if (category == "texcoord") {
        int index = 0;
        const int iv = in.input("index", 1);
        if (iv >= 0 && !g.varying(iv)) index = static_cast<int>(g.eval(iv, Vec2f(0.0f))[0]);
        if (n != 2 || !useUvSet(ctx, index == 0 ? std::string() : "st" + std::to_string(index))) return fail();
        return g.add(Op::TexCoord, 2, {});
    }
    if (category == "geompropvalue") {
        // Yalnız UV kümesi okunabilir (vector2); renk, ağırlık gibi değişkenler noktaya bağlı.
        const std::string prop = in.string("geomprop");
        if (n != 2 || !useUvSet(ctx, prop == "UV0" ? std::string() : prop)) return fail();
        return g.add(Op::TexCoord, 2, {});
    }
    if (category == "convert") {
        const int v = need(in, ctx, "in", 0, ok);
        if (!ok) return -1;
        return g.add(Op::Convert, n, {v});
    }
    if (category == "extract") {
        const int v = need(in, ctx, "in", 0, ok);
        const int idx = need(in, ctx, "index", 1, ok);
        if (!ok) return -1;
        if (g.varying(idx)) return fail();
        return g.add(Op::Extract, 1, {v}, static_cast<int>(g.eval(idx, Vec2f(0.0f))[0]));
    }
    if (category == "combine2" || category == "combine3" || category == "combine4") {
        const int count = category.back() - '0';
        std::vector<int> ins;
        for (int k = 1; k <= count; ++k) {
            const std::string name = "in" + std::to_string(k);
            const int v = in.input(name, 0);
            if (v < 0) {
                if (k == 1) return -1;
                break; // combine2_vector4VB gibi iki girişli çeşitler
            }
            ins.push_back(v);
        }
        return g.add(Op::Combine, n, ins);
    }
    if (category == "dotproduct" || category == "magnitude" || category == "normalize") {
        const int a = need(in, ctx, category == "dotproduct" ? "in1" : "in", 0, ok);
        if (!ok) return -1;
        if (category == "dotproduct") {
            const int b = need(in, ctx, "in2", 0, ok);
            if (!ok) return -1;
            return g.add(Op::DotProduct, 1, {a, b});
        }
        return g.add(category == "magnitude" ? Op::Magnitude : Op::Normalize, category == "magnitude" ? 1 : n, {a});
    }
    if (category == "ifgreater" || category == "ifgreatereq" || category == "ifequal") {
        const Op op = category == "ifgreater" ? Op::IfGreater : (category == "ifgreatereq" ? Op::IfGreaterEq : Op::IfEqual);
        const int a = need(in, ctx, "value1", 1, ok), b = need(in, ctx, "value2", 1, ok);
        if (!ok) return -1;
        if (!g.varying(a) && !g.varying(b)) {
            const float x = g.eval(a, Vec2f(0.0f))[0], y = g.eval(b, Vec2f(0.0f))[0];
            const bool c = op == Op::IfGreater ? x > y : (op == Op::IfGreaterEq ? x >= y : x == y);
            const int v = in.input(c ? "in1" : "in2", n);
            if (v >= 0) return v;
            if (in.input("in1", n) >= 0) return -1;
            return g.constant(Value::splat(c ? 1.0f : 0.0f), 1);
        }
        const int t = in.input("in1", n);
        const int f = t >= 0 ? in.input("in2", n) : -1;
        if (t < 0 || f < 0) return g.add(op, 1, {a, b});
        return g.add(op, n, {a, b, t, f});
    }
    if (category == "noise2d" || category == "fractal2d" || category == "worleynoise2d") {
        if (category == "noise2d") {
            const int amp = need(in, ctx, "amplitude", n, ok), piv = need(in, ctx, "pivot", 1, ok), tc = need(in, ctx, "texcoord", 2, ok);
            if (!ok) return -1;
            return g.add(Op::Noise2d, n, {amp, piv, tc});
        }
        if (category == "fractal2d") {
            const int amp = need(in, ctx, "amplitude", n, ok), oct = need(in, ctx, "octaves", 1, ok);
            const int lac = need(in, ctx, "lacunarity", 1, ok), dim = need(in, ctx, "diminish", 1, ok);
            const int tc = need(in, ctx, "texcoord", 2, ok);
            if (!ok || g.varying(oct)) return -1;
            const int octaves = std::clamp(static_cast<int>(g.eval(oct, Vec2f(0.0f))[0]), 0, 16);
            return g.add(Op::Fractal2d, n, {amp, lac, dim, tc}, octaves);
        }
        const int tc = need(in, ctx, "texcoord", 2, ok), jit = need(in, ctx, "jitter", 1, ok);
        const int style = in.input("style", 1);
        if (!ok) return -1;
        const int st = style >= 0 && !g.varying(style) ? static_cast<int>(g.eval(style, Vec2f(0.0f))[0]) : 0;
        return g.add(Op::WorleyNoise2d, n, {tc, jit}, st);
    }
    if (category == "noise3d" || category == "fractal3d" || category == "worleynoise3d") {
        if (category == "noise3d") {
            const int amp = need(in, ctx, "amplitude", n, ok), piv = need(in, ctx, "pivot", 1, ok), pos = need(in, ctx, "position", 3, ok);
            if (!ok) return -1;
            return g.add(Op::Noise3d, n, {amp, piv, pos});
        }
        if (category == "fractal3d") {
            const int amp = need(in, ctx, "amplitude", n, ok), oct = need(in, ctx, "octaves", 1, ok);
            const int lac = need(in, ctx, "lacunarity", 1, ok), dim = need(in, ctx, "diminish", 1, ok);
            const int pos = need(in, ctx, "position", 3, ok);
            if (!ok || g.varying(oct)) return -1;
            const int octaves = std::clamp(static_cast<int>(g.eval(oct, Vec2f(0.0f))[0]), 0, 16);
            return g.add(Op::Fractal3d, n, {amp, lac, dim, pos}, octaves);
        }
        const int pos = need(in, ctx, "position", 3, ok), jit = need(in, ctx, "jitter", 1, ok);
        const int style = in.input("style", 1);
        if (!ok) return -1;
        const int st = style >= 0 && !g.varying(style) ? static_cast<int>(g.eval(style, Vec2f(0.0f))[0]) : 0;
        return g.add(Op::WorleyNoise3d, n, {pos, jit}, st);
    }
    if (category == "triplanarprojection") {
        std::string path, cs;
        int pos = in.input("position", 3);
        if (pos < 0) pos = g.add(Op::Position, 3, {});
        int nrm = in.input("normal", 3);
        if (nrm < 0) nrm = g.add(Op::Normal, 3, {});
        int blend = in.input("blend", 1);
        if (blend < 0) blend = g.constant(Value::splat(4.0f), 1);
        if (!in.file("filex", path, cs) && !in.file("file", path, cs)) return fail();
        if (!ctx.loadImage) return fail();
        std::shared_ptr<const GraphImage> loaded = ctx.loadImage(path, cs, n >= 3, ctx.user);
        if (!loaded || !loaded->rgb) return fail();
        GraphImage img = *loaded;
        const int id = g.addImage(std::move(img));
        return g.add(Op::Triplanar, n, {pos, nrm, blend}, id);
    }
    if (category == "image") {
        std::string path, cs;
        const int tc = need(in, ctx, "texcoord", 2, ok);
        const int def = need(in, ctx, "default", n, ok);
        if (!ok) return -1;
        GraphImage img;
        img.fallback = g.varying(def) ? Value{} : g.eval(def, Vec2f(0.0f));
        if (g.componentsOf(def) == 1) img.fallback = Value::splat(img.fallback[0]);
        img.uMode = addressMode(in.string("uaddressmode"));
        img.vMode = addressMode(in.string("vaddressmode"));
        if (!in.file("file", path, cs) || !ctx.loadImage) return g.constant(img.fallback, n);
        if (path.find("<UDIM>") != std::string::npos) {
            const auto tiles = resolveUdimTiles(path);
            for (const auto& [udim, tilePath] : tiles) {
                std::shared_ptr<const GraphImage> loaded = ctx.loadImage(tilePath, cs, n >= 3, ctx.user);
                if (!loaded || !loaded->rgb) continue;
                UdimTile ut;
                ut.uTile = (udim - 1001) % 10;
                ut.vTile = (udim - 1001) / 10;
                ut.rgb = loaded->rgb;
                ut.alpha = loaded->alpha;
                img.udimTiles.push_back(std::move(ut));
                img.key += "|" + loaded->key;
                img.encoding = loaded->encoding;
            }
            if (img.udimTiles.empty()) return g.constant(img.fallback, n);
            img.file = path;
            const int id = g.addImage(std::move(img));
            return g.add(Op::Image, n, {tc}, id);
        }
        std::shared_ptr<const GraphImage> loaded = ctx.loadImage(path, cs, n >= 3, ctx.user);
        if (!loaded || !loaded->rgb) return g.constant(img.fallback, n);
        img.rgb = loaded->rgb;
        img.alpha = loaded->alpha;
        img.key = loaded->key;
        img.encoding = loaded->encoding;
        img.file = path;
        const int id = g.addImage(std::move(img));
        return g.add(Op::Image, n, {tc}, id);
    }
    // Pişirilemeyen (zaman ya da özel uzay dönüşümü isteyen) temel düğümler.
    static const char* geometric[] = {"tangent", "bitangent", "geomcolor", "time", "frame",
                                      "heighttonormal", "hextiledimage", "hextilednormalmap",
                                      "flake2d", "flake3d", "rotate3d",
                                      "transformpoint", "transformvector", "transformnormal", "transformmatrix",
                                      "normalmap", "bump", "latlongimage", "blur"};
    for (const char* gname : geometric)
        if (category == gname) return fail();

    for (const Prim& p : prims()) {
        if (category != p.category) continue;
        const int outN = p.fixedN > 0 ? p.fixedN : n;
        std::vector<int> ins;
        for (size_t k = 0; k < p.inputs.size(); ++k) {
            const int want = k < p.inN.size() && p.inN[k] > 0 ? p.inN[k] : outN;
            const int v = need(in, ctx, p.inputs[k], want, ok);
            if (!ok) return -1;
            ins.push_back(v);
        }
        return g.add(p.op, outN, ins);
    }
    return -2;
}

} // namespace mtlx
} // namespace photon
