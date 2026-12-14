// displacement.cpp — Dikişsiz üçgen alt-bölümlemesi ve skaler/vektör yer değiştirme haritası.
#include "geometry/displacement.h"
#include "geometry/mikktspace.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace photon {

namespace {

struct QuantPosKey {
    int64_t x, y, z;
    bool operator==(const QuantPosKey& o) const = default;
};

struct QuantPosHash {
    size_t operator()(const QuantPosKey& k) const noexcept {
        uint64_t h = static_cast<uint64_t>(k.x) * 73856093ull ^
                     static_cast<uint64_t>(k.y) * 19349663ull ^
                     static_cast<uint64_t>(k.z) * 83492791ull;
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdull;
        h ^= h >> 33;
        return static_cast<size_t>(h);
    }
};

QuantPosKey quantizePos(const Vec3f& p, float invEps) {
    return {static_cast<int64_t>(std::llround(static_cast<double>(p.x) * invEps)),
            static_cast<int64_t>(std::llround(static_cast<double>(p.y) * invEps)),
            static_cast<int64_t>(std::llround(static_cast<double>(p.z) * invEps))};
}

uint64_t edgeKey(uint32_t a, uint32_t b) {
    const uint32_t lo = std::min(a, b);
    const uint32_t hi = std::max(a, b);
    return (static_cast<uint64_t>(lo) << 32) | static_cast<uint64_t>(hi);
}

/// Konum-kaynaklı yumuşak normaller: UV dikişinde aynı 3B konumdaki farklı köşeler aynı normal
/// doğrultusunu paylaşır, böylece yer değiştirme sırasında dikiş yırtılmaz.
std::vector<Vec3f> computeWeldedSmoothNormals(const std::vector<Vec3f>& pos, const std::vector<uint32_t>& idx) {
    if (pos.empty()) return {};
    AABB box = AABB::empty();
    for (const auto& p : pos) box.merge(p);
    const float diag = std::max((box.pMax - box.pMin).length(), 1e-4f);
    const float invEps = 1.0f / (diag * 1e-5f);

    std::unordered_map<QuantPosKey, Vec3f, QuantPosHash> accum;
    accum.reserve(pos.size());
    for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        const Vec3f& p0 = pos[idx[i]];
        const Vec3f& p1 = pos[idx[i + 1]];
        const Vec3f& p2 = pos[idx[i + 2]];
        const Vec3f fn = (p1 - p0).cross(p2 - p0);
        accum[quantizePos(p0, invEps)] += fn;
        accum[quantizePos(p1, invEps)] += fn;
        accum[quantizePos(p2, invEps)] += fn;
    }

    std::vector<Vec3f> out(pos.size(), Vec3f(0.0f, 1.0f, 0.0f));
    for (size_t i = 0; i < pos.size(); ++i) {
        const Vec3f n = accum[quantizePos(pos[i], invEps)];
        if (n.lengthSquared() > 1e-18f) out[i] = n.normalized();
    }
    return out;
}

Vec2f evalTexCoord(const Vec3f& p, const Vec3f& n, const Vec2f& uv, bool boxMapping, float texScale) {
    if (!boxMapping) return uv * texScale;
    const float ax = std::abs(n.x), ay = std::abs(n.y), az = std::abs(n.z);
    const Vec2f boxUv = (ax >= ay && ax >= az) ? Vec2f(p.z, p.y) : (ay >= az ? Vec2f(p.x, p.z) : Vec2f(p.x, p.y));
    return boxUv * texScale;
}

} // namespace

std::shared_ptr<TriangleMesh> applyDisplacement(const TriangleMesh& mesh, const DisplacementParams& params,
                                                const Material* overrideMaterial) {
    std::vector<Vec3f> pos = mesh.positions();
    std::vector<Vec3f> nrm = mesh.normals();
    std::vector<Vec2f> uvs = mesh.uvs();
    std::vector<uint32_t> idx = mesh.indices();
    std::vector<Vec3f> pos1 = mesh.hasDeformation() ? mesh.positionsT1() : std::vector<Vec3f>{};
    const bool hasDeform = pos1.size() == pos.size() && !pos1.empty();
    const bool hasUvs = uvs.size() == pos.size() && !uvs.empty();
    if (nrm.size() != pos.size()) nrm = computeWeldedSmoothNormals(pos, idx);

    const int levels = std::clamp(params.subdivLevel, 0, 6);
    const float maxEdgeSq = params.maxEdgeLength > 0.0f ? params.maxEdgeLength * params.maxEdgeLength : 0.0f;

    // 1. Dikişsiz kenar ortası alt-bölümlemesi (düzgün veya T-kavşaksız 1/2/3-kenar uyarlamalı).
    for (int lvl = 0; lvl < levels; ++lvl) {
        const size_t nTris = idx.size() / 3;
        if (nTris == 0 || nTris * 4 > params.maxTriangles) break;

        std::unordered_map<uint64_t, uint32_t> edgeMid;
        edgeMid.reserve(nTris * 2);

        auto getMidpoint = [&](uint32_t a, uint32_t b) -> uint32_t {
            const uint64_t key = edgeKey(a, b);
            if (auto it = edgeMid.find(key); it != edgeMid.end()) return it->second;
            const uint32_t mid = static_cast<uint32_t>(pos.size());
            pos.push_back((pos[a] + pos[b]) * 0.5f);
            Vec3f mn = nrm[a] + nrm[b];
            nrm.push_back(mn.lengthSquared() > 1e-12f ? mn.normalized() : Vec3f(0.0f, 1.0f, 0.0f));
            if (hasUvs) uvs.push_back((uvs[a] + uvs[b]) * 0.5f);
            if (hasDeform) pos1.push_back((pos1[a] + pos1[b]) * 0.5f);
            edgeMid[key] = mid;
            return mid;
        };

        std::vector<uint32_t> nextIdx;
        nextIdx.reserve(idx.size() * 4);
        bool anySplit = false;

        if (maxEdgeSq <= 0.0f) {
            // Düzgün 1 → 4 bölme
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                const uint32_t v0 = idx[t], v1 = idx[t + 1], v2 = idx[t + 2];
                const uint32_t m01 = getMidpoint(v0, v1);
                const uint32_t m12 = getMidpoint(v1, v2);
                const uint32_t m20 = getMidpoint(v2, v0);
                nextIdx.insert(nextIdx.end(), {v0, m01, m20,
                                               m01, v1, m12,
                                               m20, m12, v2,
                                               m01, m12, m20});
            }
            anySplit = true;
        } else {
            // Uyarlamalı: önce uzun kenarları işaretle (paylaşılan kenar her iki komşuda aynı
            // bölünür → sıfır T-kavşağı / sıfır çatlak).
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                const uint32_t v[3] = {idx[t], idx[t + 1], idx[t + 2]};
                for (int e = 0; e < 3; ++e) {
                    const uint32_t a = v[e], b = v[(e + 1) % 3];
                    if ((pos[b] - pos[a]).lengthSquared() > maxEdgeSq) {
                        getMidpoint(a, b);
                        anySplit = true;
                    }
                }
            }
            if (!anySplit) break;
            for (size_t t = 0; t + 2 < idx.size(); t += 3) {
                const uint32_t v0 = idx[t], v1 = idx[t + 1], v2 = idx[t + 2];
                auto findMid = [&](uint32_t a, uint32_t b, uint32_t& out) {
                    auto it = edgeMid.find(edgeKey(a, b));
                    if (it == edgeMid.end()) return false;
                    out = it->second;
                    return true;
                };
                uint32_t m01 = 0, m12 = 0, m20 = 0;
                const bool s01 = findMid(v0, v1, m01);
                const bool s12 = findMid(v1, v2, m12);
                const bool s20 = findMid(v2, v0, m20);
                const int mask = (s01 ? 1 : 0) | (s12 ? 2 : 0) | (s20 ? 4 : 0);
                switch (mask) {
                    case 0:
                        nextIdx.insert(nextIdx.end(), {v0, v1, v2});
                        break;
                    case 1: // yalnız v0-v1
                        nextIdx.insert(nextIdx.end(), {v0, m01, v2, m01, v1, v2});
                        break;
                    case 2: // yalnız v1-v2
                        nextIdx.insert(nextIdx.end(), {v0, v1, m12, v0, m12, v2});
                        break;
                    case 4: // yalnız v2-v0
                        nextIdx.insert(nextIdx.end(), {v0, v1, m20, m20, v1, v2});
                        break;
                    case 3: // v0-v1 ve v1-v2
                        nextIdx.insert(nextIdx.end(), {v0, m01, v2, m01, v1, m12, m01, m12, v2});
                        break;
                    case 5: // v0-v1 ve v2-v0
                        nextIdx.insert(nextIdx.end(), {v0, m01, m20, m01, v1, v2, m01, v2, m20});
                        break;
                    case 6: // v1-v2 ve v2-v0
                        nextIdx.insert(nextIdx.end(), {v0, v1, m20, m20, v1, m12, m20, m12, v2});
                        break;
                    case 7: // tüm 3 kenar
                        nextIdx.insert(nextIdx.end(), {v0, m01, m20, m01, v1, m12, m20, m12, v2, m01, m12, m20});
                        break;
                }
            }
        }
        idx = std::move(nextIdx);
        if (!anySplit) break;
    }

    // 2. Yer değiştirme haritasını uygula (konum-kaynaklı yumuşak normal → UV dikişinde çatlak yok).
    if (params.map && std::abs(params.scale) > 1e-8f && !pos.empty()) {
        const std::vector<Vec3f> dispN = computeWeldedSmoothNormals(pos, idx);
        std::vector<Vec4f> tangents;
        if (params.vectorDisplacement && hasUvs) {
            tangents = computeMikkTSpaceTangents(pos, dispN, uvs, idx);
        }
        const std::vector<Vec3f> dispN1 = hasDeform ? computeWeldedSmoothNormals(pos1, idx) : std::vector<Vec3f>{};

        for (size_t i = 0; i < pos.size(); ++i) {
            const Vec2f uv = hasUvs ? uvs[i] : Vec2f(0.0f);
            const Vec2f tc = evalTexCoord(pos[i], dispN[i], uv, params.boxMapping || !hasUvs, params.texScale);
            const Color3f sample = params.map->sampleBilinear(tc.x, tc.y);

            Vec3f offset(0.0f);
            if (params.vectorDisplacement) {
                Vec3f T(1.0f, 0.0f, 0.0f);
                float sign = 1.0f;
                if (tangents.size() == pos.size()) {
                    T = Vec3f(tangents[i].x, tangents[i].y, tangents[i].z);
                    sign = tangents[i].w;
                } else {
                    const Vec3f& nn = dispN[i];
                    const Vec3f ref = std::abs(nn.y) < 0.9f ? Vec3f(0, 1, 0) : Vec3f(1, 0, 0);
                    T = ref.cross(nn).normalized();
                }
                const Vec3f B = dispN[i].cross(T) * sign;
                const float dx = (sample.r - params.midlevel) * params.scale;
                const float dy = (sample.g - params.midlevel) * params.scale;
                const float dz = (sample.b - params.midlevel) * params.scale;
                offset = T * dx + B * dy + dispN[i] * dz;
            } else {
                const float h = (sample.r - params.midlevel) * params.scale;
                offset = dispN[i] * h;
            }
            pos[i] += offset;
            if (hasDeform) {
                const float h = (sample.r - params.midlevel) * params.scale;
                pos1[i] += dispN1[i] * h;
            }
        }
    }

    // 3. Yer değiştirmiş yüzeyde yumuşak normalleri (ve otomatik MikkTSpace teğetlerini) kur.
    std::vector<Vec3f> finalNrm = computeWeldedSmoothNormals(pos, idx);
    const Material* mat = overrideMaterial ? overrideMaterial : mesh.material();
    auto out = std::make_shared<TriangleMesh>(pos, finalNrm, hasUvs ? uvs : std::vector<Vec2f>{}, idx, mat);
    if (hasDeform) {
        out->setDeformation(std::move(pos1));
    }
    return out;
}

} // namespace photon
