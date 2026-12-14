// mirror.cpp — Delta yansıma: wi = yansıma(wo), ağırlık = reflectance.
#include "materials/mirror.h"
#include "core/math/frame.h"

namespace photon {

bool Mirror::sample(const Vec3f& wo, const SurfaceInteraction& si, const Vec2f& /*sample*/,
                    Vec3f& wi, Color3f& brdf, float& pdf) const {
    const float cosO = wo.dot(si.normal);
    if (cosO <= 0.0f) {
        return false;
    }

    // Mükemmel speküler yansıma: wr = 2(wo·n)n − wo (çerçeve kurmaya gerek yok).
    wi = (si.normal * (2.0f * cosO) - wo).normalized();
    const float cosI = wi.dot(si.normal);
    if (cosI <= 0.0f) {
        return false;
    }

    // Delta BRDF: f = R · δ(ω - ωr) / |cos θ|. Integrator f·|cos|/pdf hesapladığı için
    // brdf = R / cos ve pdf = 1 verilir → ağırlık tam R olur. pdf = 1 bir olasılık kütlesidir.
    pdf = 1.0f;
    brdf = m_reflectance / cosI;

    return true;
}

Color3f Mirror::eval(const Vec3f& /*wo*/, const Vec3f& /*wi*/, const SurfaceInteraction& /*si*/) const {
    // Probability of matching the perfect reflection angle is zero
    return Color3f::black();
}

float Mirror::pdf(const Vec3f& /*wo*/, const Vec3f& /*wi*/, const SurfaceInteraction& /*si*/) const {
    return 0.0f;
}

} // namespace photon
