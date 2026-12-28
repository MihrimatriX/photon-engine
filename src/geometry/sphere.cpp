// Analitik küre: ışın-küre kesişimi (ikinci derece denklem), dışa dönük normal,
// küresel UV ve u yönündeki teğet.

#include "geometry/sphere.h"
#include "core/math/utils.h"
#include "core/math/float_bits.h"
#include <algorithm>
#include <cmath>

namespace photon {

bool Sphere::intersect(Ray& ray, SurfaceInteraction& isect) const {
    // Transform ray to sphere's local space (center at origin)
    Vec3f o = ray.origin - m_center;
    Vec3f d = ray.direction;

    // |o + t·d|² = r² açılınca: (d·d) t² + 2(o·d) t + (o·o - r²) = 0.
    // solveQuadratic kararlı formülü kullanır: q = -½(b + sign(b)·√Δ), t0 = q/a, t1 = c/q.
    // Klasik (-b ± √Δ)/2a'da b² ≫ 4ac iken -b + √Δ birbirine çok yakın iki sayının farkıdır
    // → basamak kaybı (catastrophic cancellation). q'da işaretler hep aynı, çıkarma yok.
    // Set up quadratic coefficients
    float a = d.dot(d);
    float b = 2.0f * o.dot(d);
    float c = o.dot(o) - m_radius * m_radius;
    if (!(a > 0.0f)) return false;

    // Ayırtaç b² − 4ac de uzak ve küçük kürede (|o| ≫ r) iptale uğrar: 4(o·d)² ile 4|o|² neredeyse
    // eşittir, fark r² mertebesindedir ve float'ta kaybolur; kenara yakın ışınlar (küre ışığının
    // görünür kenarı) yanlışlıkla ıskalanır. Eşdeğer biçim 4a(r² − |f|²), f = o − (o·d/d·d)·d
    // ışının merkeze en yakın noktasıdır; çıkarılan sayılar küçüktür (Haines vd., Ray Tracing
    // Gems böl. 7; PBRT-v4 Sphere).
    const Vec3f f = o - d * (0.5f * b / a);
    const float fl = f.length();
    const float discriminant = 4.0f * a * (m_radius + fl) * (m_radius - fl);
    if (discriminant < 0.0f) return false;
    const float rootDisc = std::sqrt(discriminant);
    const float q = -0.5f * (b < 0.0f ? b - rootDisc : b + rootDisc);
    float t0 = q / a;
    float t1 = q != 0.0f ? c / q : t0;
    if (t0 > t1) std::swap(t0, t1);

    // Check if the intersection points are within the ray's valid range
    // t0 ≤ t1. Önce yakın kök denenir; geçersizse (ör. ışın kürenin içinden çıkıyorsa
    // t0 < tMin) uzak köke düşülür.
    float tHit = t0;
    if (tHit < ray.tMin || tHit > ray.tMax) {
        tHit = t1;
        if (tHit < ray.tMin || tHit > ray.tMax) {
            return false;
        }
    }

    // Update ray's tMax so subsequent tests find closer intersections
    ray.tMax = tHit;

    // Populate intersection details
    isect.t = tHit;
    // İsabet noktası küre yüzeyine yeniden izdüşürülür (PBRT-v4): o + t·d'nin hatası ışın
    // boyuyla büyür; izdüşüm sonrası hata yalnız noktanın büyüklüğüne bağlıdır.
    Vec3f local = ray.at(tHit) - m_center;
    const float len = local.length();
    if (len > 0.0f) local = local * (m_radius / len);
    isect.point = m_center + local;
    const float iso = floatGamma(32) * std::max(m_radius + m_center.cwiseAbs().maxComponent(), 1e-20f);
    isect.pError = (local.cwiseAbs() + m_center.cwiseAbs()) * floatGamma(16) + Vec3f(iso);
    isect.hasSmoothPoint = false;

    // Normal at intersection (pointing outwards)
    Vec3f outwardNormal = local / m_radius;
    isect.ng = outwardNormal;
    isect.setFaceNormal(ray, outwardNormal);

    // Compute UV coordinates (spherical coordinates)
    // Map outwardNormal (unit vector)
    // θ = acos(y): +Y'den ölçülen kutup açısı [0, π]; φ: atan2 (-π, π] verir, +π ile [0, 2π]'ye
    // taşınır. uv = (φ / 2π, θ / π).
    float theta = std::acos(clamp(outwardNormal.y, -1.0f, 1.0f)); // theta in [0, PI]
    float phi = std::atan2(-outwardNormal.z, outwardNormal.x) + PI; // phi in [0, 2*PI]
    if (phi < 0.0f) phi += TWO_PI;

    isect.uv.x = phi / TWO_PI;
    isect.uv.y = theta / PI;

    // Teğet = ∂P/∂u yönü. φ' = atan2(-z, x) olduğundan x = r cosφ', z = -r sinφ' ve
    //   ∂P/∂φ' = (-r sinφ', 0, -r cosφ') = (z, 0, -x).
    // (2π çarpanı normalize edilince kaybolur.) Eski kodda x bileşeninin işareti tersti;
    // teğet normale dik değildi, bazı noktalarda normale ters paralel oluyordu (geometry-9).
    isect.tangent = Vec3f(outwardNormal.z, 0.0f, -outwardNormal.x);
    if (isect.tangent.lengthSquared() == 0.0f) {
        // Fallback tangent
        // Kutuplarda (n = ±Y) x = z = 0 → teğet sıfır olur. Duff vd. 2017 "Building an Orthonormal
        // Basis, Revisited" formülüyle n'ye dik birim vektör kurulur (dalsız ve sayısal kararlı).
        float sign = std::copysign(1.0f, outwardNormal.z);
        float a_coeff = -1.0f / (sign + outwardNormal.z);
        float b_coeff = outwardNormal.x * outwardNormal.y * a_coeff;
        isect.tangent = Vec3f(1.0f + sign * outwardNormal.x * outwardNormal.x * a_coeff, sign * b_coeff, -sign * outwardNormal.x);
    }
    isect.tangent = isect.tangent.normalized();
    isect.tangentSign = isect.frontFace ? 1.0f : -1.0f;

    isect.material = m_material;

    return true;
}

AABB Sphere::bounds() const {
    return AABB(
        m_center - Vec3f(m_radius),
        m_center + Vec3f(m_radius)
    );
}

} // namespace photon
