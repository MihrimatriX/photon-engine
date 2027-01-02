// test_pbr_workflow.cpp — PBR iş akışları: normal haritasının yönü (OpenGL/DirectX), paketli kanallar,
// Specular/Glossiness, kabartma, ek haritalar, doku setini adından tanıma ve kayıt. Yanlışsa kabartmalar
// çukur görünür, parlaklık haritası mat yüzeyi parlatır ya da indirilen doku seti yanlış yuvalara dağılır.
#include <gtest/gtest.h>

#include "core/image/image_io.h"
#include "core/image/tiff_reader.h"
#include "core/platform/path.h"
#include "core/math/frame.h"
#include "geometry/sphere.h"
#include "materials/disney.h"
#include "scene/material_library.h"
#include "scene/material_package.h"
#include "scene/material_starters.h"
#include "scene/primitives.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"
#include "scene/texture_set.h"
#include "scene/texture_slots.h"

#include <cmath>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>

using namespace photon;
namespace fs = std::filesystem;

namespace {

std::shared_ptr<Image> flat(const Color3f& c) {
    auto img = std::make_shared<Image>(2, 2);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) img->setPixel(x, y, c);
    return img;
}

/// Görüntünün yukarısına yatık normal (OpenGL: yeşil > 0.5).
std::shared_ptr<Image> leaningUp() { return flat(Color3f(0.5f, 0.5f + 0.5f * 0.6f, 0.5f + 0.5f * 0.8f)); }

class TempDir {
public:
    TempDir() : m_path(fs::temp_directory_path() / ("photon_pbr_" + std::to_string(std::random_device{}()))) { fs::create_directories(m_path); }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(m_path, ec);
    }
    std::string png(const std::string& name, int r, int g, int b, int a = 255) const {
        std::vector<uint8_t> px;
        for (int i = 0; i < 4; ++i)
            for (int v : {r, g, b, a}) px.push_back(static_cast<uint8_t>(v));
        const std::string p = pathToUtf8(m_path / pathFromUtf8(name));
        EXPECT_TRUE(saveRGBA8PNG(px.data(), 2, 2, p, false));
        return p;
    }
    std::string str() const { return pathToUtf8(m_path); }

private:
    fs::path m_path;
};

SurfaceInteraction facing() {
    SurfaceInteraction si;
    si.normal = si.ng = Vec3f(0, 0, 1);
    si.tangent = Vec3f(1, 0, 0);
    si.uv = Vec2f(0.4f, 0.4f);
    return si;
}

} // namespace

// Bir noktada görüntünün "yukarısı" −∂P/∂v'dir (v aşağı artar). Yukarı yatık OpenGL normali yüzeyi o yöne
// yatırmalı; DirectX seçiliyken tersine. Her hazır şekilde, kürede ve kutu eşlemede, ön ve arka yüzde.
TEST(PbrWorkflow, NormalMapGreenPointsUpThePicture) {
    auto mat = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    mat->setNormalImage(leaningUp());
    std::vector<std::pair<std::string, std::shared_ptr<Shape>>> shapes;
    for (int k = 0; k < kPrimitiveCount; ++k) {
        const auto kind = static_cast<PrimitiveKind>(k);
        auto src = makePrimitiveMesh(kind);
        shapes.emplace_back(primitiveName(kind), std::make_shared<TriangleMesh>(src->positions(), src->normals(), src->uvs(), src->indices(), mat.get()));
    }
    shapes.emplace_back("Analitik küre", std::make_shared<Sphere>(Vec3f(0.0f, 0.5f, 0.0f), 0.5f, mat.get()));
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> U(-1.0f, 1.0f);
    for (const auto mapping : {DisneyMaterial::TextureMapping::UV, DisneyMaterial::TextureMapping::Box})
        for (const auto& [name, shape] : shapes) {
            SCOPED_TRACE(name + (mapping == DisneyMaterial::TextureMapping::Box ? " (kutu eşleme)" : ""));
            mat->setTextureMapping(mapping);
            int tested = 0;
            for (int i = 0; i < 4000 && tested < 200; ++i) {
                const Vec3f to(U(rng) * 0.4f, 0.5f + U(rng) * 0.45f, U(rng) * 0.4f);
                const Vec3f from = Vec3f(U(rng), U(rng), U(rng)).normalized() * 3.0f + Vec3f(0.0f, 0.5f, 0.0f);
                Ray ray(from, (to - from).normalized());
                SurfaceInteraction si;
                if (!shape->intersect(ray, si)) continue;
                auto uvAt = [&](const Vec3f& q, Vec2f& out) { // yüzeyde komşu nokta: aynı kameradan ikinci ışın
                    Ray r2(from, (q - from).normalized());
                    SurfaceInteraction s2;
                    if (!shape->intersect(r2, s2) || s2.ng.dot(si.ng) < 0.9999f || (s2.point - q).length() > 1e-3f) return false;
                    out = mapping == DisneyMaterial::TextureMapping::Box ? boxMapCoord(s2.point, s2.ng) : s2.uv;
                    return true;
                };
                const Frame f(si.ng);
                const float h = 2e-3f;
                Vec2f a, b, c, d;
                if (!uvAt(si.point + f.s * h, a) || !uvAt(si.point - f.s * h, b) || !uvAt(si.point + f.t * h, c) || !uvAt(si.point - f.t * h, d)) continue;
                const float us = a.x - b.x, ut = c.x - d.x, vs = a.y - b.y, vt = c.y - d.y;
                const float det = us * vt - ut * vs;
                if (std::abs(det) < 1e-9f || std::abs(us) + std::abs(ut) + std::abs(vs) + std::abs(vt) > 0.2f) continue; // dikiş ya da kutup
                const Vec3f dPdv = f.s * (-ut / det) + f.t * (us / det);
                const Vec3f up = (dPdv * -1.0f).normalized();
                PbrMaps maps;
                mat->setPbrMaps(maps);
                EXPECT_GT(mat->resolve(si).normal.dot(up), 0.3f);
                maps.normalDirectX = true;
                mat->setPbrMaps(maps);
                EXPECT_LT(mat->resolve(si).normal.dot(up), -0.3f);
                ++tested;
                if (::testing::Test::HasFailure()) return;
            }
            EXPECT_GT(tested, 60);
        }
}

// Kutu eşlemede görüntü her yüzde dik ve aynalanmadan durur: sağ × yukarı dışarı bakar.
TEST(PbrWorkflow, BoxMappingIsUprightOnEveryFace) {
    for (const Vec3f n : {Vec3f(1, 0, 0), Vec3f(-1, 0, 0), Vec3f(0, 1, 0), Vec3f(0, -1, 0), Vec3f(0, 0, 1), Vec3f(0, 0, -1)}) {
        const Vec3f right = boxMapTangent(n), up = n.cross(right);
        const Vec2f o = boxMapCoord(Vec3f(0.0f), n), r = boxMapCoord(right, n), u = boxMapCoord(up, n);
        EXPECT_NEAR(r.x - o.x, 1.0f, 1e-6f);
        EXPECT_NEAR(r.y - o.y, 0.0f, 1e-6f);
        EXPECT_NEAR(u.x - o.x, 0.0f, 1e-6f);
        EXPECT_NEAR(u.y - o.y, -1.0f, 1e-6f); // v aşağı artar
        if (n.y == 0.0f) EXPECT_NEAR(up.y, 1.0f, 1e-6f);
    }
}

TEST(PbrWorkflow, NormalStrengthAndBumpTiltTheSurface) {
    DisneyMaterial mat(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    mat.setNormalImage(leaningUp());
    PbrMaps m;
    float last = 1.0f;
    for (const float s : {0.0f, 0.5f, 1.0f, 2.0f}) {
        m.normalStrength = s;
        mat.setPbrMaps(m);
        const float z = mat.resolve(facing()).normal.z;
        EXPECT_LT(z, last + 1e-4f);
        last = z;
    }
    EXPECT_NEAR(last, 0.8f / std::sqrt(0.64f + 1.44f), 0.01f);

    // Sağa doğru yükselen rampa: yüzey sola yatar. Çözünürlük eğimi değiştirmez.
    for (const int size : {32, 128}) {
        Image ramp(size, size);
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) ramp.setPixel(x, y, Color3f(static_cast<float>(x) / static_cast<float>(size)));
        const Color3f c = heightToNormal(ramp).getPixel(size / 2, size / 2);
        EXPECT_NEAR((c.r * 2.0f - 1.0f) / (c.b * 2.0f - 1.0f), -0.02f, 0.006f) << size;
        EXPECT_NEAR(c.g, 0.5f, 0.01f);
    }
}

TEST(PbrWorkflow, PackedChannelsRangesAndGloss) {
    const TempDir dir;
    DisneyMaterial mat(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    // ORM: R AO, G pürüzlülük, B metalik. Tek görüntü üç yuvada paylaşılır.
    const std::string orm = dir.png("orm.png", 51, 102, 204);
    PbrMaps m;
    m.ao.path = orm;
    mat.setPbrMaps(m);
    mat.setRoughnessMap(orm);
    mat.setMetalnessMap(orm);
    EXPECT_EQ(mat.roughnessImage().get(), mat.metalnessImage().get());
    EXPECT_EQ(static_cast<const Image*>(mat.roughnessImage().get()), mat.pbrImages().ao.get());
    auto p = mat.resolve(facing());
    EXPECT_NEAR(p.roughness, 0.4f, 0.005f);
    EXPECT_NEAR(p.metallic, 0.8f, 0.005f);
    EXPECT_NEAR(p.baseColor.r, 0.8f * 0.2f, 0.005f);

    // Unity MaskMap: R metalik, G AO, A parlaklık (1 − pürüzlülük).
    const std::string mask = dir.png("maskmap.png", 230, 128, 0, 191);
    m = PbrMaps{};
    m.roughnessChannel = MapChannel::A;
    m.roughnessMin = 1.0f;
    m.roughnessMax = 0.0f;
    m.metalnessChannel = MapChannel::R;
    m.ao = {mask, MapChannel::G, false};
    m.aoStrength = 0.5f;
    mat.setPbrMaps(m);
    mat.setRoughnessMap(mask);
    mat.setMetalnessMap(mask);
    p = mat.resolve(facing());
    EXPECT_NEAR(p.roughness, 0.25f, 0.01f);
    EXPECT_NEAR(p.metallic, 0.9f, 0.01f);
    EXPECT_NEAR(p.baseColor.r, 0.8f * 0.75f, 0.005f);

    // Kanal, harita yüklüyken de değişir; aralık daraltılabilir.
    m.roughnessChannel = MapChannel::G;
    m.roughnessMin = 0.2f;
    m.roughnessMax = 0.6f;
    mat.setPbrMaps(m);
    EXPECT_NEAR(mat.resolve(facing()).roughness, 0.4f, 0.005f);

    // Katman haritaları kaydırıcıyla çarpılır.
    mat.setClearCoat(0.8f);
    mat.setSubsurface(1.0f);
    m.coat = {mask, MapChannel::G, false};
    m.subsurface = {mask, MapChannel::R, true};
    mat.setPbrMaps(m);
    p = mat.resolve(facing());
    EXPECT_NEAR(p.clearCoat, 0.4f, 0.005f);
    EXPECT_NEAR(p.subsurface, 0.1f, 0.01f);
}

// Altın ve plastik: Specular/Glossiness değerleri bilinen Metal/Pürüzlülük karşılıklarına döner.
TEST(PbrWorkflow, SpecularGlossinessMatchesMetalRough) {
    DisneyMaterial mat(Color3f(0.0f), 0.0f, 0.3f, 0.2f);
    PbrMaps m;
    m.specGloss = true;
    m.specularFactor = Color3f(1.0f, 0.766f, 0.336f);
    mat.setPbrMaps(m);
    auto p = mat.resolve(facing());
    EXPECT_GT(p.metallic, 0.95f);
    EXPECT_NEAR(p.baseColor.r, 1.0f, 0.02f);
    EXPECT_NEAR(p.baseColor.b, 0.336f, 0.03f);
    mat.setBaseColor(Color3f(0.2f, 0.5f, 0.7f));
    m.specularFactor = Color3f(0.04f);
    mat.setPbrMaps(m);
    p = mat.resolve(facing());
    EXPECT_NEAR(p.metallic, 0.0f, 0.02f);
    EXPECT_NEAR(p.baseColor.g, 0.5f, 0.02f);
    EXPECT_NEAR(p.specular, 0.5f, 1e-5f);
}

TEST(PbrWorkflow, TextureNamesFromTheUsualLibraries) {
    using R = TextureRole;
    struct Case {
        const char* file;
        R role;
        const char* stem;
    };
    for (const Case& c : {Case{"leather_red_03_diff_1k.jpg", R::BaseColor, "leather red 03"}, // Poly Haven
                          Case{"leather_red_03_nor_gl_1k.jpg", R::Normal, "leather red 03"},
                          Case{"leather_red_03_arm_4k.png", R::ORM, "leather red 03"},
                          Case{"leather_red_03_disp_1k.png", R::Displacement, "leather red 03"},
                          Case{"Metal032_2K-JPG_Color.jpg", R::BaseColor, "metal032"}, // ambientCG
                          Case{"Metal032_2K-JPG_NormalDX.jpg", R::Normal, "metal032"},
                          Case{"Metal032_2K-JPG_AmbientOcclusion.jpg", R::AO, "metal032"},
                          Case{"Metal032_2K-JPG_Metalness.jpg", R::Metalness, "metal032"},
                          Case{"Bottle_Cap_BaseColor.png", R::BaseColor, "bottle cap"}, // Substance
                          Case{"Bottle_Cap_OcclusionRoughnessMetallic.png", R::ORM, "bottle cap"},
                          Case{"Bottle_Cap_Normal_DirectX.png", R::Normal, "bottle cap"},
                          Case{"Bottle_Cap_Glossiness.tga", R::Glossiness, "bottle cap"},
                          Case{"Bottle_Cap_ClearCoat_Roughness.tga", R::CoatRoughness, "bottle cap"},
                          Case{"T_Wood_D.tga", R::BaseColor, "wood"}, // Unreal
                          Case{"T_Wood_N.tga", R::Normal, "wood"},
                          Case{"T_Wood_ORM.tga", R::ORM, "wood"},
                          Case{"Chair_MetallicSmoothness.png", R::MetallicSmoothness, "chair"}, // Unity
                          Case{"Chair_AlbedoTransparency.png", R::BaseColor, "chair"},
                          Case{"Chair_MaskMap.png", R::MaskMap, "chair"},
                          Case{"vd3kaegs_4K_Albedo.jpg", R::BaseColor, "vd3kaegs"}, // Megascans
                          Case{"TexturesCom_Brick_height_S.tif", R::Displacement, "textures com brick"},
                          Case{"rough_final.png", R::Roughness, ""}, // elle adlandırılmış
                          Case{"albedo_4k.png", R::BaseColor, ""},
                          Case{"Normal (1).png", R::Normal, "1"},
                          Case{"wood_normal2.png", R::Normal, "wood"},
                          Case{"wood_normalmap.png", R::Normal, "wood"},
                          Case{"robot_albedo_body.png", R::BaseColor, "robot body"},
                          Case{"robot_ao_body_2k.png", R::AO, "robot body"},
                          Case{"wood_roughness_01.png", R::Roughness, "wood 01"},
                          Case{"kapak_pürüzlülük.png", R::Roughness, "kapak"},
                          Case{"kapak_renk_son.png", R::BaseColor, "kapak"},
                          Case{"metal_2k.jpg", R::Unknown, "metal"}, // malzemenin adı
                          Case{"rough_wood.jpg", R::Unknown, "rough wood"},
                          Case{"robot_arm_left.png", R::Unknown, "robot arm left"},
                          Case{"metal_plate.jpg", R::Unknown, "metal plate"}, // görev değil, ad
                          Case{"brushed_metal_dark.jpg", R::Unknown, "brushed metal dark"}}) {
        std::string stem;
        EXPECT_EQ(textureRoleFromName(c.file, &stem), c.role) << c.file;
        EXPECT_EQ(stem, c.stem) << c.file;
    }
    bool dx = false, gl = false;
    textureRoleFromName("Metal032_2K-JPG_NormalDX.jpg", nullptr, &dx, &gl);
    EXPECT_TRUE(dx && !gl);
}

TEST(PbrWorkflow, RecognizesSetsAndBuildsMaterials) {
    // İki malzeme karışık sırada; normalin iki yönü de var, çözünürlükler farklı.
    auto sets = recognizeTextureSets({"x/Metal032_2K_NormalDX.jpg", "x/Metal032_2K_NormalGL.jpg", "x/Metal032_1K_Color.jpg", "x/Metal032_4K_Color.jpg",
                                      "x/Metal032_2K_Roughness.jpg", "x/Metal032_2K_Metalness.jpg", "x/Metal032_2K_Displacement.jpg",
                                      "x/T_Wood_D.tga", "x/T_Wood_ORM.tga", "x/T_Wood_N.tga"});
    ASSERT_EQ(sets.size(), 2u) << sets[0].name << " | " << sets[1].name << " | " << sets.back().name;
    const TextureSet& metal = sets[0];
    EXPECT_EQ(metal.files.size(), 5u);
    EXPECT_FALSE(metal.normalDirectX);
    EXPECT_NE(metal.find(TextureRole::BaseColor)->path.find("4K"), std::string::npos);
    MaterialPreset p = presetFromTextureSet(metal);
    EXPECT_EQ(p.metallic, 1.0f);
    EXPECT_TRUE(p.pbr.bump.path.empty()) << "normal varken yükseklik ikinci kez kabartma olmaz";
    EXPECT_FALSE(p.displacementMap.empty());
    EXPECT_EQ(p.displacementScale, 0.0f);
    p = presetFromTextureSet(sets[1]);
    EXPECT_EQ(p.roughnessMap, p.metalnessMap);
    EXPECT_EQ(p.pbr.ao.path, p.roughnessMap);

    // Specular/Glossiness seti; tek başına yükseklik kabartma olur.
    sets = recognizeTextureSets({"Tile_Diffuse.png", "Tile_Specular.png", "Tile_Gloss.png", "Tile_Height.png"});
    ASSERT_EQ(sets.size(), 1u);
    p = presetFromTextureSet(sets[0]);
    EXPECT_TRUE(p.pbr.specGloss);
    EXPECT_FALSE(p.pbr.specularColorMap.empty());
    EXPECT_GT(p.pbr.roughnessMin, p.pbr.roughnessMax);
    EXPECT_FALSE(p.pbr.bump.path.empty());
    // Megascans yalıtkan seti: "Specular" var ama pürüzlülük de var, S/G değildir.
    sets = recognizeTextureSets({"a_4K_Albedo.jpg", "a_4K_Roughness.jpg", "a_4K_Specular.jpg"});
    EXPECT_FALSE(sets[0].specGloss());
}

// Uygulamayla gelen haritaların hepsi *_nor_gl: yön görüntünün kendisinden de doğru bulunmalı.
TEST(PbrWorkflow, DetectsNormalDirectionFromThePicture) {
    int checked = 0;
    for (const std::string& f : imagesInFolder(PHOTON_ASSETS_DIR "/textures")) {
        if (f.find("_nor_gl") == std::string::npos) continue;
        const auto img = loadImageLDR(f, TextureEncoding::Linear);
        ASSERT_TRUE(img);
        Image flipped(img->width(), img->height());
        for (int y = 0; y < img->height(); ++y)
            for (int x = 0; x < img->width(); ++x) {
                const Color3f c = img->getPixel(x, y);
                flipped.setPixel(x, y, Color3f(c.r, 1.0f - c.g, c.b));
            }
        float conf = 0.0f;
        EXPECT_FALSE(detectDirectXNormal(*img, &conf)) << f;
        EXPECT_GT(conf, 0.04f) << f; // karar eşiği 0.03
        EXPECT_TRUE(detectDirectXNormal(flipped)) << f;
        ++checked;
    }
    EXPECT_GE(checked, 5);
}

TEST(PbrWorkflow, SurvivesPresetFileAndProject) {
    const TempDir dir;
    MaterialPreset p;
    p.name = "Deneme";
    p.albedoMap = dir.png("d.png", 200, 100, 50);
    p.roughnessMap = dir.png("g.png", 64, 64, 64);
    p.clearCoat = 1.0f;
    PbrMaps& m = p.pbr;
    m.tint = Color3f(0.9f, 0.8f, 0.7f);
    m.specGloss = true;
    m.specularFactor = Color3f(0.5f);
    m.specularColorMap = dir.png("s.png", 90, 90, 90, 128);
    m.sheenColorMap = p.albedoMap;
    m.roughnessChannel = MapChannel::A;
    m.roughnessMin = 1.0f;
    m.roughnessMax = 0.25f;
    m.normalStrength = 1.5f;
    m.normalDirectX = true;
    m.bump = {dir.png("h.png", 10, 20, 30), MapChannel::B, true};
    m.bumpStrength = 2.0f;
    m.ao = {p.roughnessMap, MapChannel::Gray, false};
    m.aoStrength = 0.4f;
    m.coat = {p.roughnessMap, MapChannel::Auto, true};
    m.anisotropy.path = p.roughnessMap;

    MaterialLibrary lib;
    MaterialPreset saved = p;
    std::string saveError;
    ASSERT_TRUE(lib.saveUserPreset(saved, dir.str() + "/materials", &saveError)) << saveError;
    MaterialLibrary again;
    ASSERT_TRUE(again.loadFromDirectory(dir.str() + "/materials"));
    ASSERT_EQ(again.presets().size(), 1u);
    // Dokular kullanıcı klasörüne kopyalandı: yollar değişir, geri kalan her şey aynı.
    auto namesOnly = [](MaterialPreset q) {
        for (auto& [key, map] : presetMapSlots(q)) *map = pathToUtf8(pathFromUtf8(*map).filename());
        return q;
    };
    EXPECT_EQ(namesOnly(again.presets()[0]).pbr, namesOnly(p).pbr);
    EXPECT_EQ(presetSignature(namesOnly(again.presets()[0])), presetSignature(namesOnly(p)));

    SceneGraph graph;
    auto node = std::make_unique<SceneNode>("Parça");
    node->name = "Küp";
    node->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    node->material = MaterialLibrary::createMaterial(p);
    graph.root()->addChild(std::move(node));
    const std::string text = projectJsonText(graph, ProjectData{}, dir.str());
    SceneGraph back;
    ProjectData data;
    std::string err;
    ASSERT_TRUE(loadProjectJson(text, dir.str(), back, data, &err)) << err;
    const auto* d = dynamic_cast<const DisneyMaterial*>(back.root()->children.at(0)->material.get());
    ASSERT_NE(d, nullptr);
    PbrMaps got = d->pbrMaps();
    auto norm = [](std::string& s) { s = pathToUtf8(pathFromUtf8(s).lexically_normal()); };
    PbrMaps want = m;
    for (PbrMaps* q : {&got, &want})
        for (std::string* s : {&q->specularColorMap, &q->sheenColorMap, &q->bump.path, &q->ao.path, &q->coat.path, &q->anisotropy.path}) norm(*s);
    EXPECT_EQ(got, want);
    EXPECT_TRUE(d->pbrImages().specularColor && d->pbrImages().bumpNormal && d->pbrImages().ao && d->pbrImages().coat && d->pbrImages().anisotropy);
}

// ── Kullanıcının kendi malzemeleri ─────────────────────────────────────

TEST(OwnMaterials, SaveKeepsTexturesNextToMaterialAndReloads) {
    const TempDir user, source;
    MaterialPreset p;
    p.name = "Kırmızı Deri";
    p.category = "Deriler";
    p.albedoMap = source.png("deri_color.png", 200, 20, 20);
    p.roughnessMap = source.png("deri_orm.png", 255, 128, 0);
    p.pbr.ao.path = p.roughnessMap; // aynı dosya iki yuvada
    MaterialLibrary lib;
    std::string err;
    const std::string dir = user.str() + "/materials";
    ASSERT_TRUE(lib.saveUserPreset(p, dir, &err)) << err;
    EXPECT_TRUE(p.user);
    EXPECT_EQ(p.id.rfind("benim_", 0), 0u) << p.id;
    EXPECT_EQ(p.roughnessMap, p.pbr.ao.path);

    // Özgün dosyalar silinse de malzeme çalışır: dokular kullanıcı klasöründe.
    fs::remove(pathFromUtf8(source.str()) / "deri_color.png");
    fs::remove(pathFromUtf8(source.str()) / "deri_orm.png");
    MaterialLibrary again;
    ASSERT_TRUE(again.loadFromDirectory(dir));
    const MaterialPreset* back = again.findById(p.id);
    ASSERT_NE(back, nullptr);
    EXPECT_EQ(back->name, "Kırmızı Deri");
    EXPECT_EQ(back->category, "Deriler");
    EXPECT_TRUE(fs::exists(pathFromUtf8(back->albedoMap))) << back->albedoMap;
    EXPECT_TRUE(fs::exists(pathFromUtf8(back->roughnessMap))) << back->roughnessMap;
    const auto mat = std::dynamic_pointer_cast<DisneyMaterial>(MaterialLibrary::createMaterial(*back));
    ASSERT_TRUE(mat);
    EXPECT_TRUE(mat->pbrImages().ao);

    // Aynı adla ikinci malzeme ilkinin üstüne yazmaz; var olanı kaydetmek yeni dosya açmaz.
    MaterialPreset other;
    other.name = "Kırmızı Deri";
    ASSERT_TRUE(lib.saveUserPreset(other, dir, &err)) << err;
    EXPECT_NE(other.id, p.id);
    p.baseColor = Color3f(0.1f, 0.2f, 0.3f);
    const std::string id = p.id, file = p.file;
    ASSERT_TRUE(lib.saveUserPreset(p, dir, &err)) << err;
    EXPECT_EQ(p.id, id);
    EXPECT_EQ(p.file, file);
    EXPECT_EQ(lib.presets().size(), 2u);

    // Silinince dosyası gider, dokusu kalır: malzemeyi kullanan sahne bozulmaz.
    const std::string map = p.albedoMap;
    ASSERT_TRUE(lib.removeUserPreset(id));
    EXPECT_FALSE(fs::exists(pathFromUtf8(file)));
    EXPECT_TRUE(fs::exists(pathFromUtf8(map)));
    EXPECT_EQ(lib.findById(id), nullptr);
}

TEST(OwnMaterials, BuiltInPresetsCannotBeRemoved) {
    MaterialLibrary lib;
    MaterialPreset p;
    p.id = "krom";
    p.name = "Krom";
    lib.add(p);
    EXPECT_FALSE(lib.removeUserPreset("krom"));
    EXPECT_NE(lib.findById("krom"), nullptr);
}

TEST(OwnMaterials, MissingTextureFailsWithMessage) {
    const TempDir user;
    MaterialPreset p;
    p.name = "Eksik";
    p.albedoMap = user.str() + "/yok.png";
    MaterialLibrary lib;
    std::string err;
    EXPECT_FALSE(lib.saveUserPreset(p, user.str() + "/materials", &err));
    EXPECT_NE(err.find("yok.png"), std::string::npos) << err;
    EXPECT_TRUE(lib.presets().empty());
}

TEST(OwnMaterials, PackageCarriesTexturesToAnotherComputer) {
    const TempDir a, b;
    MaterialPreset p;
    p.name = "Paslı Çelik";

    p.albedoMap = a.png("pas_color.png", 120, 60, 20);
    p.normalMap = a.png("pas_normal.png", 128, 200, 230);
    p.pbr.normalDirectX = true;
    p.pbr.roughnessMin = 0.2f;
    p.pbr.roughnessMax = 0.7f;
    const std::string file = a.str() + "/celik.photonmat";
    std::string err;
    ASSERT_TRUE(exportMaterialPackage(p, file, &err)) << err;
    EXPECT_TRUE(isMaterialPackage(file));
    fs::remove(pathFromUtf8(p.albedoMap));
    fs::remove(pathFromUtf8(p.normalMap));

    MaterialLibrary lib;
    const std::string id = importMaterialPackage(file, lib, b.str() + "/materials", &err);
    ASSERT_FALSE(id.empty()) << err;
    const MaterialPreset* got = lib.findById(id);
    ASSERT_NE(got, nullptr);
    EXPECT_TRUE(got->user);
    EXPECT_EQ(got->name, p.name);
    EXPECT_TRUE(got->pbr.normalDirectX);
    EXPECT_FLOAT_EQ(got->pbr.roughnessMin, 0.2f);
    EXPECT_EQ(got->albedoMap.rfind(pathToUtf8(pathFromUtf8(b.str())), 0), 0u) << got->albedoMap;
    const auto img = loadImageLDR(got->albedoMap, TextureEncoding::Linear);
    ASSERT_TRUE(img);
    EXPECT_NEAR(img->getPixel(0, 0).r, 120.0f / 255.0f, 0.01f);

    // Bozuk ya da başka türden dosya kütüphaneye bir şey eklemez.
    const std::string bad = a.png("resim.png", 1, 2, 3);
    fs::rename(pathFromUtf8(bad), pathFromUtf8(a.str() + "/sahte.photonmat"));
    EXPECT_TRUE(importMaterialPackage(a.str() + "/sahte.photonmat", lib, b.str() + "/materials", &err).empty());
    EXPECT_FALSE(err.empty());
    EXPECT_EQ(lib.presets().size(), 1u);
}

TEST(OwnMaterials, StartersAreUsableMaterials) {
    const auto plain = materialStarters("yok-boyle-bir-klasor");
    EXPECT_GE(plain.size(), 8u); // dokusuz da en az bu kadar tür
    for (const MaterialStarter& s : plain) {
        EXPECT_FALSE(s.preset.name.empty());
        EXPECT_FALSE(s.hint.empty()) << s.preset.name;
        EXPECT_TRUE(MaterialLibrary::createMaterial(s.preset)) << s.preset.name;
    }
}

TEST(TextureSlots, MapFromFileNameSetsChannelAndDirection) {
    const TempDir dir;
    DisneyMaterial d(Color3f(0.5f), 0.0f, 0.5f, 0.5f);
    ASSERT_TRUE(setTextureSlot(d, TextureSlot::Roughness, dir.png("celik_ORM.png", 255, 64, 200)));
    EXPECT_NEAR(d.resolve(facing()).roughness, 64.0f / 255.0f, 0.01f) << "paketli dokunun yeşil kanalı";
    ASSERT_TRUE(setTextureSlot(d, TextureSlot::Metalness, dir.png("celik_ORM.png", 255, 64, 200)));
    EXPECT_EQ(textureSlotChannel(d, TextureSlot::Metalness), MapChannel::Auto);
    ASSERT_TRUE(setTextureSlot(d, TextureSlot::Roughness, dir.png("celik_glossiness.png", 230, 230, 230)));
    EXPECT_TRUE(textureSlotInverted(d, TextureSlot::Roughness));
    EXPECT_NEAR(d.resolve(facing()).roughness, 1.0f - 230.0f / 255.0f, 0.01f) << "parlaklık haritası terslenir";
    ASSERT_TRUE(setTextureSlot(d, TextureSlot::Normal, dir.png("celik_normal_dx.png", 128, 200, 230)));
    EXPECT_TRUE(d.pbrMaps().normalDirectX);
    ASSERT_TRUE(setTextureSlot(d, TextureSlot::Normal, dir.png("celik_nor_gl.png", 128, 200, 230)));
    EXPECT_FALSE(d.pbrMaps().normalDirectX);

    // Boş yol yuvayı boşaltır; kapalı katman doku gelince açılır.
    ASSERT_TRUE(setTextureSlot(d, TextureSlot::Roughness, ""));
    EXPECT_FALSE(textureSlotUsed(d, TextureSlot::Roughness));
    EXPECT_FLOAT_EQ(d.clearCoat(), 0.0f);
    ASSERT_TRUE(setTextureSlot(d, TextureSlot::Coat, dir.png("celik_clearcoat.png", 255, 255, 255)));
    EXPECT_GT(d.clearCoat(), 0.0f);
}

TEST(TextureSlots, MergingSetKeepsUserSettings) {
    const TempDir dir;
    MaterialPreset p;
    p.name = "Benim";
    p.clearCoat = 0.7f;
    p.pbr.tint = Color3f(0.4f, 0.5f, 0.6f);
    p.pbr.normalStrength = 1.8f;
    p.texScale = 3.0f;
    p.albedoMap = dir.png("eski.png", 1, 2, 3);
    const std::vector<std::string> files = {dir.png("tas_basecolor.png", 100, 100, 100), dir.png("tas_roughness.png", 90, 90, 90), dir.png("tas_normal_gl.png", 128, 128, 255)};
    const auto sets = recognizeTextureSets(files);
    ASSERT_EQ(sets.size(), 1u);
    const MaterialPreset m = mergeTextureSet(p, sets[0]);
    EXPECT_EQ(m.albedoMap, files[0]);
    EXPECT_EQ(m.roughnessMap, files[1]);
    EXPECT_EQ(m.normalMap, files[2]);
    EXPECT_EQ(m.name, "Benim");
    EXPECT_FLOAT_EQ(m.clearCoat, 0.7f);
    EXPECT_FLOAT_EQ(m.pbr.normalStrength, 1.8f);
    EXPECT_FLOAT_EQ(m.texScale, 3.0f);
    EXPECT_EQ(m.pbr.tint, p.pbr.tint);

    const auto mat = std::dynamic_pointer_cast<DisneyMaterial>(MaterialLibrary::createMaterial(p));
    ASSERT_TRUE(mat);
    ASSERT_TRUE(setTextureSlot(*mat, TextureSlot::Albedo, files[0]));
    EXPECT_EQ(unusedSiblingTextures(*mat, files[0]).size(), 2u);
}

TEST(TextureSlots, WorkflowSwitchKeepsLook) {
    // Metal/Pürüzlülük ↔ Specular/Parlaklık: aynı yüzey, başka anlatım.
    for (const float metal : {0.0f, 1.0f}) {
        DisneyMaterial d(Color3f(0.8f, 0.5f, 0.2f), metal, 0.3f, 0.5f);
        setSpecGlossWorkflow(d, true);
        EXPECT_TRUE(d.pbrMaps().specGloss);
        setSpecGlossWorkflow(d, false);
        EXPECT_FALSE(d.pbrMaps().specGloss);
        EXPECT_NEAR(d.metallic(), metal, 0.02f);
        EXPECT_NEAR(d.roughness(), 0.3f, 0.01f);
        EXPECT_NEAR(d.baseColor().r, 0.8f, 0.03f) << metal;
        EXPECT_NEAR(d.baseColor().b, 0.2f, 0.03f) << metal;
    }
    // Dokulu metalde renk haritası yansıma yuvasına geçer ve geri döner; yüzeyin yansıması değişmez.
    const TempDir dir;
    DisneyMaterial d(Color3f(1.0f), 1.0f, 0.3f, 0.5f);
    const std::string map = dir.png("bakir.png", 200, 120, 80);
    ASSERT_TRUE(setTextureSlot(d, TextureSlot::Albedo, map));
    const Vec3f wo = Vec3f(0.3f, 0.1f, 0.9f).normalized(), wi = Vec3f(-0.3f, -0.1f, 0.9f).normalized();
    const Color3f before = d.eval(wo, wi, facing());
    setSpecGlossWorkflow(d, true);
    EXPECT_EQ(d.pbrMaps().specularColorMap, map);
    EXPECT_TRUE(d.albedoMap().empty());
    const Color3f sg = d.eval(wo, wi, facing());
    EXPECT_NEAR(sg.r, before.r, before.r * 0.03f);
    EXPECT_NEAR(sg.b, before.b, before.b * 0.03f);
    setSpecGlossWorkflow(d, false);
    EXPECT_EQ(d.albedoMap(), map);
    EXPECT_FLOAT_EQ(d.metallic(), 1.0f);
    EXPECT_NEAR(d.eval(wo, wi, facing()).g, before.g, before.g * 0.01f);
}

// ── Kullanıcının bıraktığı haritalar ─────────────────────────────────────

TEST(OwnMaps, AssignsDroppedFilesToOneMaterial) {
    // Substance dışa aktarması.
    MapAssignment a = assignMaps({"x/Robot_BaseColor.png", "x/Robot_Metallic.png", "x/Robot_Normal_DirectX.png", "x/Robot_Roughness.png", "x/Robot_AO.png"});
    EXPECT_EQ(a.materials, 1);
    EXPECT_EQ(a.set.name, "robot");
    EXPECT_EQ(a.set.files.size(), 5u);
    EXPECT_TRUE(a.unplaced.empty());
    EXPECT_TRUE(a.set.normalDirectX && a.set.normalFromName);

    // Ortak adı olmayan dosyalar da tek malzemedir; tanınmayan sorulmak üzere ayrılır.
    a = assignMaps({"x/albedo.png", "x/my_normal.png", "x/rough_final.png", "x/resim 1.png"});
    EXPECT_LE(a.materials, 1);
    EXPECT_TRUE(a.set.find(TextureRole::BaseColor) && a.set.find(TextureRole::Normal) && a.set.find(TextureRole::Roughness));
    ASSERT_EQ(a.unplaced.size(), 1u);
    EXPECT_EQ(a.unplaced[0], "x/resim 1.png");

    // İki tam set tek malzeme değildir.
    a = assignMaps({"x/Wood_Color.png", "x/Wood_Normal.png", "x/Metal_Color.png", "x/Metal_Normal.png"});
    EXPECT_EQ(a.materials, 2);

    // Her tanınan görevin bir yuvası var; paketli haritalar için ilk uygun yuva.
    EXPECT_EQ(slotForRole(TextureRole::BaseColor), TextureSlot::Albedo);
    EXPECT_EQ(slotForRole(TextureRole::Glossiness), TextureSlot::Roughness);
    EXPECT_EQ(slotForRole(TextureRole::AO), TextureSlot::Ao);
    EXPECT_EQ(slotForRole(TextureRole::Unknown), TextureSlot::Count);
    for (int r = 1; r < static_cast<int>(TextureRole::Count); ++r) EXPECT_NE(slotForRole(static_cast<TextureRole>(r)), TextureSlot::Count) << textureRoleName(static_cast<TextureRole>(r));
}

// Adı bir şey söylemeyen dosyanın görevi görüntüsünden: uygulamanın kendi haritalarının hepsinde sınanır.
TEST(OwnMaps, GuessesNormalAndColorFromThePicture) {
    int checked = 0;
    for (const std::string& f : imagesInFolder(PHOTON_ASSETS_DIR "/textures")) {
        const TextureRole role = textureRoleFromName(f);
        std::vector<uint8_t> px;
        int w = 0, h = 0;
        ASSERT_TRUE(loadMapPixels(f, px, w, h)) << f;
        const TextureRole guess = guessTextureRole(px.data(), w, h);
        if (role == TextureRole::Normal) EXPECT_EQ(guess, TextureRole::Normal) << f;
        else if (role == TextureRole::Roughness) EXPECT_EQ(guess, TextureRole::Unknown) << f << ": gri harita sorulur";
        else EXPECT_NE(guess, TextureRole::Normal) << f;
        ++checked;
    }
    EXPECT_GE(checked, 15);
    const std::vector<uint8_t> gray(64 * 64 * 4, 128), blue = [] {
        std::vector<uint8_t> v;
        for (int i = 0; i < 64 * 64; ++i) v.insert(v.end(), {40, 60, 220, 255}); // mavi boya normal haritası değildir
        return v;
    }();
    EXPECT_EQ(guessTextureRole(gray.data(), 64, 64), TextureRole::Unknown);
    EXPECT_EQ(guessTextureRole(blue.data(), 64, 64), TextureRole::BaseColor);
    EXPECT_EQ(guessTextureRole(nullptr, 0, 0), TextureRole::Unknown);
}

TEST(OwnMaps, ReadsFloatMapsForThePreview) {
    TempDir dir;
    Image img(4, 4);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) img.setPixel(x, y, Color3f(0.5f, 0.5f, 0.5f));
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    for (const auto& [name, expected] : {std::pair<const char*, int>{"a_roughness.exr", 128}, {"a_basecolor.exr", 188}}) { // sayı olduğu gibi, renk sRGB
        const std::string file = dir.str() + "/" + name;
        ASSERT_TRUE(saveImageEXR(img, file));
        ASSERT_TRUE(loadMapPixels(file, px, w, h)) << name;
        EXPECT_EQ(w, 4);
        EXPECT_NEAR(px[0], expected, 1) << name;
    }
    EXPECT_FALSE(loadMapPixels(dir.str() + "/yok.exr", px, w, h));
    EXPECT_FALSE(loadMapPixels(dir.str() + "/yok.png", px, w, h));
}

TEST(OwnMaps, ReadsTiff) {
    if (!tiffSupported()) GTEST_SKIP() << "TIFF yalnız Windows'ta";
    // Sıkıştırılmamış, 2x2, RGB, küçük uçlu TIFF: üst satır kırmızı yeşil, alt satır mavi beyaz.
    TempDir dir;
    std::vector<uint8_t> f = {'I', 'I', 42, 0, 8, 0, 0, 0};
    auto u16 = [&](unsigned v) { f.push_back(v & 255u), f.push_back((v >> 8) & 255u); };
    auto u32 = [&](unsigned v) { u16(v & 0xFFFFu), u16(v >> 16); };
    struct Tag { unsigned id, type, count, value; };
    constexpr unsigned kTags = 10, kBits = 8 + 2 + kTags * 12 + 4, kPixels = kBits + 6;
    u16(kTags);
    for (const Tag& t : {Tag{256, 3, 1, 2}, {257, 3, 1, 2}, {258, 3, 3, kBits}, {259, 3, 1, 1}, {262, 3, 1, 2}, {273, 4, 1, kPixels}, {277, 3, 1, 3}, {278, 3, 1, 2}, {279, 4, 1, 12}, {284, 3, 1, 1}}) {
        u16(t.id), u16(t.type), u32(t.count), u32(t.value);
    }
    u32(0);
    for (int i = 0; i < 3; ++i) u16(8);
    f.insert(f.end(), {255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255});
    const std::string file = dir.str() + "/kılıf_basecolor.tif"; // adında Türkçe harf
    std::ofstream(pathFromUtf8(file), std::ios::binary).write(reinterpret_cast<const char*>(f.data()), static_cast<std::streamsize>(f.size()));

    EXPECT_TRUE(fileIsTiff(file) && isImageFile(file));
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    ASSERT_TRUE(loadMapPixels(file, px, w, h));
    ASSERT_EQ(w, 2);
    ASSERT_EQ(h, 2);
    EXPECT_EQ(std::vector<uint8_t>(px.begin(), px.end()), (std::vector<uint8_t>{255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255}));

    // Malzemede PNG ile aynı yönde: aynı görüntünün ikisi de aynı pikselleri vermeli.
    const std::string png = dir.str() + "/ayni.png";
    ASSERT_TRUE(saveRGBA8PNG(px.data(), 2, 2, png, false));
    const auto a = loadImageLDR(file, TextureEncoding::SRGB), b = loadImageLDR(png, TextureEncoding::SRGB);
    ASSERT_TRUE(a && b);
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x) {
            const Color3f p = a->getPixel(x, y), q = b->getPixel(x, y);
            EXPECT_NEAR(p.r, q.r, 1e-3f);
            EXPECT_NEAR(p.g, q.g, 1e-3f);
            EXPECT_NEAR(p.b, q.b, 1e-3f);
        }

    // Bozuk dosya: hata, çökme değil.
    std::ofstream(pathFromUtf8(file), std::ios::binary).write(reinterpret_cast<const char*>(f.data()), 40);
    EXPECT_FALSE(loadMapPixels(file, px, w, h));
}

TEST(OwnMaps, KnowsImageFiles) {
    for (const char* f : {"a.png", "a.JPG", "a.tif", "a.TIFF", "a.psd", "a.exr", "a.hdr", "a.webp", "a.tga"}) EXPECT_TRUE(isImageFile(f)) << f;
    for (const char* f : {"a.obj", "a", "png", "a.png.txt", ".png/a"}) EXPECT_FALSE(isImageFile(f)) << f;
}

// Kir ve aşınma ayarları ile maskesi dosyaya yazılıp aynen okunur; eski dosyada katman yoktur.
TEST(PbrWorkflow, DirtSurvivesSaving) {
    MaterialPreset p;
    p.pbr.dirt.amount = 0.6f;
    p.pbr.dirt.color = Color3f(0.1f, 0.2f, 0.3f);
    p.pbr.dirt.radius = 0.0f;
    p.pbr.dirt.settle = 0.25f;
    p.pbr.dirt.wearAmount = 0.4f;
    p.pbr.dirt.wearMetallic = 0.0f;
    p.pbr.dirtMask = {"", MapChannel::G, true};
    nlohmann::json j;
    presetAdvancedToJson(p, j);
    MaterialPreset back;
    presetAdvancedFromJson(j, back);
    EXPECT_EQ(back.pbr, p.pbr);

    nlohmann::json plain;
    presetAdvancedToJson(MaterialPreset{}, plain);
    EXPECT_FALSE(plain.contains("pbr"));
}
