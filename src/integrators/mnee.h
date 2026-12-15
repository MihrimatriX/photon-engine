// mnee.h — Manifold Next Event Estimation (Hanika, Droske, Dachsbacher 2015):
// Düzgün kırıcı cam/sıvı yüzeylerinin arkasındaki nokta, yönlü ve alan ışıklarından gelen
// kırılma kostiklerini yarı-vektör kısıtlı Newton–Raphson yürüyüşüyle doğrudan örnekler.
// Düz cam levha, küresel mercek (ball lens) ve yumuşak normalli üçgen ağları destekler.
#pragma once

/// @file mnee.h
/// @brief Manifold Next Event Estimation (MNEE) for refractive caustics in PhotonEngine.

#include "core/color/spectrum.h"
#include "core/math/vec.h"
#include "geometry/surface_interaction.h"

namespace photon {

class Scene;
class Light;
struct LightSample;
class Material;

/// MNEE doğrudan kostik değerlendirmesinin sonucu.
struct MneeResult {
    Color3f contribution; ///< f0 · |cos0| · Li · Π(1-F) · Π(T_med) · |det(∂ω0/∂q)| (ışık seçimi/örnek bölünmemiş)
    Vec3f wi;             ///< Alıcı x0'dan ilk kırıcı yüzeye giden yakınsamış birim yön
    bool valid = false;
};

/// Bu malzeme MNEE kırılma kostik zincirine (düzgün/düşük pürüzlülüklü kapalı kırıcı sınır)
/// aday mı?
bool isMneeCausticCaster(const Material* mat);

/// @p x0 alıcı noktasından @p light (örneği @p ls) yönüne giden kırıcı kostik zincirini çözer.
/// @p x0'dan ışığa doğru düz ışın kırıcı bir yüzeye çarpıyorsa en fazla 4 kırıcı köşeyi tohumlar,
/// yarı-vektör kısıtlarını (s_i·h_i = 0, t_i·h_i = 0) Newton–Raphson ile çözer, görünürlüğü ve
/// Fresnel/Beer–Lambert geçirgenliğini doğrular ve genelleştirilmiş geometrik Jacobian'ı hesaplar.
MneeResult evaluateMnee(const Scene& scene, const SurfaceInteraction& x0, const Vec3f& wo,
                        const Vec3f& shadingN, const Light& light, const LightSample& ls,
                        int lightIndex, float rayTime);

} // namespace photon
