// lambertian.h — Lambert (ideal mat/dağınık) malzeme: ışığı her yöne eşit saçar.
// BRDF sabittir: f = albedo / π. İsteğe bağlı 'emission' ile yüzey ışık da yayabilir
// (sahne yayıcı mesh'leri MeshLight olarak ışık listesine ekler).
#pragma once

/// @file lambertian.h
/// @brief Lambertian diffuse material in PhotonEngine.

#include "materials/material.h"

namespace photon {

/// @brief Ideal diffuse (Lambertian) reflection material.
class Lambertian : public Material {
public:
    explicit Lambertian(const Color3f& albedo, const Color3f& emission = Color3f::black())
        : m_albedo(albedo), m_emission(emission) {}

    bool sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& sample,
                Vec3f& wi, Color3f& brdf, float& pdf) const override;

    Color3f eval(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override;

    float pdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si) const override;

    Color3f evalPdf(const Vec3f& wo, const Vec3f& wi, const SurfaceInteraction& si, float& pdfOut) const override;

    /// Tek yüzlü yayıcıda (ışık geometrisi) arka yüze çarpan ışın emisyon görmez.
    Color3f emitted(const SurfaceInteraction& si) const override {
        return m_oneSidedEmission && !si.frontFace ? Color3f::black() : m_emission;
    }

    const Color3f& albedo() const { return m_albedo; }

    /// true: yalnız ön yüz (dış normalin baktığı taraf) ışır. Tek yüzlü alan ışıkları ve dışa
    /// ışıyan küre/tüp ışıklarının yüzeyi için.
    void setOneSidedEmission(bool v) { m_oneSidedEmission = v; }
    bool oneSidedEmission() const { return m_oneSidedEmission; }

private:
    Color3f m_albedo;
    Color3f m_emission;
    bool m_oneSidedEmission = false;
};

} // namespace photon
