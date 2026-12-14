// mesh.h — Üçgen ağı (TriangleMesh): köşe konumları, normaller, UV'ler ve indeks tamponu.
// BVH ve Embree tek tek üçgenlere (index) erişir; yığında ayrı Triangle nesnesi tutulmaz.
#pragma once

/// @file mesh.h
/// @brief TriangleMesh class storing vertex buffers and generating individual triangles in PhotonEngine.

#include "geometry/shape.h"
#include "geometry/triangle.h"
#include <vector>
#include <memory>
#include <cstdint>

namespace photon {

/// @brief Mesh primitive containing vertex and index buffers.
class TriangleMesh : public Shape {
public:
    TriangleMesh(const std::vector<Vec3f>& positions,
                 const std::vector<Vec3f>& normals,
                 const std::vector<Vec2f>& uvs,
                 const std::vector<uint32_t>& indices,
                 const Material* material);

    bool intersect(Ray& ray, SurfaceInteraction& isect) const override;
    /// Yerel uzay BLAS BVH ile hızlandırılmış kesişim (MeshInstance + yerleşik BVH için).
    bool intersectAccelerated(Ray& ray, SurfaceInteraction& isect) const;
    bool intersectAnyAccelerated(const Ray& ray) const;
    AABB bounds() const override;

    size_t numTriangles() const { return m_indices.size() / 3; }

    /// Stack triangle, no heap shape. BVH leaves index these.
    bool intersectTriangle(size_t index, Ray& ray, SurfaceInteraction& isect) const;
    /// Kesişim dışarıda (Embree) bulunduysa: t ve barisentriklerle yüzey verisini doldur.
    void shadeTriangle(size_t index, const Ray& ray, float t, float u, float v, SurfaceInteraction& isect) const;
    AABB triangleBounds(size_t index) const;
    float triangleArea(size_t index) const;
    void triangleVertices(size_t index, Vec3f& p0, Vec3f& p1, Vec3f& p2) const;
    void triangleVerticesAt(size_t index, float time, Vec3f& p0, Vec3f& p1, Vec3f& p2) const;
    void triangleUVs(size_t index, Vec2f& uv0, Vec2f& uv1, Vec2f& uv2) const;

    /// Deformasyon hareket bulanıklığı (Faz 10): enstantane sonundaki (t = 1) köşe konumları ve
    /// (isteğe bağlı) normalleri. Topoloji t = 0 ile aynı olmalıdır; eksik normaller hesaplanır.
    void setDeformation(std::vector<Vec3f> positionsT1, std::vector<Vec3f> normalsT1 = {});
    bool hasDeformation() const { return m_positionsT1.size() == m_positions.size() && !m_positionsT1.empty(); }
    const std::vector<Vec3f>& positionsT1() const { return m_positionsT1; }
    const std::vector<Vec3f>& normalsT1() const { return m_normalsT1; }

    /// Get individual triangle shape for acceleration structures
    std::shared_ptr<Triangle> getTriangle(size_t index) const;

    const std::vector<Vec3f>& positions() const { return m_positions; }
    const std::vector<Vec3f>& normals() const { return m_normals; }
    const std::vector<Vec2f>& uvs() const { return m_uvs; }
    const std::vector<Vec4f>& tangents() const { return m_tangents; }
    bool hasTangents() const { return m_tangents.size() == m_positions.size() && !m_tangents.empty(); }
    void setTangents(std::vector<Vec4f> tangents);
    void computeTangents();
    const std::vector<uint32_t>& indices() const { return m_indices; }
    const Material* material() const { return m_material; }

private:
    struct BlasCache;

    std::vector<Vec3f> m_positions;
    std::vector<Vec3f> m_normals;
    std::vector<Vec3f> m_positionsT1;
    std::vector<Vec3f> m_normalsT1;
    std::vector<Vec2f> m_uvs;
    std::vector<Vec4f> m_tangents;
    std::vector<uint32_t> m_indices;
    const Material* m_material;

    AABB m_bounds;
    std::shared_ptr<BlasCache> m_blas;

    void calculateNormals();
    static std::vector<Vec3f> computeVertexNormals(const std::vector<Vec3f>& positions,
                                                   const std::vector<uint32_t>& indices);
};

} // namespace photon
