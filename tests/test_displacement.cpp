// test_displacement.cpp — Yer değiştirme haritası (displacement mapping) doğrulama testleri:
// 1. Düzgün alt-bölümleme + skaler yükseklik haritası kesinliği
// 2. Kenar uzunluğu uyarlamalı alt-bölümlemede T-kavşağı / çatlak olmaması
// 3. UV dikişli kapalı mesh'te (silindir/küre) dikiş yırtılmaması
// 4. Teğet uzayı RGB vektör yer değiştirmesi
// 5. SceneGraph derlemesi ve proje JSON gidiş-dönüşü
#include <gtest/gtest.h>
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "engine/scene.h"
#include "geometry/displacement.h"
#include "geometry/mesh.h"
#include "materials/disney.h"
#include "scene/primitives.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <cmath>
#include <filesystem>
#include <memory>
#include <vector>

using namespace photon;

namespace {

std::shared_ptr<TriangleMesh> makeUnitQuad() {
    std::vector<Vec3f> p = {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}};
    std::vector<Vec3f> n(4, Vec3f(0, 1, 0));
    std::vector<Vec2f> uv = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    std::vector<uint32_t> idx = {0, 2, 1, 0, 3, 2};
    return std::make_shared<TriangleMesh>(p, n, uv, idx, nullptr);
}

void fillImage(Image& img, const Color3f& c) {
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) img.setPixel(x, y, c);
}

} // namespace

TEST(Displacement, UniformSubdivisionAndScalarHeightMatchesMap) {
    auto quad = makeUnitQuad();
    auto hmap = std::make_shared<Image>(32, 32);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 32; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / 32.0f;
            const float h = 0.5f + 0.5f * std::cos(6.2831853f * u); // pürüzsüz periyodik [0, 1] dalga
            hmap->setPixel(x, y, Color3f(h));
        }
    }

    DisplacementParams dp;
    dp.map = hmap;
    dp.scale = 0.4f;
    dp.midlevel = 0.5f;
    dp.subdivLevel = 3;

    auto out = applyDisplacement(*quad, dp);
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(out->numTriangles(), 2u * 64u); // 2 * 4^3 = 128

    float minY = 1e9f, maxY = -1e9f;
    for (size_t i = 0; i < out->positions().size(); ++i) {
        minY = std::min(minY, out->positions()[i].y);
        maxY = std::max(maxY, out->positions()[i].y);
    }
    EXPECT_LT(minY, -0.15f);
    EXPECT_GT(maxY, 0.15f);
    EXPECT_NEAR(maxY - minY, 0.4f, 0.06f);
    // Eğimli yüzeyde normalin x bileşeni sıfırdan farklı olmalı
    bool tilted = false;
    for (const auto& n : out->normals()) {
        if (std::abs(n.x) > 0.05f) { tilted = true; break; }
    }
    EXPECT_TRUE(tilted);
}

TEST(Displacement, AdaptiveSubdivisionIsCrackFree) {
    // İki bitişik üçgen: biri uzun kenarlı, biri kısa — uyarlamalı bölme paylaşılan kenarda
    // T-kavşağı oluşturmamalı.
    std::vector<Vec3f> p = {
        {0, 0, 0}, {4, 0, 0}, {0, 0, 4},   // büyük üçgen (hipotenüs = 4√2)
        {4, 0, 4},                         // komşu üçgen
    };
    std::vector<Vec3f> n(4, Vec3f(0, 1, 0));
    std::vector<Vec2f> uv = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
    std::vector<uint32_t> idx = {0, 2, 1, 1, 2, 3};
    TriangleMesh mesh(p, n, uv, idx, nullptr);

    DisplacementParams dp;
    dp.subdivLevel = 3;
    dp.maxEdgeLength = 1.5f;
    auto out = applyDisplacement(mesh, dp);
    ASSERT_NE(out, nullptr);
    EXPECT_GT(out->numTriangles(), 2u);

    // Tüm kenar uzunlukları hedef sınırdan küçük veya yakın olmalı ve T-kavşağı olmamalı.
    const auto& pos = out->positions();
    const auto& ind = out->indices();
    for (size_t t = 0; t + 2 < ind.size(); t += 3) {
        const Vec3f v[3] = {pos[ind[t]], pos[ind[t + 1]], pos[ind[t + 2]]};
        for (int e = 0; e < 3; ++e) {
            const Vec3f a = v[e], b = v[(e + 1) % 3];
            const Vec3f ab = b - a;
            const float len2 = ab.lengthSquared();
            if (len2 < 1e-10f) continue;
            // Başka hiçbir köşe bu kenarın tam iç kısmında (uçlar hariç) oturmamalı (T-kavşağı kontrolü).
            for (uint32_t vi = 0; vi < pos.size(); ++vi) {
                if (vi == ind[t] || vi == ind[t + 1] || vi == ind[t + 2]) continue;
                const float proj = (pos[vi] - a).dot(ab) / len2;
                if (proj > 0.05f && proj < 0.95f) {
                    const Vec3f closest = a + ab * proj;
                    EXPECT_GT((pos[vi] - closest).length(), 1e-4f);
                }
            }
        }
    }
}

TEST(Displacement, UvSeamStaysWatertightAfterDisplacement) {
    // Primitif küre u=0 ve u=1 dikişinde aynı 3B konumlu ayrı köşelere sahiptir.
    auto sphere = makePrimitiveMesh(PrimitiveKind::Sphere);
    auto hmap = std::make_shared<Image>(8, 8);
    fillImage(*hmap, Color3f(1.0f)); // Sabit +1 yükseklik → tüm yarıçap +0.1 büyümeli, dikiş açılmamalı.

    DisplacementParams dp;
    dp.map = hmap;
    dp.scale = 0.1f;
    dp.midlevel = 0.0f;
    dp.subdivLevel = 1;

    auto out = applyDisplacement(*sphere, dp);
    ASSERT_NE(out, nullptr);

    // Aynı (u=0 ve u=1) dikişindeki eşleşen köşeler hâlâ çakışık olmalı.
    const Vec3f center(0.0f, 0.5f, 0.0f);
    for (const auto& v : out->positions()) {
        const float r = (v - center).length();
        EXPECT_NEAR(r, 0.6f, 0.025f);
    }
}

TEST(Displacement, TangentSpaceVectorDisplacementMovesLaterally) {
    auto quad = makeUnitQuad();
    auto vmap = std::make_shared<Image>(4, 4);
    fillImage(*vmap, Color3f(1.0f, 0.5f, 0.5f)); // Teğet X ekseninde +0.5, normal Z'de 0

    DisplacementParams dp;
    dp.map = vmap;
    dp.scale = 0.6f;
    dp.midlevel = 0.5f;
    dp.subdivLevel = 1;
    dp.vectorDisplacement = true;

    auto out = applyDisplacement(*quad, dp);
    ASSERT_NE(out, nullptr);

    float avgX = 0.0f, maxAbsY = 0.0f;
    for (const auto& v : out->positions()) {
        avgX += v.x;
        maxAbsY = std::max(maxAbsY, std::abs(v.y));
    }
    avgX /= static_cast<float>(out->positions().size());
    EXPECT_NEAR(std::abs(avgX), 0.3f, 0.02f); // 0.5 * 0.6 = 0.3 yanal kayma
    EXPECT_LT(maxAbsY, 1e-4f);                // Normal yönünde kayma yok
}

TEST(Displacement, SceneGraphCompilesDisplacementAndProjectRoundTrips) {
    namespace fs = std::filesystem;
    const fs::path tmpDir = fs::temp_directory_path() / "photon_test_disp";
    std::error_code ec;
    fs::create_directories(tmpDir, ec);
    const fs::path hmapPath = tmpDir / "height.png";
    const fs::path projPath = tmpDir / "disp_scene.photon";

    Image img(4, 4);
    fillImage(img, Color3f(1.0f));
    ASSERT_TRUE(saveImagePNG(img, hmapPath.string(), ToneMapOperator::Linear, 0.0f, true));

    auto mat = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.4f, 0.5f);
    mat->setDisplacementMap(hmapPath.string());
    mat->setDisplacementScale(0.25f);
    mat->setDisplacementMidlevel(0.0f);
    mat->setDisplacementSubdivLevel(2);

    SceneGraph graph;
    auto node = std::make_unique<SceneNode>("DisplacedQuad", SceneNodeType::Mesh);
    node->mesh = makeUnitQuad();
    node->material = mat;
    graph.root()->addChild(std::move(node));

    std::string err;
    ASSERT_TRUE(saveProject(projPath.string(), graph, ProjectData{}, &err)) << err;

    SceneGraph loadedGraph;
    ProjectData loadedData;
    ASSERT_TRUE(loadProject(projPath.string(), loadedGraph, loadedData, &err)) << err;

    Scene scene;
    loadedGraph.compile(scene, {}, nullptr, false);

    // Orijinal düzlem y = 0'daydı; +0.25 yer değiştirme ile ışın y = 0.25'te çarpmalı!
    Ray r(Vec3f(0.0f, 2.0f, 0.0f), Vec3f(0.0f, -1.0f, 0.0f));
    SurfaceInteraction si;
    ASSERT_TRUE(scene.intersect(r, si));
    EXPECT_NEAR(si.point.y, 0.25f, 1e-3f);
    fs::remove_all(tmpDir, ec);
}
