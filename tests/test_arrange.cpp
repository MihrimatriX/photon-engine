// Dizme yardımcıları (scene/arrange.h): hizalama, dağıtma, dizi, komşuya yapışma, yönlü kutu.
#include <gtest/gtest.h>

#include "core/math/constants.h"
#include "scene/arrange.h"
#include "scene/primitives.h"
#include "scene/scene_graph.h"

#include <cmath>

using namespace photon;

namespace {

AABB boxAt(float x, float y, float z, float w, float h, float d) { return AABB(Vec3f(x, y, z), Vec3f(x + w, y + h, z + d)); }
AABB moved(const AABB& b, const Vec3f& s) { return AABB(b.pMin + s, b.pMax + s); }
Vec3f mul(const Mat4f& m, const Vec3f& p) {
    const Vec4f q = m * Vec4f(p.x, p.y, p.z, 1.0f);
    return Vec3f(q.x, q.y, q.z);
}

} // namespace

TEST(Arrange, AlignsEdgesAndCenters) {
    const AABB a = boxAt(5, 1, 2, 2, 1, 1), ref = boxAt(0, 0, 0, 10, 4, 6);
    EXPECT_NEAR(moved(a, alignShift(a, ref, 0, AlignEdge::Min)).pMin.x, 0.0f, 1e-6f);
    EXPECT_NEAR(moved(a, alignShift(a, ref, 1, AlignEdge::Max)).pMax.y, 4.0f, 1e-6f);
    const Vec3f s = alignShift(a, ref, 2, AlignEdge::Center);
    EXPECT_NEAR(moved(a, s).centroid().z, 3.0f, 1e-6f);
    EXPECT_FLOAT_EQ(s.x, 0.0f);
    EXPECT_FLOAT_EQ(s.y, 0.0f);
}

TEST(Arrange, DistributeEqualizesGapsAndKeepsEnds) {
    // Sıra dışı girdi ve farklı genişlikler: boşluklar eşitlenir, uçtakiler oynamaz.
    std::vector<AABB> b = {boxAt(20, 0, 0, 2, 1, 1), boxAt(0, 0, 0, 1, 1, 1), boxAt(2, 0, 0, 4, 1, 1), boxAt(7, 0, 0, 3, 1, 1)};
    const auto s = distributeShifts(b, 0);
    ASSERT_EQ(s.size(), 4u);
    EXPECT_FLOAT_EQ(s[0].x, 0.0f);
    EXPECT_FLOAT_EQ(s[1].x, 0.0f);
    for (size_t i = 0; i < b.size(); ++i) b[i] = moved(b[i], s[i]);
    const float g1 = b[2].pMin.x - b[1].pMax.x, g2 = b[3].pMin.x - b[2].pMax.x, g3 = b[0].pMin.x - b[3].pMax.x;
    EXPECT_NEAR(g1, 4.0f, 1e-5f); // (20 − 1 − 7) / 3
    EXPECT_NEAR(g2, g1, 1e-5f);
    EXPECT_NEAR(g3, g1, 1e-5f);
    EXPECT_FLOAT_EQ(distributeShifts({b[0], b[1]}, 0)[1].x, 0.0f);
}

TEST(Arrange, LineAndGridKeepTheGap) {
    const AABB b = boxAt(1, 0, 1, 2, 3, 4);
    ArraySpec s;
    s.count = 4;
    s.gap = 0.5f;
    auto m = arrayTransforms(s, b);
    ASSERT_EQ(m.size(), 3u);
    EXPECT_NEAR(mul(m[2], b.pMin).x, 1.0f + 3 * 2.5f, 1e-5f);
    s.mode = ArraySpec::Mode::Grid;
    s.count = 3;
    s.countZ = 2;
    m = arrayTransforms(s, b);
    ASSERT_EQ(m.size(), 5u);
    const Vec3f last = mul(m[4], b.pMin); // ix = 2, iz = 1
    EXPECT_NEAR(last.x, 1.0f + 2 * 2.5f, 1e-5f);
    EXPECT_NEAR(last.z, 1.0f + 4.5f, 1e-5f);
    EXPECT_NEAR(last.y, 0.0f, 1e-6f);
}

TEST(Arrange, CircleSpacesCopiesAroundTheCenter) {
    const AABB b = boxAt(-0.5f, 0, -0.5f, 1, 1, 1);
    ArraySpec s;
    s.mode = ArraySpec::Mode::Circle;
    s.count = 6;
    s.radius = 3.0f;
    for (const bool face : {true, false}) {
        s.faceOut = face;
        const auto m = arrayTransforms(s, b);
        ASSERT_EQ(m.size(), 5u);
        Vec3f prev(0.0f);
        for (const Mat4f& x : m) {
            const Vec3f p = mul(x, Vec3f(0.0f));
            EXPECT_NEAR(std::hypot(p.x + 3.0f, p.z), 3.0f, 1e-4f);
            EXPECT_NEAR((p - prev).length(), 3.0f, 1e-4f); // altıgenin kenarı = yarıçap
            prev = p;
        }
        const Vec3f dir = mul(m[0], Vec3f(1, 0, 0)) - mul(m[0], Vec3f(0.0f));
        EXPECT_NEAR(dir.x, face ? 0.5f : 1.0f, 1e-4f);
    }
    s.angle = 180.0f; // yarım tur: son kopya tam karşıda
    s.faceOut = false;
    EXPECT_NEAR(mul(arrayTransforms(s, b).back(), Vec3f(0.0f)).x, -6.0f, 1e-4f);
}

TEST(Arrange, JitterStaysInRangeOnTheGroundAndIsStable) {
    const AABB b = boxAt(-1, 0, -1, 2, 2, 2);
    ArraySpec s;
    s.count = 40;
    s.jitterRotation = 30.0f;
    s.jitterScale = 0.2f;
    const auto a = arrayTransforms(s, b);
    s.count = 60;
    const auto c = arrayTransforms(s, b);
    float lo = 9, hi = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        const Vec3f o = mul(a[i], Vec3f(0.0f)), y = mul(a[i], Vec3f(0, 1, 0));
        EXPECT_NEAR(o.y, 0.0f, 1e-5f);
        const float k = (y - o).length();
        lo = std::min(lo, k);
        hi = std::max(hi, k);
        const Vec3f o2 = mul(c[i], Vec3f(1, 2, 3)), o1 = mul(a[i], Vec3f(1, 2, 3));
        EXPECT_NEAR((o1 - o2).length(), 0.0f, 1e-5f); // sayı artınca öncekiler değişmez
    }
    EXPECT_GE(lo, 0.8f - 1e-4f);
    EXPECT_LE(hi, 1.2f + 1e-4f);
    EXPECT_GT(hi - lo, 0.1f);
}

TEST(Arrange, SnapsToNearestEdgeOnMovedAxesOnly) {
    const std::vector<AABB> others = {boxAt(0, 0, 0, 2, 2, 2), boxAt(10, 0, 0, 2, 2, 2)};
    const AABB m = boxAt(2.04f, 0.03f, 0.3f, 1, 1, 1);
    const bool xy[3] = {true, true, false};
    const SnapResult r = snapToNeighbors(m, others, xy, 0.1f);
    EXPECT_NEAR(moved(m, r.shift).pMin.x, 2.0f, 1e-5f); // sol komşuya değer
    EXPECT_NEAR(moved(m, r.shift).pMin.y, 0.0f, 1e-5f);
    EXPECT_FLOAT_EQ(r.shift.z, 0.0f);
    ASSERT_EQ(r.guides.size(), 2u);
    EXPECT_EQ(r.guides[0].other, 0);
    const bool none[3] = {false, false, false};
    EXPECT_TRUE(snapToNeighbors(m, others, none, 0.1f).guides.empty());
    EXPECT_TRUE(snapToNeighbors(boxAt(5, 5, 5, 1, 1, 1), others, xy, 0.1f).guides.empty());
}

TEST(Arrange, OrientedBoxHugsRotatedObject) {
    SceneNode root("kök", SceneNodeType::Group);
    auto cube = std::make_unique<SceneNode>("küp", SceneNodeType::Mesh);
    cube->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    cube->localTransform = Transform::rotateY(45.0f * DEG_TO_RAD) * Transform::scale(Vec3f(2.0f));
    SceneNode* c = root.addChild(std::move(cube));
    const AABB aabb = SceneGraph::nodeWorldBounds(*c);
    EXPECT_NEAR(aabb.pMax.x - aabb.pMin.x, 2.0f * std::sqrt(2.0f), 1e-3f);
    const OrientedBox o = nodeOrientedBox(*c);
    ASSERT_TRUE(o.valid());
    EXPECT_NEAR((o.corner(1) - o.corner(0)).length(), 2.0f, 1e-3f);
    EXPECT_NEAR((o.corner(4) - o.corner(0)).length(), 2.0f, 1e-3f);
    // Grubu seçince de tek parçanın çerçevesi kullanılır.
    EXPECT_NEAR((nodeOrientedBox(root).corner(1) - nodeOrientedBox(root).corner(0)).length(), 2.0f, 1e-3f);
}

TEST(Arrange, TransformNodeWorldRespectsParent) {
    SceneNode root("kök", SceneNodeType::Group);
    auto group = std::make_unique<SceneNode>("grup", SceneNodeType::Group);
    group->localTransform = Transform::rotateY(1.0f) * Transform::scale(Vec3f(3.0f));
    auto child = std::make_unique<SceneNode>("parça", SceneNodeType::Group);
    child->localTransform = Transform::translate(Vec3f(1, 2, 3));
    SceneNode* c = group->addChild(std::move(child));
    root.addChild(std::move(group));
    const Vec3f before = c->worldTransform().transformPoint(Vec3f(0.0f));
    transformNodeWorld(*c, Transform::translate(Vec3f(0.5f, 0, 0)).matrix());
    const Vec3f after = c->worldTransform().transformPoint(Vec3f(0.0f));
    EXPECT_NEAR(after.x - before.x, 0.5f, 1e-4f);
    EXPECT_NEAR(after.y - before.y, 0.0f, 1e-4f);
    EXPECT_NEAR(after.z - before.z, 0.0f, 1e-4f);
}
