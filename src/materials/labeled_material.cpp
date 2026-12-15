// labeled_material.cpp — Etiket izdüşümü ve kesişimde malzeme seçimi. Bkz. labeled_material.h.
#include "materials/labeled_material.h"

#include <algorithm>
#include <cstring>

namespace photon {

namespace {

uint32_t floatBits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

/// Noktanın [0, 1) karması (MurmurHash3 sonlandırıcısı). Aynı noktada aynı seçim: NEE, BSDF
/// örneklemesi ve gölge ışınları aynı malzemeyi görür.
float hashPoint(const Vec3f& p) {
    uint32_t h = floatBits(p.x) * 0x9E3779B1u;
    h ^= floatBits(p.y) + 0x7F4A7C15u + (h << 6) + (h >> 2);
    h ^= floatBits(p.z) + 0x94D049BBu + (h << 6) + (h >> 2);
    h ^= h >> 16;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    h *= 0xC2B2AE35u;
    h ^= h >> 16;
    return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

} // namespace

LabeledMaterial::LabeledMaterial(std::shared_ptr<const Material> base, const std::vector<Label>& labels,
                                 const Transform& objectToWorld)
    : m_base(std::move(base)) {
    m_roundEdges = m_base ? m_base->roundEdgeRadius() : 0.0f;
    for (const Label& l : labels) {
        if (!l.pixels || !l.pixels->color || l.width <= 0.0f) continue;
        Vec3f right, upAxis, n;
        l.frame(right, upAxis, n);
        const float w = l.width, h = l.height(), depth = l.effectiveDepth();
        Projection p;
        p.mode = l.projection;
        // Eksenler kovaryant (M⁻ᵀ): dünya noktasının farkıyla iç çarpım, nesne uzayındaki iç çarpımın
        // aynısı. Eşit olmayan ölçek ve döndürme etiketi parçayla birlikte gerer.
        p.origin = objectToWorld.transformPoint(l.center);
        p.axisU = objectToWorld.transformNormal(right) * (1.0f / w);
        p.axisV = objectToWorld.transformNormal(upAxis) * (1.0f / h);
        p.normal = objectToWorld.transformNormal(n) * (1.0f / depth);
        const Vec3f worldR = objectToWorld.transformVector(right * w);
        const Vec3f worldU = objectToWorld.transformVector(upAxis * h);
        const Vec3f worldN = objectToWorld.transformVector(n * depth);
        p.worldWidth = std::max(1e-6f, worldR.length());
        p.worldHeight = std::max(1e-6f, worldU.length());
        p.worldRadius = std::max(1e-6f, worldN.length());
        p.rightUnit = worldR / p.worldWidth;
        p.upUnit = worldU / p.worldHeight;
        p.normalUnit = worldN / p.worldRadius;
        p.twoSided = l.twoSided;
        p.flip = l.flip;
        p.opacity = std::clamp(l.opacity, 0.0f, 1.0f);
        p.roughness = std::clamp(l.roughness, 0.0f, 1.0f);
        p.metallic = std::clamp(l.metallic, 0.0f, 1.0f);
        p.specular = std::clamp(l.specular, 0.0f, 1.0f);
        p.uvDensity = 0.5f * (p.axisU.length() + p.axisV.length());
        p.halfTexelU = 0.5f / static_cast<float>(std::max(1, l.pixels->width));
        p.halfTexelV = 0.5f / static_cast<float>(std::max(1, l.pixels->height));
        p.color = l.pixels->color;
        p.alpha = l.pixels->alpha;
        auto s = std::make_shared<DisneyMaterial>(Color3f(1.0f), p.metallic, p.roughness, p.specular);
        s->setAlbedoImage(l.pixels->color);
        s->setRoundEdgeRadius(m_roundEdges);
        p.surface = std::move(s);
        if (p.opacity > 0.0f) m_proj.push_back(std::move(p));
    }
}

float LabeledMaterial::coverage(size_t i, const SurfaceInteraction& si, Vec2f* uvOut) const {
    const Projection& p = m_proj[i];
    float s = 0.0f, t = 0.0f;
    if (p.mode == Label::Projection::Planar) {
        const Vec3f d = si.point - p.origin;
        s = d.dot(p.axisU) + 0.5f;
        t = d.dot(p.axisV) + 0.5f;
        if (!(s >= 0.0f && s <= 1.0f && t >= 0.0f && t <= 1.0f)) return 0.0f;
        if (std::abs(d.dot(p.normal)) > 1.0f) return 0.0f;
        if (!p.twoSided) {
            const Vec3f& ng = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
            if (ng.dot(p.normal) <= 0.0f) return 0.0f;
        }
    } else if (p.mode == Label::Projection::Cylindrical) {
        // Silindir ekseni etiketin merkezinden yarıçap kadar içeride (upUnit boyunca):
        // etiket ön yüzde merkezlenip silindir çevresine gerçek yay uzunluğuyla sarılır.
        const Vec3f cylCenter = p.origin - p.normalUnit * p.worldRadius;
        const Vec3f q = si.point - cylCenter;
        const float qr = q.dot(p.rightUnit);
        const float qn = q.dot(p.normalUnit);
        const float qu = q.dot(p.upUnit);
        const float rho = std::hypot(qr, qn);
        if (rho < 1e-6f || std::abs(rho - p.worldRadius) > p.worldRadius * 0.85f) return 0.0f;
        const float phi = std::atan2(qr, qn);
        s = (p.worldRadius * phi) / p.worldWidth + 0.5f;
        t = qu / p.worldHeight + 0.5f;
        if (!(s >= 0.0f && s <= 1.0f && t >= 0.0f && t <= 1.0f)) return 0.0f;
        if (!p.twoSided) {
            const Vec3f& ng = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
            const Vec3f radial = p.rightUnit * qr + p.normalUnit * qn;
            if (ng.dot(radial) <= 0.0f) return 0.0f;
        }
    } else {
        // Küresel izdüşüm: etiket merkezinin R arkasındaki küre merkezinden enlem-boylam sarımı.
        const Vec3f sphCenter = p.origin - p.normalUnit * p.worldRadius;
        const Vec3f q = si.point - sphCenter;
        const float rLen = q.length();
        if (rLen < 1e-6f || std::abs(rLen - p.worldRadius) > p.worldRadius * 0.85f) return 0.0f;
        const float qr = q.dot(p.rightUnit);
        const float qn = q.dot(p.normalUnit);
        const float qu = q.dot(p.upUnit);
        const float phi = std::atan2(qr, qn);
        const float theta = std::asin(std::clamp(qu / rLen, -1.0f, 1.0f));
        s = (p.worldRadius * phi) / p.worldWidth + 0.5f;
        t = (p.worldRadius * theta) / p.worldHeight + 0.5f;
        if (!(s >= 0.0f && s <= 1.0f && t >= 0.0f && t <= 1.0f)) return 0.0f;
        if (!p.twoSided) {
            const Vec3f& ng = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
            if (ng.dot(q) <= 0.0f) return 0.0f;
        }
    }
    // Görüntü koordinatı: v aşağı (satır 0 görüntünün üstü). Kenar pikselinin yarısı içeride
    // tutulur, çift doğrusal okuma karşı kenara sarmasın.
    Vec2f uv(p.flip ? 1.0f - s : s, 1.0f - t);
    uv.x = std::clamp(uv.x, p.halfTexelU, 1.0f - p.halfTexelU);
    uv.y = std::clamp(uv.y, p.halfTexelV, 1.0f - p.halfTexelV);
    float a = p.opacity;
    if (p.alpha) a *= std::clamp(p.alpha->sampleBilinear(uv.x, uv.y).r, 0.0f, 1.0f);
    if (uvOut) *uvOut = uv;
    return a;
}

const Material* LabeledMaterial::resolveAt(SurfaceInteraction& si) const {
    // Üstteki (son eklenen) etiketten aşağı: "over" ağırlıkları a_k · Π(1 − a_üsttekiler).
    // ξ ∈ [0, kalan) değişmezi korunur; tam kapsayan etiket kalan olasılığın hepsini alır.
    float xi = -1.0f;
    float remaining = 1.0f;
    for (size_t k = m_proj.size(); k-- > 0;) {
        Vec2f uv;
        const float a = coverage(k, si, &uv);
        if (a <= 0.0f) continue;
        bool take = a >= 1.0f;
        if (!take) {
            if (xi < 0.0f) xi = hashPoint(si.point);
            const float w = a * remaining;
            take = xi < w;
            if (!take) {
                xi -= w;
                remaining -= w;
            }
        }
        if (take) {
            const Projection& p = m_proj[k];
            si.uv = uv;
            si.uvDensity = p.uvDensity;
            return p.surface.get();
        }
    }
    return m_base.get();
}

} // namespace photon
