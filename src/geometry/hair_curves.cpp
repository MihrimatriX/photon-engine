// hair_curves.cpp — Çok telli yuvarlatılmış doğrusal eğri (HairCurves) kesişim ve BVH uygulaması.
#include "geometry/hair_curves.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace photon {

namespace {

inline bool hitBoxFast(const AABB& b, const Vec3f& o, const Vec3f& inv, const int dirIsNeg[3],
                       float tMin, float tMax, float& tNear) {
    const float tx0 = ((dirIsNeg[0] ? b.pMax.x : b.pMin.x) - o.x) * inv.x;
    const float tx1 = ((dirIsNeg[0] ? b.pMin.x : b.pMax.x) - o.x) * inv.x;
    const float ty0 = ((dirIsNeg[1] ? b.pMax.y : b.pMin.y) - o.y) * inv.y;
    const float ty1 = ((dirIsNeg[1] ? b.pMin.y : b.pMax.y) - o.y) * inv.y;
    const float tz0 = ((dirIsNeg[2] ? b.pMax.z : b.pMin.z) - o.z) * inv.z;
    const float tz1 = ((dirIsNeg[2] ? b.pMin.z : b.pMax.z) - o.z) * inv.z;
    const float t0 = std::max(std::max(tMin, tx0), std::max(ty0, tz0));
    const float t1 = std::min(std::min(tMax, tx1), std::min(ty1, tz1)) * 1.0000004f;
    tNear = t0;
    return t0 <= t1;
}

/// Analitik yuvarlatılmış kesik koni (round cone / tapered capsule) ışın kesişimi
/// (Inigo Quilez / Embree ROUND_LINEAR_CURVE geometrisi ile uyumlu).
bool intersectRoundCone(const Ray& ray, const Vec3f& pa, const Vec3f& pb, float ra, float rb,
                        float& outT, float& outSegU, Vec3f& outNormal) {
    const Vec3f ba = pb - pa;
    const float l2 = ba.lengthSquared();
    const float rr = ra - rb;
    const float a2 = l2 - rr * rr;

    const float dirLenSq = ray.direction.lengthSquared();
    if (!(dirLenSq > 1e-18f)) return false;
    const float invDirLen = 1.0f / std::sqrt(dirLenSq);
    const Vec3f rd = ray.direction * invDirLen;
    const float tMinS = ray.tMin * std::sqrt(dirLenSq);
    const float tMaxS = ray.tMax * std::sqrt(dirLenSq);

    const Vec3f oa = ray.origin - pa;
    const Vec3f ob = ray.origin - pb;

    float bestT = tMaxS;
    bool hit = false;
    float bestU = 0.0f;
    Vec3f bestN(0.0f, 1.0f, 0.0f);

    // 1. Kesik koni gövdesi (iki uç küresine tam teğet koni: Embree ROUND_LINEAR_CURVE ile birebir).
    if (a2 > 1e-12f && l2 > 1e-12f) {
        const float l = std::sqrt(l2);
        const float invL = 1.0f / l;
        const Vec3f e = ba * invL;
        const float sinT = rr * invL;
        const float cosT = std::sqrt(a2) * invL;
        const float invCosT = 1.0f / std::max(cosT, 1e-6f);
        const float tanT = sinT * invCosT;

        const float z0 = oa.dot(e);
        const float dz = rd.dot(e);
        const Vec3f pPerp = oa - e * z0;
        const Vec3f dPerp = rd - e * dz;
        // R(z) = (ra - z * sinT) / cosT = r0 - z * tanT, R(z(t)) = rAt0 - t * (dz * tanT)
        const float rAt0 = (ra - z0 * sinT) * invCosT;
        const float drDt = dz * tanT;

        const float A = dPerp.dot(dPerp) - drDt * drDt;
        const float B = dPerp.dot(pPerp) + rAt0 * drDt;
        const float C = pPerp.dot(pPerp) - rAt0 * rAt0;

        const float disc = B * B - A * C;
        if (disc >= 0.0f && std::abs(A) > 1e-12f) {
            const float sDisc = std::sqrt(disc);
            float t0 = (-B - sDisc) / A;
            float t1 = (-B + sDisc) / A;
            if (t0 > t1) std::swap(t0, t1);
            const float zMin = ra * sinT;
            const float zMax = l + rb * sinT;
            for (float t : {t0, t1}) {
                if (t > tMinS && t < bestT) {
                    const float zHit = z0 + t * dz;
                    if (zHit >= zMin && zHit <= zMax) {
                        const Vec3f perp = pPerp + dPerp * t;
                        const float plen = perp.length();
                        if (plen > 1e-12f) {
                            const Vec3f n = (perp * (cosT / plen) + e * sinT).normalized();
                            bestT = t;
                            bestU = std::clamp(zHit * invL, 0.0f, 1.0f);
                            bestN = n;
                            hit = true;
                            break;
                        }
                    }
                }
            }
        }
    }

    // 2. Uç küre kapakları (kök ve uç)
    auto testSphere = [&](const Vec3f& oc, float r, float uCap) {
        if (!(r > 0.0f)) return;
        const float b = oc.dot(rd);
        const float c = oc.dot(oc) - r * r;
        const float disc = b * b - c;
        if (disc < 0.0f) return;
        const float sDisc = std::sqrt(disc);
        float t = -b - sDisc;
        if (t <= tMinS) t = -b + sDisc;
        if (t > tMinS && t < bestT) {
            const Vec3f n = (oc + rd * t) / r;
            bestT = t;
            bestU = uCap;
            bestN = n.normalized();
            hit = true;
        }
    };
    testSphere(oa, ra, 0.0f);
    testSphere(ob, rb, 1.0f);

    if (!hit) return false;
    outT = bestT * invDirLen;
    outSegU = bestU;
    outNormal = bestN;
    return true;
}

} // namespace

void HairCurves::addStrand(const std::vector<Vec3f>& positions, float rootRadius, float tipRadius) {
    if (positions.size() < 2) return;
    std::vector<float> radii(positions.size());
    const float invN = 1.0f / static_cast<float>(positions.size() - 1);
    for (size_t i = 0; i < positions.size(); ++i) {
        const float u = static_cast<float>(i) * invN;
        radii[i] = std::max(1e-5f, rootRadius * (1.0f - u) + tipRadius * u);
    }
    addStrand(positions, radii);
}

void HairCurves::addStrand(const std::vector<Vec3f>& positions, const std::vector<float>& radii) {
    if (positions.size() < 2 || radii.size() != positions.size()) return;
    const uint32_t base = static_cast<uint32_t>(m_points.size());
    const uint32_t strandId = static_cast<uint32_t>(m_strandCount++);

    std::vector<float> cumLen(positions.size(), 0.0f);
    for (size_t i = 1; i < positions.size(); ++i) {
        cumLen[i] = cumLen[i - 1] + (positions[i] - positions[i - 1]).length();
    }
    const float totalLen = cumLen.back() > 1e-8f ? cumLen.back() : 1.0f;

    for (size_t i = 0; i < positions.size(); ++i) {
        const float r = std::max(1e-5f, radii[i]);
        m_points.emplace_back(positions[i].x, positions[i].y, positions[i].z, r);
        m_uCoords.push_back(cumLen[i] / totalLen);
        m_bounds.merge(positions[i] - Vec3f(r));
        m_bounds.merge(positions[i] + Vec3f(r));
    }
    for (size_t i = 0; i + 1 < positions.size(); ++i) {
        m_segmentStarts.push_back(base + static_cast<uint32_t>(i));
        m_strandIds.push_back(strandId);
    }
}

AABB HairCurves::segmentBounds(uint32_t segIdx) const {
    const uint32_t i0 = m_segmentStarts[segIdx];
    const Vec4f& p0 = m_points[i0];
    const Vec4f& p1 = m_points[i0 + 1];
    const Vec3f v0(p0.x, p0.y, p0.z), v1(p1.x, p1.y, p1.z);
    const Vec3f r0(p0.w), r1(p1.w);
    AABB box(v0 - r0, v0 + r0);
    box.merge(v1 - r1);
    box.merge(v1 + r1);
    return box;
}

void HairCurves::build() {
    m_bounds = AABB::empty();
    for (const auto& p : m_points) {
        const Vec3f v(p.x, p.y, p.z);
        m_bounds.merge(v - Vec3f(p.w));
        m_bounds.merge(v + Vec3f(p.w));
    }
    buildSegmentBvh();
}

void HairCurves::buildSegmentBvh() {
    m_bvhNodes.clear();
    const uint32_t n = static_cast<uint32_t>(m_segmentStarts.size());
    m_bvhOrder.resize(n);
    std::iota(m_bvhOrder.begin(), m_bvhOrder.end(), 0u);
    if (n == 0) return;

    std::vector<AABB> segBoxes(n);
    std::vector<Vec3f> centroids(n);
    for (uint32_t i = 0; i < n; ++i) {
        segBoxes[i] = segmentBounds(i);
        centroids[i] = segBoxes[i].centroid();
    }

    m_bvhNodes.reserve(n * 2);
    auto buildRec = [&](auto&& self, uint32_t start, uint32_t end, int depth) -> uint32_t {
        const uint32_t nodeIdx = static_cast<uint32_t>(m_bvhNodes.size());
        m_bvhNodes.push_back(SegNode{});
        AABB box = AABB::empty();
        AABB cbox = AABB::empty();
        for (uint32_t i = start; i < end; ++i) {
            box.merge(segBoxes[m_bvhOrder[i]]);
            cbox.merge(centroids[m_bvhOrder[i]]);
        }
        const uint32_t cnt = end - start;
        if (cnt <= 4 || depth >= 48) {
            m_bvhNodes[nodeIdx] = SegNode{box, start, cnt, 0};
            return nodeIdx;
        }
        const int axis = cbox.maxExtent();
        const uint32_t mid = (start + end) / 2;
        std::nth_element(m_bvhOrder.begin() + start, m_bvhOrder.begin() + mid, m_bvhOrder.begin() + end,
                         [&](uint32_t a, uint32_t b) { return centroids[a][axis] < centroids[b][axis]; });
        self(self, start, mid, depth + 1);
        const uint32_t right = self(self, mid, end, depth + 1);
        m_bvhNodes[nodeIdx] = SegNode{box, right, 0u, static_cast<uint8_t>(axis)};
        return nodeIdx;
    };
    buildRec(buildRec, 0, n, 0);
}

bool HairCurves::intersectSegment(uint32_t segIdx, Ray& ray, float& outT, float& outSegU, Vec3f& outNormal) const {
    const uint32_t i0 = m_segmentStarts[segIdx];
    const Vec4f& p0 = m_points[i0];
    const Vec4f& p1 = m_points[i0 + 1];
    return intersectRoundCone(ray, Vec3f(p0.x, p0.y, p0.z), Vec3f(p1.x, p1.y, p1.z), p0.w, p1.w,
                              outT, outSegU, outNormal);
}

void HairCurves::shadeSegment(uint32_t segIndex, const Ray& ray, float t, float segU, const Vec3f& geomNormal,
                              SurfaceInteraction& isect) const {
    const uint32_t i0 = m_segmentStarts[segIndex];
    const Vec4f& p0 = m_points[i0];
    const Vec4f& p1 = m_points[i0 + 1];
    const Vec3f v0(p0.x, p0.y, p0.z), v1(p1.x, p1.y, p1.z);
    const Vec3f axis = v1 - v0;
    const Vec3f tangent = axis.lengthSquared() > 1e-12f ? axis.normalized() : Vec3f(0.0f, 1.0f, 0.0f);

    const Vec3f hitP = ray.at(t);
    Vec3f outN = geomNormal.lengthSquared() > 1e-12f ? geomNormal.normalized() : Vec3f(0.0f, 0.0f, 1.0f);
    // Normali tel teğetine dikleştir (yuvarlak silindir kesiti)
    Vec3f perpN = outN - tangent * outN.dot(tangent);
    if (perpN.lengthSquared() > 1e-12f) outN = perpN.normalized();

    // Enine ofset h ∈ [-1, 1]: bakış düzlemindeki yatay kesit parametresi (Chiang 2016)
    const Vec3f wo = (-ray.direction).normalized();
    Vec3f vAxis = wo - tangent * wo.dot(tangent);
    float h = 0.0f;
    if (vAxis.lengthSquared() > 1e-10f) {
        vAxis = vAxis.normalized();
        const Vec3f wAxis = tangent.cross(vAxis);
        h = std::clamp(outN.dot(wAxis), -0.9999f, 0.9999f);
    }

    const float uCurve = m_uCoords[i0] * (1.0f - segU) + m_uCoords[i0 + 1] * segU;
    const float vAcross = 0.5f * (h + 1.0f);
    const float radius = p0.w * (1.0f - segU) + p1.w * segU;

    isect.t = t;
    isect.point = hitP;
    isect.ng = outN;
    isect.setFaceNormal(ray, outN);
    isect.tangent = tangent;
    isect.tangentSign = 1.0f;
    isect.uv = Vec2f(uCurve, vAcross);
    isect.pError = Vec3f(std::max(radius * 1e-3f, 1e-5f)) +
                   Vec3f(std::abs(hitP.x), std::abs(hitP.y), std::abs(hitP.z)) * 1e-5f;
    isect.material = m_material;
    isect.primIndex = static_cast<int>(segIndex);
    isect.hitObject = this;
}

bool HairCurves::intersect(Ray& ray, SurfaceInteraction& isect) const {
    if (m_segmentStarts.empty()) return false;
    if ((visibilityMask() & ray.visibilityMask) == 0) return false;
    if (m_bvhNodes.empty()) {
        // BVH henüz kurulmadıysa doğrusal tara (küçük test telleri için güvenli)
        bool hit = false;
        uint32_t bestSeg = 0;
        float bestT = ray.tMax, bestU = 0.0f;
        Vec3f bestN(0, 1, 0);
        for (uint32_t i = 0; i < m_segmentStarts.size(); ++i) {
            float t, u;
            Vec3f n;
            if (intersectSegment(i, ray, t, u, n) && t < bestT) {
                bestT = t;
                ray.tMax = t;
                bestSeg = i;
                bestU = u;
                bestN = n;
                hit = true;
            }
        }
        if (hit) shadeSegment(bestSeg, ray, bestT, bestU, bestN, isect);
        return hit;
    }

    const Vec3f inv(1.0f / ray.direction.x, 1.0f / ray.direction.y, 1.0f / ray.direction.z);
    const int dirIsNeg[3] = {inv.x < 0.0f ? 1 : 0, inv.y < 0.0f ? 1 : 0, inv.z < 0.0f ? 1 : 0};
    float tNear = 0.0f;
    if (!hitBoxFast(m_bvhNodes[0].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, tNear)) return false;

    struct StackItem { uint32_t node; float tNear; };
    StackItem stack[64];
    int top = 0;
    uint32_t node = 0;
    bool hit = false;
    uint32_t bestSeg = 0;
    float bestT = ray.tMax, bestU = 0.0f;
    Vec3f bestN(0, 1, 0);

    while (true) {
        const SegNode& n = m_bvhNodes[node];
        if (n.count > 0) {
            for (uint32_t k = 0; k < n.count; ++k) {
                const uint32_t seg = m_bvhOrder[n.first + k];
                float t, u;
                Vec3f hn;
                if (intersectSegment(seg, ray, t, u, hn) && t < bestT) {
                    bestT = t;
                    ray.tMax = t;
                    bestSeg = seg;
                    bestU = u;
                    bestN = hn;
                    hit = true;
                }
            }
        } else {
            const uint32_t c0 = node + 1;
            const uint32_t c1 = n.first;
            float t0, t1;
            const bool h0 = hitBoxFast(m_bvhNodes[c0].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, t0);
            const bool h1 = hitBoxFast(m_bvhNodes[c1].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, t1);
            if (h0 && h1) {
                if (t1 < t0) {
                    if (top < 64) stack[top++] = {c0, t0};
                    node = c1;
                } else {
                    if (top < 64) stack[top++] = {c1, t1};
                    node = c0;
                }
                continue;
            }
            if (h0) { node = c0; continue; }
            if (h1) { node = c1; continue; }
        }
        bool found = false;
        while (top > 0) {
            const StackItem e = stack[--top];
            if (e.tNear <= ray.tMax) {
                node = e.node;
                found = true;
                break;
            }
        }
        if (!found) break;
    }

    if (hit) shadeSegment(bestSeg, ray, bestT, bestU, bestN, isect);
    return hit;
}

bool HairCurves::intersectAny(const Ray& ray) const {
    Ray r = ray;
    SurfaceInteraction dummy;
    return intersect(r, dummy);
}

std::shared_ptr<HairCurves> HairCurves::transformed(const Transform& xform, const Material* overrideMaterial) const {
    auto out = std::make_shared<HairCurves>(overrideMaterial ? overrideMaterial : m_material);
    const Vec3f sx = xform.transformVector(Vec3f(1, 0, 0));
    const Vec3f sy = xform.transformVector(Vec3f(0, 1, 0));
    const Vec3f sz = xform.transformVector(Vec3f(0, 0, 1));
    const float rScale = std::cbrt(std::max(sx.length() * sy.length() * sz.length(), 1e-12f));

    out->m_points.reserve(m_points.size());
    for (const auto& p : m_points) {
        const Vec3f wp = xform.transformPoint(Vec3f(p.x, p.y, p.z));
        out->m_points.emplace_back(wp.x, wp.y, wp.z, std::max(1e-5f, p.w * rScale));
    }
    out->m_segmentStarts = m_segmentStarts;
    out->m_uCoords = m_uCoords;
    out->m_strandIds = m_strandIds;
    out->m_strandCount = m_strandCount;
    out->setVisibilityMask(visibilityMask());
    out->build();
    return out;
}

} // namespace photon
