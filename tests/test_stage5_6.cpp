// test_stage5_6.cpp — Aşama 5 ve 6 birim testleri: yüzeye hizalama + dosya izleyici (F4.34),
// LookMatrix & çözünürlük geçersiz kılma (F4.23), kademeli patlatma + kılavuz çizgileri (F4.29),
// MaterialTemplate regex/renk/öğrenme (F4.27), tekil matris/ölçek güvenliği (F1.41) ve eşdüzlemli
// çakışan alan ışıkları uyarısı.
#include <gtest/gtest.h>

#include "app/file_watcher.h"
#include "core/math/mat.h"
#include "engine/scene.h"
#include "lights/area_light.h"
#include "lights/shape_lights.h"
#include "materials/disney.h"
#include "scene/explode.h"
#include "scene/look.h"
#include "scene/material_library.h"
#include "scene/material_template.h"
#include "scene/placement.h"
#include "scene/primitives.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>

namespace photon {
namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    explicit TempDir(const char* name) {
        path = fs::temp_directory_path() / (std::string("photon_s56_") + name + "_" +
                                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::unique_ptr<SceneNode> makeBoxNode(const std::string& name, float sx, float sy, float sz,
                                       const Vec3f& pos = Vec3f(0.0f)) {
    auto n = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
    n->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    n->localTransform = Transform::translate(pos) * Transform::scale(Vec3f(sx, sy, sz));
    n->material = std::make_shared<DisneyMaterial>(Color3f(0.7f, 0.7f, 0.7f), 0.0f, 0.5f, 0.5f);
    return n;
}

TEST(Stage56, SurfaceSnapAlignsToSlopedAndSideNormals) {
    SceneGraph g;
    auto box = makeBoxNode("Kutu", 0.4f, 1.0f, 0.4f);
    SceneNode* ptr = box.get();
    g.root()->addChild(std::move(box));

    // +X duvarına yasla: düğümün yerel +Y ekseni +X yönüne dönmeli, kutunun sol yüzü x = 2.0'a değmeli.
    const Vec3f wallPt(2.0f, 1.5f, 0.0f);
    const Vec3f wallN(1.0f, 0.0f, 0.0f);
    ptr->localTransform = surfaceSnapAlignTransform(*ptr, wallPt, wallN);

    const Vec3f upAfter = ptr->worldTransform().transformVector(Vec3f(0.0f, 1.0f, 0.0f)).normalized();
    EXPECT_NEAR(upAfter.dot(wallN), 1.0f, 1e-4f);

    const AABB wb = SceneGraph::nodeWorldBounds(*ptr);
    EXPECT_NEAR(wb.pMin.x, wallPt.x, 1e-3f);
    EXPECT_NEAR(wb.centroid().y, wallPt.y, 1e-3f);

    // 45° eğik yüzey normali: +Y ekseni normalle hizalanmalı ve tüm köşeler düzlemin üst tarafında kalmalı.
    const Vec3f slopeN = Vec3f(0.0f, 1.0f, 1.0f).normalized();
    const Vec3f slopePt(0.0f, 1.0f, 1.0f);
    ptr->localTransform = surfaceSnapAlignTransform(*ptr, slopePt, slopeN);
    const Vec3f upSlope = ptr->worldTransform().transformVector(Vec3f(0.0f, 1.0f, 0.0f)).normalized();
    EXPECT_NEAR(upSlope.dot(slopeN), 1.0f, 1e-4f);

    // Zıt normal (-Y tavan): 180° döndürme tekil olmamalı.
    const Vec3f ceilN(0.0f, -1.0f, 0.0f);
    const Vec3f ceilPt(0.0f, 3.0f, 0.0f);
    ptr->localTransform = surfaceSnapAlignTransform(*ptr, ceilPt, ceilN);
    const Vec3f upCeil = ptr->worldTransform().transformVector(Vec3f(0.0f, 1.0f, 0.0f)).normalized();
    EXPECT_NEAR(upCeil.dot(ceilN), 1.0f, 1e-4f);
    EXPECT_NEAR(SceneGraph::nodeWorldBounds(*ptr).pMax.y, ceilPt.y, 1e-3f);
}

TEST(Stage56, SceneFileWatcherDetectsSingleModification) {
    TempDir tmp("watch");
    const fs::path srcFile = tmp.path / "part.obj";
    {
        std::ofstream out(srcFile);
        out << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    }

    SceneGraph g;
    auto node = std::make_unique<SceneNode>("Part", SceneNodeType::Group);
    node->sourcePath = srcFile.string();
    const uint64_t uid = node->uid;
    g.root()->addChild(std::move(node));

    SceneFileWatcher watcher;
    watcher.sync(g);
    EXPECT_EQ(watcher.watchedCount(), 1u);
    EXPECT_TRUE(watcher.poll(g).empty());

    // Dosyanın son yazma zamanını kesin olarak ileri al.
    const auto oldTime = fs::last_write_time(srcFile);
    fs::last_write_time(srcFile, oldTime + std::chrono::seconds(5));

    const auto changed = watcher.poll(g);
    ASSERT_EQ(changed.size(), 1u);
    EXPECT_EQ(changed[0].nodeUid, uid);
    EXPECT_EQ(changed[0].path, srcFile.string());

    // İkinci yoklamada değişiklik yoksa tekrar tetiklenmemeli.
    EXPECT_TRUE(watcher.poll(g).empty());
}

TEST(Stage56, LookMatrixCartesianAndRenderOverrideRoundTrip) {
    SceneGraph g;
    auto body = makeBoxNode("Gövde", 1.0f, 1.0f, 1.0f);
    auto lid = makeBoxNode("Kapak", 1.0f, 0.2f, 1.0f, Vec3f(0.0f, 0.6f, 0.0f));
    SceneNode* bodyPtr = body.get();
    SceneNode* lidPtr = lid.get();
    g.root()->addChild(std::move(body));
    g.root()->addChild(std::move(lid));

    EnvironmentDesc env;
    std::vector<LightDesc> lights;

    bodyPtr->material = std::make_shared<DisneyMaterial>(Color3f(0.9f, 0.1f, 0.1f), 0.0f, 0.3f, 0.5f);
    Look red = captureLook(*g.root(), lights, env, "Kırmızı", Look::Materials);
    bodyPtr->material = std::make_shared<DisneyMaterial>(Color3f(0.1f, 0.2f, 0.9f), 0.0f, 0.3f, 0.5f);
    Look blue = captureLook(*g.root(), lights, env, "Mavi", Look::Materials);
    EXPECT_FALSE(red.thumbnailKey.empty());
    EXPECT_NE(red.thumbnailKey, blue.thumbnailKey);

    lidPtr->visible = true;
    Look closed = captureLook(*g.root(), lights, env, "Kapaklı", Look::Visibility);
    lidPtr->visible = false;
    Look open = captureLook(*g.root(), lights, env, "Açık", Look::Visibility);

    LookMatrix matrix;
    matrix.colorLooks = {red, blue};
    matrix.modelSetLooks = {closed, open};
    std::vector<Look> expanded = expandLookMatrix(matrix);
    ASSERT_EQ(expanded.size(), 4u);
    EXPECT_EQ(expanded[0].name, "Kırmızı · Kapaklı");
    EXPECT_EQ(expanded[3].name, "Mavi · Açık");

    // 4. kombinasyonu (Mavi + Açık) uygula: hem renk hem görünürlük gelmeli.
    applyLook(expanded[3], *g.root(), lights, env);
    auto appliedBody = std::dynamic_pointer_cast<DisneyMaterial>(bodyPtr->material);
    ASSERT_NE(appliedBody, nullptr);
    EXPECT_GT(appliedBody->baseColor().b, 0.8f);
    EXPECT_FALSE(lidPtr->visible);

    // RenderOverride + thumbnailKey .photon proje dosyasında kayıpsız gidip gelmeli.
    expanded[0].renderOverride.enabled = true;
    expanded[0].renderOverride.width = 1280;
    expanded[0].renderOverride.height = 720;
    expanded[0].renderOverride.spp = 96;

    TempDir tmp("look");
    const std::string projPath = (tmp.path / "looks.photon").string();
    ProjectData pd;
    pd.looks = {expanded[0]};
    ASSERT_TRUE(saveProject(projPath, g, pd));

    SceneGraph loadedG;
    ProjectData loadedPd;
    ASSERT_TRUE(loadProject(projPath, loadedG, loadedPd));
    ASSERT_EQ(loadedPd.looks.size(), 1u);
    EXPECT_TRUE(loadedPd.looks[0].renderOverride.enabled);
    EXPECT_EQ(loadedPd.looks[0].renderOverride.width, 1280);
    EXPECT_EQ(loadedPd.looks[0].renderOverride.height, 720);
    EXPECT_EQ(loadedPd.looks[0].renderOverride.spp, 96);
    EXPECT_EQ(loadedPd.looks[0].thumbnailKey, expanded[0].thumbnailKey);
}

TEST(Stage56, ExplodeStaggeredStepsGuidesAndProjectRoundTrip) {
    SceneGraph g;
    auto asmNode = std::make_unique<SceneNode>("Montaj", SceneNodeType::Group);
    auto p0 = makeBoxNode("Parça0", 0.5f, 0.5f, 0.5f, Vec3f(-1.0f, 0.0f, 0.0f));
    auto p1 = makeBoxNode("Parça1", 0.5f, 0.5f, 0.5f, Vec3f(1.0f, 0.0f, 0.0f));
    p0->explodeStep = 0;
    p1->explodeStep = 1;
    SceneNode* asmPtr = asmNode.get();
    SceneNode* p0Ptr = p0.get();
    SceneNode* p1Ptr = p1.get();
    asmNode->addChild(std::move(p0));
    asmNode->addChild(std::move(p1));
    g.root()->addChild(std::move(asmNode));

    // amount = 0.4: 2 adım [0..0.5] ve [0.5..1.0] → adım 0 ayrılmış, adım 1 henüz yerinde olmalı.
    asmPtr->explode.amount = 0.4f;
    asmPtr->explode.spread = 1.0f;
    asmPtr->explode.anchorLargest = false;
    applyExplode(*asmPtr);
    EXPECT_GT(p0Ptr->explodeOffset.length(), 0.1f);
    EXPECT_NEAR(p1Ptr->explodeOffset.length(), 0.0f, 1e-5f);

    // amount = 1.0: her iki parça da tam ayrılmış ve 2 kılavuz çizgisi üretilmiş olmalı.
    asmPtr->explode.amount = 1.0f;
    applyExplode(*asmPtr);
    EXPECT_GT(p0Ptr->explodeOffset.length(), 0.1f);
    EXPECT_GT(p1Ptr->explodeOffset.length(), 0.1f);

    const auto guides = collectExplodeGuides(*asmPtr);
    ASSERT_EQ(guides.size(), 2u);
    for (const auto& gl : guides) {
        EXPECT_GT((gl.explodedWorld - gl.assembledWorld).length(), 0.1f);
    }

    // explodeStep JSON proje dosyasında saklanmalı.
    TempDir tmp("explode");
    const std::string projPath = (tmp.path / "exp.photon").string();
    ProjectData pd;
    ASSERT_TRUE(saveProject(projPath, g, pd));
    SceneGraph loadedG;
    ProjectData loadedPd;
    ASSERT_TRUE(loadProject(projPath, loadedG, loadedPd));
    ASSERT_EQ(loadedG.root()->children.size(), 1u);
    const SceneNode& loadedAsm = *loadedG.root()->children[0];
    ASSERT_EQ(loadedAsm.children.size(), 2u);
    EXPECT_EQ(loadedAsm.children[0]->explodeStep, 0);
    EXPECT_EQ(loadedAsm.children[1]->explodeStep, 1);
}

TEST(Stage56, MaterialTemplateRegexColorAndSceneLearning) {
    // Regex eşleşme + geçersiz regex çökmemeli.
    MaterialRule rx;
    rx.match = MaterialRule::Match::Regex;
    rx.pattern = "^bolt_m[0-9]+$";
    rx.materialId = "steel";
    EXPECT_TRUE(ruleMatches(rx, PartNames{"Bolt_M12", {}, ""}));
    EXPECT_FALSE(ruleMatches(rx, PartNames{"Washer_M12", {}, ""}));

    MaterialRule badRx = rx;
    badRx.pattern = "[unclosed_group(";
    EXPECT_NO_THROW(EXPECT_FALSE(ruleMatches(badRx, PartNames{"Bolt_M12", {}, ""})));

    // Renk toleransı eşleşmesi (Field::Color: desende "#RRGGBB", tolerans CIELAB ΔE).
    MaterialRule col;
    col.field = MaterialRule::Field::Color;
    col.pattern = hexColor(Color3f(0.8f, 0.1f, 0.1f));
    col.tolerance = 10.0f;
    col.materialId = "red_paint";
    PartNames nearRed{"PartA", {}, "", true, Color3f(0.75f, 0.12f, 0.12f)};
    PartNames farBlue{"PartB", {}, "", true, Color3f(0.1f, 0.2f, 0.9f)};
    EXPECT_TRUE(ruleMatches(col, nearRed));
    EXPECT_FALSE(ruleMatches(col, farBlue));

    // JSON gidiş-dönüş (Regex ve Color).
    MaterialTemplate tpl;
    tpl.id = "custom_s5";
    tpl.name = "Aşama 5";
    tpl.rules = {rx, col};
    const MaterialTemplate back = templateFromJson(templateToJson(tpl));
    ASSERT_EQ(back.rules.size(), 2u);
    EXPECT_EQ(back.rules[0].match, MaterialRule::Match::Regex);
    EXPECT_EQ(back.rules[0].pattern, rx.pattern);
    EXPECT_EQ(back.rules[1].field, MaterialRule::Field::Color);
    EXPECT_EQ(back.rules[1].pattern, col.pattern);
    EXPECT_NEAR(back.rules[1].tolerance, 10.0f, 1e-4f);

    // Sahneden şablon öğrenme (learnTemplate).
    MaterialLibrary lib;
    MaterialPreset gold;
    gold.id = "gold_test";
    gold.name = "Altın";
    gold.baseColor = Color3f(0.95f, 0.78f, 0.35f);
    gold.metallic = 1.0f;
    gold.roughness = 0.15f;
    lib.add(gold);

    MaterialPreset plastic;
    plastic.id = "blue_plastic";
    plastic.name = "Mavi Plastik";
    plastic.baseColor = Color3f(0.1f, 0.25f, 0.85f);
    plastic.metallic = 0.0f;
    plastic.roughness = 0.45f;
    lib.add(plastic);

    SceneGraph g;
    auto n1 = makeBoxNode("Halka", 1.0f, 1.0f, 1.0f);
    n1->material = MaterialLibrary::createMaterial(gold);
    auto n2 = makeBoxNode("Kapak", 1.0f, 1.0f, 1.0f);
    n2->material = MaterialLibrary::createMaterial(plastic);
    g.root()->addChild(std::move(n1));
    g.root()->addChild(std::move(n2));

    const MaterialTemplate learned = learnTemplate(*g.root(), lib, "Öğrenilen");
    ASSERT_EQ(learned.rules.size(), 2u);
    EXPECT_EQ(learned.rules[0].materialId, "gold_test");
    EXPECT_EQ(learned.rules[1].materialId, "blue_plastic");
}

TEST(Stage56, Mat4InverseSingularGuardAndProjectZeroScaleClamp) {
    bool ok = false;
    const Mat4f m = Transform::translate(Vec3f(1.0f, -2.0f, 3.0f)).matrix() *
                    Transform::scale(Vec3f(2.0f, 0.5f, 4.0f)).matrix();
    const Mat4f inv = m.inverse(&ok);
    EXPECT_TRUE(ok);
    const Mat4f prod = m * inv;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) EXPECT_NEAR(prod(r, c), r == c ? 1.0f : 0.0f, 1e-4f);

    // Sıfır ölçekli tekil matris: ok = false ve birim matris (NaN/Inf yok).
    const Mat4f singular = Transform::scale(Vec3f(1.0f, 0.0f, 1.0f)).matrix();
    const Mat4f sinv = singular.inverse(&ok);
    EXPECT_FALSE(ok);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            EXPECT_TRUE(std::isfinite(sinv(r, c)));
            EXPECT_NEAR(sinv(r, c), r == c ? 1.0f : 0.0f, 1e-6f);
        }

    // Proje dosyasında sıfır ölçekli düğüm ve transformTrack güvenli biçimde kelepçelenmeli.
    TempDir tmp("scale");
    const std::string projPath = (tmp.path / "zero_scale.photon").string();
    nlohmann::json childJson = {
        {"name", "TekilKutu"},
        {"type", "group"},
        {"linkUid", 2},
        {"xf",
         nlohmann::json::array({0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 2.0, 0.0, 0.0, 0.0, 3.0, 0.0, 0.0, 0.0, 1.0})},
        {"transformKeys",
         nlohmann::json::array({{{"t", 0.0},
                                 {"p", {0.0, 0.0, 0.0}},
                                 {"r", {0.0, 0.0, 0.0}},
                                 {"s", {0.0, 0.0, 1.0}}}})},
    };
    nlohmann::json j = {
        {"version", 2},
        {"nodes", nlohmann::json::array({childJson})},
    };
    {
        std::ofstream out(projPath);
        out << j.dump(2);
    }

    SceneGraph loaded;
    ProjectData pd;
    ASSERT_TRUE(loadProject(projPath, loaded, pd));
    ASSERT_EQ(loaded.root()->children.size(), 1u);
    const SceneNode& child = *loaded.root()->children[0];
    // Tekil matris güvenli terslenebilir duruma düşürülmeli (sonlu elemanlar).
    const Mat4f invMat = child.localTransform.inverseMatrix();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) EXPECT_TRUE(std::isfinite(invMat(r, c)));
    ASSERT_EQ(child.transformTrack.keys.size(), 1u);
    EXPECT_GE(std::abs(child.transformTrack.keys[0].scale.x), 1e-6f);
    EXPECT_GE(std::abs(child.transformTrack.keys[0].scale.y), 1e-6f);
}

TEST(Stage56, OverlappingCoplanarLightsWarning) {
    // Eşdüzlemli çakışan iki alan ışığı uyarı üretmeli.
    Scene overlap;
    overlap.addLight(std::make_shared<AreaLight>(Vec3f(0.0f, 2.0f, 0.0f), Vec3f(1.0f, 0.0f, 0.0f),
                                                 Vec3f(0.0f, 0.0f, 1.0f), Color3f(5.0f)));
    overlap.addLight(std::make_shared<AreaLight>(Vec3f(0.2f, 2.0f, 0.0f), Vec3f(1.0f, 0.0f, 0.0f),
                                                 Vec3f(0.0f, 0.0f, 1.0f), Color3f(5.0f)));
    overlap.buildAccelerator();
    EXPECT_FALSE(overlap.warnings().empty());

    // Ayrık veya dik ışıklar uyarı üretmemeli.
    Scene clean;
    clean.addLight(std::make_shared<AreaLight>(Vec3f(-3.0f, 2.0f, 0.0f), Vec3f(0.5f, 0.0f, 0.0f),
                                               Vec3f(0.0f, 0.0f, 0.5f), Color3f(5.0f)));
    clean.addLight(std::make_shared<AreaLight>(Vec3f(3.0f, 2.0f, 0.0f), Vec3f(0.5f, 0.0f, 0.0f),
                                               Vec3f(0.0f, 0.0f, 0.5f), Color3f(5.0f)));
    clean.addLight(std::make_shared<DiskLight>(Vec3f(0.0f, 2.0f, 0.0f), Vec3f(0.0f, 0.5f, 0.0f),
                                               Vec3f(0.0f, 0.0f, 0.5f), Color3f(5.0f), false));
    clean.buildAccelerator();
    EXPECT_TRUE(clean.warnings().empty());
}

} // namespace
} // namespace photon
