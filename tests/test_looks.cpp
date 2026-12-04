// test_looks.cpp — Varyasyonlar (renk seçenekleri, model setleri): kaydetme, uygulama, birebir geri
// yükleme, proje dosyasında gidiş-dönüş ve toplu render dosya adları.

#include <gtest/gtest.h>

#include "materials/disney.h"
#include "scene/look.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <memory>
#include <string>
#include <vector>

using namespace photon;

namespace {

std::shared_ptr<TriangleMesh> quad(const Material* mat) {
    std::vector<Vec3f> pos = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}};
    std::vector<Vec3f> nrm;
    std::vector<Vec2f> uv = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
    return std::make_shared<TriangleMesh>(pos, nrm, uv, idx, mat);
}

std::shared_ptr<DisneyMaterial> paint(float r, float g, float b) {
    return std::make_shared<DisneyMaterial>(Color3f(r, g, b), 0.0f, 0.4f, 0.5f);
}

Color3f base(const SceneNode& n) {
    auto d = std::dynamic_pointer_cast<DisneyMaterial>(n.material);
    return d ? d->baseColor() : Color3f(-1.0f);
}

/// Ürün: gövde ve kapak aynı boyayı paylaşır, düğme ayrı; "Aksesuar" grubunda bir kayış.
struct Product {
    SceneGraph graph;
    SceneNode* body = nullptr;
    SceneNode* lid = nullptr;
    SceneNode* button = nullptr;
    SceneNode* strap = nullptr;
    SceneNode* accessory = nullptr;

    Product() {
        auto red = paint(0.8f, 0.1f, 0.1f);
        auto black = paint(0.02f, 0.02f, 0.02f);
        auto add = [&](SceneNode* parent, const char* name, std::shared_ptr<Material> m) {
            auto n = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
            n->material = m;
            n->mesh = quad(m.get());
            return parent->addChild(std::move(n));
        };
        body = add(graph.root(), "Gövde", red);
        lid = add(graph.root(), "Kapak", red);
        button = add(graph.root(), "Düğme", black);
        accessory = graph.root()->addChild(std::make_unique<SceneNode>("Aksesuar", SceneNodeType::Group));
        strap = add(accessory, "Kayış", black);
    }
};

} // namespace

TEST(Looks, CaptureCopiesMaterialsAndApplyRestoresColorway) {
    Product p;
    std::vector<LightDesc> lights;
    EnvironmentDesc env;
    const Look red = captureLook(*p.graph.root(), lights, env, "Kırmızı", Look::Materials | Look::Visibility);
    ASSERT_EQ(red.materials.size(), 4u);
    EXPECT_EQ(red.visibility.size(), 5u); // dört parça + grup; kök yok
    // Kopya: aynı nesne değil, ama paylaşım korunur (gövde ve kapak tek kopyayı paylaşır).
    EXPECT_NE(red.materials[0].second.get(), p.body->material.get());
    EXPECT_EQ(red.materials[0].second.get(), red.materials[1].second.get());

    // Sahne düzenlenir: boya maviye döner (yerinde), kayış gizlenir, düğmeye yeni malzeme.
    std::dynamic_pointer_cast<DisneyMaterial>(p.body->material)->setBaseColor(Color3f(0.1f, 0.2f, 0.9f));
    p.accessory->visible = false;
    p.button->material = paint(1.0f, 1.0f, 1.0f);
    EXPECT_FLOAT_EQ(base(*p.lid).b, 0.9f); // paylaşılan boya: kapak da mavi
    EXPECT_FLOAT_EQ(std::dynamic_pointer_cast<DisneyMaterial>(red.materials[0].second)->baseColor().r, 0.8f);

    const LookApplyResult r = applyLook(red, *p.graph.root(), lights, env);
    EXPECT_EQ(r.materials, 4u);
    EXPECT_EQ(r.visibility, 1u);
    EXPECT_EQ(r.missing, 0u);
    EXPECT_FLOAT_EQ(base(*p.body).r, 0.8f);
    EXPECT_FLOAT_EQ(base(*p.lid).r, 0.8f);
    EXPECT_FLOAT_EQ(base(*p.button).r, 0.02f);
    EXPECT_TRUE(p.accessory->visible);
    // Uygulanan da kopya: sahnede yeniden düzenlemek kayıtlı varyasyonu bozmaz, paylaşım sürer.
    EXPECT_EQ(p.body->material.get(), p.lid->material.get());
    EXPECT_NE(p.body->material.get(), red.materials[0].second.get());
    std::dynamic_pointer_cast<DisneyMaterial>(p.body->material)->setBaseColor(Color3f(0.0f));
    EXPECT_FLOAT_EQ(std::dynamic_pointer_cast<DisneyMaterial>(red.materials[0].second)->baseColor().r, 0.8f);
}

TEST(Looks, PartsLimitWhatChanges) {
    Product p;
    std::vector<LightDesc> lights(1);
    lights[0].name = "Anahtar";
    EnvironmentDesc env;
    env.intensity = 1.0f;
    const Look onlyVis = captureLook(*p.graph.root(), lights, env, "Model seti", Look::Visibility);
    EXPECT_TRUE(onlyVis.materials.empty());
    const Look onlyEnv = captureLook(*p.graph.root(), lights, env, "Işık", Look::Environment);
    EXPECT_TRUE(onlyEnv.visibility.empty());
    ASSERT_EQ(onlyEnv.lights.size(), 1u);

    auto blue = paint(0.1f, 0.2f, 0.9f);
    p.body->material = blue;
    p.strap->visible = false;
    lights.clear();
    env.intensity = 3.0f;

    applyLook(onlyVis, *p.graph.root(), lights, env);
    EXPECT_TRUE(p.strap->visible);
    EXPECT_EQ(p.body->material, blue); // malzemeler varyasyonda yok: dokunulmaz
    EXPECT_TRUE(lights.empty());
    EXPECT_FLOAT_EQ(env.intensity, 3.0f);

    applyLook(onlyEnv, *p.graph.root(), lights, env);
    ASSERT_EQ(lights.size(), 1u);
    EXPECT_EQ(lights[0].name, "Anahtar");
    EXPECT_FLOAT_EQ(env.intensity, 1.0f);
    EXPECT_EQ(p.body->material, blue);
}

TEST(Looks, ExactRestoreAndDeletedNodesAreSkipped) {
    Product p;
    std::vector<LightDesc> lights;
    EnvironmentDesc env;
    const Look red = captureLook(*p.graph.root(), lights, env, "Kırmızı", Look::Materials | Look::Visibility);

    auto blue = paint(0.1f, 0.2f, 0.9f);
    p.body->material = blue;
    p.lid->material = blue;
    p.accessory->visible = false;
    const Material* buttonBefore = p.button->material.get();

    // Toplu render: varyasyonu geçici uygula, sonra kopyasız kayıtla birebir geri yükle.
    const Look saved = captureLook(*p.graph.root(), lights, env, "", red.parts, false);
    applyLook(red, *p.graph.root(), lights, env);
    EXPECT_NE(p.body->material, blue);
    applyLook(saved, *p.graph.root(), lights, env, false);
    EXPECT_EQ(p.body->material, blue);
    EXPECT_EQ(p.lid->material, blue);
    EXPECT_EQ(p.button->material.get(), buttonBefore);
    EXPECT_FALSE(p.accessory->visible);

    // Silinen parça: atlanır ve sayılır; kalanlar uygulanır.
    p.graph.removeNode(p.button);
    const LookApplyResult r = applyLook(red, *p.graph.root(), lights, env);
    EXPECT_EQ(r.missing, 1u);
    EXPECT_EQ(r.materials, 3u);
    EXPECT_FLOAT_EQ(base(*p.body).r, 0.8f);
}

TEST(Looks, ProjectRoundTripRemapsNodes) {
    Product p;
    ProjectData data;
    data.lights.resize(1);
    data.lights[0].name = "Ana";
    data.environment.intensity = 1.0f;
    Look red = captureLook(*p.graph.root(), data.lights, data.environment, "Kırmızı", Look::AllParts);
    red.camera = {{"fov", 30.0}};
    data.looks.push_back(red);

    auto blue = paint(0.1f, 0.2f, 0.9f);
    p.body->material = blue;
    p.lid->material = blue;
    p.accessory->visible = false;
    data.looks.push_back(captureLook(*p.graph.root(), data.lights, data.environment, "Mavi, kayışsız",
                                     Look::Materials | Look::Visibility));
    data.lights.clear();
    data.environment.intensity = 4.0f;

    const std::string text = projectJsonText(p.graph, data, ".");
    SceneGraph g;
    ProjectData d;
    std::string err;
    ASSERT_TRUE(loadProjectJson(text, ".", g, d, &err)) << err;
    ASSERT_EQ(d.looks.size(), 2u);
    EXPECT_EQ(d.looks[0].name, "Kırmızı");
    EXPECT_EQ(d.looks[0].parts, Look::AllParts);
    EXPECT_EQ(d.looks[0].materials.size(), 4u);
    EXPECT_EQ(d.looks[0].visibility.size(), 5u);
    EXPECT_DOUBLE_EQ(d.looks[0].camera.value("fov", 0.0), 30.0);
    ASSERT_EQ(d.looks[0].lights.size(), 1u);
    EXPECT_EQ(d.looks[1].parts, Look::Materials | Look::Visibility);
    EXPECT_TRUE(d.looks[1].lights.empty());

    // Yüklenen sahne mavi ve kayışsız; kırmızı varyasyon yeni düğümlere uygulanır.
    SceneNode* body = g.root()->children[0].get();
    SceneNode* lid = g.root()->children[1].get();
    SceneNode* accessory = g.root()->children[3].get();
    EXPECT_FLOAT_EQ(base(*body).b, 0.9f);
    EXPECT_FALSE(accessory->visible);
    const LookApplyResult r = applyLook(d.looks[0], *g.root(), d.lights, d.environment);
    EXPECT_EQ(r.missing, 0u);
    EXPECT_EQ(r.materials, 4u);
    EXPECT_FLOAT_EQ(base(*body).r, 0.8f);
    EXPECT_EQ(body->material, lid->material); // paylaşım dosyadan geçti
    EXPECT_TRUE(accessory->visible);
    ASSERT_EQ(d.lights.size(), 1u);
    EXPECT_EQ(d.lights[0].name, "Ana");
    EXPECT_FLOAT_EQ(d.environment.intensity, 1.0f);
    // İkinci varyasyon geri çevirir.
    applyLook(d.looks[1], *g.root(), d.lights, d.environment);
    EXPECT_FLOAT_EQ(base(*lid).b, 0.9f);
    EXPECT_FALSE(accessory->visible);

    // Varyasyonsuz proje dosyasında "looks" alanı yazılmaz (eski sürümlerle aynı dosya).
    ProjectData plain;
    EXPECT_EQ(projectJsonText(p.graph, plain, ".").find("\"looks\""), std::string::npos);
}

TEST(Looks, OutputPathsAreSafeAndUnique) {
    const std::vector<std::string> paths =
        lookOutputPaths("çıktı/urun.png", {"Kırmızı", "Mavi/Beyaz: v2?", "", "Kırmızı", " Siyah. "});
    ASSERT_EQ(paths.size(), 5u);
    EXPECT_EQ(paths[0], "çıktı/urun_Kırmızı.png");
    EXPECT_EQ(paths[1], "çıktı/urun_Mavi_Beyaz_ v2_.png");
    EXPECT_EQ(paths[2], "çıktı/urun_Varyasyon 3.png");
    EXPECT_EQ(paths[3], "çıktı/urun_Kırmızı_2.png");
    EXPECT_EQ(paths[4], "çıktı/urun_Siyah.png");
}
