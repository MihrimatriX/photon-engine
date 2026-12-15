// triangle.h — Tek üçgen şekli. Mesh dışındaki bağımsız üçgenler (alan ışığı dörtgenleri)
// bunu kullanır; mesh üçgenleri de isabet sonrası yüzey verisi için geçici olarak kurulur.
#pragma once

/// @file triangle.h
/// @brief Triangle shape primitive in PhotonEngine.

#include "geometry/shape.h"

namespace photon {

/// Su geçirmez ışın–üçgen kesişimi (Woop, Benthin & Wald 2013, JCGT 2(1), F6.3).
/// Paylaşılan üçgen kenarlarında kayan nokta yuvarlama çatlağı ve ışık sızıntısı bırakmaz;
/// kenar üstü eşitliklerde çift duyarlığa düşer.
bool watertightTriangleIntersect(const Ray& ray, const Vec3f& v0, const Vec3f& v1, const Vec3f& v2,
                                 float& tOut, float& uOut, float& vOut);

/// @brief Triangle shape primitive.
class Triangle : public Shape {
public:
    Triangle(const Vec3f& v0, const Vec3f& v1, const Vec3f& v2,
             const Vec3f& n0, const Vec3f& n1, const Vec3f& n2,
             const Vec2f& uv0, const Vec2f& uv1, const Vec2f& uv2,
             const Material* material)
        : m_v0(v0), m_v1(v1), m_v2(v2),
          m_n0(n0), m_n1(n1), m_n2(n2),
          m_uv0(uv0), m_uv1(uv1), m_uv2(uv2),
          m_material(material) {}

    /// MikkTSpace veya glTF TANGENT köşe teğetleri (xyz = birim teğet, w = ±1 el yönü).
    void setTangents(const Vec4f& t0, const Vec4f& t1, const Vec4f& t2) {
        m_t0 = t0;
        m_t1 = t1;
        m_t2 = t2;
        m_hasTangents = true;
    }

    bool intersect(Ray& ray, SurfaceInteraction& isect) const override;
    AABB bounds() const override;

    /// Kesişim bulunduktan sonra (t ve barisentrik u, v biliniyorsa) yüzey verisini
    /// doldurur: nokta, geometrik/gölgelendirme normali, UV, teğet, malzeme. Hem kendi
    /// testimiz hem Embree aynı fonksiyonu kullanır; sonuçlar birebir aynı olur.
    void fillHit(const Ray& ray, float t, float u, float v, SurfaceInteraction& isect) const;

    const Vec3f& v0() const { return m_v0; }
    const Vec3f& v1() const { return m_v1; }
    const Vec3f& v2() const { return m_v2; }
    const Vec3f& n0() const { return m_n0; }
    const Vec3f& n1() const { return m_n1; }
    const Vec3f& n2() const { return m_n2; }
    const Vec2f& uv0() const { return m_uv0; }
    const Vec2f& uv1() const { return m_uv1; }
    const Vec2f& uv2() const { return m_uv2; }
    const Material* material() const { return m_material; }

private:
    Vec3f m_v0, m_v1, m_v2;
    Vec3f m_n0, m_n1, m_n2;
    Vec2f m_uv0, m_uv1, m_uv2;
    Vec4f m_t0{0.0f}, m_t1{0.0f}, m_t2{0.0f};
    bool m_hasTangents = false;
    const Material* m_material;
};

} // namespace photon
