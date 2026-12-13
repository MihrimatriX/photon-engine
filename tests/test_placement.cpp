// Yerleştirme ve boyutlandırma testleri (scene/placement): içe aktarılan model zemine oturur,
// var olan içerikle çakışmadan yanına konur ya da dosyadaki yerinde kalır; birim hatası
// (mm / cm / inç) tanınır; ölçekleme tabanı yerinde tutar; gerçek boyuta getirme ve döndürme
// dönmüş / ölçeklenmiş bir grubun içindeki düğümde de dünya eksenlerine göre doğrudur.
#include <gtest/gtest.h>
#include "scene/placement.h"
#include "scene/primitives.h"

using namespace photon;

namespace {

/// 1 birimlik küp (taban y = 0, merkez x = z = 0).
SceneNode* addCube(SceneNode& parent, const char* name, const Transform& xf) {
    auto n = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
    n->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    n->localTransform = xf;
    return parent.addChild(std::move(n));
}

AABB box(const Vec3f& lo, const Vec3f& hi) {
    AABB b;
    b.pMin = lo;
    b.pMax = hi;
    return b;
}

bool overlaps(const AABB& a, const AABB& b) {
    return a.pMin.x < b.pMax.x && b.pMin.x < a.pMax.x && a.pMin.y < b.pMax.y && b.pMin.y < a.pMax.y &&
           a.pMin.z < b.pMax.z && b.pMin.z < a.pMax.z;
}

} // namespace

TEST(Placement, ShiftFollowsPlacementMode) {
    const AABB model = box(Vec3f(10, 3, -2), Vec3f(12, 5, 0));
    const AABB scene = box(Vec3f(-1, 0, -1), Vec3f(1, 2, 1));
    AABB empty;
    empty.pMin = Vec3f(1.0f);
    empty.pMax = Vec3f(-1.0f);

    // Boş sahne: zemine ve merkeze.
    Vec3f s = placementShift(ImportPlacement::Ground, model, empty);
    EXPECT_FLOAT_EQ(s.x, -11.0f);
    EXPECT_FLOAT_EQ(s.y, -3.0f);
    EXPECT_FLOAT_EQ(s.z, 1.0f);
    // Dolu sahne, zemine oturt: yalnız y.
    s = placementShift(ImportPlacement::Ground, model, scene);
    EXPECT_FLOAT_EQ(s.x, 0.0f);
    EXPECT_FLOAT_EQ(s.y, -3.0f);
    EXPECT_FLOAT_EQ(s.z, 0.0f);
    // Yanına: zeminde, sahneyle çakışmaz, derinlikte ortalı.
    s = placementShift(ImportPlacement::Beside, model, scene);
    const AABB moved = box(model.pMin + s, model.pMax + s);
    EXPECT_FLOAT_EQ(moved.pMin.y, 0.0f);
    EXPECT_FALSE(overlaps(moved, scene));
    EXPECT_GT(moved.pMin.x, scene.pMax.x);
    EXPECT_LT(moved.pMin.x - scene.pMax.x, 1.0f); // uzağa da kaçmaz
    EXPECT_NEAR(moved.centroid().z, scene.centroid().z, 1e-5f);
    // Özgün konum: dokunulmaz.
    s = placementShift(ImportPlacement::Original, model, scene);
    EXPECT_FLOAT_EQ(s.length(), 0.0f);
}

TEST(Placement, UnitMistakesAreRecognised) {
    // Boş sahne: 1200 birimlik model metre olamaz, santimetre de olamaz (12 m) → milimetre.
    UnitSuggestion u = suggestUnitFix(1200.0f, 0.0f);
    ASSERT_TRUE(u.valid());
    EXPECT_FLOAT_EQ(u.factor, 0.001f);
    EXPECT_NE(u.description.find("milimetre"), std::string::npos);
    // 150 birim belirsizdir (150 mm de 150 cm de olabilir): ürün ölçeğine yakın olan seçilir
    // (mm); arayüz bütün birim seçeneklerini ayrıca sunar.
    u = suggestUnitFix(150.0f, 0.0f);
    ASSERT_TRUE(u.valid());
    EXPECT_FLOAT_EQ(u.factor, 0.001f);
    u = suggestUnitFix(50.0f, 0.0f); // 50 mm aralığın kenarında, 50 cm ortasında → cm
    ASSERT_TRUE(u.valid());
    EXPECT_FLOAT_EQ(u.factor, 0.01f);
    // Makul boyut: öneri yok.
    EXPECT_FALSE(suggestUnitFix(0.3f, 0.0f).valid());
    EXPECT_FALSE(suggestUnitFix(2.0f, 0.0f).valid());
    // Sahnedeki nesneler ~0.2 m iken 20 birimlik model (cm yazılmış 20 cm).
    u = suggestUnitFix(20.0f, 0.2f);
    ASSERT_TRUE(u.valid());
    EXPECT_FLOAT_EQ(u.factor, 0.01f);
    // Sahne mm çalışıyor (nesneler ~150 birim), gelen model metre (0.15): ×1000.
    u = suggestUnitFix(0.15f, 150.0f);
    ASSERT_TRUE(u.valid());
    EXPECT_FLOAT_EQ(u.factor, 1000.0f);
    // Sahneye göre makul (5 katı): dokunulmaz.
    EXPECT_FALSE(suggestUnitFix(1.0f, 0.2f).valid());
    EXPECT_FALSE(suggestUnitFix(0.0f, 0.2f).valid());
}

TEST(Placement, ScaleKeepsBaseOnGroundAndSetsRealDimension) {
    SceneGraph g;
    SceneNode* cube = addCube(*g.root(), "küp", Transform::translate(Vec3f(3, 0, -2)));
    scaleNodeAboutBase(*cube, 0.5f);
    AABB b = SceneGraph::nodeWorldBounds(*cube);
    EXPECT_NEAR(b.pMin.y, 0.0f, 1e-5f);
    EXPECT_NEAR(b.centroid().x, 3.0f, 1e-5f);
    EXPECT_NEAR(b.centroid().z, -2.0f, 1e-5f);
    EXPECT_NEAR(b.diagonal().y, 0.5f, 1e-5f);

    ASSERT_TRUE(setNodeDimension(*cube, 1, 0.12f)); // yükseklik 120 mm
    b = SceneGraph::nodeWorldBounds(*cube);
    EXPECT_NEAR(b.diagonal().y, 0.12f, 1e-5f);
    EXPECT_NEAR(b.diagonal().x, 0.12f, 1e-5f); // düzgün ölçek: oranlar korunur
    EXPECT_NEAR(b.pMin.y, 0.0f, 1e-5f);
    EXPECT_FALSE(setNodeDimension(*cube, 1, 0.0f));
    EXPECT_FALSE(setNodeDimension(*cube, 5, 1.0f));
}

// Ebeveyni dönmüş ve ölçeklenmiş düğümde de işlemler dünya eksenlerine göredir.
TEST(Placement, WorksInsideTransformedGroup) {
    SceneGraph g;
    auto grp = std::make_unique<SceneNode>("grup", SceneNodeType::Group);
    grp->localTransform = Transform::translate(Vec3f(1, 0.5f, 0)) * Transform::rotateY(0.6f) * Transform::scale(Vec3f(2.0f));
    SceneNode* group = g.root()->addChild(std::move(grp));
    SceneNode* cube = addCube(*group, "küp", Transform::translate(Vec3f(0.2f, 0, 0.1f)));

    const AABB before = SceneGraph::nodeWorldBounds(*cube);
    ASSERT_TRUE(setNodeDimension(*cube, 0, before.diagonal().x * 0.25f));
    AABB b = SceneGraph::nodeWorldBounds(*cube);
    EXPECT_NEAR(b.diagonal().x, before.diagonal().x * 0.25f, 1e-4f);
    EXPECT_NEAR(b.pMin.y, before.pMin.y, 1e-4f);
    EXPECT_NEAR(b.centroid().x, before.centroid().x, 1e-4f);

    // 90° X: yatık model ayağa kalkar; taban yüksekliği korunur, merkez x/z yerinde.
    SceneNode* slab = addCube(*g.root(), "levha", Transform::scale(Vec3f(1.0f, 0.1f, 2.0f)));
    const AABB sb = SceneGraph::nodeWorldBounds(*slab);
    rotateNodeAboutCenter(*slab, 0, 90.0f);
    const AABB sa = SceneGraph::nodeWorldBounds(*slab);
    EXPECT_NEAR(sa.diagonal().y, sb.diagonal().z, 1e-4f);
    EXPECT_NEAR(sa.diagonal().z, sb.diagonal().y, 1e-4f);
    EXPECT_NEAR(sa.pMin.y, sb.pMin.y, 1e-4f);
    EXPECT_NEAR(sa.centroid().x, sb.centroid().x, 1e-4f);
    EXPECT_NEAR(sa.centroid().z, sb.centroid().z, 1e-4f);
}

TEST(Placement, TypicalObjectSizeIsMedianAndSkipsExcluded) {
    SceneGraph g;
    EXPECT_FLOAT_EQ(typicalObjectSize(g), 0.0f);
    addCube(*g.root(), "a", Transform::scale(Vec3f(0.1f)));
    addCube(*g.root(), "b", Transform::scale(Vec3f(0.2f)));
    SceneNode* huge = addCube(*g.root(), "dev", Transform::scale(Vec3f(500.0f)));
    EXPECT_NEAR(typicalObjectSize(g), 0.2f, 1e-5f);
    EXPECT_NEAR(typicalObjectSize(g, huge), 0.2f, 1e-5f); // ortanca: {0.1, 0.2} → üst
    addCube(*g.root(), "c", Transform::scale(Vec3f(0.3f)));
    EXPECT_NEAR(typicalObjectSize(g, huge), 0.2f, 1e-5f);
}
