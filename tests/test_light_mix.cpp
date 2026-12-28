// Canlı ışık karışımı (scene/light_mix.h, RenderSession::setGroupGains): kanallar, kazançlar, ışıklara
// işleme; karıştırılmış birikim kazançları ışıklara yazılmış sahneyle aynı görüntüyü verir (CPU ve GPU).
#include <gtest/gtest.h>

#include "camera/perspective_camera.h"
#include "engine/render_session.h"
#include "materials/disney.h"
#include "scene/light_mix.h"
#include "scene/primitives.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"
#include "scene/usd_exporter.h"

#include <cmath>
#include <memory>

using namespace photon;

namespace {

LightDesc pointLight(const char* name, const Vec3f& p, const Color3f& c, float intensity, const char* group = "") {
    LightDesc d;
    d.type = LightDesc::Type::Point;
    d.name = name;
    d.position = p;
    d.color = c;
    d.intensity = intensity;
    d.lightGroup = group;
    return d;
}

struct Doc {
    SceneGraph graph;
    std::vector<LightDesc> lights;
    EnvironmentDesc env;
    EnvironmentCache cache;
};

/// Küp + zemin + iki renkli ışık + gradyan ortam; kameranın gördüğü boşlukta düz renk arka plan.
void fill(Doc& d) {
    auto cube = std::make_unique<SceneNode>("Küp", SceneNodeType::Mesh);
    cube->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    cube->material = std::make_shared<DisneyMaterial>(Color3f(0.7f), 0.0f, 0.4f, 0.5f);
    d.graph.root()->addChild(std::move(cube));
    d.lights = {pointLight("Ana", Vec3f(-2.0f, 2.5f, 2.5f), Color3f(1.0f, 0.6f, 0.3f), 12.0f),
                pointLight("Dolgu", Vec3f(2.5f, 2.0f, 2.0f), Color3f(0.3f, 0.5f, 1.0f), 8.0f)};
    d.env.intensity = 0.5f;
    d.env.background.mode = Background::Mode::Color;
    d.env.background.color = Color3f(0.2f, 0.4f, 0.1f);
}

PerspectiveCamera camera() {
    return PerspectiveCamera(Vec3f(0.6f, 1.6f, 3.2f), Vec3f(0.0f, 0.5f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f), 45.0f, 1.0f);
}

RenderSettings settings(int size) {
    RenderSettings rs;
    rs.width = rs.height = size;
    rs.maxBounces = 4;
    rs.filter = PixelFilter{PixelFilterType::Box, 1.0f};
    rs.samplingPattern = SamplingPattern::Sobol;
    return rs;
}

void run(RenderSession& s, const RenderSettings& rs, int spp, bool groups, bool passes = false) {
    SessionConfig c;
    c.targetSpp = spp;
    c.lightGroups = groups;
    c.passes = passes;
    s.begin(std::make_shared<PerspectiveCamera>(camera()), rs, c);
    while (s.advance()) {}
}

double meanOf(const Image& im, int ch) {
    double sum = 0.0;
    for (int y = 0; y < im.height(); ++y)
        for (int x = 0; x < im.width(); ++x) sum += im.getPixel(x, y)[ch];
    return sum / (im.width() * im.height());
}

double maxDiff(const Image& a, const Image& b) {
    double m = 0.0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x)
            for (int c = 0; c < 3; ++c) m = std::max(m, std::abs(static_cast<double>(a.getPixel(x, y)[c]) - b.getPixel(x, y)[c]));
    return m;
}

std::shared_ptr<Scene> mixScene(Doc& d) {
    const LightMixScene m = lightMixScene(d.lights, d.env);
    return buildRenderScene(d.graph, m.lights, m.environment, d.cache, false, false, false, 0.0f, 0.0f, m.groups);
}

/// Karıştırılmış birikim, kazançları ışıklara yazılmış sahnenin görüntüsüne yakınsar.
void expectMixMatchesBaked(const std::string& device, double tol) {
    Doc d;
    fill(d);
    const RenderSettings rs = settings(32);
    std::string err;
    auto dev = createDevice(device, &err);
    ASSERT_NE(dev, nullptr) << err;

    dev->setScene(mixScene(d));
    RenderSession live(*dev);
    run(live, rs, 256, true);
    ASSERT_NE(live.passes(), nullptr);
    EXPECT_TRUE(live.passes()->groupsOnly);
    EXPECT_EQ(live.passes()->depth.width(), 0); // yalnız ışık grupları birikir
    const Image neutral = live.resolve();

    d.lights[0].mixGain = 0.25f;
    d.lights[1].mixGain = 3.0f;
    d.lights[1].mixTint = Color3f(1.0f, 0.2f, 0.5f);
    d.env.mixGain = 0.0f;
    live.setGroupGains(lightMixGains(lightMixChannels(d.lights, d.env), d.lights, d.env));
    const Image mixed = live.resolve();
    EXPECT_GT(maxDiff(neutral, mixed), 0.05);

    // Aynı belge karışımsız yoldan (son render, CLI): kazançlar ışıkta çarpan.
    dev->setScene(buildRenderScene(d.graph, d.lights, d.env, d.cache, false));
    RenderSession baked(*dev);
    run(baked, rs, 256, false);
    const Image ref = baked.resolve();
    for (int c = 0; c < 3; ++c) EXPECT_NEAR(meanOf(mixed, c) / meanOf(ref, c), 1.0, tol) << "kanal " << c;

    // Köşe pikseli boş arka plandır: ortam kısılınca kararmaz.
    const Color3f corner = mixed.getPixel(0, 0);
    EXPECT_NEAR(corner.r, 0.2f, 1e-3f);
    EXPECT_NEAR(corner.g, 0.4f, 1e-3f);
    EXPECT_NEAR(corner.b, 0.1f, 1e-3f);
}

bool hasVulkan() {
    for (const DeviceInfo& i : enumerateDevices())
        if (i.kind == DeviceKind::Vulkan && i.usable) return true;
    return false;
}

} // namespace

TEST(LightMix, ChannelsFollowDocument) {
    EnvironmentDesc env;
    std::vector<LightDesc> l = {pointLight("A", Vec3f(0.0f), Color3f(1.0f), 1.0f), pointLight("B", Vec3f(0.0f), Color3f(1.0f), 1.0f, "Arka"),
                                pointLight("C", Vec3f(0.0f), Color3f(1.0f), 0.0f), pointLight("D", Vec3f(0.0f), Color3f(1.0f), 1.0f, "Arka"),
                                pointLight("A", Vec3f(0.0f), Color3f(1.0f), 1.0f)};
    auto ch = lightMixChannels(l, env);
    ASSERT_EQ(ch.size(), 4u); // ortam, A, Arka (B + D), ikinci A; şiddeti 0 olan C yok
    EXPECT_TRUE(ch[0].environment);
    EXPECT_EQ(ch[1].name, "A");
    EXPECT_EQ(ch[2].name, "Arka");
    EXPECT_EQ(ch[2].lights, (std::vector<int>{1, 3}));
    EXPECT_NE(ch[1].group, ch[3].group); // aynı adlı iki ışık karışmaz

    setLightMixGain(ch[2], 2.0f, l, env);
    EXPECT_FLOAT_EQ(l[1].mixGain, 2.0f);
    EXPECT_FLOAT_EQ(l[3].mixGain, 2.0f);
    EXPECT_FLOAT_EQ(l[0].mixGain, 1.0f);

    env.intensity = 0.0f;
    EXPECT_FALSE(lightMixChannels(l, env).front().environment);

    // Sınırı aşan ışıklar son kanalda toplanır, hiçbiri kaybolmaz.
    std::vector<LightDesc> many(40, pointLight("X", Vec3f(0.0f), Color3f(1.0f), 1.0f));
    env.intensity = 1.0f;
    ch = lightMixChannels(many, env);
    ASSERT_EQ(ch.size(), static_cast<size_t>(kMaxLightMixChannels));
    size_t total = 0;
    for (const auto& c : ch) total += c.lights.size();
    EXPECT_EQ(total, many.size());
    EXPECT_EQ(lightMixScene(many, env).groups.size(), 16u);
}

TEST(LightMix, GainsSoloAndBake) {
    Doc d;
    fill(d);
    d.lights[0].temperatureK = 3200.0f;
    d.lights[0].mixGain = 0.5f;
    d.lights[0].mixTint = Color3f(0.2f, 1.0f, 0.4f);
    d.lights[1].mixGain = 0.0f;
    d.env.mixGain = 3.0f;
    const auto ch = lightMixChannels(d.lights, d.env);
    auto g = lightMixGains(ch, d.lights, d.env);
    ASSERT_EQ(g.size(), 4u);
    EXPECT_FLOAT_EQ(g[0].r, 1.0f); // ışığı bilinmeyen katkı değişmez
    EXPECT_FLOAT_EQ(g[1].r, 3.0f);
    EXPECT_FLOAT_EQ(g[2].g, 0.5f);
    EXPECT_FLOAT_EQ(g[3].r, 0.0f);
    g = lightMixGains(ch, d.lights, d.env, 2);
    EXPECT_FLOAT_EQ(g[0].r, 0.0f);
    EXPECT_FLOAT_EQ(g[1].r, 0.0f);
    EXPECT_FLOAT_EQ(g[3].r, 1.0f); // kapalı ışığın solosu onu gösterir

    const Color3f before = lightEmission(d.lights[0]);
    const float dimmed = d.lights[1].intensity;
    EXPECT_TRUE(lightMixActive(d.lights, d.env));
    bakeLightMix(d.lights, d.env);
    EXPECT_FALSE(lightMixActive(d.lights, d.env));
    const Color3f after = lightEmission(d.lights[0]);
    for (int c = 0; c < 3; ++c) EXPECT_NEAR(after[c], before[c], 1e-4f);
    EXPECT_FALSE(d.lights[1].enabled);
    EXPECT_FLOAT_EQ(d.lights[1].intensity, dimmed);
    EXPECT_FLOAT_EQ(d.env.intensity, 1.5f);
}

TEST(LightMix, NeutralGainsLeaveBeautyUntouched) {
    Doc d;
    fill(d);
    auto dev = createDevice("cpu");
    dev->setScene(mixScene(d));
    RenderSession s(*dev);
    run(s, settings(24), 8, true);
    const Image beauty = s.film().resolve();
    s.setGroupGains(lightMixGains(lightMixChannels(d.lights, d.env), d.lights, d.env));
    EXPECT_EQ(maxDiff(beauty, s.resolve()), 0.0);
    // Bütün kanallar (ışığı bilinmeyen dahil) kapanınca siyah: gruplar beauty'yi tam paylaşır.
    s.setGroupGains(std::vector<Color3f>(4, Color3f(0.0f)));
    const Image black = s.resolve();
    EXPECT_LT(maxDiff(black, Image(24, 24)), 1e-4);
}

TEST(LightMix, MatchesBakedLightsOnCpu) { expectMixMatchesBaked("cpu", 0.02); }

TEST(LightMix, SurvivesProjectRoundTripAndUsdExport) {
    Doc d;
    fill(d);
    ProjectData data;
    data.lights = d.lights;
    data.environment = d.env;
    // Karışımsız projede alan yazılmaz (eski sürümlerin dosyası değişmez).
    EXPECT_EQ(projectJsonText(d.graph, data, ".").find("mixGain"), std::string::npos);
    data.lights[0].mixGain = 0.5f;
    data.lights[1].mixTint = Color3f(0.1f, 0.2f, 0.3f);
    data.environment.mixGain = 2.0f;
    SceneGraph g2;
    ProjectData back;
    std::string err;
    ASSERT_TRUE(loadProjectJson(projectJsonText(d.graph, data, "."), ".", g2, back, &err)) << err;
    EXPECT_FLOAT_EQ(back.lights[0].mixGain, 0.5f);
    EXPECT_FLOAT_EQ(back.lights[1].mixTint.b, 0.3f);
    EXPECT_FLOAT_EQ(back.environment.mixGain, 2.0f);

    // USD'de karışım kavramı yok: dosyaya ışıklara işlenmiş değerler yazılır.
    ProjectData baked = data;
    bakeLightMix(baked.lights, baked.environment);
    EXPECT_EQ(exportSceneToUsdaText(d.graph, data, UsdExportOptions{}), exportSceneToUsdaText(d.graph, baked, UsdExportOptions{}));
}

TEST(LightMixVulkan, MatchesBakedLightsOnGpu) {
    if (!hasVulkan()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";
    expectMixMatchesBaked("vulkan:0", 0.02);
}

TEST(LightMixVulkan, GroupsOnlyEqualsFullPasses) {
    if (!hasVulkan()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";
    Doc d;
    fill(d);
    auto dev = createDevice("vulkan:0");
    ASSERT_NE(dev, nullptr);
    dev->setScene(mixScene(d));
    for (const GpuMode mode : {GpuMode::Wavefront, GpuMode::RayQuery, GpuMode::Megakernel}) {
        RenderSettings rs = settings(24);
        rs.gpuMode = mode;
        RenderSession only(*dev), full(*dev);
        run(only, rs, 8, true);
        run(full, rs, 8, false, true);
        ASSERT_EQ(only.passes()->lightGroups.size(), 4u);
        ASSERT_EQ(full.passes()->lightGroups.size(), 4u);
        EXPECT_LT(maxDiff(only.resolve(), full.resolve()), 1e-5) << static_cast<int>(mode);
        Image sum(24, 24);
        for (size_t g = 0; g < 4; ++g) {
            const Image a = only.passes()->lightGroups[g].second.resolve(), b = full.passes()->lightGroups[g].second.resolve();
            EXPECT_LT(maxDiff(a, b), 1e-5) << static_cast<int>(mode) << " grup " << g;
            for (int y = 0; y < 24; ++y)
                for (int x = 0; x < 24; ++x) sum.setPixel(x, y, sum.getPixel(x, y) + a.getPixel(x, y));
        }
        EXPECT_LT(maxDiff(sum, only.resolve()), 1e-3) << static_cast<int>(mode);
    }
}

TEST(LightMixVulkan, HybridAccumulatesGroups) {
    if (!hasVulkan()) GTEST_SKIP() << "Vulkan cihazı bulunamadı";
    expectMixMatchesBaked("hybrid", 0.02);
}
