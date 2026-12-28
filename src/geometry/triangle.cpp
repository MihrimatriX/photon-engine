// Tek üçgen ışın kesişimi (Möller–Trumbore 1997) ve kesişim noktasında normal, UV,
// teğet enterpolasyonu. Mesh dışındaki bağımsız üçgenler (ör. alan ışığı quad'ları) bunu kullanır.

#include "geometry/triangle.h"
#include "core/math/float_bits.h"
#include <algorithm>
#include <cmath>

namespace photon {

bool watertightTriangleIntersect(const Ray& ray, const Vec3f& v0, const Vec3f& v1, const Vec3f& v2,
                                 float& tOut, float& uOut, float& vOut) {
    // 1) Baskın ışın ekseni kz ve sarma yönünü koruyan permütasyon (kx, ky, kz).
    const Vec3f d = ray.direction;
    const float absX = std::abs(d.x);
    const float absY = std::abs(d.y);
    const float absZ = std::abs(d.z);
    int kz = (absX > absY) ? ((absX > absZ) ? 0 : 2) : ((absY > absZ) ? 1 : 2);
    const float dKz = d[kz];
    if (!(dKz != 0.0f)) return false;

    int kx = kz + 1;
    if (kx == 3) kx = 0;
    int ky = kx + 1;
    if (ky == 3) ky = 0;
    if (dKz < 0.0f) std::swap(kx, ky);

    // 2) Kesme (shear) ve ölçek sabitleri: ışını (0, 0, +z) eksenine eşler.
    const float Sz = 1.0f / dKz;
    const float Sx = d[kx] * Sz;
    const float Sy = d[ky] * Sz;

    // 3) Işın başlangıcına göre köşeler + 2B kesme izdüşümü.
    const Vec3f A = v0 - ray.origin;
    const Vec3f B = v1 - ray.origin;
    const Vec3f C = v2 - ray.origin;

    const float Ax = A[kx] - Sx * A[kz];
    const float Ay = A[ky] - Sy * A[kz];
    const float Bx = B[kx] - Sx * B[kz];
    const float By = B[ky] - Sy * B[kz];
    const float Cx = C[kx] - Sx * C[kz];
    const float Cy = C[ky] - Sy * C[kz];

    // 4) Ölçekli barisentrik kenar fonksiyonları: -ffast-math / FMA altında bile paylaşılan
    //    kenarda (P, Q) ile (Q, P) bit-düzeyinde tam ters işaretli olsun diye uç noktalar
    //    kanonik sıraya konur (Woop 2013 + FMA koruması).
    auto edgeFn = [](double px, double py, double qx, double qy) -> double {
        const bool swap = (px > qx) || (px == qx && py > qy);
        const double x0 = swap ? qx : px;
        const double y0 = swap ? qy : py;
        const double x1 = swap ? px : qx;
        const double y1 = swap ? py : qy;
        const double val = x0 * y1 - y0 * x1;
        return swap ? -val : val;
    };
    const double U = edgeFn(Cx, Cy, Bx, By);
    const double V = edgeFn(Ax, Ay, Cx, Cy);
    const double W = edgeFn(Bx, By, Ax, Ay);

    // İki yüzlü test: üç kenar fonksiyonu aynı işaretli (veya 0) olmalı.
    if ((U < 0.0 || V < 0.0 || W < 0.0) && (U > 0.0 || V > 0.0 || W > 0.0)) {
        return false;
    }

    const double det = U + V + W;
    if (!(det != 0.0)) return false;

    // 5) Ölçekli derinlik T ve [tMin, tMax] denetimi (det işaretine göre bölmesiz).
    const double Az = static_cast<double>(Sz) * static_cast<double>(A[kz]);
    const double Bz = static_cast<double>(Sz) * static_cast<double>(B[kz]);
    const double Cz = static_cast<double>(Sz) * static_cast<double>(C[kz]);
    const double T = U * Az + V * Bz + W * Cz;

    if (det > 0.0) {
        if (T < static_cast<double>(ray.tMin) * det || T > static_cast<double>(ray.tMax) * det) return false;
    } else {
        if (T > static_cast<double>(ray.tMin) * det || T < static_cast<double>(ray.tMax) * det) return false;
    }

    const double invDet = 1.0 / det;
    const float t = static_cast<float>(T * invDet);
    const float u = static_cast<float>(V * invDet);
    const float v = static_cast<float>(W * invDet);
    if (!finiteFloat(t) || !(t >= ray.tMin && t <= ray.tMax)) return false;

    tOut = t;
    uOut = u;
    vOut = v;
    return true;
}

bool Triangle::intersect(Ray& ray, SurfaceInteraction& isect) const {
    float t = 0.0f, u = 0.0f, v = 0.0f;
    if (!watertightTriangleIntersect(ray, m_v0, m_v1, m_v2, t, u, v)) {
        return false;
    }
    ray.tMax = t;
    fillHit(ray, t, u, v, isect);
    return true;
}

void Triangle::fillHit(const Ray& ray, float t, float u, float v, SurfaceInteraction& isect) const {
    const Vec3f edge1 = m_v1 - m_v0;
    const Vec3f edge2 = m_v2 - m_v0;
    isect.t = t;

    // Compute barycentric weights
    float w = 1.0f - u - v;

    // Nokta barisentriklerden (o + t·d değil): hatası yalnız köşe büyüklüklerine bağlıdır, ışının
    // ne kadar yol aldığına değil. Sınır PBRT-v4 Triangle ile aynı biçim, γ(7) yerine fast-math
    // (FMA, yeniden sıralama) payıyla γ(16). Ek izotrop terim (köşelerin en büyük bileşeni ×
    // γ(32)): t hatasını ofset karşılar.
    const Vec3f a0 = m_v0 * w, a1 = m_v1 * u, a2 = m_v2 * v;
    isect.point = a0 + a1 + a2;
    const float iso = floatGamma(32) * std::max({m_v0.cwiseAbs().maxComponent(), m_v1.cwiseAbs().maxComponent(),
                                                 m_v2.cwiseAbs().maxComponent(), 1e-20f});
    isect.pError = (a0.cwiseAbs() + a1.cwiseAbs() + a2.cwiseAbs()) * floatGamma(16) + Vec3f(iso);

    // Geometric normal (cross product of edges)
    Vec3f geomNormal = edge1.cross(edge2).normalized();

    // Shading normal (interpolate if available)
    Vec3f shadingNormal;
    if (m_n0.lengthSquared() > 0.0f && m_n1.lengthSquared() > 0.0f && m_n2.lengthSquared() > 0.0f) {
        shadingNormal = (m_n0 * w + m_n1 * u + m_n2 * v).normalized();
    } else {
        shadingNormal = geomNormal;
    }

    isect.ng = geomNormal;
    isect.setFaceNormal(ray, shadingNormal);

    // Gölge terminatörü (Hanika 2021, "Hacking the Shadow Terminator", RTG II böl. 4)
    isect.hasSmoothPoint = false;
    if (m_n0.lengthSquared() > 0.0f && m_n1.lengthSquared() > 0.0f && m_n2.lengthSquared() > 0.0f) {
        const Vec3f& p = isect.point;
        const Vec3f n0 = m_n0.normalized(), n1 = m_n1.normalized(), n2 = m_n2.normalized();
        const Vec3f lift = n0 * (w * std::max(0.0f, (m_v0 - p).dot(n0))) +
                           n1 * (u * std::max(0.0f, (m_v1 - p).dot(n1))) +
                           n2 * (v * std::max(0.0f, (m_v2 - p).dot(n2)));
        if (lift.lengthSquared() > 0.0f) {
            isect.pSmooth = p + lift;
            isect.hasSmoothPoint = true;
        }
    }

    // Interpolate UV coordinates
    isect.uv = m_uv0 * w + m_uv1 * u + m_uv2 * v;

    // UV yoğunluğu (mipmap LOD için)
    const Vec2f deltaUV1 = m_uv1 - m_uv0;
    const Vec2f deltaUV2 = m_uv2 - m_uv0;
    const float r = deltaUV1.x * deltaUV2.y - deltaUV2.x * deltaUV1.y;
    const float worldArea2 = edge1.cross(edge2).length();
    isect.uvDensity = (worldArea2 > 1e-12f && std::abs(r) > 1e-12f)
                          ? std::sqrt(std::abs(r) / worldArea2)
                          : 0.0f;

    // Teğet ve el yönü (F7.7): köşe MikkTSpace / glTF TANGENT varsa enterpole et;
    // yoksa UV türevinden hesapla ve el yönünü (handedness) belirle.
    isect.tangentSign = 1.0f;
    if (m_hasTangents) {
        const Vec3f tInterp(m_t0.x * w + m_t1.x * u + m_t2.x * v,
                            m_t0.y * w + m_t1.y * u + m_t2.y * v,
                            m_t0.z * w + m_t1.z * u + m_t2.z * v);
        Vec3f tOrtho = tInterp - isect.normal * tInterp.dot(isect.normal);
        if (tOrtho.lengthSquared() > 1e-10f) {
            isect.tangent = tOrtho.normalized();
            // Arka yüzde gölgelendirme normali çevrildiğinde bitangent yönünü korumak için işaret de çevrilir.
            const float signW = (m_t0.w < 0.0f) ? -1.0f : 1.0f;
            isect.tangentSign = isect.frontFace ? signW : -signW;
        } else {
            const float sign = std::copysign(1.0f, isect.normal.z);
            const float a_coeff = -1.0f / (sign + isect.normal.z);
            const float b_coeff = isect.normal.x * isect.normal.y * a_coeff;
            isect.tangent = Vec3f(1.0f + sign * isect.normal.x * isect.normal.x * a_coeff, sign * b_coeff, -sign * isect.normal.x).normalized();
        }
    } else if (std::abs(r) < 1e-6f) {
        // Fallback tangent
        float sign = std::copysign(1.0f, isect.normal.z);
        float a_coeff = -1.0f / (sign + isect.normal.z);
        float b_coeff = isect.normal.x * isect.normal.y * a_coeff;
        isect.tangent = Vec3f(1.0f + sign * isect.normal.x * isect.normal.x * a_coeff, sign * b_coeff, -sign * isect.normal.x).normalized();
    } else {
        const float invR = 1.0f / r;
        const Vec3f rawT = (edge1 * deltaUV2.y - edge2 * deltaUV1.y) * invR;
        const Vec3f rawB = (edge2 * deltaUV1.x - edge1 * deltaUV2.x) * invR;
        Vec3f tOrtho = rawT - isect.normal * rawT.dot(isect.normal);
        if (tOrtho.lengthSquared() > 1e-12f) {
            isect.tangent = tOrtho.normalized();
            isect.tangentSign = (isect.normal.cross(isect.tangent).dot(rawB) < 0.0f) ? 1.0f : -1.0f; // B = −∂P/∂v (görüntüde yukarı)
        } else {
            isect.tangent = rawT.normalized();
        }
    }

    isect.material = m_material;
}

AABB Triangle::bounds() const {
    AABB box;
    box.pMin = m_v0.cwiseMin(m_v1).cwiseMin(m_v2);
    box.pMax = m_v0.cwiseMax(m_v1).cwiseMax(m_v2);
    return box;
}

} // namespace photon
