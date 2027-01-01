// showcase.cpp — İlk açılışta gelen ürün sahnesi: parfüm, serum ve krem, kemerli bir stüdyo fonunda.
// Ölçüler gerçektir (şişe 118 mm), parçalar ayrı ayrı seçilip malzeme alabilir. Modeller
// scripts/gen_product_models.py, baskılar scripts/gen_product_labels.ps1 ile üretilir.
#include "app/application.h"
#include "core/math/constants.h"
#include "core/platform/path.h"
#include "io/imported_model.h"

#include <filesystem>
#include <functional>
#include <utility>

namespace photon {

namespace fs = std::filesystem;

std::vector<Application::DemoScene>& Application::demoScenes() {
    if (!m_demos.empty()) return m_demos;
    const fs::path assets = pathFromUtf8(m_s.assetsRoot);
    // Tek dosyalık paketler (bench/gallery/ornekler.py üretir); dosyası olmayan listeye girmez.
    static constexpr std::pair<const char*, const char*> kPacked[] = {
        {"Sofra", "sofra"}, {"Oyuncak araba", "araba"}, {"Mikroskop", "mikroskop"}, {"Çilekli pasta", "pasta"}, {"Çay takımı", "cay"}};
    for (const auto& [name, id] : kPacked) {
        const fs::path file = assets / "scenes" / (std::string(id) + ".photonpack");
        std::error_code ec;
        if (fs::is_regular_file(file, ec))
            m_demos.push_back({name, std::string("demo_") + id + ".jpg", [this, path = pathToUtf8(file)] { openProject(path); }, {}});
    }
    m_demos.push_back({"Kozmetik vitrini", "demo_cosmetics.jpg", [this] { loadShowcaseScene(); }, {}});
    m_demos.push_back({"Malzeme küreleri", "demo_spheres.jpg", [this] { loadSampleScene(); }, {}});
    m_demos.push_back({"Cornell kutusu", "demo_cornell.jpg", [this] { loadCornellScene(); }, {}});
    return m_demos;
}

void Application::loadShowcaseScene() {
    newScene();
    const fs::path assets = pathFromUtf8(m_s.assetsRoot);
    // Kütüphanedeki bir malzeme ya da ondan türetilmiş, bu sahneye özgü bir renk.
    auto library = [&](const char* id) {
        const MaterialPreset* p = m_s.materials.findById(id);
        return p ? *p : MaterialPreset{};
    };
    auto matte = [](const char* name, const Color3f& color, float roughness) {
        MaterialPreset p;
        p.name = name;
        p.baseColor = color;
        p.roughness = roughness;
        p.specular = 0.35f;
        return p;
    };
    // Camın rengi yüzey geçişinden gelir, hacim soğurmasından değil: soğurma yalnız CPU'da çalışır ve ilk
    // açılan sahnenin ekran kartında akıcı dönmesi gerekir.
    auto tinted = [&](const char* id, const Color3f& tint) {
        MaterialPreset p = library(id);
        p.baseColor = tint;
        p.absorbColor = Color3f(1.0f);
        return p;
    };
    auto printed = [&](const char* file, bool mask) {
        MaterialPreset p = matte("Baskı", mask ? Color3f(0.035f, 0.022f, 0.016f) : Color3f(1.0f), mask ? 0.45f : 0.7f);
        (mask ? p.opacityMap : p.albedoMap) = pathToUtf8(assets / "textures" / file);
        return p;
    };
    using Look = std::pair<const char*, MaterialPreset>;
    auto place = [&](const char* file, const char* name, const Vec3f& at, float turnDeg, const std::vector<Look>& looks) {
        std::string err;
        auto node = importModelFile(pathToUtf8(assets / "models" / file), &err);
        if (!node) return;
        node->name = name;
        node->localTransform = Transform::translate(at) * Transform::rotateY(turnDeg * DEG_TO_RAD);
        std::function<void(SceneNode&)> dress = [&](SceneNode& n) {
            for (const auto& [part, preset] : looks)
                if (n.name.rfind(part, 0) == 0) n.material = MaterialLibrary::createMaterial(preset);
            for (auto& c : n.children) dress(*c);
        };
        dress(*node);
        m_s.graph.root()->addChild(std::move(node));
    };

    const MaterialPreset gold = library("satin_gold");
    place("display_set.obj", "Dekor", Vec3f(0.0f), 0.0f,
          {{"Yuvarlak kaide", matte("Şeftali sıva", Color3f(0.72f, 0.46f, 0.34f), 0.8f)},
           {"Alçak kaide", matte("Krem sıva", Color3f(0.78f, 0.66f, 0.55f), 0.8f)},
           {"Blok", matte("Kiremit", Color3f(0.50f, 0.17f, 0.085f), 0.75f)},
           {"Kemer", matte("Koyu kiremit", Color3f(0.40f, 0.115f, 0.055f), 0.7f)},
           {"Altın top", library("gold")},
           {"Mat top", matte("Krem sıva", Color3f(0.78f, 0.66f, 0.55f), 0.8f)},
           {"Fon", matte("Şeftali fon", Color3f(0.70f, 0.40f, 0.27f), 0.9f)}});
    place("perfume_bottle.obj", "Parfüm", Vec3f(0.0f, 0.026f, 0.0f), 8.0f,
          {{"Cam", library("clear_glass")},
           {"Sıvı", tinted("perfume", Color3f(1.0f, 0.74f, 0.44f))},
           {"Boğaz", gold},
           {"Kapak", library("piano_black")},
           {"Etiket", printed("label_perfume_mask.png", true)}});
    place("serum_bottle.obj", "Serum", Vec3f(-0.092f, 0.044f, -0.012f), -5.0f,
          {{"Şişe", tinted("amber_glass", Color3f(0.84f, 0.38f, 0.12f))},
           {"Bilezik", gold},
           {"Damlalık", library("black_rubber")},
           {"Etiket", printed("label_serum.png", false)}});
    place("cream_jar.obj", "Krem", Vec3f(0.082f, 0.011f, 0.034f), 0.0f, {{"Kavanoz", library("porcelain")}, {"Kapak", gold}});
    if (m_s.graph.empty()) {
        loadSampleScene(); // modeller silinmiş: eski örnek sahne
        return;
    }

    EnvironmentDesc& e = m_s.environment;
    e.intensity = 0.34f;
    e.rotationDeg = 40.0f;
    e.groundEnabled = false; // fonun kendi zemini var
    auto softbox = [&](const char* name, const Vec3f& at, const Vec3f& target, float w, float h, float power, const Color3f& color) {
        LightDesc l;
        l.name = name;
        l.type = LightDesc::Type::Area;
        l.position = at;
        l.target = target;
        l.width = w;
        l.height = h;
        l.intensity = power;
        l.color = color;
        m_s.lights.push_back(l);
    };
    softbox("Ana ışık", Vec3f(-0.52f, 0.62f, 0.42f), Vec3f(0.0f, 0.05f, 0.0f), 0.34f, 0.34f, 17.0f, Color3f(1.0f, 0.93f, 0.84f));
    softbox("Kenar ışığı", Vec3f(0.46f, 0.30f, 0.10f), Vec3f(0.0f, 0.08f, 0.0f), 0.10f, 0.42f, 12.0f, Color3f(1.0f, 0.97f, 0.94f));

    OrbitCamera& c = m_s.camera;
    c.target[0] = -0.002f;
    c.target[1] = 0.092f;
    c.target[2] = 0.0f;
    c.fov = 26.0f;
    c.focalLengthMm = 52.0f;
    c.radius = 0.72f;
    c.theta = 1.43f;
    c.phi = 1.50f;
    markDocumentChanged();
    m_s.undo.clear();
    m_s.documentDirty = false;
    setStatus("Vitrin sahnesi yüklendi");
}

} // namespace photon
