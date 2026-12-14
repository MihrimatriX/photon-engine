// test_material_templates.cpp — Malzeme şablonları: ad katlama ve kelimelere bölme, kural eşleştirme
// (kelime / içerir / tam / ile başlar, alanlar, üst gruplar), uygulama (paylaşım, rengi koru, etiketler,
// eksik malzeme), JSON ve klasör, hazır şablon, içe aktarmada kaynak malzeme adı (OBJ) ve proje dosyası.
#include <gtest/gtest.h>

#include "core/platform/path.h"
#include "geometry/mesh.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/lambertian.h"
#include "scene/material_template.h"
#include "scene/model_import.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace photon;
namespace fs = std::filesystem;

namespace {

fs::path scratch(const char* name) {
    const fs::path dir = fs::temp_directory_path() / name;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

MaterialRule rule(const char* pattern, const char* material,
                  MaterialRule::Match match = MaterialRule::Match::Word,
                  MaterialRule::Field field = MaterialRule::Field::Any, bool keepColor = false) {
    MaterialRule r;
    r.pattern = pattern;
    r.materialId = material;
    r.match = match;
    r.field = field;
    r.keepColor = keepColor;
    return r;
}

bool matches(const MaterialRule& r, const char* part, const char* material = "") {
    PartNames n;
    n.part = part;
    n.material = material;
    return ruleMatches(r, n);
}

std::shared_ptr<TriangleMesh> tri(const Material* m) {
    return std::make_shared<TriangleMesh>(std::vector<Vec3f>{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, std::vector<Vec3f>{},
                                          std::vector<Vec2f>{}, std::vector<uint32_t>{0, 1, 2}, m);
}

SceneNode* addPart(SceneNode& parent, const std::string& name, std::shared_ptr<Material> mat,
                   const std::string& sourceMaterial = "") {
    auto n = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
    n->material = std::move(mat);
    n->mesh = tri(n->material.get());
    n->sourceMaterial = sourceMaterial;
    return parent.addChild(std::move(n));
}

SceneNode* addGroup(SceneNode& parent, const std::string& name) {
    return parent.addChild(std::make_unique<SceneNode>(name, SceneNodeType::Group));
}

MaterialLibrary testLibrary() {
    MaterialLibrary lib;
    MaterialPreset steel;
    steel.id = "steel";
    steel.name = "Çelik";
    steel.baseColor = Color3f(0.6f);
    steel.metallic = 1.0f;
    steel.roughness = 0.3f;
    lib.addOrReplace(steel);
    MaterialPreset plastic;
    plastic.id = "plastic";
    plastic.name = "Plastik";
    plastic.baseColor = Color3f(0.9f);
    plastic.roughness = 0.2f;
    lib.addOrReplace(plastic);
    MaterialPreset glass;
    glass.id = "glass";
    glass.name = "Cam";
    glass.kind = MaterialKind::Glass;
    glass.baseColor = Color3f(1.0f);
    glass.roughness = 0.0f;
    lib.addOrReplace(glass);
    return lib;
}

std::shared_ptr<DisneyMaterial> colored(const Color3f& c) {
    return std::make_shared<DisneyMaterial>(c, 0.0f, 0.5f, 0.5f);
}

} // namespace

TEST(MaterialTemplates, FoldingAndWordSplitting) {
    EXPECT_EQ(foldName("CIVATA_M3"), "civata m3");
    EXPECT_EQ(foldName("Cıvata"), "civata");
    EXPECT_EQ(foldName("İç Gövde"), "ic govde");
    EXPECT_EQ(foldName("ŞİŞE  Kapağı"), "sise kapagi");
    EXPECT_EQ(foldName("Crème brûlée"), "creme brulee");
    EXPECT_EQ(foldName("#C0C0C0"), "c0c0c0");

    EXPECT_EQ(nameTokens("CameraBody_M3x10"), (std::vector<std::string>{"camera", "body", "m", "3", "x", "10"}));
    EXPECT_EQ(nameTokens("Ön Kapak-2"), (std::vector<std::string>{"on", "kapak", "2"}));
    EXPECT_EQ(nameTokens("ÖnKapak"), (std::vector<std::string>{"on", "kapak"}));
    // Büyük harf dizileri (kısaltmalar) bölünmez.
    EXPECT_EQ(nameTokens("PCBBoard"), (std::vector<std::string>{"pcbboard"}));
    EXPECT_EQ(nameTokens("LED_Panel"), (std::vector<std::string>{"led", "panel"}));
    EXPECT_TRUE(nameTokens(" __ ").empty());
}

TEST(MaterialTemplates, WordMatchingIsWholeWordWithCommonSuffixes) {
    const MaterialRule cam = rule("cam, glass", "glass");
    EXPECT_TRUE(matches(cam, "Cam_Kapak"));
    EXPECT_TRUE(matches(cam, "ÖnCam"));
    EXPECT_TRUE(matches(cam, "CAMLAR"));      // Türkçe çoğul
    EXPECT_TRUE(matches(cam, "Camı"));        // iyelik
    EXPECT_TRUE(matches(cam, "Glasses 2"));   // İngilizce çoğul
    EXPECT_FALSE(matches(cam, "Camera"));     // başka kelime
    EXPECT_FALSE(matches(cam, "Kamera"));
    EXPECT_FALSE(matches(cam, "Fiberglass")); // kelimenin ortası değil

    const MaterialRule oring = rule("o ring", "rubber");
    EXPECT_TRUE(matches(oring, "O-Ring_12"));
    EXPECT_TRUE(matches(oring, "o_rings"));
    EXPECT_FALSE(matches(oring, "Ring"));
    EXPECT_FALSE(matches(oring, "os ring"));

    const MaterialRule screw = rule("screw|vida ; cıvata", "steel");
    EXPECT_TRUE(matches(screw, "Screws"));
    EXPECT_TRUE(matches(screw, "VIDALAR"));
    EXPECT_TRUE(matches(screw, "Civata M8"));
    EXPECT_FALSE(matches(screw, "Screwdriver")); // "driver" ek değil
}

TEST(MaterialTemplates, OtherMatchModesAndFields) {
    EXPECT_TRUE(matches(rule("cam", "x", MaterialRule::Match::Contains), "Camera"));
    EXPECT_TRUE(matches(rule("kapak", "x", MaterialRule::Match::StartsWith), "Kapak_Sol"));
    EXPECT_FALSE(matches(rule("kapak", "x", MaterialRule::Match::StartsWith), "Sol Kapak"));
    EXPECT_TRUE(matches(rule("sol kapak", "x", MaterialRule::Match::Exact), "SOL_KAPAK"));
    EXPECT_FALSE(matches(rule("sol kapak", "x", MaterialRule::Match::Exact), "Sol Kapak 2"));
    // Renkle eşleşme: CAD ve Rhino renkli parçalara "#RRGGBB" malzeme adı verir.
    EXPECT_TRUE(matches(rule("#c0c0c0", "x", MaterialRule::Match::Exact), "Parça", "#C0C0C0"));
    EXPECT_FALSE(matches(rule("#c0c0c0", "x", MaterialRule::Match::Exact), "Parça", "#C0C0C1"));

    // Alanlar: Parça adı yalnız parçaya, Malzeme adı yalnız kaynak malzemeye bakar.
    const MaterialRule partOnly = rule("chrome", "x", MaterialRule::Match::Word, MaterialRule::Field::Part);
    const MaterialRule matOnly = rule("chrome", "x", MaterialRule::Match::Word, MaterialRule::Field::Material);
    EXPECT_TRUE(matches(partOnly, "Chrome Trim", "Paint"));
    EXPECT_FALSE(matches(partOnly, "Trim", "Chrome"));
    EXPECT_TRUE(matches(matOnly, "Trim", "Chrome"));
    EXPECT_FALSE(matches(matOnly, "Chrome Trim", "Paint"));
    EXPECT_TRUE(matches(rule("chrome", "x"), "Trim", "Chrome"));

    // "*" her parçayı yakalar; boş desen hiçbirini.
    EXPECT_TRUE(matches(rule("*", "x"), "Herhangi"));
    EXPECT_FALSE(matches(rule(" , ", "x"), "Herhangi"));
}

TEST(MaterialTemplates, GroupNamesCountButNotTheFileRoot) {
    SceneGraph graph;
    SceneNode* file = addGroup(*graph.root(), "cam_sise"); // dosya adı "cam" içeriyor
    file->sourcePath = "/x/cam_sise.step";
    SceneNode* screws = addGroup(*file, "Vidalar");
    SceneNode* screw = addPart(*screws, "M3x10", colored(Color3f(0.5f)));
    SceneNode* body = addPart(*file, "Gövde", colored(Color3f(0.5f)));

    MaterialTemplate t;
    t.rules = {rule("vida", "steel"), rule("cam", "glass")};
    // Üst grup "Vidalar" eşleşir; dosyanın kök grubu ("cam_sise") eşleşmez.
    EXPECT_EQ(matchTemplate(t, partNamesOf(*screw, file)), 0);
    EXPECT_EQ(matchTemplate(t, partNamesOf(*body, file)), -1);
    EXPECT_EQ(matchTemplate(t, partNamesOf(*body, graph.root())), -1);
    // Grup seçilip uygulanırsa grubun adı da sayılır; tek parça seçilirse yalnız kendi adları.
    EXPECT_EQ(matchTemplate(t, partNamesOf(*screw, screws)), 0);
    EXPECT_EQ(matchTemplate(t, partNamesOf(*screw, screw)), -1);
    // "Parça adı" alanı grupları görmez.
    MaterialTemplate partOnly;
    partOnly.rules = {rule("vida", "steel", MaterialRule::Match::Word, MaterialRule::Field::Part)};
    EXPECT_EQ(matchTemplate(partOnly, partNamesOf(*screw, file)), -1);

    // İlk eşleşen kural kazanır.
    SceneNode* glassScrew = addPart(*screws, "Cam vida", colored(Color3f(0.5f)));
    EXPECT_EQ(matchTemplate(t, partNamesOf(*glassScrew, file)), 0);
    std::swap(t.rules[0], t.rules[1]);
    EXPECT_EQ(matchTemplate(t, partNamesOf(*glassScrew, file)), 0);
    EXPECT_EQ(t.rules[0].materialId, "glass");
}

TEST(MaterialTemplates, ApplySharesMaterialsKeepsColorsAndLabels) {
    const MaterialLibrary lib = testLibrary();
    SceneGraph graph;
    SceneNode* file = addGroup(*graph.root(), "urun");
    file->sourcePath = "/x/urun.step";
    auto red = colored(Color3f(0.8f, 0.1f, 0.1f));
    auto blue = std::make_shared<Lambertian>(Color3f(0.1f, 0.2f, 0.9f)); // OBJ Kd
    SceneNode* s1 = addPart(*file, "Vida 1", colored(Color3f(0.5f)));
    SceneNode* s2 = addPart(*file, "Vida 2", colored(Color3f(0.4f)));
    SceneNode* k1 = addPart(*file, "Kapak", red, "ABS");
    SceneNode* k2 = addPart(*file, "Tuş", red, "ABS");
    SceneNode* k3 = addPart(*file, "Düğme", blue, "ABS");
    SceneNode* lens = addPart(*file, "Lens", colored(Color3f(0.2f)));
    SceneNode* other = addPart(*file, "Gövde", colored(Color3f(0.3f)));
    SceneNode* missing = addPart(*file, "LED", colored(Color3f(0.3f)));
    const std::shared_ptr<Material> otherBefore = other->material;
    const std::shared_ptr<Material> missingBefore = missing->material;
    // Etiketli parça: etiket yeni malzemeye geçer.
    Label label;
    label.width = 0.5f;
    lens->material->labels().push_back(label);

    MaterialTemplate t;
    t.rules = {rule("vida", "steel"), rule("abs", "plastic", MaterialRule::Match::Word, MaterialRule::Field::Material, true),
               rule("lens", "glass", MaterialRule::Match::Word, MaterialRule::Field::Any, true), rule("led", "led_panel")};
    const TemplateApplyResult r = applyMaterialTemplate(t, *file, lib);
    EXPECT_EQ(r.parts, 8);
    EXPECT_EQ(r.matched, 6);
    EXPECT_EQ(r.perRule, (std::vector<int>{2, 3, 1, 0}));
    EXPECT_EQ(r.missing, (std::vector<std::string>{"led_panel"}));

    // Aynı kural → aynı malzeme (birini düzenlemek hepsini değiştirir).
    auto steel = std::dynamic_pointer_cast<DisneyMaterial>(s1->material);
    ASSERT_TRUE(steel);
    EXPECT_EQ(s1->material, s2->material);
    EXPECT_FLOAT_EQ(steel->metallic(), 1.0f);
    EXPECT_NEAR(steel->baseColor().r, 0.6f, 1e-6f); // renk korunmadı: kütüphanenin rengi

    // Rengi koru: aynı renk paylaşır, farklı renk ayrı malzeme; Lambert'in rengi de okunur.
    auto p1 = std::dynamic_pointer_cast<DisneyMaterial>(k1->material);
    auto p3 = std::dynamic_pointer_cast<DisneyMaterial>(k3->material);
    ASSERT_TRUE(p1 && p3);
    EXPECT_EQ(k1->material, k2->material);
    EXPECT_NE(k1->material, k3->material);
    EXPECT_NEAR(p1->baseColor().r, 0.8f, 1e-6f);
    EXPECT_NEAR(p1->baseColor().g, 0.1f, 1e-6f);
    EXPECT_FLOAT_EQ(p1->roughness(), 0.2f); // gerisi kütüphaneden
    EXPECT_NEAR(p3->baseColor().b, 0.9f, 1e-6f);

    // Cam hedefte "rengi koru" uygulanmaz (parçanın opak rengi camı boyamasın); etiket taşınır.
    auto g = std::dynamic_pointer_cast<Dielectric>(lens->material);
    ASSERT_TRUE(g);
    EXPECT_NEAR(g->tint().r, 1.0f, 1e-6f);
    ASSERT_EQ(lens->material->labels().size(), 1u);
    EXPECT_FLOAT_EQ(lens->material->labels()[0].width, 0.5f);

    // Eşleşmeyen ve malzemesi kütüphanede olmayan parçalar değişmez.
    EXPECT_EQ(other->material, otherBefore);
    EXPECT_EQ(missing->material, missingBefore);
}

TEST(MaterialTemplates, JsonAndDirectoryRoundTrip) {
    MaterialTemplate t;
    t.name = "Fabrika şablonu";
    t.rules = {rule("vida", "steel"), rule("ABS", "plastic", MaterialRule::Match::Exact, MaterialRule::Field::Material, true),
               rule("kapak", "plastic", MaterialRule::Match::StartsWith, MaterialRule::Field::Part)};
    const fs::path dir = scratch("photon_templates");
    ASSERT_TRUE(saveTemplate(t, pathToUtf8(dir)));
    EXPECT_EQ(t.id, "fabrika_sablonu");
    MaterialTemplate same = t;
    same.id.clear();
    ASSERT_TRUE(saveTemplate(same, pathToUtf8(dir)));
    EXPECT_EQ(same.id, "fabrika_sablonu_2"); // var olanın üstüne yazılmaz
    { std::ofstream(dir / "bozuk.json") << "{ not json"; }

    const std::vector<MaterialTemplate> loaded = loadTemplatesFromDirectory(pathToUtf8(dir), false);
    ASSERT_EQ(loaded.size(), 2u);
    const MaterialTemplate& r = loaded[0];
    EXPECT_EQ(r.name, "Fabrika şablonu");
    EXPECT_FALSE(r.builtin);
    ASSERT_EQ(r.rules.size(), 3u);
    EXPECT_EQ(r.rules[0].field, MaterialRule::Field::Any);
    EXPECT_EQ(r.rules[0].match, MaterialRule::Match::Word);
    EXPECT_FALSE(r.rules[0].keepColor);
    EXPECT_EQ(r.rules[1].pattern, "ABS");
    EXPECT_EQ(r.rules[1].field, MaterialRule::Field::Material);
    EXPECT_EQ(r.rules[1].match, MaterialRule::Match::Exact);
    EXPECT_TRUE(r.rules[1].keepColor);
    EXPECT_EQ(r.rules[2].match, MaterialRule::Match::StartsWith);
    EXPECT_EQ(r.rules[2].field, MaterialRule::Field::Part);
    EXPECT_EQ(r.rules[2].materialId, "plastic");
}

TEST(MaterialTemplates, DefaultTemplateUsesLibraryMaterials) {
    const std::vector<MaterialTemplate> builtin = loadTemplatesFromDirectory(PHOTON_ASSETS_DIR "/material_templates", true);
    ASSERT_FALSE(builtin.empty());
    MaterialLibrary lib;
    ASSERT_TRUE(lib.loadFromDirectory(PHOTON_ASSETS_DIR "/materials"));
    for (const MaterialTemplate& t : builtin) {
        EXPECT_TRUE(t.builtin);
        ASSERT_FALSE(t.rules.empty()) << t.name;
        for (const MaterialRule& r : t.rules) EXPECT_NE(lib.findById(r.materialId), nullptr) << r.materialId;
    }
    const MaterialTemplate& d = builtin.front();
    auto materialFor = [&](const char* part, const char* mat = "") -> std::string {
        PartNames n;
        n.part = part;
        n.material = mat;
        const int i = matchTemplate(d, n);
        return i < 0 ? std::string() : d.rules[static_cast<size_t>(i)].materialId;
    };
    EXPECT_EQ(materialFor("Vida M3x8"), "stainless_steel");
    EXPECT_EQ(materialFor("Hex_Bolt_M8"), "stainless_steel");
    EXPECT_EQ(materialFor("Ön Cam"), "clear_glass");
    EXPECT_EQ(materialFor("Buzlu Cam"), "frosted_glass");   // özel olan önce
    EXPECT_EQ(materialFor("Conta"), "black_rubber");
    EXPECT_EQ(materialFor("O-Ring 12x2"), "black_rubber");
    EXPECT_EQ(materialFor("Kasa", "ABS"), "white_gloss_plastic");
    EXPECT_EQ(materialFor("Krom Kulp"), "chrome");
    EXPECT_EQ(materialFor("LED Göstergesi"), "led_panel");
    EXPECT_EQ(materialFor("Camera Housing"), "");             // "cam" kamerayı yakalamaz
    EXPECT_EQ(materialFor("Body"), "");
}

TEST(MaterialTemplates, ObjImportKeepsPartAndMaterialNames) {
    const fs::path dir = scratch("photon_templates_obj");
    {
        std::ofstream mtl(dir / "urun.mtl");
        mtl << "newmtl Chrome\nKd 0.8 0.8 0.8\nnewmtl Kauçuk\nKd 0.05 0.05 0.05\n";
        std::ofstream obj(dir / "urun.obj");
        obj << "mtllib urun.mtl\n"
               "v 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\n"
               "f 1 3 4\n" // adsız, malzemesiz
               "o Kulp\nusemtl Chrome\nf 1 2 3\n"
               "o Teker\nusemtl Chrome\nf 2 4 3\nusemtl Kauçuk\nf 1 2 4\n";
    }
    std::string err;
    auto root = importModelFile(pathToUtf8(dir / "urun.obj"), &err);
    ASSERT_TRUE(root) << err;
    std::vector<std::pair<std::string, std::string>> got;
    for (const auto& c : root->children) got.emplace_back(c->name, c->sourceMaterial);
    ASSERT_EQ(got.size(), 4u);
    EXPECT_EQ(got[0], (std::pair<std::string, std::string>{"Parça 1", ""})); // adsız nesne
    EXPECT_EQ(got[1], (std::pair<std::string, std::string>{"Kulp", "Chrome"}));
    EXPECT_EQ(got[2], (std::pair<std::string, std::string>{"Teker · Chrome", "Chrome"}));
    EXPECT_EQ(got[3], (std::pair<std::string, std::string>{"Teker · Kauçuk", "Kauçuk"}));

    // Şablon kaynak malzeme adıyla eşleşir; proje dosyası adı saklar.
    MaterialTemplate t;
    t.rules = {rule("kaucuk", "rubber", MaterialRule::Match::Word, MaterialRule::Field::Material)};
    EXPECT_EQ(matchTemplate(t, partNamesOf(*root->children[3], root.get())), 0);
    EXPECT_EQ(matchTemplate(t, partNamesOf(*root->children[2], root.get())), -1);

    SceneGraph graph;
    auto part = std::make_unique<SceneNode>("Teker", SceneNodeType::Mesh);
    part->material = colored(Color3f(0.1f));
    part->mesh = tri(part->material.get());
    part->sourceMaterial = "Kauçuk";
    graph.root()->addChild(std::move(part));
    ProjectData data;
    const std::string text = projectJsonText(graph, data, pathToUtf8(dir));
    SceneGraph g;
    ProjectData d;
    ASSERT_TRUE(loadProjectJson(text, pathToUtf8(dir), g, d, &err)) << err;
    ASSERT_EQ(g.root()->children.size(), 1u);
    EXPECT_EQ(g.root()->children[0]->sourceMaterial, "Kauçuk");
    // Kopyalar (çoğalt, geri al) adı taşır.
    EXPECT_EQ(SceneGraph::cloneTree(*g.root()->children[0], true)->sourceMaterial, "Kauçuk");
}

// F4.27: renk toleranslı kurallar. CAD'de malzeme adı çoğu zaman yoktur, renk vardır.
TEST(MaterialTemplates, ColorRuleMatchesWithinTolerance) {
    Color3f red, nearRed, blue;
    ASSERT_TRUE(parseHexColor("#C81E1E", red));
    ASSERT_TRUE(parseHexColor(" #c21a22 ", nearRed));
    ASSERT_TRUE(parseHexColor("#14F", blue));
    EXPECT_FALSE(parseHexColor("C81E1E", red));
    EXPECT_FALSE(parseHexColor("#C81E1", red));
    EXPECT_FALSE(parseHexColor("#GGGGGG", red));
    EXPECT_EQ(hexColor(red), "#C81E1E");
    EXPECT_NEAR(colorDeltaE(red, red), 0.0f, 1e-4f);
    EXPECT_LT(colorDeltaE(red, nearRed), 6.0f);
    EXPECT_GT(colorDeltaE(red, blue), 60.0f);
    // Bilinen değer: beyaz ile siyah arası ΔE = 100 (L* 100 → 0).
    EXPECT_NEAR(colorDeltaE(Color3f(1.0f), Color3f(0.0f)), 100.0f, 0.05f);

    MaterialRule r = rule("#C81E1E, #1144FF", "abs", MaterialRule::Match::Word, MaterialRule::Field::Color);
    r.tolerance = 8.0f;
    PartNames n;
    n.part = "Kapak";
    EXPECT_FALSE(ruleMatches(r, n)) << "rengi bilinmeyen parça renk kuralına uymaz";
    n.hasColor = true;
    n.color = nearRed;
    EXPECT_TRUE(ruleMatches(r, n));
    n.color = blue;
    EXPECT_TRUE(ruleMatches(r, n)) << "listedeki ikinci renk";
    n.color = Color3f(0.0f, 0.4f, 0.0f);
    EXPECT_FALSE(ruleMatches(r, n));
    r.tolerance = 0.5f;
    n.color = nearRed;
    EXPECT_FALSE(ruleMatches(r, n)) << "dar toleransta yakın ton uymaz";

    // JSON gidiş-dönüşü alanı ve toleransı korur.
    MaterialTemplate t;
    t.name = "Renkler";
    r.tolerance = 12.5f;
    t.rules = {r};
    const MaterialTemplate back = templateFromJson(templateToJson(t));
    ASSERT_EQ(back.rules.size(), 1u);
    EXPECT_EQ(back.rules[0].field, MaterialRule::Field::Color);
    EXPECT_NEAR(back.rules[0].tolerance, 12.5f, 1e-5f);
}

// Parçanın rengi: CAD kaynak rengi (#RRGGBB) önce gelir, yoksa şimdiki malzemenin taban rengi.
TEST(MaterialTemplates, ColorRuleReadsCadColorOrCurrentMaterial) {
    SceneGraph graph;
    SceneNode* file = addGroup(*graph.root(), "montaj");
    file->sourcePath = "/x/montaj.step";
    SceneNode* cad = addPart(*file, "Solid1", colored(Color3f(0.5f)), "#C81E1E");
    Color3f nearRed;
    ASSERT_TRUE(parseHexColor("#C0202A", nearRed));
    SceneNode* painted = addPart(*file, "Solid2", colored(nearRed));
    SceneNode* grey = addPart(*file, "Solid3", colored(Color3f(0.5f)));

    MaterialTemplate t;
    MaterialRule r = rule("#C81E1E", "abs", MaterialRule::Match::Word, MaterialRule::Field::Color);
    r.tolerance = 10.0f;
    t.rules = {r};
    std::set<const SceneNode*> hit;
    for (const TemplateMatch& m : matchTemplateTree(t, *graph.root()))
        if (m.rule == 0) hit.insert(m.node);
    EXPECT_TRUE(hit.count(cad));
    EXPECT_TRUE(hit.count(painted));
    EXPECT_FALSE(hit.count(grey));
}

// F4.27: sahnedeki atamalardan öğrenilen şablon, aynı montaja uygulanınca aynı atamayı üretir.
TEST(MaterialTemplates, LearnedTemplateReproducesAssignments) {
    const MaterialLibrary lib = testLibrary();
    ASSERT_GE(lib.presets().size(), 3u);
    const MaterialPreset& pa = lib.presets()[0];
    const MaterialPreset& pb = lib.presets()[1];
    const MaterialPreset& pc = lib.presets()[2];

    auto build = [&](SceneGraph& graph, bool assign) {
        SceneNode* file = addGroup(*graph.root(), "cihaz");
        file->sourcePath = "/x/cihaz.step";
        auto pick = [&](const MaterialPreset& p) -> std::shared_ptr<Material> {
            return assign ? MaterialLibrary::createMaterial(p) : colored(Color3f(0.5f));
        };
        std::vector<SceneNode*> parts;
        parts.push_back(addPart(*file, "Vida 1", pick(pa)));              // ad kökü: "vida"
        parts.push_back(addPart(*file, "Vida 2", pick(pa)));
        parts.push_back(addPart(*file, "Vida_003", pick(pa)));
        parts.push_back(addPart(*file, "Kapak", pick(pb), "ABS_Grey"));   // kaynak malzeme adı
        parts.push_back(addPart(*file, "Tuş", pick(pb), "ABS_Grey"));
        parts.push_back(addPart(*file, "Solid7", pick(pc), "#C81E1E"));   // CAD rengi
        parts.push_back(addPart(*file, "Solid8", pick(pc), "#C81E1E"));
        parts.push_back(addPart(*file, "Solid9", colored(Color3f(0.3f)), "#202020")); // kütüphane dışı
        return parts;
    };

    SceneGraph source;
    const std::vector<SceneNode*> assigned = build(source, true);
    int skipped = 0;
    const MaterialTemplate learned = learnTemplate(*source.root(), lib, "Öğrenilen", &skipped);
    ASSERT_EQ(learned.rules.size(), 3u);
    EXPECT_EQ(skipped, 1);
    std::set<MaterialRule::Field> fields;
    for (const MaterialRule& r : learned.rules) fields.insert(r.field);
    EXPECT_TRUE(fields.count(MaterialRule::Field::Part));
    EXPECT_TRUE(fields.count(MaterialRule::Field::Material));
    EXPECT_TRUE(fields.count(MaterialRule::Field::Color));

    // Aynı ürünün yeni içe aktarımı (malzemesiz): şablon aynı kütüphane malzemelerini verir.
    SceneGraph fresh;
    const std::vector<SceneNode*> parts = build(fresh, false);
    const std::shared_ptr<Material> untouched = parts[7]->material;
    const TemplateApplyResult res = applyMaterialTemplate(learned, *fresh.root(), lib);
    EXPECT_EQ(res.matched, 7);
    EXPECT_TRUE(res.missing.empty());
    const auto sig = [](const Material& m) {
        MaterialPreset p = MaterialLibrary::presetFromMaterial(m, "");
        return presetSignature(p);
    };
    for (size_t i = 0; i < 7; ++i)
        EXPECT_EQ(sig(*parts[i]->material), sig(*assigned[i]->material)) << parts[i]->name;
    EXPECT_EQ(parts[7]->material, untouched);
}
