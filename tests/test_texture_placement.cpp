// test_texture_placement.cpp — Dokunun yüzeydeki yeri (kaydırma, döndürme, U/V tekrarı), parçaya UV
// üretme (kutu, düzlem, silindir, küre) ve ikisinin projeye kaydı. Yanlışsa dokular kayar, döndürülen
// normal haritasında ışık ters yönden gelir ya da silindir dikişinde görüntü sıkışır.
#include <gtest/gtest.h>

#include "core/image/image.h"
#include "core/math/texture_placement.h"
#include "geometry/uv_projection.h"
#include "materials/disney.h"
#include "scene/material_library.h"
#include "scene/placement.h"
#include "scene/primitives.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <nlohmann/json.hpp>

#include <cmath>
#include <filesystem>

using namespace photon;

namespace {

void expectNear(const Vec2f& a, const Vec2f& b, float eps = 1e-5f) {
    EXPECT_NEAR(a.x, b.x, eps);
    EXPECT_NEAR(a.y, b.y, eps);
}

/// En büyük üçgen UV kenarı (dikişi yanlış geçen üçgen neredeyse bir tur uzunluğunda olur).
float longestUvEdge(const TriangleMesh& m) {
    float longest = 0.0f;
    const auto& I = m.indices();
    for (size_t t = 0; t + 2 < I.size(); t += 3)
        for (int k = 0; k < 3; ++k) {
            const Vec2f d = m.uvs()[I[t + k]] - m.uvs()[I[t + (k + 1) % 3]];
            longest = std::max(longest, std::sqrt(d.x * d.x + d.y * d.y));
        }
    return longest;
}

UvProjection projection(UvProjection::Mode mode, float tile = 0.0f, int axis = 1) {
    UvProjection p;
    p.mode = mode;
    p.tile = tile;
    p.axis = axis;
    return p;
}

} // namespace

// Eski projeler birebir aynı görünmeli: yalnız tekrar verilince sonuç bit düzeyinde uv · tekrar.
TEST(TexturePlacement, RepeatOnlyIsExactlyTheOldScale) {
    const TextureMatrix m = textureMatrix(TexturePlacement{}, 2.7f, true);
    for (const Vec2f uv : {Vec2f(0.13f, 0.91f), Vec2f(-3.7f, 12.25f), Vec2f(0.5f, 0.0f)}) {
        const Vec2f t = m.apply(uv);
        EXPECT_EQ(t.x, uv.x * 2.7f);
        EXPECT_EQ(t.y, uv.y * 2.7f);
    }
    float nx = 0.3f, ny = -0.2f;
    m.rotateNormal(nx, ny);
    EXPECT_EQ(nx, 0.3f);
    EXPECT_EQ(ny, -0.2f);
}

TEST(TexturePlacement, OffsetMovesThePictureNotTheWindow) {
    TexturePlacement p;
    p.offset = Vec2f(0.25f, -0.1f);
    const TextureMatrix m = textureMatrix(p, 3.0f, true);
    // Görüntünün (0,0) köşesi yüzeyde offset kadar ötede görünür.
    expectNear(m.apply(Vec2f(0.25f, -0.1f)), Vec2f(0.0f, 0.0f));
}

// Sürükleme, boyutlandırma ve döndürme tutamaçlarının dayandığı koşul: imlecin altındaki doku noktası sabit kalır.
TEST(TexturePlacement, OffsetForPinsTheGrabbedPoint) {
    for (const bool centered : {true, false})
        for (const float angle : {0.0f, 90.0f, 33.0f, -120.0f})
            for (const float repeat : {0.4f, 1.0f, 5.5f}) {
                TexturePlacement p;
                p.rotation = angle;
                p.stretch = 1.7f;
                p.offset = Vec2f(0.31f, -2.2f); // eski kaydırmadan bağımsız olmalı
                const Vec2f surface(0.72f, 0.18f), tex(-0.45f, 1.9f);
                p.offset = textureOffsetFor(p, repeat, centered, surface, tex);
                expectNear(textureMatrix(p, repeat, centered).apply(surface), tex, 1e-4f);
            }
}

TEST(TexturePlacement, PositiveAngleTurnsThePictureCounterClockwise) {
    TexturePlacement p;
    p.rotation = 90.0f;
    const TextureMatrix m = textureMatrix(p, 1.0f, true);
    // v aşağı bakar: görüntünün sağ kenarının ortası (1, 0.5) saat yönünün tersine dönünce üste gelir.
    expectNear(m.apply(Vec2f(0.5f, 0.0f)), Vec2f(1.0f, 0.5f));
    EXPECT_EQ(m.m00, 0.0f); // dik açı tam
    p.rotation = 37.0f;
    p.offset = Vec2f(0.2f, 0.4f);
    p.stretch = 2.5f;
    const TextureMatrix r = textureMatrix(p, 1.7f, true);
    expectNear(r.applyInverse(r.apply(Vec2f(0.31f, 0.77f))), Vec2f(0.31f, 0.77f));
    EXPECT_NEAR(r.meanScale(), 1.7f * std::sqrt(2.5f), 1e-4f);
}

// Döndürülmüş dokunun normal haritası, aynı görüntünün elle döndürülmüş hâliyle aynı ışığı vermeli:
// görüntüde sağa yatık normal, görüntü 90° dönünce yüzeyde yukarı yatık olur.
TEST(TexturePlacement, NormalMapLeansWithThePicture) {
    auto img = std::make_shared<Image>(1, 1);
    img->setPixel(0, 0, Color3f(0.5f + 0.5f * 0.6f, 0.5f, 0.5f + 0.5f * 0.8f)); // (0.6, 0, 0.8)
    DisneyMaterial mat(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    mat.setNormalImage(img);
    SurfaceInteraction si;
    si.normal = si.ng = Vec3f(0, 0, 1);
    si.tangent = Vec3f(1, 0, 0);   // +u sağa
    si.tangentSign = 1.0f;         // B = N × T · işaret = +Y: görüntünün yukarısı
    si.uv = Vec2f(0.4f, 0.4f);
    const Vec3f flat = mat.resolve(si).normal;
    EXPECT_NEAR(flat.x, 0.6f, 1e-3f);
    TexturePlacement p;
    p.rotation = 90.0f;
    mat.setTexturePlacement(p);
    const Vec3f turned = mat.resolve(si).normal;
    EXPECT_NEAR(turned.x, 0.0f, 1e-3f);
    EXPECT_NEAR(turned.y, 0.6f, 1e-3f); // saat yönünün tersi: sağ → yukarı
    EXPECT_NEAR(turned.z, 0.8f, 1e-3f);
}

TEST(TexturePlacement, SurvivesPresetJsonAndCloning) {
    auto mat = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    TexturePlacement p;
    p.offset = Vec2f(0.1f, -0.35f);
    p.rotation = 42.0f;
    p.stretch = 1.5f;
    mat->setTextureScale(4.0f);
    mat->setTexturePlacement(p);
    nlohmann::json j;
    presetAdvancedToJson(MaterialLibrary::presetFromMaterial(*mat, "x"), j);
    MaterialPreset back;
    presetAdvancedFromJson(j, back);
    EXPECT_TRUE(back.texPlacement == p);
    const auto copy = std::dynamic_pointer_cast<DisneyMaterial>(cloneMaterial(*mat));
    ASSERT_TRUE(copy);
    expectNear(copy->textureTransform().apply(Vec2f(0.3f, 0.6f)), mat->textureTransform().apply(Vec2f(0.3f, 0.6f)));
    // Yerleşim verilmemişse dosyaya yazılmaz (eski sürümlerle aynı çıktı).
    nlohmann::json plain;
    presetAdvancedToJson(MaterialPreset{}, plain);
    EXPECT_FALSE(plain.contains("texPlacement"));
}

TEST(UvProjection, BoxGivesEveryFaceAnUprightUnmirroredPicture) {
    const auto cube = makePrimitiveMesh(PrimitiveKind::Cube);
    const auto m = projectUvs(*cube, projection(UvProjection::Mode::Box));
    ASSERT_TRUE(m);
    EXPECT_EQ(m->numTriangles(), cube->numTriangles());
    const auto& I = m->indices();
    for (size_t t = 0; t + 2 < I.size(); t += 3) {
        const Vec3f p0 = m->positions()[I[t]], p1 = m->positions()[I[t + 1]], p2 = m->positions()[I[t + 2]];
        const Vec2f a = m->uvs()[I[t]], b = m->uvs()[I[t + 1]], c = m->uvs()[I[t + 2]];
        // Dışarıdan saat yönünün tersine örülü üçgen, v aşağı bakan UV'de saat yönünde görünür (alan < 0):
        // pozitif alan aynalanmış doku demektir.
        const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        EXPECT_LT(area, 0.0f);
        // Köşe UV'si [0, 1] içinde ve yüzün alanı bozulmadan taşınmış.
        const float world = (p1 - p0).cross(p2 - p0).length();
        EXPECT_NEAR(std::abs(area), world, 1e-4f);
        for (const Vec2f& q : {a, b, c}) {
            EXPECT_GE(q.x, -1e-4f);
            EXPECT_LE(q.x, 1.0001f);
        }
    }
}

TEST(UvProjection, RealSizeTilesUseSceneUnits) {
    const auto cube = makePrimitiveMesh(PrimitiveKind::Cube); // 1 × 1 × 1
    UvProjection p = projection(UvProjection::Mode::Box, 0.5f);
    p.scale = Vec3f(3.0f, 3.0f, 3.0f); // sahnede 3 birimlik küp, 0.5 birimlik karo → 6 karo
    const UvStats s = analyzeUvs(*projectUvs(*cube, p));
    EXPECT_NEAR(s.max.x - s.min.x, 6.0f, 1e-3f);
    EXPECT_NEAR(s.max.y - s.min.y, 6.0f, 1e-3f);
}

TEST(UvProjection, CylinderAndSphereSeamsDoNotSmear) {
    const auto cyl = makePrimitiveMesh(PrimitiveKind::Cylinder);
    const auto c = projectUvs(*cyl, projection(UvProjection::Mode::Cylindrical));
    ASSERT_TRUE(c);
    EXPECT_LT(longestUvEdge(*c), 0.5f);
    const auto ball = makePrimitiveMesh(PrimitiveKind::Sphere);
    const auto s = projectUvs(*ball, projection(UvProjection::Mode::Spherical));
    ASSERT_TRUE(s);
    EXPECT_LT(longestUvEdge(*s), 0.25f);
    EXPECT_TRUE(analyzeUvs(*s).usable());
    // Gerçek boyda çevreye tam sayıda karo sığar: dikişin iki yanı aynı texel.
    const auto tiled = projectUvs(*cyl, projection(UvProjection::Mode::Cylindrical, 0.4f));
    const UvStats st = analyzeUvs(*tiled);
    EXPECT_LT(longestUvEdge(*tiled), 4.0f);
    EXPECT_GT(st.max.x, 2.0f);
}

TEST(UvProjection, AnalysisFindsMissingAndCollapsedUvs) {
    const std::vector<Vec3f> pos = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    const std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
    const TriangleMesh none(pos, {}, {}, idx, nullptr);
    EXPECT_FALSE(hasUsableUvs(none));
    EXPECT_FALSE(analyzeUvs(none).present);
    const TriangleMesh flat(pos, {}, std::vector<Vec2f>(4, Vec2f(0.5f, 0.5f)), idx, nullptr);
    EXPECT_TRUE(analyzeUvs(flat).present);
    EXPECT_FALSE(analyzeUvs(flat).usable());
    EXPECT_FALSE(hasUsableUvs(flat));
    const TriangleMesh good(pos, {}, {{0, 0}, {1, 0}, {1, 1}, {0, 1}}, idx, nullptr);
    const UvStats s = analyzeUvs(good);
    EXPECT_TRUE(s.usable());
    EXPECT_EQ(s.islands, 1u);
    EXPECT_EQ(uvEdges(good, false).size(), 5u * 2u); // 4 kenar + köşegen
    EXPECT_EQ(uvEdges(good, true).size(), 4u * 2u);
}

// Üretilen UV projeyle saklanır; geometri asıl UV'leriyle yazılır, "Dosyadaki" seçeneği açılışta da çalışır.
TEST(UvProjection, ProjectRoundTripKeepsTheOriginalUvs) {
    SceneGraph graph;
    auto node = std::make_unique<SceneNode>("küp", SceneNodeType::Mesh);
    node->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    node->material = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    const auto original = node->mesh;
    UvProjection p = projection(UvProjection::Mode::Box, 0.25f);
    p.scale = Vec3f(2.0f, 1.0f, 1.0f);
    node->setUvProjection(p);
    EXPECT_NE(node->mesh, original);
    EXPECT_EQ(node->sourceMesh(), original);
    const std::vector<Vec2f> generated = node->mesh->uvs();
    graph.root()->addChild(std::move(node));

    // Kopya (geri al, çoğalt) da üretilmiş UV'yi taşır.
    const auto clone = SceneGraph::cloneTree(*graph.root(), false);
    EXPECT_TRUE(clone->children[0]->uvProjection == p);
    EXPECT_EQ(clone->children[0]->sourceMesh(), original);

    const std::filesystem::path path = std::filesystem::temp_directory_path() / "photon_uv_projection.photon";
    std::string err;
    ASSERT_TRUE(saveProject(path.string(), graph, ProjectData{}, &err)) << err;
    SceneGraph loaded;
    ProjectData data;
    ASSERT_TRUE(loadProject(path.string(), loaded, data, &err)) << err;
    std::filesystem::remove(path);
    ASSERT_EQ(loaded.root()->children.size(), 1u);
    SceneNode& n = *loaded.root()->children[0];
    EXPECT_TRUE(n.uvProjection == p);
    ASSERT_EQ(n.mesh->uvs().size(), generated.size());
    for (size_t i = 0; i < generated.size(); ++i) expectNear(n.mesh->uvs()[i], generated[i]);
    n.setUvProjection(UvProjection{});
    ASSERT_EQ(n.mesh->uvs().size(), original->uvs().size());
    for (size_t i = 0; i < original->uvs().size(); ++i) expectNear(n.mesh->uvs()[i], original->uvs()[i]);
}

TEST(UvProjection, ReimportReappliesToTheNewGeometry) {
    SceneNode from("eski"), to("yeni");
    for (SceneNode* root : {&from, &to}) {
        auto part = std::make_unique<SceneNode>("Kapak", SceneNodeType::Mesh);
        part->mesh = makePrimitiveMesh(root == &from ? PrimitiveKind::Cube : PrimitiveKind::Cylinder);
        part->material = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
        root->addChild(std::move(part));
    }
    from.children[0]->setUvProjection(projection(UvProjection::Mode::Planar));
    transferMaterialsByName(from, to);
    EXPECT_EQ(to.children[0]->uvProjection.mode, UvProjection::Mode::Planar);
    EXPECT_TRUE(to.children[0]->uvSourceMesh);
    EXPECT_EQ(to.children[0]->mesh->numTriangles(), makePrimitiveMesh(PrimitiveKind::Cylinder)->numTriangles());
}
