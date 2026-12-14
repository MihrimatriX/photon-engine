// mesh.cpp — TriangleMesh: sınırlar, eksik normallerin hesaplanması, tek üçgen kesişimi
// ve dışarıda (Embree) bulunan isabet için yüzey verisinin doldurulması.
#include "geometry/mesh.h"
#include "geometry/bvh.h"
#include "geometry/mikktspace.h"
#include <iostream>
#include <mutex>

namespace photon {

struct TriangleMesh::BlasCache {
    std::once_flag once;
    BVH bvh;
};

TriangleMesh::TriangleMesh(const std::vector<Vec3f>& positions,
                           const std::vector<Vec3f>& normals,
                           const std::vector<Vec2f>& uvs,
                           const std::vector<uint32_t>& indices,
                           const Material* material)
    : m_positions(positions), m_normals(normals), m_uvs(uvs), m_indices(indices), m_material(material),
      m_blas(std::make_shared<BlasCache>()) {
    
    if (m_normals.empty() && !m_positions.empty() && !m_indices.empty()) {
        calculateNormals();
    }
    if (!m_uvs.empty() && m_uvs.size() == m_positions.size() && !m_indices.empty()) {
        computeTangents();
    }

    // Compute bounding box
    m_bounds = AABB::empty();
    for (const auto& p : m_positions) {
        m_bounds.merge(p);
    }
}

void TriangleMesh::setTangents(std::vector<Vec4f> tangents) {
    if (tangents.size() == m_positions.size()) {
        m_tangents = std::move(tangents);
    }
}

void TriangleMesh::computeTangents() {
    m_tangents = computeMikkTSpaceTangents(m_positions, m_normals, m_uvs, m_indices);
}

std::vector<Vec3f> TriangleMesh::computeVertexNormals(const std::vector<Vec3f>& positions,
                                                      const std::vector<uint32_t>& indices) {
    std::vector<Vec3f> out(positions.size(), Vec3f(0.0f));
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const uint32_t idx0 = indices[i];
        const uint32_t idx1 = indices[i + 1];
        const uint32_t idx2 = indices[i + 2];
        const Vec3f n = (positions[idx1] - positions[idx0]).cross(positions[idx2] - positions[idx0]);
        out[idx0] += n;
        out[idx1] += n;
        out[idx2] += n;
    }
    for (auto& n : out) {
        if (n.lengthSquared() > 0.0f) n = n.normalized();
    }
    return out;
}

void TriangleMesh::calculateNormals() {
    m_normals = computeVertexNormals(m_positions, m_indices);
}

void TriangleMesh::setDeformation(std::vector<Vec3f> positionsT1, std::vector<Vec3f> normalsT1) {
    if (positionsT1.size() != m_positions.size()) return;
    m_positionsT1 = std::move(positionsT1);
    if (normalsT1.size() == m_positions.size()) {
        m_normalsT1 = std::move(normalsT1);
    } else if (!m_indices.empty()) {
        m_normalsT1 = computeVertexNormals(m_positionsT1, m_indices);
    } else {
        m_normalsT1.clear();
    }
    m_bounds = AABB::empty();
    for (const auto& p : m_positions) m_bounds.merge(p);
    for (const auto& p : m_positionsT1) m_bounds.merge(p);
    m_blas = std::make_shared<BlasCache>();
}

void TriangleMesh::triangleVertices(size_t index, Vec3f& p0, Vec3f& p1, Vec3f& p2) const {
    size_t offset = index * 3;
    p0 = m_positions[m_indices[offset]];
    p1 = m_positions[m_indices[offset + 1]];
    p2 = m_positions[m_indices[offset + 2]];
}

void TriangleMesh::triangleVerticesAt(size_t index, float time, Vec3f& p0, Vec3f& p1, Vec3f& p2) const {
    const size_t offset = index * 3;
    const uint32_t i0 = m_indices[offset];
    const uint32_t i1 = m_indices[offset + 1];
    const uint32_t i2 = m_indices[offset + 2];
    if (!hasDeformation() || time <= 0.0f) {
        p0 = m_positions[i0];
        p1 = m_positions[i1];
        p2 = m_positions[i2];
        return;
    }
    const float a = std::clamp(time, 0.0f, 1.0f);
    const float b = 1.0f - a;
    p0 = m_positions[i0] * b + m_positionsT1[i0] * a;
    p1 = m_positions[i1] * b + m_positionsT1[i1] * a;
    p2 = m_positions[i2] * b + m_positionsT1[i2] * a;
}

void TriangleMesh::triangleUVs(size_t index, Vec2f& uv0, Vec2f& uv1, Vec2f& uv2) const {
    if (m_uvs.size() != m_positions.size()) {
        uv0 = uv1 = uv2 = Vec2f(0.0f);
        return;
    }
    const size_t offset = index * 3;
    uv0 = m_uvs[m_indices[offset]];
    uv1 = m_uvs[m_indices[offset + 1]];
    uv2 = m_uvs[m_indices[offset + 2]];
}

float TriangleMesh::triangleArea(size_t index) const {
    Vec3f p0, p1, p2;
    triangleVertices(index, p0, p1, p2);
    return 0.5f * (p1 - p0).cross(p2 - p0).length();
}

AABB TriangleMesh::triangleBounds(size_t index) const {
    const size_t offset = index * 3;
    const uint32_t i0 = m_indices[offset];
    const uint32_t i1 = m_indices[offset + 1];
    const uint32_t i2 = m_indices[offset + 2];
    AABB box;
    box.pMin = m_positions[i0].cwiseMin(m_positions[i1]).cwiseMin(m_positions[i2]);
    box.pMax = m_positions[i0].cwiseMax(m_positions[i1]).cwiseMax(m_positions[i2]);
    if (hasDeformation()) {
        box.merge(m_positionsT1[i0]);
        box.merge(m_positionsT1[i1]);
        box.merge(m_positionsT1[i2]);
    }
    return box;
}

bool TriangleMesh::intersectTriangle(size_t index, Ray& ray, SurfaceInteraction& isect) const {
    size_t offset = index * 3;
    uint32_t idx0 = m_indices[offset];
    uint32_t idx1 = m_indices[offset + 1];
    uint32_t idx2 = m_indices[offset + 2];

    const bool deform = hasDeformation() && ray.time > 0.0f;
    const float a = deform ? std::clamp(ray.time, 0.0f, 1.0f) : 0.0f;
    const float b = 1.0f - a;

    const Vec3f p0 = deform ? (m_positions[idx0] * b + m_positionsT1[idx0] * a) : m_positions[idx0];
    const Vec3f p1 = deform ? (m_positions[idx1] * b + m_positionsT1[idx1] * a) : m_positions[idx1];
    const Vec3f p2 = deform ? (m_positions[idx2] * b + m_positionsT1[idx2] * a) : m_positions[idx2];

    const bool hasN = m_normals.size() == m_positions.size();
    const bool hasN1 = deform && m_normalsT1.size() == m_positions.size();
    auto interpN = [&](uint32_t idx) -> Vec3f {
        if (!hasN) return Vec3f(0.0f);
        if (!hasN1) return m_normals[idx];
        Vec3f n = m_normals[idx] * b + m_normalsT1[idx] * a;
        return n.lengthSquared() > 1e-12f ? n.normalized() : m_normals[idx];
    };
    const bool hasUV = m_uvs.size() == m_positions.size();
    const Vec2f uv0 = hasUV ? m_uvs[idx0] : Vec2f(0.0f);
    const Vec2f uv1 = hasUV ? m_uvs[idx1] : Vec2f(0.0f);
    const Vec2f uv2 = hasUV ? m_uvs[idx2] : Vec2f(0.0f);

    Triangle tri(p0, p1, p2, interpN(idx0), interpN(idx1), interpN(idx2), uv0, uv1, uv2, m_material);
    if (m_tangents.size() == m_positions.size()) {
        tri.setTangents(m_tangents[idx0], m_tangents[idx1], m_tangents[idx2]);
    }
    if (!tri.intersect(ray, isect)) return false;
    isect.primIndex = static_cast<int>(index);
    return true;
}

void TriangleMesh::shadeTriangle(size_t index, const Ray& ray, float t, float u, float v,
                                 SurfaceInteraction& isect) const {
    // Yığında geçici üçgen (getTriangle heap ayırır; isabet başına ayırma pahalı).
    const size_t o = index * 3;
    const uint32_t i0 = m_indices[o], i1 = m_indices[o + 1], i2 = m_indices[o + 2];
    const bool deform = hasDeformation() && ray.time > 0.0f;
    const float a = deform ? std::clamp(ray.time, 0.0f, 1.0f) : 0.0f;
    const float b = 1.0f - a;

    const Vec3f p0 = deform ? (m_positions[i0] * b + m_positionsT1[i0] * a) : m_positions[i0];
    const Vec3f p1 = deform ? (m_positions[i1] * b + m_positionsT1[i1] * a) : m_positions[i1];
    const Vec3f p2 = deform ? (m_positions[i2] * b + m_positionsT1[i2] * a) : m_positions[i2];

    const bool hasN = m_normals.size() == m_positions.size();
    const bool hasN1 = deform && m_normalsT1.size() == m_positions.size();
    auto interpN = [&](uint32_t idx) -> Vec3f {
        if (!hasN) return Vec3f(0.0f);
        if (!hasN1) return m_normals[idx];
        Vec3f n = m_normals[idx] * b + m_normalsT1[idx] * a;
        return n.lengthSquared() > 1e-12f ? n.normalized() : m_normals[idx];
    };
    const bool hasUV = m_uvs.size() == m_positions.size();
    Triangle tri(p0, p1, p2, interpN(i0), interpN(i1), interpN(i2),
                 hasUV ? m_uvs[i0] : Vec2f(0.0f), hasUV ? m_uvs[i1] : Vec2f(0.0f), hasUV ? m_uvs[i2] : Vec2f(0.0f),
                 m_material);
    if (m_tangents.size() == m_positions.size()) {
        tri.setTangents(m_tangents[i0], m_tangents[i1], m_tangents[i2]);
    }
    tri.fillHit(ray, t, u, v, isect);
    isect.primIndex = static_cast<int>(index);
}

std::shared_ptr<Triangle> TriangleMesh::getTriangle(size_t index) const {
    size_t offset = index * 3;
    uint32_t idx0 = m_indices[offset];
    uint32_t idx1 = m_indices[offset + 1];
    uint32_t idx2 = m_indices[offset + 2];

    bool hasN = m_normals.size() == m_positions.size();
    bool hasUV = m_uvs.size() == m_positions.size();
    Vec3f n0 = hasN ? m_normals[idx0] : Vec3f(0.0f);
    Vec3f n1 = hasN ? m_normals[idx1] : Vec3f(0.0f);
    Vec3f n2 = hasN ? m_normals[idx2] : Vec3f(0.0f);

    Vec2f uv0 = hasUV ? m_uvs[idx0] : Vec2f(0.0f);
    Vec2f uv1 = hasUV ? m_uvs[idx1] : Vec2f(0.0f);
    Vec2f uv2 = hasUV ? m_uvs[idx2] : Vec2f(0.0f);

    auto tri = std::make_shared<Triangle>(
        m_positions[idx0], m_positions[idx1], m_positions[idx2],
        n0, n1, n2,
        uv0, uv1, uv2,
        m_material
    );
    if (m_tangents.size() == m_positions.size()) {
        tri->setTangents(m_tangents[idx0], m_tangents[idx1], m_tangents[idx2]);
    }
    return tri;
}

bool TriangleMesh::intersect(Ray& ray, SurfaceInteraction& isect) const {
    bool hit = false;
    size_t numTris = numTriangles();
    for (size_t i = 0; i < numTris; ++i) {
        if (intersectTriangle(i, ray, isect)) hit = true;
    }
    return hit;
}

bool TriangleMesh::intersectAccelerated(Ray& ray, SurfaceInteraction& isect) const {
    if (numTriangles() <= 16) return intersect(ray, isect);
    std::call_once(m_blas->once, [this] { m_blas->bvh.buildMesh(*this); });
    return m_blas->bvh.intersect(ray, isect);
}

bool TriangleMesh::intersectAnyAccelerated(const Ray& ray) const {
    if (numTriangles() <= 16) {
        Ray r = ray;
        SurfaceInteraction tmp;
        return intersect(r, tmp);
    }
    std::call_once(m_blas->once, [this] { m_blas->bvh.buildMesh(*this); });
    return m_blas->bvh.intersectAny(ray);
}

AABB TriangleMesh::bounds() const {
    return m_bounds;
}

} // namespace photon
