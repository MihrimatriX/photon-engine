// volume_set.h — Sahnedeki tüm heterojen hacimler ve ışın sorguları.
//
// Üst üste binen hacimler birbirinden bağımsız çarpışma süreçleridir: birleşik ilk çarpışma,
// her hacmin kendi ilk çarpışmasının en küçüğüdür (sönüm katsayıları toplanır). Emisyon tahmini
// bu en küçük t'ye kadar sayılmalı; birden çok hacimde aynı tohumla ikinci kez yürünerek
// (aynı deneme noktaları) yalnız t* öncesindekiler toplanır. Tek hacimde tek geçiş yeter.
//
// Rastgele sayılar örnekleyiciden değil, ışın başına tohumlanan PCG32'den gelir: izleme adım
// sayısı değişkendir, örnekleyicinin boyut düzenini (Sobol/PMJ) bozmamalı.
#pragma once

#include "volumes/grid_volume.h"
#include <memory>
#include <vector>

namespace photon {

class VolumeSet {
public:
    struct Hit {
        const GridVolume* volume = nullptr; ///< nullptr → aralıkta çarpışma yok
        float t = INFINITY_F;
    };

    void add(std::shared_ptr<const GridVolume> volume);
    void clear();
    bool empty() const { return m_volumes.empty(); }
    size_t size() const { return m_volumes.size(); }
    const AABB& bounds() const { return m_bounds; }
    const std::vector<std::shared_ptr<const GridVolume>>& volumes() const { return m_volumes; }

    /// o + t·d (d birim), t ∈ (0, tMax) aralığında ilk gerçek çarpışma. @p emission doluysa
    /// aralığın emisyon integrali ∫ T ε e^{−σh t} dt'nin tahmini ona eklenir.
    Hit sample(const Vec3f& o, const Vec3f& d, float tMax, uint64_t seed, Color3f* emission = nullptr,
               const Color3f& homogeneousSigmaT = Color3f(0.0f)) const;

    /// [0, tMax] aralığının geçirgenliği (oran izleme, tüm hacimlerin çarpımı).
    float transmittance(const Vec3f& o, const Vec3f& d, float tMax, uint64_t seed) const;

    /// Tohum: örnekleyiciden bir sayı ve ışının başlangıcı karıştırılır.
    static uint64_t seedFrom(float u, const Vec3f& origin);

private:
    std::vector<std::shared_ptr<const GridVolume>> m_volumes;
    AABB m_bounds;
};

} // namespace photon
