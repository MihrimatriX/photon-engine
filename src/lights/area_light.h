// area_light.h — Alan ışıkları: dikdörtgen (AreaLight) ve yayıcı üçgen (TriangleLight). Disk, küre ve
// silindir ışıkları shape_lights.h içinde.
// Delta ışıkların aksine yüzeyleri vardır: ışınlar onlara çarpabilir, yumuşak gölge verirler.
// Yüzeyde düzgün (uniform) alan örneklemesi yapılır, pdf katı açıya çevrilir. pdfLi aynı pdf'i
// verir ki BSDF örneklemesi ışığa çarptığında MIS ağırlığı hesaplanabilsin.
#pragma once

/// @file area_light.h
/// @brief Rectangular area light source in PhotonEngine.

#include "lights/light.h"
#include <cmath>
#include <vector>

namespace photon {

class Material;

/// @brief Rectangular area light. Radiance leaves the side the normal u × v points to, or both
/// sides when two-sided (the engine's historical default; KeyShot/V-Ray/Cycles lights are one-sided).
class AreaLight : public Light {
public:
    AreaLight(const Vec3f& position, const Vec3f& u, const Vec3f& v, const Color3f& radiance, bool twoSided = true)
        : m_position(position), m_u(u), m_v(v), m_radiance(radiance), m_twoSided(twoSided) {
        // u × v: uzunluğu paralelkenarın alanı (|u||v| sin θ), yönü yüzey normali.
        Vec3f normal = u.cross(v);
        m_area = normal.length();
        m_normal = normal.normalized();
        // Küresel dikdörtgen örneklemesi dik kenarlar ister (paralelkenarda alan örneklemesi).
        const float lu = u.length(), lv = v.length();
        m_rectangle = lu > 0.0f && lv > 0.0f && std::abs(u.dot(v)) <= 1e-4f * lu * lv;
    }

    /// Örnekleme: alıcıdan görülen dikdörtgen bir küresel dörtgendir; nokta o katı açı
    /// içinde DÜZGÜN seçilir (Ureña, Fajardo, King 2013). Alan örneklemesinin 1/r² ve
    /// kenar açısı kaynaklı gürültüsü yok olur: yakındaki büyük softbox'lar çok daha
    /// temiz çıkar. Çok küçük görünen ışıkta (Ω < 1e-4 sr) alan örneklemesine dönülür.
    LightSample sampleLi(const SurfaceInteraction& si, const Vec2f& sample) const override;
    bool isDelta() const override { return false; }
    Color3f power() const override;
    float importance(const Vec3f& p, const Vec3f& n) const override;
    float pdfLiHit(const Vec3f& ref, const SurfaceInteraction& hit) const override { return pdfLi(ref, hit.point); }
    bool bounds(LightBounds& out) const override;

    /// Solid-angle PDF of @p pLight as seen from @p ref. Matches sampleLi. 0 if @p pLight is off the quad.
    float pdfLi(const Vec3f& ref, const Vec3f& pLight) const;

    /// @p ref'ten görülen katı açı (sr); dikdörtgen değilse 0.
    float solidAngle(const Vec3f& ref) const;

    /// Kamera ışınları ışığın dörtgenini görsün mü? (KeyShot "kameraya görünür").
    /// Görünmezse yansımalarda ve aydınlatmada yine vardır; yalnız doğrudan bakışta yoktur.
    void setVisibleToCamera(bool v) { m_visibleToCamera = v; }
    bool visibleToCamera() const { return m_visibleToCamera; }

    const Vec3f& position() const { return m_position; }
    const Vec3f& u() const { return m_u; }
    const Vec3f& v() const { return m_v; }
    const Vec3f& normal() const { return m_normal; }
    float area() const { return m_area; }
    const Color3f& radiance() const { return m_radiance; }
    void setRadiance(const Color3f& r) { m_radiance = r; }
    /// İki yüzlü mü? Tek yüzlüde ışık yalnız normalin baktığı yarı uzaya ışır.
    bool twoSided() const { return m_twoSided; }
    /// Kenarlar dik: katı açıda (küresel dikdörtgen) örneklenir.
    bool isRectangle() const { return m_rectangle; }

private:
    /// Tek yüzlü ışıkta alıcı normalin arkasındaysa ışık onu hiç görmez.
    bool facing(const Vec3f& ref) const { return m_twoSided || (ref - m_position).dot(m_normal) > 0.0f; }

    Vec3f m_position;
    Vec3f m_u;
    Vec3f m_v;
    Color3f m_radiance;
    bool m_twoSided = true;

    Vec3f m_normal;
    float m_area;
    bool m_rectangle = false;
    bool m_visibleToCamera = true;
};

class Material;

/// Işık yayan tek bir üçgen (yayıcı mesh'lerin her üçgeni ayrı bir ışık olur). Böylece ışık
/// BVH'si büyük bir yayıcı mesh'te (LED şerit, neon, ekran) noktaya yakın ve ona bakan
/// üçgenleri seçer; eskiden tüm mesh alan oranıyla örneklenir, uzaktaki üçgen yakındaki kadar
/// sık seçilirdi. İki yüzden ışır (yayıcı malzeme yüzün iki tarafında da görünür).
class TriangleLight : public Light {
public:
    TriangleLight(const Vec3f& p0, const Vec3f& p1, const Vec3f& p2, const Color3f& radiance);
    /// Dokulu emisyonlu üçgen: örnekleme anında UV enterpolasyonu ile malzemeden gerçek emisyon
    /// okunur; güç/sınır tahmini tabanlıdır ki küçük parlak pikseller ışık ağacında hiç budanmasın.
    TriangleLight(const Vec3f& p0, const Vec3f& p1, const Vec3f& p2, const Color3f& fallbackRadiance,
                  const Vec2f& uv0, const Vec2f& uv1, const Vec2f& uv2, const Material* material);

    LightSample sampleLi(const SurfaceInteraction& si, const Vec2f& sample) const override;
    bool isDelta() const override { return false; }
    Color3f power() const override;
    float importance(const Vec3f& p, const Vec3f& n) const override;
    /// O(1): çarpılan nokta üçgenin üzerindedir.
    float pdfLiHit(const Vec3f& ref, const SurfaceInteraction& hit) const override;
    bool bounds(LightBounds& out) const override;

    const Color3f& radiance() const { return m_radiance; }
    /// Emisyon dokusu üçgenin örneklenen her noktasında siyah: radiance() yalnız budanmasın diye konan tabandır.
    bool looksDark() const { return m_looksDark; }
    float area() const { return m_area; }
    const Vec3f& p0() const { return m_p0; }
    const Vec3f& p1() const { return m_p1; }
    const Vec3f& p2() const { return m_p2; }
    const Vec3f& normal() const { return m_normal; }

private:
    Vec3f m_p0, m_p1, m_p2;
    Vec3f m_normal;
    Color3f m_radiance;
    Vec2f m_uv0{0.0f}, m_uv1{0.0f}, m_uv2{0.0f};
    const Material* m_material = nullptr;
    float m_area = 0.0f;
    bool m_looksDark = false;
};

} // namespace photon
