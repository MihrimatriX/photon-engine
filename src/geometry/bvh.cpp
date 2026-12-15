// bvh.cpp — BVH yapımı (12 kovalı ön/son taramalı SAH, düzleştirilmiş 32 baytlık düğümler)
// ve gezinme: sabit boyutlu yığın (iç içe BVH güvenli), Woop 2013 su geçirmez üçgen kesişimi,
// yakın-çocuk-önce sıralı gezinme ve gölge ışınları için erken çıkış.
#include "geometry/bvh.h"
#include "geometry/mesh.h"
#include "geometry/triangle.h"
#include <algorithm>
#include <iostream>
#include <vector>

namespace photon {

namespace {
constexpr int kMaxBvhDepth = 60;
constexpr int kMaxLeafPrims = 8;
} // namespace

void BVH::build(std::vector<std::shared_ptr<Shape>> primitives) {
    m_keep = std::move(primitives);
    m_nodes.clear();
    m_prims.clear();

    std::vector<PrimRef> refs;
    for (auto& shape : m_keep) {
        if (auto* mesh = dynamic_cast<TriangleMesh*>(shape.get())) {
            uint32_t n = static_cast<uint32_t>(mesh->numTriangles());
            for (uint32_t i = 0; i < n; ++i) refs.push_back(PrimRef{nullptr, mesh, i});
        } else if (shape) {
            refs.push_back(PrimRef{shape.get(), nullptr, 0});
        }
    }
    if (refs.empty()) return;

    std::vector<BuildPrimitive> buildPrims;
    buildPrims.reserve(refs.size());
    for (size_t i = 0; i < refs.size(); ++i) {
        AABB bounds = refs[i].mesh ? refs[i].mesh->triangleBounds(refs[i].tri) : refs[i].shape->bounds();
        buildPrims.emplace_back(i, bounds);
    }

    int totalNodes = 0;
    std::vector<PrimRef> orderedPrims;
    orderedPrims.reserve(refs.size());

    BVHBuildNode* root = recursiveBuild(buildPrims, 0, static_cast<int>(buildPrims.size()), 0,
                                        &totalNodes, orderedPrims, refs);
    m_prims = std::move(orderedPrims);
    m_tris.resize(m_prims.size());
    m_hasDeformation = false;
    for (size_t i = 0; i < m_prims.size(); ++i) {
        if (!m_prims[i].mesh) continue;
        if (m_prims[i].mesh->hasDeformation()) m_hasDeformation = true;
        Vec3f p0, p1, p2;
        m_prims[i].mesh->triangleVertices(m_prims[i].tri, p0, p1, p2);
        m_tris[i] = TriAccel{p0, p1, p2};
    }

    m_nodes.resize(totalNodes);
    int offset = 0;
    flattenBVHTree(root, &offset);
    freeBuildTree(root);
}

void BVH::buildMesh(const TriangleMesh& mesh) {
    m_keep.clear();
    m_nodes.clear();
    m_prims.clear();
    m_tris.clear();
    m_hasDeformation = mesh.hasDeformation();

    const uint32_t n = static_cast<uint32_t>(mesh.numTriangles());
    if (n == 0) return;

    std::vector<PrimRef> refs;
    refs.reserve(n);
    std::vector<BuildPrimitive> buildPrims;
    buildPrims.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        refs.push_back(PrimRef{nullptr, &mesh, i});
        buildPrims.emplace_back(i, mesh.triangleBounds(i));
    }

    int totalNodes = 0;
    std::vector<PrimRef> orderedPrims;
    orderedPrims.reserve(n);
    BVHBuildNode* root = recursiveBuild(buildPrims, 0, static_cast<int>(buildPrims.size()), 0,
                                        &totalNodes, orderedPrims, refs);
    m_prims = std::move(orderedPrims);
    m_tris.resize(m_prims.size());
    for (size_t i = 0; i < m_prims.size(); ++i) {
        Vec3f p0, p1, p2;
        mesh.triangleVertices(m_prims[i].tri, p0, p1, p2);
        m_tris[i] = TriAccel{p0, p1, p2};
    }
    m_nodes.resize(totalNodes);
    int offset = 0;
    flattenBVHTree(root, &offset);
    freeBuildTree(root);
}

struct BucketInfo {
    int count = 0;
    AABB bounds = AABB::empty();
};

BVH::BVHBuildNode* BVH::recursiveBuild(
    std::vector<BuildPrimitive>& buildPrims,
    int start, int end, int depth, int* totalNodes,
    std::vector<PrimRef>& orderedPrims,
    const std::vector<PrimRef>& refs) {
    
    (*totalNodes)++;
    BVHBuildNode* node = new BVHBuildNode();

    AABB bounds = AABB::empty();
    for (int i = start; i < end; ++i) {
        bounds = bounds.merged(buildPrims[i].bounds);
    }

    const int nPrims = end - start;
    auto makeLeaf = [&]() {
        int firstPrimOffset = static_cast<int>(orderedPrims.size());
        for (int i = start; i < end; ++i) {
            orderedPrims.push_back(refs[buildPrims[i].primIndex]);
        }
        node->initLeaf(firstPrimOffset, nPrims, bounds);
        return node;
    };

    if (nPrims == 1 || (depth >= kMaxBvhDepth && nPrims <= 65535)) {
        return makeLeaf();
    }

    AABB centroidBounds = AABB::empty();
    for (int i = start; i < end; ++i) {
        centroidBounds.merge(buildPrims[i].centroid);
    }

    const int dim = centroidBounds.maxExtent();

    // Tüm merkezler üst üste: ortadan böl (uint16 yaprak sınırını aşmasın).
    if (centroidBounds.pMax[dim] == centroidBounds.pMin[dim]) {
        if (nPrims > kMaxLeafPrims && depth < kMaxBvhDepth) {
            const int mid = (start + end) / 2;
            node->initInterior(dim,
                               recursiveBuild(buildPrims, start, mid, depth + 1, totalNodes, orderedPrims, refs),
                               recursiveBuild(buildPrims, mid, end, depth + 1, totalNodes, orderedPrims, refs));
            return node;
        }
        return makeLeaf();
    }

    int mid = (start + end) / 2;
    if (nPrims <= 2) {
        std::nth_element(buildPrims.begin() + start, buildPrims.begin() + mid, buildPrims.begin() + end,
                         [dim](const BuildPrimitive& a, const BuildPrimitive& b) {
                             return a.centroid[dim] < b.centroid[dim];
                         });
    } else {
        // Ön/son taramalı O(B) kovalı SAH (F6.5): 12 kova, sol ve sağ önek/sonek birikimleri.
        constexpr int nBuckets = 12;
        BucketInfo buckets[nBuckets];

        for (int i = start; i < end; ++i) {
            int b = static_cast<int>(nBuckets * centroidBounds.offset(buildPrims[i].centroid)[dim]);
            if (b < 0) b = 0;
            if (b >= nBuckets) b = nBuckets - 1;
            buckets[b].count++;
            buckets[b].bounds = buckets[b].bounds.merged(buildPrims[i].bounds);
        }

        AABB leftBounds[nBuckets - 1];
        int leftCounts[nBuckets - 1];
        AABB curLeft = AABB::empty();
        int curLeftCount = 0;
        for (int i = 0; i < nBuckets - 1; ++i) {
            curLeft = curLeft.merged(buckets[i].bounds);
            curLeftCount += buckets[i].count;
            leftBounds[i] = curLeft;
            leftCounts[i] = curLeftCount;
        }

        float minCost = 1e30f;
        int minCostSplitBucket = 0;
        const float invParentArea = bounds.surfaceArea() > 0.0f ? 1.0f / bounds.surfaceArea() : 0.0f;
        AABB curRight = AABB::empty();
        int curRightCount = 0;
        for (int i = nBuckets - 2; i >= 0; --i) {
            curRight = curRight.merged(buckets[i + 1].bounds);
            curRightCount += buckets[i + 1].count;
            const float c = 0.5f + (leftCounts[i] * leftBounds[i].surfaceArea() +
                                    curRightCount * curRight.surfaceArea()) * invParentArea;
            if (c < minCost) {
                minCost = c;
                minCostSplitBucket = i;
            }
        }

        const float leafCost = static_cast<float>(nPrims);
        if (nPrims > kMaxLeafPrims || minCost < leafCost) {
            auto pmid = std::partition(buildPrims.begin() + start, buildPrims.begin() + end,
                                       [=](const BuildPrimitive& bp) {
                                           int b = static_cast<int>(nBuckets * centroidBounds.offset(bp.centroid)[dim]);
                                           if (b < 0) b = 0;
                                           if (b >= nBuckets) b = nBuckets - 1;
                                           return b <= minCostSplitBucket;
                                       });
            mid = static_cast<int>(pmid - buildPrims.begin());
            if (mid != start && mid != end) {
                node->initInterior(dim,
                                   recursiveBuild(buildPrims, start, mid, depth + 1, totalNodes, orderedPrims, refs),
                                   recursiveBuild(buildPrims, mid, end, depth + 1, totalNodes, orderedPrims, refs));
                return node;
            }
            // Kova bölmesi boş kalırsa büyük yapraklarda ortanca bölmeye düş.
            if (nPrims > kMaxLeafPrims) {
                mid = (start + end) / 2;
                std::nth_element(buildPrims.begin() + start, buildPrims.begin() + mid, buildPrims.begin() + end,
                                 [dim](const BuildPrimitive& a, const BuildPrimitive& b) {
                                     return a.centroid[dim] < b.centroid[dim];
                                 });
                node->initInterior(dim,
                                   recursiveBuild(buildPrims, start, mid, depth + 1, totalNodes, orderedPrims, refs),
                                   recursiveBuild(buildPrims, mid, end, depth + 1, totalNodes, orderedPrims, refs));
                return node;
            }
        }
        return makeLeaf();
    }

    node->initInterior(dim,
                       recursiveBuild(buildPrims, start, mid, depth + 1, totalNodes, orderedPrims, refs),
                       recursiveBuild(buildPrims, mid, end, depth + 1, totalNodes, orderedPrims, refs));
    return node;
}

int BVH::flattenBVHTree(BVHBuildNode* node, int* offset) {
    int myOffset = (*offset)++;
    BVHNode& linearNode = m_nodes[myOffset];
    linearNode.bounds = node->bounds;

    if (node->nPrimitives > 0) {
        linearNode.primitivesOffset = node->firstPrimOffset;
        linearNode.nPrimitives = static_cast<uint16_t>(node->nPrimitives);
    } else {
        linearNode.splitAxis = static_cast<uint8_t>(node->splitAxis);
        linearNode.nPrimitives = 0;
        flattenBVHTree(node->children[0], offset);
        linearNode.secondChildOffset = flattenBVHTree(node->children[1], offset);
    }
    return myOffset;
}

void BVH::freeBuildTree(BVHBuildNode* node) {
    if (node == nullptr) return;
    freeBuildTree(node->children[0]);
    freeBuildTree(node->children[1]);
    delete node;
}

namespace {

// Bölmesiz ve takassız slab testi (F6.2, PBRT-v3/v4): invDir işaretine göre pMin/pMax seçilir.
inline bool hitBox(const AABB& b, const Vec3f& o, const Vec3f& inv, const int dirIsNeg[3],
                   float tMin, float tMax, float& tNear) {
    const float tx0 = ((dirIsNeg[0] ? b.pMax.x : b.pMin.x) - o.x) * inv.x;
    const float tx1 = ((dirIsNeg[0] ? b.pMin.x : b.pMax.x) - o.x) * inv.x;
    const float ty0 = ((dirIsNeg[1] ? b.pMax.y : b.pMin.y) - o.y) * inv.y;
    const float ty1 = ((dirIsNeg[1] ? b.pMin.y : b.pMax.y) - o.y) * inv.y;
    const float tz0 = ((dirIsNeg[2] ? b.pMax.z : b.pMin.z) - o.z) * inv.z;
    const float tz1 = ((dirIsNeg[2] ? b.pMin.z : b.pMax.z) - o.z) * inv.z;
    // NaN (0·∞) her karşılaştırmada false döner; std::max(a, NaN) = a olduğu için
    // NaN olabilecek değerler ikinci argümanda tutulur. Çıkış 1 + 2γ3 ile genişletilir.
    const float t0 = std::max(std::max(tMin, tx0), std::max(ty0, tz0));
    const float t1 = std::min(std::min(tMax, tx1), std::min(ty1, tz1)) * 1.0000004f;
    tNear = t0;
    return t0 <= t1;
}

struct StackEntry {
    int node;
    float tNear;
};

constexpr int kStackCapacity = 96;

} // namespace

// Woop 2013 su geçirmez üçgen kesişimi (F6.3): aday testi yalnız (t, u, v) döner.
bool BVH::hitTriangleLean(uint32_t i, const Ray& r, float& t, float& u, float& v) const {
    if (m_hasDeformation && r.time > 0.0f) {
        const PrimRef& p = m_prims[i];
        if (p.mesh && p.mesh->hasDeformation()) {
            Vec3f v0, v1, v2;
            p.mesh->triangleVerticesAt(p.tri, r.time, v0, v1, v2);
            return watertightTriangleIntersect(r, v0, v1, v2, t, u, v);
        }
    }
    const TriAccel& T = m_tris[i];
    return watertightTriangleIntersect(r, T.v0, T.v1, T.v2, t, u, v);
}

// En yakın kesişim (F6.1, F6.4): yerel sabit yığın (iç içe BVH güvenli), yakın çocuk önce,
// gölgelendirme verisi döngü sonunda yalnız en yakın üçgen için shadeTriangle() ile bir kez.
bool BVH::intersect(Ray& ray, SurfaceInteraction& isect) const {
    if (m_nodes.empty()) return false;
    const Vec3f inv(1.0f / ray.direction.x, 1.0f / ray.direction.y, 1.0f / ray.direction.z);
    const int dirIsNeg[3] = {inv.x < 0.0f ? 1 : 0, inv.y < 0.0f ? 1 : 0, inv.z < 0.0f ? 1 : 0};

    StackEntry stack[kStackCapacity];
    int stackTop = 0;

    int bestTri = -1;
    float bestT = ray.tMax, bestU = 0.0f, bestV = 0.0f;
    bool shapeHit = false;
    int node = 0;
    float tNear = 0.0f;
    if (!hitBox(m_nodes[0].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, tNear)) return false;

    while (true) {
        const BVHNode& n = m_nodes[static_cast<size_t>(node)];
        if (n.isLeaf()) {
            for (int k = 0; k < n.nPrimitives; ++k) {
                const uint32_t pi = n.primitivesOffset + static_cast<uint32_t>(k);
                const PrimRef& p = m_prims[pi];
                if (p.mesh) {
                    if ((p.mesh->visibilityMask() & ray.visibilityMask) == 0) continue;
                    float t, u, v;
                    if (hitTriangleLean(pi, ray, t, u, v)) {
                        ray.tMax = t;
                        bestTri = static_cast<int>(pi);
                        bestT = t;
                        bestU = u;
                        bestV = v;
                        shapeHit = false;
                    }
                } else if (p.shape) {
                    if ((p.shape->visibilityMask() & ray.visibilityMask) == 0) continue;
                    if (p.shape->intersect(ray, isect)) {
                        isect.hitObject = p.shape;
                        bestTri = -1;
                        shapeHit = true;
                    }
                }
            }
        } else {
            const int c0 = node + 1;
            const int c1 = static_cast<int>(n.secondChildOffset);
            float t0, t1;
            const bool h0 = hitBox(m_nodes[static_cast<size_t>(c0)].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, t0);
            const bool h1 = hitBox(m_nodes[static_cast<size_t>(c1)].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, t1);
            if (h0 && h1) {
                if (t1 < t0) {
                    if (stackTop < kStackCapacity) stack[stackTop++] = {c0, t0};
                    node = c1;
                } else {
                    if (stackTop < kStackCapacity) stack[stackTop++] = {c1, t1};
                    node = c0;
                }
                continue;
            }
            if (h0) { node = c0; continue; }
            if (h1) { node = c1; continue; }
        }
        bool found = false;
        while (stackTop > 0) {
            const StackEntry e = stack[--stackTop];
            if (e.tNear <= ray.tMax) {
                node = e.node;
                found = true;
                break;
            }
        }
        if (!found) break;
    }

    if (bestTri >= 0) {
        const PrimRef& p = m_prims[static_cast<size_t>(bestTri)];
        p.mesh->shadeTriangle(p.tri, ray, bestT, bestU, bestV, isect);
        isect.hitObject = p.mesh;
        return true;
    }
    return shapeHit;
}

// Gölge ışını: herhangi bir isabette hemen dön; gölgelendirme verisi hiç hesaplanmaz.
bool BVH::intersectAny(const Ray& ray) const {
    if (m_nodes.empty()) return false;
    const Vec3f inv(1.0f / ray.direction.x, 1.0f / ray.direction.y, 1.0f / ray.direction.z);
    const int dirIsNeg[3] = {inv.x < 0.0f ? 1 : 0, inv.y < 0.0f ? 1 : 0, inv.z < 0.0f ? 1 : 0};

    int stack[kStackCapacity];
    int stackTop = 0;
    int node = 0;
    float tNear = 0.0f;
    if (!hitBox(m_nodes[0].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, tNear)) return false;

    while (true) {
        const BVHNode& n = m_nodes[static_cast<size_t>(node)];
        if (n.isLeaf()) {
            for (int k = 0; k < n.nPrimitives; ++k) {
                const uint32_t pi = n.primitivesOffset + static_cast<uint32_t>(k);
                const PrimRef& p = m_prims[pi];
                float t, u, v;
                if (p.mesh) {
                    if ((p.mesh->visibilityMask() & ray.visibilityMask) == 0) continue;
                    if (hitTriangleLean(pi, ray, t, u, v)) return true;
                } else if (p.shape) {
                    if ((p.shape->visibilityMask() & ray.visibilityMask) == 0) continue;
                    Ray r = ray;
                    SurfaceInteraction dummy;
                    if (p.shape->intersect(r, dummy)) return true;
                }
            }
        } else {
            const int c0 = node + 1;
            const int c1 = static_cast<int>(n.secondChildOffset);
            float t0, t1;
            const bool h0 = hitBox(m_nodes[static_cast<size_t>(c0)].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, t0);
            const bool h1 = hitBox(m_nodes[static_cast<size_t>(c1)].bounds, ray.origin, inv, dirIsNeg, ray.tMin, ray.tMax, t1);
            if (h0 && h1) {
                if (dirIsNeg[n.splitAxis]) {
                    if (stackTop < kStackCapacity) stack[stackTop++] = c0;
                    node = c1;
                } else {
                    if (stackTop < kStackCapacity) stack[stackTop++] = c1;
                    node = c0;
                }
                continue;
            }
            if (h0) { node = c0; continue; }
            if (h1) { node = c1; continue; }
        }
        if (stackTop == 0) break;
        node = stack[--stackTop];
    }
    return false;
}

} // namespace photon
