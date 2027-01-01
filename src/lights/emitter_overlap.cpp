// emitter_overlap.cpp — Eş düzlemli örtüşen yayıcıların bulunması: düzleme göre kovalama, düzlem
// içinde süpürme (sweep) ve iki boyutlu ayırıcı eksen testi (SAT).
#include "lights/emitter_overlap.h"
#include "lights/area_light.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace photon {

namespace {

struct Tri2 {
    float x[3], y[3];
    float minX, maxX, minY, maxY;
    float size;  ///< tipik kenar uzunluğu (tolerans ölçeği)
    int owner;   ///< aynı ışığın iki üçgeni birbiriyle karşılaştırılmaz
};

struct PlaneKey {
    int64_t nx, ny, nz, d;
    bool operator==(const PlaneKey& o) const { return nx == o.nx && ny == o.ny && nz == o.nz && d == o.d; }
};

struct PlaneKeyHash {
    size_t operator()(const PlaneKey& k) const {
        uint64_t h = 1469598103934665603ull;
        for (int64_t v : {k.nx, k.ny, k.nz, k.d}) {
            h ^= static_cast<uint64_t>(v);
            h *= 1099511628211ull;
        }
        return static_cast<size_t>(h);
    }
};

/// İki üçgenin iç bölgeleri kesişiyor mu? Altı kenar normalinden birinde izdüşümler ayrıksa
/// (ya da yalnız tolerans kadar değiyorsa: ortak kenar/köşe) kesişmez. @p noise köşe koordinatlarının
/// yuvarlama payı: mum alevinin ucundaki mikronluk üçgenler yalnız onun kadar örtüşür.
bool interiorsOverlap(const Tri2& a, const Tri2& b, float noise) {
    const float tol = std::max(1e-3f * std::min(a.size, b.size), noise);
    for (const Tri2* t : {&a, &b}) {
        for (int e = 0; e < 3; ++e) {
            const int f = (e + 1) % 3;
            float ax = -(t->y[f] - t->y[e]), ay = t->x[f] - t->x[e];
            const float len = std::sqrt(ax * ax + ay * ay);
            if (!(len > 0.0f)) continue;
            ax /= len;
            ay /= len;
            float minA = 1e30f, maxA = -1e30f, minB = 1e30f, maxB = -1e30f;
            for (int i = 0; i < 3; ++i) {
                const float pa = a.x[i] * ax + a.y[i] * ay, pb = b.x[i] * ax + b.y[i] * ay;
                minA = std::min(minA, pa);
                maxA = std::max(maxA, pa);
                minB = std::min(minB, pb);
                maxB = std::max(maxB, pb);
            }
            if (std::min(maxA, maxB) - std::max(minA, minB) <= tol) return false;
        }
    }
    return true;
}

} // namespace

size_t countOverlappingEmitters(const std::vector<const Light*>& lights, size_t maxPairs) {
    struct Tri3 {
        Vec3f p[3];
        int owner;
    };
    std::vector<Tri3> tris;
    Vec3f lo(1e30f), hi(-1e30f);
    for (size_t i = 0; i < lights.size(); ++i) {
        const int owner = static_cast<int>(i);
        if (const auto* t = dynamic_cast<const TriangleLight*>(lights[i])) {
            if (!(t->area() > 0.0f) || t->radiance().isBlack() || t->looksDark()) continue;
            tris.push_back({{t->p0(), t->p1(), t->p2()}, owner});
        } else if (const auto* a = dynamic_cast<const AreaLight*>(lights[i])) {
            if (a->radiance().isBlack()) continue;
            const Vec3f p0 = a->position(), p1 = p0 + a->u(), p2 = p1 + a->v(), p3 = p0 + a->v();
            tris.push_back({{p0, p1, p2}, owner});
            tris.push_back({{p0, p2, p3}, owner});
        }
    }
    if (tris.size() < 2) return 0;
    for (const Tri3& t : tris)
        for (const Vec3f& p : t.p) {
            lo = lo.cwiseMin(p);
            hi = hi.cwiseMax(p);
        }
    const float extent = std::max((hi - lo).length(), 1e-20f);
    const float planeStep = 1e-5f * extent; // aynı düzlem sayılacak uzaklık
    const float noise = 4.0f * std::numeric_limits<float>::epsilon() * std::max({extent, lo.cwiseAbs().maxComponent(), hi.cwiseAbs().maxComponent()});
    const Vec3f origin = (lo + hi) * 0.5f;  // uzaklık sahnenin ortasından: büyük koordinatta da duyarlı

    std::unordered_map<PlaneKey, std::vector<Tri2>, PlaneKeyHash> buckets;
    for (const Tri3& t : tris) {
        Vec3f n = (t.p[1] - t.p[0]).cross(t.p[2] - t.p[0]);
        const float len = n.length();
        if (!(len > 0.0f)) continue;
        n = n / len;
        // Yön işareti ayırt etmesin: en büyük bileşen pozitif.
        const float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
        const int major = (ax >= ay && ax >= az) ? 0 : (ay >= az ? 1 : 2);
        if (n[major] < 0.0f) n = -n;
        const float d = n.dot(t.p[0] - origin);
        const PlaneKey key{std::llround(n.x * 2000.0f), std::llround(n.y * 2000.0f), std::llround(n.z * 2000.0f),
                           std::llround(d / planeStep)};
        Tri2 q;
        const int u = (major + 1) % 3, v = (major + 2) % 3;
        for (int i = 0; i < 3; ++i) {
            q.x[i] = t.p[i][u] - origin[u];
            q.y[i] = t.p[i][v] - origin[v];
        }
        q.minX = std::min({q.x[0], q.x[1], q.x[2]});
        q.maxX = std::max({q.x[0], q.x[1], q.x[2]});
        q.minY = std::min({q.y[0], q.y[1], q.y[2]});
        q.maxY = std::max({q.y[0], q.y[1], q.y[2]});
        q.size = std::sqrt(len);
        q.owner = t.owner;
        buckets[key].push_back(q);
    }

    size_t pairs = 0;
    size_t budget = 4'000'000; // çift testi sınırı: yoğun tek düzlemli sahnede süre sabit kalsın
    for (auto& [key, list] : buckets) {
        if (list.size() < 2) continue;
        std::sort(list.begin(), list.end(), [](const Tri2& a, const Tri2& b) { return a.minX < b.minX; });
        for (size_t i = 0; i < list.size(); ++i) {
            for (size_t j = i + 1; j < list.size() && list[j].minX < list[i].maxX; ++j) {
                if (budget == 0) return pairs;
                --budget;
                if (list[i].owner == list[j].owner) continue;
                if (list[j].minY >= list[i].maxY || list[i].minY >= list[j].maxY) continue;
                if (interiorsOverlap(list[i], list[j], noise) && ++pairs >= maxPairs) return pairs;
            }
        }
    }
    return pairs;
}

} // namespace photon
