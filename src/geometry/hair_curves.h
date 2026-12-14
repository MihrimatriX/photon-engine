// hair_curves.h — Saç ve kürk eğri geometrisi (HairCurves): çok telli yuvarlatılmış doğrusal
// eğriler (round linear curves). Embree 4'te doğrudan RTC_GEOMETRY_TYPE_ROUND_LINEAR_CURVE
// olarak hızlandırılır; yerleşik BVH yedek yolunda dahili segment BVH'si + analitik yuvarlatılmış
// koni (round cone / kapsül) kesişimi kullanır.
#pragma once

/// @file hair_curves.h
/// @brief Multi-strand hair and fur curve geometry primitive in PhotonEngine.

#include "core/math/transform.h"
#include "geometry/shape.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace photon {

/// Çok telli saç / kürk eğri topluluğu.
/// Her kontrol noktası (x, y, z, yarıçap) biçimindedir; her segment (i, i+1) bir yuvarlatılmış
/// kesik koni (tapered capsule) tanımlar. Kesişimde isect.tangent tel boyunca (kök → uç),
/// isect.normal/ng dış radyal normal, isect.uv = (u_boyunca, v_enine) olarak doldurulur.
class HairCurves : public Shape {
public:
    explicit HairCurves(const Material* material = nullptr) : m_material(material) {}

    /// Yeni bir saç/kürk teli ekler. @p positions en az 2 nokta içermelidir.
    /// @p radii boşsa @p rootRadius → @p tipRadius doğrusal incelme kullanılır.
    void addStrand(const std::vector<Vec3f>& positions, float rootRadius, float tipRadius);
    void addStrand(const std::vector<Vec3f>& positions, const std::vector<float>& radii);

    /// Tel ekleme bittikten sonra sınırları ve CPU segment BVH'sini kurar.
    void build();

    bool intersect(Ray& ray, SurfaceInteraction& isect) const override;
    bool intersectAny(const Ray& ray) const;
    AABB bounds() const override { return m_bounds; }

    /// Embree 4 ROUND_LINEAR_CURVE kesişiminden yüzey etkileşimi doldurur.
    void shadeSegment(uint32_t segIndex, const Ray& ray, float t, float segU, const Vec3f& geomNormal,
                      SurfaceInteraction& isect) const;

    /// Dünya dönüşümü uygulanmış yeni bir HairCurves kopyası üretir (SceneGraph::compileNode için).
    std::shared_ptr<HairCurves> transformed(const Transform& xform, const Material* overrideMaterial = nullptr) const;

    const std::vector<Vec4f>& points() const { return m_points; }
    const std::vector<uint32_t>& segmentStarts() const { return m_segmentStarts; }
    const std::vector<float>& uCoords() const { return m_uCoords; }
    const std::vector<uint32_t>& strandIds() const { return m_strandIds; }
    size_t segmentCount() const { return m_segmentStarts.size(); }
    size_t strandCount() const { return m_strandCount; }
    const Material* material() const { return m_material; }
    void setMaterial(const Material* mat) { m_material = mat; }

private:
    struct SegNode {
        AABB bounds;
        uint32_t first = 0; ///< İç düğüm: sağ çocuk indeksi; yaprak: segment dizisi başlangıcı
        uint32_t count = 0; ///< 0 = iç düğüm, >0 = yaprak segment sayısı
        uint8_t axis = 0;
    };

    bool intersectSegment(uint32_t segIdx, Ray& ray, float& outT, float& outSegU, Vec3f& outNormal) const;
    AABB segmentBounds(uint32_t segIdx) const;
    void buildSegmentBvh();

    std::vector<Vec4f> m_points;           ///< xyz = konum, w = yarıçap
    std::vector<uint32_t> m_segmentStarts; ///< Her segmentin başlangıç nokta indeksi (i → i+1)
    std::vector<float> m_uCoords;          ///< Kontrol noktası başına kök(0) → uç(1) parametresi
    std::vector<uint32_t> m_strandIds;     ///< Segment başına tel kimliği
    size_t m_strandCount = 0;
    const Material* m_material = nullptr;
    AABB m_bounds = AABB::empty();

    std::vector<SegNode> m_bvhNodes;
    std::vector<uint32_t> m_bvhOrder;
};

} // namespace photon
