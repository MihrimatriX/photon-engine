// caustics.h — Kostik fotonlarının nereye atılacağı: camın, sıvının, aynanın ve parlak metalin kutuları ile foton
// geçişinin yarıçapı. Foton haritasının kendisi engine/shaders/pt_caustics.glsl ve caustics.comp içindedir.
#pragma once

#include "camera/camera.h"
#include "core/math/aabb.h"

#include <cstdint>
#include <vector>

namespace photon {

class Scene;

constexpr size_t kMaxCausticTargets = 64;

/// Kostik düşürebilen şekillerin dünya kutuları (Material::mayCastCaustics), büyükten küçüğe. Başka bir kutunun içinde
/// kalan atılır, sınırı aşan kalabalık komşularıyla birleştirilir: her kostik yüzey en az bir kutunun içindedir.
std::vector<AABB> causticTargets(const Scene& scene);

struct CausticPass {
    std::vector<float> pick;  ///< kutunun seçilme olasılığı
    float radius = 0.0f;      ///< ilk örneğin toplama yarıçapı; sonrakiler (örnek + 1)^(-1/6) ile küçülür
    uint32_t photons = 0;     ///< örnek başına foton (ikinin kuvveti)
};

/// Kutuya düşen foton payı yüzeyiyle ve ekranda kapladığı yerle, yarıçap pikselin oradaki boyuyla orantılıdır.
CausticPass planCaustics(const std::vector<AABB>& targets, const CameraGpuDesc& camera, int width, int height);

} // namespace photon
