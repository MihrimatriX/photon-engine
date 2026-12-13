// Yerleştirme ve boyutlandırma testleri (scene/placement): içe aktarılan model zemine oturur,
// var olan içerikle çakışmadan yanına konur ya da dosyadaki yerinde kalır; birim hatası
// (mm / cm / inç) tanınır; ölçekleme tabanı yerinde tutar; gerçek boyuta getirme ve döndürme
// dönmüş / ölçeklenmiş bir grubun içindeki düğümde de dünya eksenlerine göre doğrudur.
#include <gtest/gtest.h>
#include "scene/placement.h"
#include "materials/lambertian.h"
#include "scene/primitives.h"
#include "scene/project_io.h"

#include <filesystem>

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

// Yüzeye oturtma: kutu yüzeye değer, gömülmez; zeminde taban, duvarda yan yüz, eğik yüzeyde köşe.
TEST(Placement, SurfaceSnapTouchesSurfaceWithoutPenetrating) {
    const AABB b = box(Vec3f(4, 7, -3), Vec3f(6, 8, 1)); // 2 × 1 × 4
    // Zemin (y = 0.5 yüksekliğinde raf).
    Vec3f s = surfaceSnapShift(b, Vec3f(1, 0.5f, 2), Vec3f(0, 1, 0));
    AABB m = box(b.pMin + s, b.pMax + s);
    EXPECT_NEAR(m.pMin.y, 0.5f, 1e-5f);
    EXPECT_NEAR(m.centroid().x, 1.0f, 1e-5f);
    EXPECT_NEAR(m.centroid().z, 2.0f, 1e-5f);
    // Duvar (x = 0 düzlemi, +x'e bakıyor): kutunun −x yüzü duvara yaslanır.
    s = surfaceSnapShift(b, Vec3f(0, 1, 0), Vec3f(1, 0, 0));
    m = box(b.pMin + s, b.pMax + s);
    EXPECT_NEAR(m.pMin.x, 0.0f, 1e-5f);
    EXPECT_NEAR(m.centroid().y, 1.0f, 1e-5f);
    // 45° eğik yüzey: kutunun sekiz köşesi de düzlemin önünde, en yakını tam üstünde.
    const Vec3f n = Vec3f(1, 1, 0).normalized(), p(2, 2, 0);
    s = surfaceSnapShift(b, p, n * 3.0f); // normal birim olmasa da
    float nearest = 1e9f;
    for (int i = 0; i < 8; ++i) {
        const Vec3f c((i & 1 ? b.pMax.x : b.pMin.x) + s.x, (i & 2 ? b.pMax.y : b.pMin.y) + s.y, (i & 4 ? b.pMax.z : b.pMin.z) + s.z);
        nearest = std::min(nearest, (c - p).dot(n));
    }
    EXPECT_NEAR(nearest, 0.0f, 1e-4f);
}

// Pivot kipleri ve nesneyle birlikte taşınan özel pivot.
TEST(Placement, PivotModesAndCustomPivotFollowTheNode) {
    SceneGraph g;
    // Orijini modelin dışında olan parça: küp (0..1 taban, merkez x=z=0) + öteleme.
    SceneNode* cube = addCube(*g.root(), "küp", Transform::translate(Vec3f(5, 2, -1)) * Transform::scale(Vec3f(2.0f)));
    const Vec3f c = nodePivotWorld(*cube, PivotMode::Center);
    EXPECT_NEAR(c.x, 5.0f, 1e-5f);
    EXPECT_NEAR(c.y, 3.0f, 1e-5f);
    const Vec3f b = nodePivotWorld(*cube, PivotMode::Base);
    EXPECT_NEAR(b.y, 2.0f, 1e-5f);
    const Vec3f o = nodePivotWorld(*cube, PivotMode::Origin);
    EXPECT_NEAR(o.x, 5.0f, 1e-5f);
    EXPECT_NEAR(o.y, 2.0f, 1e-5f);
    EXPECT_NEAR(o.z, -1.0f, 1e-5f);

    // Özel pivot: bir köşe. Kip ne olursa olsun o döner; nesne taşınınca birlikte gider.
    const AABB wb = SceneGraph::nodeWorldBounds(*cube);
    setNodePivotWorld(*cube, wb.pMax);
    ASSERT_TRUE(cube->hasPivot);
    for (PivotMode m : {PivotMode::Center, PivotMode::Base, PivotMode::Origin}) {
        const Vec3f p = nodePivotWorld(*cube, m);
        EXPECT_NEAR((p - wb.pMax).length(), 0.0f, 1e-4f);
    }
    cube->localTransform = Transform::translate(Vec3f(1, 0, 0)) * cube->localTransform;
    EXPECT_NEAR((nodePivotWorld(*cube, PivotMode::Center) - (wb.pMax + Vec3f(1, 0, 0))).length(), 0.0f, 1e-4f);
    // Kopya (geri al anlık görüntüsü) pivotu taşır.
    const auto copy = SceneGraph::cloneTree(*cube, false);
    EXPECT_TRUE(copy->hasPivot);
    EXPECT_NEAR((copy->pivot - cube->pivot).length(), 0.0f, 1e-6f);
}

// Model yenilenince kullanıcının malzemeleri parça adına göre korunur.
TEST(Placement, MaterialsSurviveReplacementByPartName) {
    const auto red = std::make_shared<Lambertian>(Color3f(1, 0, 0));
    const auto blue = std::make_shared<Lambertian>(Color3f(0, 0, 1));
    const auto green = std::make_shared<Lambertian>(Color3f(0, 1, 0));
    SceneNode oldRoot("model");
    addCube(oldRoot, "gövde", Transform())->material = red;
    addCube(oldRoot, "kapak", Transform())->material = blue;
    addCube(oldRoot, "vida", Transform())->material = green;
    addCube(oldRoot, "vida", Transform())->material = blue;

    SceneNode newRoot("model");
    auto grp = std::make_unique<SceneNode>("alt grup", SceneNodeType::Group);
    SceneNode* sub = newRoot.addChild(std::move(grp));
    SceneNode* body = addCube(*sub, "gövde", Transform()); // hiyerarşi değişmiş olabilir
    SceneNode* s1 = addCube(newRoot, "vida", Transform());
    SceneNode* s2 = addCube(newRoot, "vida", Transform());
    SceneNode* s3 = addCube(newRoot, "vida", Transform()); // yeni eklenen üçüncü vida
    SceneNode* fresh = addCube(newRoot, "yeni parça", Transform());
    const auto imported = std::make_shared<Lambertian>(Color3f(0.5f));
    fresh->material = imported;

    EXPECT_EQ(transferMaterialsByName(oldRoot, newRoot), 4u);
    EXPECT_EQ(body->material, red);
    EXPECT_EQ(s1->material, green);
    EXPECT_EQ(s2->material, blue);
    EXPECT_EQ(s3->material, blue);         // sonuncunun malzemesi sürer
    EXPECT_EQ(fresh->material, imported);  // eşleşmeyen parça dosyadaki malzemesiyle kalır
}

// Özel pivot proje dosyasında saklanır.
TEST(Placement, CustomPivotRoundTripsThroughProjectFile) {
    SceneGraph g;
    SceneNode* cube = addCube(*g.root(), "küp", Transform::translate(Vec3f(1, 0, 0)));
    cube->hasPivot = true;
    cube->pivot = Vec3f(0.5f, 1.0f, -0.25f);
    addCube(*g.root(), "pivotsuz", Transform());
    const std::string path = (std::filesystem::temp_directory_path() / "photon_pivot_test.photon").string();
    std::string err;
    ASSERT_TRUE(saveProject(path, g, ProjectData{}, &err)) << err;
    SceneGraph loaded;
    ProjectData data;
    ASSERT_TRUE(loadProject(path, loaded, data, &err)) << err;
    ASSERT_EQ(loaded.root()->children.size(), 2u);
    const SceneNode& a = *loaded.root()->children[0];
    EXPECT_TRUE(a.hasPivot);
    EXPECT_NEAR((a.pivot - Vec3f(0.5f, 1.0f, -0.25f)).length(), 0.0f, 1e-6f);
    EXPECT_FALSE(loaded.root()->children[1]->hasPivot);
    std::filesystem::remove(path);
}
