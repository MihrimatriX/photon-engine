// test_labels.cpp — Etiketler: izdüşüm ekseni, kapsama (alfa, yön, derinlik), görüntü yönü, kenar
// dolgusu, parçayla birlikte hareket, kesişimde malzeme seçimi, render (beyaz fırında beklenen
// parlaklık elle hesaplanır) ve proje dosyasında gidiş-dönüş.
//
// Render testlerinde kart siyah ve speküler değil; etiket beyaz difüz. Beyaz fırında (L = 1) beyaz
// difüz yüzey 1, siyah kart 0 döner: etiketin içinde 1, dışında 0, %50 opak etikette 0.5 beklenir.
// Son durum, kısmi kapsamada rastgele seçimin "over" karışımına yakınsadığını (yansız) gösterir.

#include <gtest/gtest.h>

#include "core/image/image_io.h"
#include "core/platform/path.h"
#include "engine/scene.h"
#include "geometry/mesh.h"
#include "integrators/path_tracer.h"
#include "lights/environment_light.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/labeled_material.h"
#include "samplers/independent_sampler.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <array>
#include <cmath>
#include <filesystem>
#include <memory>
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

/// w×h RGBA8 PNG yazar; @p px (x, y) için {r, g, b, a} döner (y = 0 üst satır).
template <typename F>
std::string writePng(const fs::path& path, int w, int h, F px) {
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const std::array<uint8_t, 4> c = px(x, y);
            for (int k = 0; k < 4; ++k) rgba[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4 + static_cast<size_t>(k)] = c[static_cast<size_t>(k)];
        }
    const std::string p = pathToUtf8(path);
    EXPECT_TRUE(saveRGBA8PNG(rgba.data(), w, h, p, false));
    return p;
}

std::string whitePng(const fs::path& dir, int w = 8, int h = 8) {
    return writePng(dir / "white.png", w, h, [](int, int) { return std::array<uint8_t, 4>{255, 255, 255, 255}; });
}

/// z = 0 düzleminde [-2, 2]² kart (+z'ye bakar).
std::shared_ptr<TriangleMesh> makeCard(const Material* m) {
    return std::make_shared<TriangleMesh>(
        std::vector<Vec3f>{{-2, -2, 0}, {2, -2, 0}, {2, 2, 0}, {-2, 2, 0}}, std::vector<Vec3f>{},
        std::vector<Vec2f>{{0, 1}, {1, 1}, {1, 0}, {0, 0}}, std::vector<uint32_t>{0, 1, 2, 0, 2, 3}, m);
}

/// Orijinde, +z'ye bakan, 1 birim genişliğinde etiket.
Label frontLabel(const std::string& image) {
    Label l;
    EXPECT_TRUE(l.loadImage(image));
    l.center = Vec3f(0.0f);
    l.normal = Vec3f(0, 0, 1);
    l.up = Vec3f(0, 1, 0);
    l.width = 1.0f;
    l.roughness = 1.0f;
    l.specular = 0.0f;
    return l;
}

SurfaceInteraction cardPoint(float x, float y, float z = 0.0f, const Vec3f& ng = Vec3f(0, 0, 1)) {
    SurfaceInteraction si;
    si.point = Vec3f(x, y, z);
    si.ng = ng;
    si.normal = ng;
    si.uv = Vec2f(0.25f, 0.25f);
    return si;
}

std::shared_ptr<DisneyMaterial> blackCard() { return std::make_shared<DisneyMaterial>(Color3f(0.0f), 0.0f, 1.0f, 0.0f); }

/// (x, y)'den kartın üstüne dik bakan ışınların beyaz fırındaki ortalaması.
float furnace(const std::shared_ptr<Material>& wrapped, float x, float y, int n = 4000) {
    Scene scene;
    scene.retainMaterial(wrapped);
    scene.addShape(makeCard(wrapped.get()));
    scene.setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 2.0f)); // L = 1
    scene.buildAccelerator();
    PathTracer pt(4);
    IndependentSampler sampler(11);
    Color3f sum(0.0f);
    for (int i = 0; i < n; ++i) {
        // Piksel içi titreme: kısmi kapsamada seçim noktanın karmasına bağlı, ışınlar farklı noktalara düşsün.
        const float jx = (sampler.get1D() - 0.5f) * 0.02f, jy = (sampler.get1D() - 0.5f) * 0.02f;
        sum += pt.Li(Ray(Vec3f(x + jx, y + jy, 5.0f), Vec3f(0, 0, -1)), scene, sampler);
    }
    return (sum / static_cast<float>(n)).luminance();
}

} // namespace

TEST(Labels, FrameAspectAndRotation) {
    const fs::path dir = scratch("photon_labels_frame");
    Label l = frontLabel(writePng(dir / "wide.png", 20, 10, [](int, int) { return std::array<uint8_t, 4>{0, 0, 0, 255}; }));
    l.width = 2.0f;
    EXPECT_FLOAT_EQ(l.aspect(), 0.5f);
    EXPECT_FLOAT_EQ(l.height(), 1.0f);
    EXPECT_FLOAT_EQ(l.effectiveDepth(), 1.0f);
    Vec3f r, u, n;
    l.frame(r, u, n);
    // Etikete önden bakan (+z'de duran) gözlemcinin sağı +x, üstü +y.
    EXPECT_NEAR(r.x, 1.0f, 1e-5f);
    EXPECT_NEAR(u.y, 1.0f, 1e-5f);
    EXPECT_NEAR(n.z, 1.0f, 1e-5f);
    l.rotation = 90.0f; // saat yönünün tersine: sağ yukarıya döner
    l.frame(r, u, n);
    EXPECT_NEAR(r.y, 1.0f, 1e-5f);
    EXPECT_NEAR(u.x, -1.0f, 1e-5f);
    // Yukarı yön normale paralelse (tepeden etiket) yine dik bir eksen bulunur.
    l.normal = Vec3f(0, 1, 0);
    l.rotation = 0.0f;
    l.frame(r, u, n);
    EXPECT_NEAR(r.length(), 1.0f, 1e-5f);
    EXPECT_NEAR(std::abs(r.dot(n)) + std::abs(u.dot(n)) + std::abs(r.dot(u)), 0.0f, 1e-5f);
}

TEST(Labels, CoverageRespectsBoundsFacingAndDepth) {
    const fs::path dir = scratch("photon_labels_cov");
    const Label l = frontLabel(whitePng(dir));
    LabeledMaterial m(blackCard(), {l}, Transform{});
    ASSERT_EQ(m.labelCount(), 1u);
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(0.0f, 0.0f)), 1.0f);
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(0.45f, -0.45f)), 1.0f);
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(0.55f, 0.0f)), 0.0f); // genişlik 1: ±0.5
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(0.0f, 0.6f)), 0.0f);
    // Arkaya bakan yüz (ince levhanın arkası, şişenin uzak duvarı) etiket almaz.
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(0.0f, 0.0f, 0.0f, Vec3f(0, 0, -1))), 0.0f);
    // Derinlik: otomatik 0.5 (kare görüntü, genişlik 1).
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(0.0f, 0.0f, 0.4f)), 1.0f);
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(0.0f, 0.0f, -0.6f)), 0.0f);

    Label two = l;
    two.twoSided = true;
    two.opacity = 0.25f;
    LabeledMaterial m2(blackCard(), {two}, Transform{});
    EXPECT_FLOAT_EQ(m2.coverage(0, cardPoint(0.0f, 0.0f, 0.0f, Vec3f(0, 0, -1))), 0.25f);

    Label missing;
    missing.image = (dir / "yok.png").string();
    LabeledMaterial m3(blackCard(), {missing}, Transform{});
    EXPECT_EQ(m3.labelCount(), 0u); // görüntüsü olmayan etiket atlanır
}

TEST(Labels, ImageOrientationAlphaAndEdgePadding) {
    const fs::path dir = scratch("photon_labels_img");
    // Üst yarı kırmızı, alt yarı mavi; sağ yarının alt çeyreği saydam (rengi siyah yazılır).
    const std::string path = writePng(dir / "logo.png", 16, 16, [](int x, int y) {
        if (x >= 8 && y >= 12) return std::array<uint8_t, 4>{0, 0, 0, 0};
        return y < 8 ? std::array<uint8_t, 4>{255, 0, 0, 255} : std::array<uint8_t, 4>{0, 0, 255, 255};
    });
    const Label l = frontLabel(path);
    ASSERT_TRUE(l.pixels && l.pixels->alpha);
    // Kenar dolgusu: saydam piksellerin rengi siyah değil, komşu mavi.
    const Color3f padded = l.pixels->color->getPixel(15, 15);
    EXPECT_GT(padded.b, 0.5f);
    EXPECT_LT(padded.r, 0.1f);

    LabeledMaterial m(blackCard(), {l}, Transform{});
    auto colorAt = [&](float x, float y) {
        SurfaceInteraction si = cardPoint(x, y);
        const Material* chosen = m.resolveAt(si);
        EXPECT_EQ(chosen, m.labelSurface(0).get());
        return m.labelSurface(0)->resolve(si).baseColor;
    };
    // Görüntünün üstü etiketin "yukarı" (+y) tarafında.
    const Color3f top = colorAt(-0.2f, 0.3f), bottom = colorAt(-0.2f, -0.3f);
    EXPECT_GT(top.r, 0.9f);
    EXPECT_LT(top.b, 0.1f);
    EXPECT_GT(bottom.b, 0.9f);
    // Saydam köşe (görüntünün sağ altı = +x, −y) alttaki malzemeye düşer.
    SurfaceInteraction corner = cardPoint(0.45f, -0.45f);
    EXPECT_FLOAT_EQ(m.coverage(0, corner), 0.0f);
    EXPECT_EQ(m.resolveAt(corner), &m.base());
    // Aynalama: sol ve sağ yer değiştirir.
    Label flipped = l;
    flipped.flip = true;
    LabeledMaterial mf(blackCard(), {flipped}, Transform{});
    EXPECT_FLOAT_EQ(mf.coverage(0, cardPoint(-0.45f, -0.45f)), 0.0f);
    EXPECT_FLOAT_EQ(mf.coverage(0, cardPoint(0.45f, -0.45f)), 1.0f);
}

TEST(Labels, FollowsThePartTransform) {
    const fs::path dir = scratch("photon_labels_xf");
    const Label l = frontLabel(whitePng(dir));
    // Parça 5 birim sağa taşınmış ve x'te 2 kat gerilmiş: etiket 2 birim genişliğinde, x = 5'te.
    const Transform xf = Transform::translate(Vec3f(5, 0, 0)) * Transform::scale(Vec3f(2, 1, 1));
    LabeledMaterial m(blackCard(), {l}, xf);
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(5.9f, 0.0f)), 1.0f);
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(6.1f, 0.0f)), 0.0f);
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(0.0f, 0.0f)), 0.0f);
    EXPECT_FLOAT_EQ(m.coverage(0, cardPoint(5.0f, 0.45f)), 1.0f);
}

TEST(Labels, StackedLabelsTopWinsAndPartialCoverageIsUnbiased) {
    const fs::path dir = scratch("photon_labels_stack");
    const Label under = frontLabel(whitePng(dir));
    Label over = under;
    over.width = 0.4f;
    LabeledMaterial m(blackCard(), {under, over}, Transform{});
    SurfaceInteraction center = cardPoint(0.0f, 0.0f);
    EXPECT_EQ(m.resolveAt(center), m.labelSurface(1).get()); // son eklenen üstte
    SurfaceInteraction side = cardPoint(0.35f, 0.0f);
    EXPECT_EQ(m.resolveAt(side), m.labelSurface(0).get());

    // %30 opak tek etiket: farklı noktaların ~%30'u etikete düşer.
    Label faint = under;
    faint.opacity = 0.3f;
    LabeledMaterial mf(blackCard(), {faint}, Transform{});
    int hits = 0;
    const int n = 20000;
    IndependentSampler s(3);
    for (int i = 0; i < n; ++i) {
        SurfaceInteraction si = cardPoint(s.get1D() - 0.5f, s.get1D() - 0.5f);
        if (mf.resolveAt(si) != &mf.base()) ++hits;
    }
    EXPECT_NEAR(static_cast<float>(hits) / static_cast<float>(n), 0.3f, 0.015f);
}

TEST(Labels, FurnaceRenderMatchesCoverage) {
    const fs::path dir = scratch("photon_labels_render");
    const Label l = frontLabel(whitePng(dir));
    auto labeled = std::make_shared<LabeledMaterial>(blackCard(), std::vector<Label>{l}, Transform{});
    EXPECT_NEAR(furnace(labeled, 0.0f, 0.0f, 2000), 1.0f, 0.05f); // beyaz difüz etiket
    EXPECT_NEAR(furnace(labeled, 1.2f, 0.0f, 500), 0.0f, 0.01f);  // siyah kart

    Label half = l;
    half.opacity = 0.5f;
    auto halfLabeled = std::make_shared<LabeledMaterial>(blackCard(), std::vector<Label>{half}, Transform{});
    EXPECT_NEAR(furnace(halfLabeled, 0.0f, 0.0f, 8000), 0.5f, 0.04f);
}

TEST(Labels, GlassBaseKeepsItsBehaviourOutsideTheLabel) {
    const fs::path dir = scratch("photon_labels_glass");
    const Label l = frontLabel(whitePng(dir));
    auto glass = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
    LabeledMaterial m(glass, {l}, Transform{});
    EXPECT_TRUE(m.isDelta());
    SurfaceInteraction out = cardPoint(1.0f, 0.0f);
    const Material* atGlass = m.resolveAt(out);
    EXPECT_EQ(atGlass, glass.get());
    EXPECT_TRUE(atGlass->isDelta());
    SurfaceInteraction in = cardPoint(0.0f, 0.0f);
    const Material* atLabel = m.resolveAt(in);
    EXPECT_FALSE(atLabel->isDelta()); // etiket kâğıdı opak ve pürüzlü
    EXPECT_FALSE(atLabel->transmitsShadows());
}

TEST(Labels, SceneGraphCompileWrapsAndMovesWithNode) {
    const fs::path dir = scratch("photon_labels_graph");
    auto mat = blackCard();
    mat->labels().push_back(frontLabel(whitePng(dir)));
    SceneGraph graph;
    auto node = std::make_unique<SceneNode>("Kapak", SceneNodeType::Mesh);
    node->material = mat;
    node->mesh = makeCard(mat.get());
    node->localTransform = Transform::translate(Vec3f(3, 0, 0));
    graph.root()->addChild(std::move(node));

    Scene scene;
    graph.compileInto(scene, true);
    scene.buildAccelerator();
    EXPECT_TRUE(scene.hasLabels());
    auto hitAt = [&](float x) {
        Ray r(Vec3f(x, 0.0f, 5.0f), Vec3f(0, 0, -1));
        SurfaceInteraction si;
        EXPECT_TRUE(scene.intersect(r, si));
        return si.material;
    };
    const Material* atLabel = hitAt(3.0f);
    const Material* beside = hitAt(4.0f);
    ASSERT_NE(atLabel, nullptr);
    ASSERT_NE(beside, nullptr);
    EXPECT_NE(atLabel, beside);
    EXPECT_FALSE(dynamic_cast<const LabeledMaterial*>(atLabel)); // kesişim çözülmüş malzemeyi verir
    const auto* labelSurface = dynamic_cast<const DisneyMaterial*>(atLabel);
    ASSERT_NE(labelSurface, nullptr);
    EXPECT_NEAR(labelSurface->roughness(), 1.0f, 1e-6f);

    // Etiketsiz malzemeli sahne: işaret yok (GPU yolu açık kalır).
    SceneGraph plain;
    auto n2 = std::make_unique<SceneNode>("Gövde", SceneNodeType::Mesh);
    auto m2 = blackCard();
    n2->material = m2;
    n2->mesh = makeCard(m2.get());
    plain.root()->addChild(std::move(n2));
    Scene s2;
    plain.compileInto(s2, false);
    EXPECT_FALSE(s2.hasLabels());
}

TEST(Labels, ProjectRoundTripKeepsLabels) {
    const fs::path dir = scratch("photon_labels_project");
    const std::string img = whitePng(dir, 30, 10);
    auto mat = blackCard();
    Label l = frontLabel(img);
    l.center = Vec3f(0.1f, 0.2f, 0.3f);
    l.normal = Vec3f(1, 0, 0);
    l.up = Vec3f(0, 0, 1);
    l.width = 0.25f;
    l.rotation = 15.0f;
    l.flip = true;
    l.twoSided = true;
    l.opacity = 0.8f;
    l.metallic = 1.0f;
    mat->labels().push_back(l);
    auto glass = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
    glass->labels().push_back(frontLabel(img));

    SceneGraph graph;
    for (auto [name, m] : {std::pair<const char*, std::shared_ptr<Material>>{"Kutu", mat}, {"Şişe", glass}}) {
        auto n = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
        n->material = m;
        n->mesh = makeCard(m.get());
        graph.root()->addChild(std::move(n));
    }
    ProjectData data;
    const std::string base = pathToUtf8(dir);
    const std::string text = projectJsonText(graph, data, base);
    EXPECT_NE(text.find("\"white.png\""), std::string::npos); // proje klasörüne göreli

    SceneGraph g;
    ProjectData d;
    std::string err;
    ASSERT_TRUE(loadProjectJson(text, base, g, d, &err)) << err;
    ASSERT_EQ(g.root()->children.size(), 2u);
    const Material& lm = *g.root()->children[0]->material;
    ASSERT_EQ(lm.labels().size(), 1u);
    const Label& r = lm.labels()[0];
    ASSERT_TRUE(r.pixels);
    EXPECT_EQ(r.pixels->width, 30);
    EXPECT_NEAR(r.center.y, 0.2f, 1e-6f);
    EXPECT_NEAR(r.normal.x, 1.0f, 1e-6f);
    EXPECT_NEAR(r.up.z, 1.0f, 1e-6f);
    EXPECT_NEAR(r.width, 0.25f, 1e-6f);
    EXPECT_NEAR(r.rotation, 15.0f, 1e-5f);
    EXPECT_TRUE(r.flip);
    EXPECT_TRUE(r.twoSided);
    EXPECT_NEAR(r.opacity, 0.8f, 1e-6f);
    EXPECT_NEAR(r.metallic, 1.0f, 1e-6f);
    const Material& gm = *g.root()->children[1]->material;
    EXPECT_TRUE(dynamic_cast<const Dielectric*>(&gm));
    EXPECT_EQ(gm.labels().size(), 1u);

    // Etiketsiz projede alan yazılmaz.
    SceneGraph plain;
    auto n = std::make_unique<SceneNode>("Gövde", SceneNodeType::Mesh);
    n->material = blackCard();
    n->mesh = makeCard(n->material.get());
    plain.root()->addChild(std::move(n));
    EXPECT_EQ(projectJsonText(plain, data, base).find("\"labels\""), std::string::npos);
}
