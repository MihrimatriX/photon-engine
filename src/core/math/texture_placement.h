// texture_placement.h — Dokunun yüzeydeki yeri: kaydırma, döndürme, tekrar. Tek kaynak: CPU malzemesi,
// yer değiştirme haritası, Vulkan gölgelendiricisi, gerçek zamanlı görünüm ve UV penceresi aynı matrisi kullanır.
#pragma once

#include "core/math/constants.h"
#include "core/math/vec.h"

#include <cmath>

namespace photon {

/// Dokuyu yüzeyde bir çıkartma gibi yerleştirir. Değerler GÖRÜNTÜNÜN hareketidir: offset (0.1, 0)
/// görüntüyü +u yönünde kaydırır, pozitif açı görüntüyü saat yönünün tersine çevirir (v aşağı bakar).
struct TexturePlacement {
    Vec2f offset{0.0f, 0.0f}; ///< UV birimi (kutu eşlemede sahne birimi)
    float rotation = 0.0f;    ///< derece
    float stretch = 1.0f;     ///< V tekrarı / U tekrarı (1 = eşit)

    bool isIdentity() const { return offset.x == 0.0f && offset.y == 0.0f && rotation == 0.0f && stretch == 1.0f; }
    bool operator==(const TexturePlacement& o) const {
        return offset.x == o.offset.x && offset.y == o.offset.y && rotation == o.rotation && stretch == o.stretch;
    }
};

/// Yüzey UV'sini doku koordinatına çeviren 2×3 matris: tex = M · uv + t.
struct TextureMatrix {
    float m00 = 1.0f, m01 = 0.0f, m10 = 0.0f, m11 = 1.0f;
    float tx = 0.0f, ty = 0.0f;

    Vec2f apply(const Vec2f& uv) const {
        return Vec2f(m00 * uv.x + m01 * uv.y + tx, m10 * uv.x + m11 * uv.y + ty);
    }
    /// Doku koordinatından yüzey UV'sine (UV penceresinde görüntüyü çizmek için).
    Vec2f applyInverse(const Vec2f& t) const {
        const float det = m00 * m11 - m01 * m10;
        const float inv = std::abs(det) > 1e-20f ? 1.0f / det : 0.0f;
        const float x = t.x - tx, y = t.y - ty;
        return Vec2f((m11 * x - m01 * y) * inv, (m00 * y - m10 * x) * inv);
    }
    /// Ortalama büyütme (mip seviyesi için): alan oranının karekökü.
    float meanScale() const { return std::sqrt(std::abs(m00 * m11 - m01 * m10)); }
    /// Normal haritasının xy'si (x sağ, y yukarı) görüntüyle birlikte döner.
    void rotateNormal(float& nx, float& ny) const {
        if (m01 == 0.0f && m00 > 0.0f) return;
        const float len = std::sqrt(m00 * m00 + m01 * m01);
        if (len <= 1e-20f) return;
        const float c = m00 / len, s = -m01 / len;
        const float x = c * nx - s * ny;
        ny = s * nx + c * ny;
        nx = x;
    }
};

/// @p repeat tekrar sayısı (U). @p centered: döndürme karonun ortası (0.5, 0.5) çevresinde; kutu
/// eşlemede false (karo yok, sahne orijini). Yalnız tekrar verildiğinde sonuç tam olarak uv · repeat'tir.
inline TextureMatrix textureMatrix(const TexturePlacement& p, float repeat, bool centered) {
    float c = 1.0f, s = 0.0f;
    float deg = std::fmod(p.rotation, 360.0f);
    if (deg < 0.0f) deg += 360.0f;
    // Dik açılar tam: 90° dönen doku piksel hizasını korur.
    if (deg == 90.0f) c = 0.0f, s = 1.0f;
    else if (deg == 180.0f) c = -1.0f, s = 0.0f;
    else if (deg == 270.0f) c = 0.0f, s = -1.0f;
    else if (deg != 0.0f) c = std::cos(deg * DEG_TO_RAD), s = std::sin(deg * DEG_TO_RAD);
    const float su = repeat, sv = repeat * p.stretch;
    const float px = centered ? 0.5f : 0.0f, py = px;
    const float qx = p.offset.x + px, qy = p.offset.y + py;
    TextureMatrix m;
    m.m00 = su * c;
    m.m01 = -su * s;
    m.m10 = sv * s;
    m.m11 = sv * c;
    m.tx = su * (px - (c * qx - s * qy));
    m.ty = sv * (py - (s * qx + c * qy));
    return m;
}

/// Yüzeydeki @p surfaceUv noktasına dokunun @p texCoord noktasını getiren kaydırma (döndürme ve tekrar
/// aynı kalır). İmleç altındaki noktayı sabit tutarak sürüklemek, ölçeklemek ve döndürmek için.
inline Vec2f textureOffsetFor(TexturePlacement p, float repeat, bool centered, const Vec2f& surfaceUv, const Vec2f& texCoord) {
    p.offset = Vec2f(0.0f, 0.0f);
    return surfaceUv - textureMatrix(p, repeat, centered).applyInverse(texCoord);
}

/// Kutu eşleme koordinatı: noktayı normalin baskın eksenine dik düzleme izdüşürür. Görüntü her yüzde dik ve
/// aynalanmadan durur (v aşağı bakar; üst yüzde yukarı = −z). GLSL eşleri: pathtracer_common.glsl, raster_view.cpp.
inline Vec2f boxMapCoord(const Vec3f& p, const Vec3f& n) {
    const float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
    if (ax >= ay && ax >= az) return Vec2f(n.x < 0.0f ? p.z : -p.z, -p.y);
    if (ay >= az) return Vec2f(p.x, n.y < 0.0f ? -p.z : p.z);
    return Vec2f(n.z < 0.0f ? -p.x : p.x, -p.y);
}

/// Kutu eşlemede görüntünün sağ yönü (teğet). cross(n, teğet) görüntünün yukarısıdır.
inline Vec3f boxMapTangent(const Vec3f& n) {
    const float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
    if (ax >= ay && ax >= az) return Vec3f(0.0f, 0.0f, n.x < 0.0f ? 1.0f : -1.0f);
    if (ay >= az) return Vec3f(1.0f, 0.0f, 0.0f);
    return Vec3f(n.z < 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f);
}

} // namespace photon
