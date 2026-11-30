// volume_set.cpp — Çok hacimli ışın sorguları (bkz. volume_set.h).
#include "volumes/volume_set.h"
#include "core/math/ray.h"
#include <cstring>

namespace photon {

namespace {

uint64_t splitmix(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

uint32_t bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}

/// Işının hacim kutusuyla kesiştiği aralık [0, tMax] içinde mi?
bool overlaps(const GridVolume& v, const Vec3f& o, const Vec3f& d, float tMax) {
    float t0 = 0.0f, t1 = 0.0f;
    return v.worldBounds().intersect(Ray(o, d, 0.0f, tMax), t0, t1);
}

} // namespace

void VolumeSet::add(std::shared_ptr<const GridVolume> volume) {
    if (!volume || !volume->valid()) return;
    m_bounds.merge(volume->worldBounds());
    m_volumes.push_back(std::move(volume));
}

void VolumeSet::clear() {
    m_volumes.clear();
    m_bounds = AABB();
}

uint64_t VolumeSet::seedFrom(float u, const Vec3f& origin) {
    uint64_t h = splitmix(bits(u));
    h = splitmix(h ^ bits(origin.x));
    h = splitmix(h ^ (uint64_t(bits(origin.y)) << 32 | bits(origin.z)));
    return h;
}

VolumeSet::Hit VolumeSet::sample(const Vec3f& o, const Vec3f& d, float tMax, uint64_t seed, Color3f* emission,
                                 const Color3f& homSigmaT) const {
    Hit hit;
    if (m_volumes.empty()) return hit;
    float tb0 = 0.0f, tb1 = 0.0f;
    if (!m_bounds.intersect(Ray(o, d, 0.0f, tMax), tb0, tb1)) return hit;

    // Aday hacimler (kutusu ışın aralığına değenler), en çok 16.
    const GridVolume* cand[16];
    int n = 0;
    for (const auto& v : m_volumes) {
        if (n < 16 && overlaps(*v, o, d, tMax)) cand[n++] = v.get();
    }
    if (n == 0) return hit;
    if (n == 1) {
        RNG rng(seed);
        hit.t = cand[0]->sampleCollision(o, d, tMax, rng, emission, homSigmaT);
        if (hit.t < tMax) hit.volume = cand[0];
        else hit.t = INFINITY_F;
        return hit;
    }

    // 1. geçiş: her hacmin ilk çarpışması, aralık her bulunan çarpışmada kısalır. Yayan
    //    hacimler emisyon tabanlı majorantla yürür (2. geçişin aynı noktaları üretmesi için).
    float tStar = tMax;
    Color3f dummy(0.0f);
    for (int k = 0; k < n; ++k) {
        RNG rng(splitmix(seed + static_cast<uint64_t>(k)));
        const bool e = emission && cand[k]->emissive();
        const float t = cand[k]->sampleCollision(o, d, tStar, rng, e ? &dummy : nullptr, homSigmaT, -1.0f);
        if (t < tStar) {
            tStar = t;
            hit.volume = cand[k];
            hit.t = t;
        }
    }
    // 2. geçiş: yayan hacimlerin aynı deneme dizisi, yalnız t* öncesi emisyonla.
    if (emission) {
        for (int k = 0; k < n; ++k) {
            if (!cand[k]->emissive()) continue;
            RNG rng(splitmix(seed + static_cast<uint64_t>(k)));
            cand[k]->sampleCollision(o, d, tMax, rng, emission, homSigmaT, tStar);
        }
    }
    return hit;
}

float VolumeSet::transmittance(const Vec3f& o, const Vec3f& d, float tMax, uint64_t seed) const {
    if (m_volumes.empty()) return 1.0f;
    float tb0 = 0.0f, tb1 = 0.0f;
    if (!m_bounds.intersect(Ray(o, d, 0.0f, tMax), tb0, tb1)) return 1.0f;
    float T = 1.0f;
    uint64_t k = 0;
    for (const auto& v : m_volumes) {
        ++k;
        if (!overlaps(*v, o, d, tMax)) continue;
        RNG rng(splitmix(seed + k));
        T *= v->transmittance(o, d, tMax, rng);
        if (T <= 0.0f) return 0.0f;
    }
    return T;
}

} // namespace photon
