// uv_projection.cpp — UV üretme ve çözümleme (bkz. uv_projection.h).
#include "geometry/uv_projection.h"

#include "core/math/constants.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numeric>
#include <unordered_map>

namespace photon {

namespace {

float comp(const Vec3f& v, int a) { return a == 0 ? v.x : (a == 1 ? v.y : v.z); }

/// Dışarıdan bakınca görüntünün sağı ve aşağısı (v aşağı artar). Yan yüzlerde yukarı +Y'dir;
/// üst ve alt yüze, önden (+Z'den) eğilip bakan biri gibi.
void faceAxes(int axis, bool negative, Vec3f& right, Vec3f& down) {
    if (axis == 0) {
        right = Vec3f(0.0f, 0.0f, negative ? 1.0f : -1.0f);
        down = Vec3f(0.0f, -1.0f, 0.0f);
    } else if (axis == 1) {
        right = Vec3f(1.0f, 0.0f, 0.0f);
        down = Vec3f(0.0f, 0.0f, negative ? -1.0f : 1.0f);
    } else {
        right = Vec3f(negative ? -1.0f : 1.0f, 0.0f, 0.0f);
        down = Vec3f(0.0f, -1.0f, 0.0f);
    }
}

struct Builder {
    const TriangleMesh& src;
    std::vector<Vec3f> pos, nrm, pos1, nrm1;
    std::vector<Vec2f> uv;
    std::vector<uint32_t> idx;
    std::unordered_map<uint64_t, uint32_t> remap;

    explicit Builder(const TriangleMesh& m) : src(m) {
        pos.reserve(m.positions().size());
        idx.reserve(m.indices().size());
    }
    /// @p chart aynı köşenin farklı UV'li kopyalarını ayırır.
    void corner(uint32_t vertex, uint32_t chart, const Vec2f& t) {
        const uint64_t key = (static_cast<uint64_t>(chart) << 32) | vertex;
        auto [it, added] = remap.try_emplace(key, static_cast<uint32_t>(pos.size()));
        if (added) {
            pos.push_back(src.positions()[vertex]);
            if (src.normals().size() == src.positions().size()) nrm.push_back(src.normals()[vertex]);
            if (src.hasDeformation()) {
                pos1.push_back(src.positionsT1()[vertex]);
                if (src.normalsT1().size() == src.positions().size()) nrm1.push_back(src.normalsT1()[vertex]);
            }
            uv.push_back(t);
        }
        idx.push_back(it->second);
    }
    std::shared_ptr<TriangleMesh> build() {
        auto m = std::make_shared<TriangleMesh>(pos, nrm, uv, idx, src.material());
        if (!pos1.empty()) m->setDeformation(std::move(pos1), std::move(nrm1));
        return m;
    }
};

struct UnionFind {
    std::vector<uint32_t> p;
    explicit UnionFind(size_t n) : p(n) { std::iota(p.begin(), p.end(), 0u); }
    uint32_t find(uint32_t a) {
        while (p[a] != a) a = p[a] = p[p[a]];
        return a;
    }
    void unite(uint32_t a, uint32_t b) {
        a = find(a), b = find(b);
        if (a != b) p[std::max(a, b)] = std::min(a, b);
    }
};

float uvArea2(const Vec2f& a, const Vec2f& b, const Vec2f& c) {
    return (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
}

uint64_t uvKey(const Vec2f& t) {
    const auto q = [](float v) { return static_cast<uint32_t>(static_cast<int32_t>(std::lround(std::clamp(v, -1e4f, 1e4f) * 65536.0f))); };
    return (static_cast<uint64_t>(q(t.x)) << 32) | q(t.y);
}

} // namespace

std::shared_ptr<TriangleMesh> projectUvs(const TriangleMesh& mesh, const UvProjection& proj) {
    if (!proj.active() || mesh.positions().empty() || mesh.indices().size() < 3) return nullptr;
    const auto& P = mesh.positions();
    const auto& I = mesh.indices();
    AABB box = AABB::empty();
    for (const Vec3f& p : P) box.merge(p * proj.scale);
    const Vec3f center = box.centroid();
    const Vec3f ext = box.pMax - box.pMin;
    const float largest = std::max({ext.x, ext.y, ext.z, 1e-12f});
    const int axis = std::clamp(proj.axis, 0, 2);
    const float tile = proj.tile > 0.0f ? proj.tile : largest;
    auto local = [&](uint32_t i) { return P[i] * proj.scale - center; };
    auto planar = [&](const Vec3f& d, int a, bool neg) {
        Vec3f right, down;
        faceAxes(a, neg, right, down);
        return Vec2f(0.5f + d.dot(right) / tile, 0.5f + d.dot(down) / tile);
    };

    Builder b(mesh);
    if (proj.mode == UvProjection::Mode::Planar) {
        for (uint32_t i : I) b.corner(i, 0, planar(local(i), axis, false));
        return b.build();
    }
    if (proj.mode == UvProjection::Mode::Box) {
        for (size_t t = 0; t + 2 < I.size(); t += 3) {
            const Vec3f d[3] = {local(I[t]), local(I[t + 1]), local(I[t + 2])};
            const Vec3f n = (d[1] - d[0]).cross(d[2] - d[0]);
            const float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
            const int a = (ax >= ay && ax >= az) ? 0 : (ay >= az ? 1 : 2);
            const bool neg = comp(n, a) < 0.0f;
            for (int c = 0; c < 3; ++c) b.corner(I[t + c], static_cast<uint32_t>(a * 2 + (neg ? 1 : 0)), planar(d[c], a, neg));
        }
        return b.build();
    }

    // Silindir ve küre: eksen çevresinde açı → u. Texel'ler kare kalsın diye v de çevreyle aynı
    // ölçekte. Karo boyu verildiyse çevreye tam sayıda karo sığdırılır (dikiş görünmez).
    const bool sphere = proj.mode == UvProjection::Mode::Spherical;
    const Vec3f up = axis == 0 ? Vec3f(1, 0, 0) : (axis == 1 ? Vec3f(0, 1, 0) : Vec3f(0, 0, 1));
    const Vec3f front = axis == 2 ? Vec3f(0, -1, 0) : Vec3f(0, 0, 1); // u = 0.5 öne bakar
    const Vec3f right = up.cross(front);
    float radius = 1e-12f;
    for (uint32_t i : I) {
        const Vec3f d = local(i);
        radius = std::max(radius, sphere ? d.length() : (d - up * d.dot(up)).length());
    }
    const float circumference = TWO_PI * radius;
    const float around = proj.tile > 0.0f ? std::max(1.0f, std::round(circumference / proj.tile)) : 1.0f;
    for (size_t t = 0; t + 2 < I.size(); t += 3) {
        const Vec3f d[3] = {local(I[t]), local(I[t + 1]), local(I[t + 2])};
        const Vec3f n = (d[1] - d[0]).cross(d[2] - d[0]);
        const float nl = n.length();
        // Silindirin kapakları düzlem izdüşümü alır; yoksa doku merkezde bir noktaya büzülür.
        if (!sphere && nl > 0.0f && std::abs(n.dot(up)) > 0.9f * nl) {
            const bool neg = n.dot(up) < 0.0f;
            Vec3f r, dn;
            faceAxes(axis, neg, r, dn);
            for (int c = 0; c < 3; ++c)
                b.corner(I[t + c], neg ? 2u : 1u, Vec2f(0.5f + d[c].dot(r) * around / circumference,
                                                        0.5f + d[c].dot(dn) * around / circumference));
            continue;
        }
        float u[3], v[3];
        bool pole[3];
        for (int c = 0; c < 3; ++c) {
            const float x = d[c].dot(right), z = d[c].dot(front), h = d[c].dot(up);
            const float r = std::sqrt(x * x + z * z);
            pole[c] = r < radius * 1e-4f;
            u[c] = 0.5f + std::atan2(x, z) * INV_TWO_PI;
            v[c] = sphere ? 0.5f - 0.5f * std::atan2(h, r) * INV_PI : 0.5f - h / circumference;
        }
        // Dikişi (u = 0/1) kesen üçgende küçük u'lar bir tur ileri alınır.
        float lo = 2.0f, hi = -1.0f;
        for (int c = 0; c < 3; ++c)
            if (!pole[c]) lo = std::min(lo, u[c]), hi = std::max(hi, u[c]);
        bool shifted[3] = {};
        if (hi - lo > 0.5f)
            for (int c = 0; c < 3; ++c)
                if (!pole[c] && u[c] < 0.5f) u[c] += 1.0f, shifted[c] = true;
        // Kutuptaki köşenin açısı tanımsızdır: üçgenin öteki köşelerinin ortası.
        float sum = 0.0f;
        int cnt = 0;
        for (int c = 0; c < 3; ++c)
            if (!pole[c]) sum += u[c], ++cnt;
        for (int c = 0; c < 3; ++c) {
            uint32_t chart = shifted[c] ? 3u : 0u;
            if (pole[c]) {
                u[c] = cnt ? sum / static_cast<float>(cnt) : 0.5f;
                chart = 16u + static_cast<uint32_t>(t / 3); // her üçgene kendi kopyası
            }
            b.corner(I[t + c], chart, Vec2f(u[c] * around, 0.5f + (v[c] - 0.5f) * around));
        }
    }
    return b.build();
}

std::shared_ptr<TriangleMesh> projectUvsShared(const std::shared_ptr<TriangleMesh>& mesh, const UvProjection& proj) {
    if (!mesh || !proj.active()) return nullptr;
    struct Entry {
        std::weak_ptr<TriangleMesh> source, result;
        UvProjection projection;
    };
    static std::mutex mutex;
    static std::vector<Entry> cache;
    {
        std::lock_guard<std::mutex> lk(mutex);
        std::erase_if(cache, [](const Entry& e) { return e.source.expired() || e.result.expired(); });
        for (const Entry& e : cache)
            if (e.projection == proj && e.source.lock() == mesh)
                if (auto r = e.result.lock()) return r;
    }
    auto r = projectUvs(*mesh, proj);
    if (r) {
        std::lock_guard<std::mutex> lk(mutex);
        cache.push_back({mesh, r, proj});
    }
    return r;
}

bool hasUsableUvs(const TriangleMesh& mesh) {
    const auto& T = mesh.uvs();
    const auto& I = mesh.indices();
    if (T.empty() || T.size() != mesh.positions().size() || I.size() < 3) return false;
    // En çok ~4000 üçgenlik eşit aralıklı örnek yeter (milyonluk modelde arayüz beklemesin).
    const size_t tris = I.size() / 3, step = std::max<size_t>(1, tris / 4000);
    size_t seen = 0, bad = 0;
    for (size_t t = 0; t < tris; t += step) {
        ++seen;
        if (std::abs(uvArea2(T[I[t * 3]], T[I[t * 3 + 1]], T[I[t * 3 + 2]])) <= 1e-12f) ++bad;
    }
    return bad * 2 < seen;
}

UvStats analyzeUvs(const TriangleMesh& mesh) {
    UvStats s;
    const auto& T = mesh.uvs();
    const auto& I = mesh.indices();
    s.triangles = I.size() / 3;
    s.present = !T.empty() && T.size() == mesh.positions().size();
    if (!s.present || s.triangles == 0) return s;
    s.min = Vec2f(INFINITY_F, INFINITY_F);
    s.max = Vec2f(-INFINITY_F, -INFINITY_F);
    // Aynı UV'deki köşeler aynı noktadır (sert normal dikişleri adayı bölmesin).
    std::unordered_map<uint64_t, uint32_t> welded;
    std::vector<uint32_t> id(T.size());
    for (size_t i = 0; i < T.size(); ++i)
        id[i] = welded.try_emplace(uvKey(T[i]), static_cast<uint32_t>(welded.size())).first->second;
    UnionFind uf(welded.size());
    std::vector<bool> used(welded.size(), false);
    for (size_t t = 0; t + 2 < I.size(); t += 3) {
        const Vec2f &a = T[I[t]], &b = T[I[t + 1]], &c = T[I[t + 2]];
        if (std::abs(uvArea2(a, b, c)) <= 1e-12f) ++s.degenerate;
        for (const Vec2f& q : {a, b, c}) {
            s.min = Vec2f(std::min(s.min.x, q.x), std::min(s.min.y, q.y));
            s.max = Vec2f(std::max(s.max.x, q.x), std::max(s.max.y, q.y));
        }
        uf.unite(id[I[t]], id[I[t + 1]]);
        uf.unite(id[I[t]], id[I[t + 2]]);
        for (int k = 0; k < 3; ++k) used[id[I[t + k]]] = true;
    }
    for (uint32_t i = 0; i < used.size(); ++i)
        if (used[i] && uf.find(i) == i) ++s.islands;
    return s;
}

std::vector<Vec2f> uvEdges(const TriangleMesh& mesh, bool boundaryOnly) {
    std::vector<Vec2f> out;
    const auto& T = mesh.uvs();
    const auto& I = mesh.indices();
    if (T.empty() || T.size() != mesh.positions().size()) return out;
    std::unordered_map<uint64_t, uint32_t> welded;
    std::vector<uint32_t> id(T.size());
    std::vector<Vec2f> at;
    for (size_t i = 0; i < T.size(); ++i) {
        auto [it, added] = welded.try_emplace(uvKey(T[i]), static_cast<uint32_t>(at.size()));
        if (added) at.push_back(T[i]);
        id[i] = it->second;
    }
    std::unordered_map<uint64_t, uint32_t> count;
    count.reserve(I.size());
    for (size_t t = 0; t + 2 < I.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            uint32_t a = id[I[t + k]], b = id[I[t + (k + 1) % 3]];
            if (a == b) continue;
            if (a > b) std::swap(a, b);
            ++count[(static_cast<uint64_t>(a) << 32) | b];
        }
    out.reserve(count.size() * 2);
    for (const auto& [key, n] : count) {
        if (boundaryOnly && n != 1) continue;
        out.push_back(at[key >> 32]);
        out.push_back(at[key & 0xFFFFFFFFu]);
    }
    return out;
}

} // namespace photon
