// test_explode.cpp — Patlatılmış görünüm: merkezden ve eksen boyunca açma, gövdenin yerinde kalması,
// zeminin sabit kalması, seviyeler (alt montajlar / tüm parçalar / kademeli), ebeveyn dönüşümü (ölçek,
// döndürme), birleşik hale birebir dönüş, kullanıcının taşıdığı parçanın korunması, hedef montaj
// seçimi, proje dosyası ve kopya, animasyon eğrisi.
#include <gtest/gtest.h>

#include "core/math/constants.h"
#include "geometry/mesh.h"
#include "scene/explode.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace photon;

namespace {

std::shared_ptr<TriangleMesh> boxMesh(const Vec3f& c, const Vec3f& size) {
    std::vector<Vec3f> p;
    for (int i = 0; i < 8; ++i)
        p.emplace_back(c.x + ((i & 1) ? 0.5f : -0.5f) * size.x, c.y + ((i & 2) ? 0.5f : -0.5f) * size.y,
                       c.z + ((i & 4) ? 0.5f : -0.5f) * size.z);
    const std::vector<uint32_t> idx = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                                       2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};
    return std::make_shared<TriangleMesh>(p, std::vector<Vec3f>{}, std::vector<Vec2f>{}, idx, nullptr);
}

SceneNode* addBox(SceneNode& parent, const std::string& name, const Vec3f& c, const Vec3f& size) {
    auto n = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
    n->mesh = boxMesh(c, size);
    return parent.addChild(std::move(n));
}

SceneNode* addGroup(SceneNode& parent, const std::string& name, const Transform& xf = Transform{}) {
    auto n = std::make_unique<SceneNode>(name, SceneNodeType::Group);
    n->localTransform = xf;
    return parent.addChild(std::move(n));
}

Vec3f centerOf(const SceneNode& n) { return SceneGraph::nodeWorldBounds(n).centroid(); }
float sizeOf(const SceneNode& n) { return SceneGraph::nodeWorldBounds(n).diagonal().length(); }

/// Beklenen kayma (explode.h): v · (1 + kExplodeGap · boyut / |v|) · uzaklık · açıklık.
Vec3f gapShift(const Vec3f& v, float size, float k = 1.0f) {
    return v * ((1.0f + kExplodeGap * size / v.length()) * k);
}

void expectNear(const Vec3f& a, const Vec3f& b, float eps = 1e-4f) {
    EXPECT_NEAR(a.x, b.x, eps);
    EXPECT_NEAR(a.y, b.y, eps);
    EXPECT_NEAR(a.z, b.z, eps);
}

void expectSameTransform(const Transform& a, const Transform& b, float eps = 1e-5f) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) EXPECT_NEAR(a.matrix()(r, c), b.matrix()(r, c), eps) << r << "," << c;
}

/// Gövde (büyük) + sağda bir kapak + arkada bir vida + altta bir ayak.
struct Device {
    SceneGraph graph;
    SceneNode* root = nullptr;
    SceneNode *body = nullptr, *cover = nullptr, *screw = nullptr, *foot = nullptr;
    Device() {
        root = addGroup(*graph.root(), "Cihaz");
        body = addBox(*root, "Gövde", Vec3f(0, 1, 0), Vec3f(2, 1, 1));
        cover = addBox(*root, "Kapak", Vec3f(1.5f, 1, 0), Vec3f(0.2f, 0.8f, 0.8f));
        screw = addBox(*root, "Vida", Vec3f(0, 1, -0.75f), Vec3f(0.1f, 0.1f, 0.3f));
        foot = addBox(*root, "Ayak", Vec3f(0, 0.25f, 0), Vec3f(0.3f, 0.5f, 0.3f));
    }
};

} // namespace

TEST(Explode, RadialMovesPartsAwayFromTheBody) {
    Device d;
    const float size = sizeOf(*d.root);
    d.root->explode.amount = 1.0f;
    d.root->explode.keepGround = false;
    const ExplodeResult r = applyExplode(*d.root);
    EXPECT_EQ(r.units, 4);
    EXPECT_EQ(r.moved, 3); // gövde yerinde
    // Merkez gövdenin merkezi (0,1,0); kayma = uzaklık (orantılı) + montaj boyutuyla sabit aralık.
    expectNear(centerOf(*d.body), Vec3f(0, 1, 0));
    expectNear(centerOf(*d.cover), Vec3f(1.5f, 1, 0) + gapShift(Vec3f(1.5f, 0, 0), size));
    expectNear(centerOf(*d.screw), Vec3f(0, 1, -0.75f) + gapShift(Vec3f(0, 0, -0.75f), size));
    expectNear(centerOf(*d.foot), Vec3f(0, 0.25f, 0) + gapShift(Vec3f(0, -0.75f, 0), size));
    // Merkeze yakın ince parça da gövdeden en az aralık kadar ayrılır.
    EXPECT_GT(centerOf(*d.cover).x - 1.5f, kExplodeGap * size);

    // Yarım açıklık ve iki kat uzaklık aynı yolun yarısı / iki katı.
    d.root->explode.amount = 0.5f;
    applyExplode(*d.root);
    expectNear(centerOf(*d.cover), Vec3f(1.5f, 1, 0) + gapShift(Vec3f(1.5f, 0, 0), size, 0.5f));
    d.root->explode.amount = 1.0f;
    d.root->explode.spread = 2.0f;
    applyExplode(*d.root);
    expectNear(centerOf(*d.cover), Vec3f(1.5f, 1, 0) + gapShift(Vec3f(1.5f, 0, 0), size, 2.0f));

    // Gövde sabit değilse merkez montajın kutusunun merkezi; gövde de kayar.
    d.root->explode.spread = 1.0f;
    d.root->explode.anchorLargest = false;
    applyExplode(*d.root);
    const Vec3f c = AABB(Vec3f(-1, 0, -0.9f), Vec3f(1.6f, 1.5f, 0.5f)).centroid();
    expectNear(centerOf(*d.body), Vec3f(0, 1, 0) + gapShift(Vec3f(0, 1, 0) - c, size));
}

TEST(Explode, AxisDirectionsMoveAlongOneAxisOnly) {
    Device d;
    const float size = sizeOf(*d.root);
    d.root->explode.amount = 1.0f;
    d.root->explode.keepGround = false;
    d.root->explode.direction = ExplodeSettings::Direction::AxisY;
    applyExplode(*d.root);
    expectNear(centerOf(*d.cover), Vec3f(1.5f, 1, 0)); // gövdeyle aynı yükseklikte: kımıldamaz
    expectNear(centerOf(*d.screw), Vec3f(0, 1, -0.75f));
    expectNear(centerOf(*d.foot), Vec3f(0, 0.25f, 0) + gapShift(Vec3f(0, -0.75f, 0), size));
    d.root->explode.direction = ExplodeSettings::Direction::AxisZ;
    applyExplode(*d.root);
    expectNear(centerOf(*d.screw), Vec3f(0, 1, -0.75f) + gapShift(Vec3f(0, 0, -0.75f), size));
    expectNear(centerOf(*d.foot), Vec3f(0, 0.25f, 0));
    expectNear(centerOf(*d.cover), Vec3f(1.5f, 1, 0));
}

TEST(Explode, KeepGroundHoldsTheLowestPoint) {
    Device d;
    const float size = sizeOf(*d.root);
    d.root->explode.amount = 1.0f;
    applyExplode(*d.root); // zemin sabit (varsayılan)
    const AABB b = SceneGraph::nodeWorldBounds(*d.root);
    EXPECT_NEAR(b.pMin.y, 0.0f, 1e-4f);
    // Her şey ayağın inişi kadar yükselir: göreli düzen aynı.
    const float lift = -gapShift(Vec3f(0, -0.75f, 0), size).y;
    expectNear(centerOf(*d.foot), Vec3f(0, 0.25f, 0));
    expectNear(centerOf(*d.body), Vec3f(0, 1 + lift, 0));
    expectNear(centerOf(*d.cover), Vec3f(1.5f, 1 + lift, 0) + gapShift(Vec3f(1.5f, 0, 0), size));
}

TEST(Explode, BackToZeroRestoresTheAssemblyExactly) {
    Device d;
    std::vector<Transform> before;
    for (const auto& c : d.root->children) before.push_back(c->localTransform);
    for (float a : {0.3f, 0.7f, 1.0f, 0.2f, 0.9f, 0.0f}) {
        d.root->explode.amount = a;
        applyExplode(*d.root);
    }
    for (size_t i = 0; i < before.size(); ++i) {
        expectSameTransform(d.root->children[i]->localTransform, before[i]);
        expectNear(d.root->children[i]->explodeOffset, Vec3f(0.0f), 0.0f);
    }
}

TEST(Explode, ParentScaleAndRotationAreRespected) {
    // İçe aktarılan dosya kökü: 90° döndürülmüş ve yarı ölçekli (mm → m gibi). Kayma dünyada ölçülür.
    SceneGraph g;
    SceneNode* file = addGroup(*g.root(), "dosya.step", Transform::rotateZ(PI * 0.5f) * Transform::scale(Vec3f(0.5f)));
    SceneNode* body = addBox(*file, "Gövde", Vec3f(0, 0, 0), Vec3f(4, 4, 4));
    SceneNode* part = addBox(*file, "Parça", Vec3f(4, 0, 0), Vec3f(1, 1, 1)); // dünyada (0, 2, 0)
    expectNear(centerOf(*part), Vec3f(0, 2, 0));
    const float size = sizeOf(*file);
    file->explode.amount = 1.0f;
    file->explode.keepGround = false;
    applyExplode(*file);
    expectNear(centerOf(*body), Vec3f(0, 0, 0));
    expectNear(centerOf(*part), Vec3f(0, 2, 0) + gapShift(Vec3f(0, 2, 0), size));
    file->explode.direction = ExplodeSettings::Direction::AxisX; // dünya X'inde parça gövdeyle hizalı
    applyExplode(*file);
    expectNear(centerOf(*part), Vec3f(0, 2, 0));
}

TEST(Explode, LevelsMoveSubassembliesPartsOrBoth) {
    SceneGraph g;
    SceneNode* root = addGroup(*g.root(), "Montaj");
    addBox(*root, "Gövde", Vec3f(0, 0, 0), Vec3f(4, 4, 4));
    SceneNode* sub = addGroup(*root, "Alt montaj");
    SceneNode* s1 = addBox(*sub, "Teker", Vec3f(4, 0, 0), Vec3f(1, 1, 1));
    SceneNode* s2 = addBox(*sub, "Teker kapağı", Vec3f(4, 2, 0), Vec3f(0.5f, 0.5f, 0.5f));
    // Parçanın altındaki parça (glTF hiyerarşisi): kayma iki kez eklenmemeli.
    SceneNode* nested = addBox(*s1, "Somun", Vec3f(4, -2, 0), Vec3f(0.5f, 0.5f, 0.5f));
    const float size = sizeOf(*root), subSize = sizeOf(*sub);
    auto ownCenter = [](const SceneNode& n) { return n.worldTransform().transformAABB(n.mesh->bounds()).centroid(); };
    root->explode.amount = 1.0f;
    root->explode.keepGround = false;

    root->explode.level = ExplodeSettings::Level::Children;
    applyExplode(*root);
    // Alt montaj tek parça: kendi merkezi (4, 0, 0) uzaklaşır; içindekiler aynı kaymayı alır.
    const Vec3f subShift = gapShift(Vec3f(4, 0, 0), size);
    expectNear(centerOf(*s2), Vec3f(4, 2, 0) + subShift);
    expectNear(ownCenter(*nested), Vec3f(4, -2, 0) + subShift);

    root->explode.level = ExplodeSettings::Level::Parts;
    applyExplode(*root);
    expectNear(ownCenter(*s1), Vec3f(4, 0, 0) + gapShift(Vec3f(4, 0, 0), size));
    expectNear(centerOf(*s2), Vec3f(4, 2, 0) + gapShift(Vec3f(4, 2, 0), size));
    // Kendi kayması: ebeveyninkiyle (Teker) toplanmaz.
    expectNear(ownCenter(*nested), Vec3f(4, -2, 0) + gapShift(Vec3f(4, -2, 0), size));

    root->explode.level = ExplodeSettings::Level::Hierarchical;
    applyExplode(*root);
    // Alt montaj gövdeden uzaklaşır. İçinde Teker (somunuyla en büyük) alt montajla birlikte kalır;
    // kapak Teker'in alt ağacının merkezinden (4, -0.875, 0) uzaklaşır (aralık alt montajın boyutuyla).
    expectNear(ownCenter(*s1), Vec3f(4, 0, 0) + subShift);
    expectNear(centerOf(*s2), Vec3f(4, 2, 0) + subShift + gapShift(Vec3f(0, 2.875f, 0), subSize));
}

TEST(Explode, UserMovesWhileExplodedAreKept) {
    Device d;
    d.root->explode.amount = 1.0f;
    d.root->explode.keepGround = false;
    applyExplode(*d.root);
    // Kullanıcı patlatılmış kapağı 1 birim yukarı taşır (gizmo localTransform'u değiştirir).
    d.cover->localTransform = Transform::translate(Vec3f(0, 1, 0)) * d.cover->localTransform;
    d.root->explode.amount = 0.0f;
    applyExplode(*d.root);
    expectNear(centerOf(*d.cover), Vec3f(1.5f, 2, 0));
}

TEST(Explode, TargetIsTheAssemblyAndNestedRootsAreClosed) {
    SceneGraph g;
    SceneNode* file = addGroup(*g.root(), "dosya.step");
    SceneNode* top = addGroup(*file, "Üst montaj"); // dosya kökü tek çocuklu sarmalayıcı
    SceneNode* a = addBox(*top, "A", Vec3f(0, 0, 0), Vec3f(1, 1, 1));
    SceneNode* sub = addGroup(*top, "Alt");
    SceneNode* b = addBox(*sub, "B", Vec3f(3, 0, 0), Vec3f(1, 1, 1));
    addBox(*sub, "C", Vec3f(5, 0, 0), Vec3f(1, 1, 1));

    EXPECT_EQ(explodeTargetFor(a), top);
    EXPECT_EQ(explodeTargetFor(b), sub);
    EXPECT_EQ(explodeTargetFor(file), top); // tek çocuklu zincirden iner
    EXPECT_EQ(explodeTargetFor(nullptr), nullptr);
    EXPECT_FALSE(canExplode(*a));

    sub->explode.amount = 1.0f;
    applyExplode(*sub);
    EXPECT_EQ(explodeTargetFor(b), sub);
    // Üst montaj patlatılınca alt montajın ötelemeleri kalkar ve kendisi kapanır.
    top->explode.amount = 1.0f;
    top->explode.level = ExplodeSettings::Level::Parts;
    applyExplode(*top);
    EXPECT_EQ(sub->explode.amount, 0.0f);
    EXPECT_EQ(explodeTargetFor(b), top); // patlatılmış en üst ata
    top->explode.amount = 0.0f;
    applyExplode(*top);
    expectNear(centerOf(*b), Vec3f(3, 0, 0));
}

TEST(Explode, ProjectFileAndCloneKeepTheExplodedState) {
    Device d;
    d.root->explode.amount = 0.6f;
    d.root->explode.direction = ExplodeSettings::Direction::AxisZ;
    d.root->explode.level = ExplodeSettings::Level::Parts;
    d.root->explode.spread = 1.5f;
    d.root->explode.anchorLargest = false;
    applyExplode(*d.root);
    const Vec3f screwExploded = centerOf(*d.screw);

    auto clone = SceneGraph::cloneTree(*d.root, false);
    EXPECT_EQ(clone->explode.amount, 0.6f);
    EXPECT_EQ(clone->explode.direction, ExplodeSettings::Direction::AxisZ);
    expectNear(clone->children[2]->explodeOffset, d.screw->explodeOffset, 0.0f);

    ProjectData data;
    const std::string text = projectJsonText(d.graph, data, ".");
    SceneGraph back;
    ProjectData backData;
    std::string err;
    ASSERT_TRUE(loadProjectJson(text, ".", back, backData, &err)) << err;
    SceneNode* root = back.root()->children[0].get();
    EXPECT_FLOAT_EQ(root->explode.amount, 0.6f);
    EXPECT_EQ(root->explode.direction, ExplodeSettings::Direction::AxisZ);
    EXPECT_EQ(root->explode.level, ExplodeSettings::Level::Parts);
    EXPECT_FLOAT_EQ(root->explode.spread, 1.5f);
    EXPECT_FALSE(root->explode.anchorLargest);
    EXPECT_TRUE(root->explode.keepGround);
    expectNear(centerOf(*root->children[2]), screwExploded);
    // Açılan projede birleştirmek asıl konumlara döner.
    root->explode.amount = 0.0f;
    applyExplode(*root);
    expectNear(centerOf(*root->children[2]), Vec3f(0, 1, -0.75f));
}

TEST(Explode, AnimationCurveOpensClosesAndEases) {
    EXPECT_FLOAT_EQ(explodeAnimationAmount(0, 10, 0), 0.0f);
    EXPECT_FLOAT_EQ(explodeAnimationAmount(9, 10, 0), 1.0f);
    EXPECT_FLOAT_EQ(explodeAnimationAmount(0, 10, 1), 1.0f);
    EXPECT_FLOAT_EQ(explodeAnimationAmount(9, 10, 1), 0.0f);
    EXPECT_FLOAT_EQ(explodeAnimationAmount(0, 11, 2), 0.0f);
    EXPECT_FLOAT_EQ(explodeAnimationAmount(5, 11, 2), 1.0f);
    EXPECT_FLOAT_EQ(explodeAnimationAmount(10, 11, 2), 0.0f);
    float prev = -1.0f;
    for (int i = 0; i < 30; ++i) {
        const float a = explodeAnimationAmount(i, 30, 0);
        EXPECT_GT(a, prev);
        prev = a;
    }
    // Yumuşak başlangıç: ilk adım doğrusaldan küçük.
    EXPECT_LT(explodeAnimationAmount(1, 30, 0), 1.0f / 29.0f);
    EXPECT_FLOAT_EQ(explodeEase(0.5f), 0.5f);
}
