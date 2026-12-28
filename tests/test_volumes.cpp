// Heterojen hacim testleri (OpenVDB/NanoVDB, src/volumes): trilineer örnekleme, analitik
// geçirgenlik (sabit ve rampa yoğunluk, döndürülmüş/ölçeklenmiş ızgara), delta izlemenin
// çarpışma dağılımı, emisyon integrali (soğurucu ve sönümsüz), üst üste binen hacimler, kara
// cisim rengi, .vdb yazma/okuma (karolar dahil), yol izleyicide beyaz fırın (NEE + faz MIS),
// içe aktarma → proje kaydı → yükleme ve hacimli sahnenin GPU isteğinin CPU'ya yönlendirilmesi.

#include <gtest/gtest.h>
#include "engine/render_device.h"
#include "engine/scene.h"
#include "geometry/hair_curves.h"
#include "geometry/sphere.h"
#include "scene/model_import.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"
#include "integrators/path_tracer.h"
#include "lights/environment_light.h"
#include "lights/point_light.h"
#include "materials/dielectric.h"
#include "samplers/independent_sampler.h"
#include "volumes/grid_volume.h"
#include "volumes/vdb_file.h"
#include "volumes/volume_set.h"

#include <cmath>
#include <filesystem>
#include <memory>
#include <vector>

using namespace photon;

namespace {

/// n³ sabit değerli yoğun ızgara, voksel boyu h, (0,0,0) vokseli orijinde.
std::shared_ptr<VolumeAsset> constantAsset(int n, float h, float value = 1.0f, const std::string& name = "density") {
    auto asset = std::make_shared<VolumeAsset>();
    asset->grids.push_back(makeDenseGrid(name, n, n, n, std::vector<float>(static_cast<size_t>(n) * n * n, value),
                                         Transform::scale(Vec3f(h))));
    return asset;
}

/// Sabit ızgarada eksen boyunca optik derinlik: trilineer şapka fonksiyonlarının integrali
/// voksel başına 1 → τ = density · n · h (iki uçtaki birer voksellik rampalar dahil).
float slabDepth(int n, float h, float density) { return density * static_cast<float>(n) * h; }

/// Hacmi x ekseni boyunca, ortadan geçen ışın.
struct AxisRay {
    Vec3f o, d;
    float tMax;
};
AxisRay throughCenter(int n, float h) {
    const float mid = 0.5f * static_cast<float>(n - 1) * h;
    return {Vec3f(-5.0f, mid, mid), Vec3f(1.0f, 0.0f, 0.0f), 100.0f};
}

std::shared_ptr<EnvironmentLight> whiteFurnace() {
    return std::make_shared<EnvironmentLight>(nullptr, 0.0f, 2.0f); // görüntüsüz: 0.5 · yoğunluk = 1
}

/// Etkin karolu ızgara (writeVdb'nin fill yolunu ve NanoVDB karo dolaşımını sınar): 16³'lük
/// sabit kutu tek bir kutu olarak verilir.
class TileGrid final : public VolumeGrid {
public:
    TileGrid() {
        m_name = "density";
        m_activeBox.lo[0] = m_activeBox.lo[1] = m_activeBox.lo[2] = 0;
        m_activeBox.hi[0] = m_activeBox.hi[1] = m_activeBox.hi[2] = 15;
        m_minValue = m_maxValue = 2.0f;
        m_indexToObject = Transform::scale(Vec3f(0.1f));
    }
    float sample(const Vec3f& p) const override {
        auto w = [](float x) { return std::clamp(std::min(x + 1.0f, 16.0f - x), 0.0f, 1.0f); };
        return 2.0f * w(p.x) * w(p.y) * w(p.z);
    }
    void forEachActive(const std::function<void(const IndexBox&, float)>& fn) const override { fn(m_activeBox, 2.0f); }
    size_t memoryBytes() const override { return 0; }
};

} // namespace

TEST(VolumeGrid, DenseTrilinear) {
    std::vector<float> v = {0, 1, 2, 3, 4, 5, 6, 7}; // 2×2×2
    auto g = makeDenseGrid("d", 2, 2, 2, v);
    ASSERT_TRUE(g);
    EXPECT_FLOAT_EQ(g->sample(Vec3f(0, 0, 0)), 0.0f);
    EXPECT_FLOAT_EQ(g->sample(Vec3f(1, 1, 1)), 7.0f);
    EXPECT_FLOAT_EQ(g->sample(Vec3f(0.5f, 0.5f, 0.5f)), 3.5f);
    EXPECT_FLOAT_EQ(g->sample(Vec3f(1, 0, 0)), 1.0f);
    EXPECT_FLOAT_EQ(g->sample(Vec3f(-1.0f, 0, 0)), 0.0f); // dışarısı 0
    EXPECT_NEAR(g->sample(Vec3f(-0.5f, 0, 0)), 0.0f, 1e-6f);
    EXPECT_NEAR(g->sample(Vec3f(1.5f, 1, 1)), 3.5f, 1e-6f); // 7 → 0 rampasının ortası
}

TEST(GridVolume, ConstantSlabTransmittance) {
    const int n = 8;
    const float h = 0.25f;
    VolumeParams p;
    p.density = 0.5f;
    GridVolume vol(constantAsset(n, h), p, Transform());
    ASSERT_TRUE(vol.valid());
    const AxisRay r = throughCenter(n, h);
    const double expected = std::exp(-slabDepth(n, h, p.density)); // e^-1
    RNG rng(7);
    const int N = 40000;
    double ratio = 0.0, survive = 0.0;
    for (int i = 0; i < N; ++i) {
        ratio += vol.transmittance(r.o, r.d, r.tMax, rng);
        survive += vol.sampleCollision(r.o, r.d, r.tMax, rng) >= r.tMax ? 1.0 : 0.0;
    }
    EXPECT_NEAR(ratio / N, expected, 0.01);
    EXPECT_NEAR(survive / N, expected, 0.01);
    EXPECT_NEAR(vol.sigmaT(Vec3f(1.0f, 1.0f, 1.0f)), 0.5f, 1e-6f);
}

TEST(GridVolume, RampInTransformedGrid) {
    // x boyunca 0..1 rampa; ızgara 2× ölçekli, 30° döndürülmüş ve ötelenmiş bir düğümde.
    const int n = 10;
    std::vector<float> v(static_cast<size_t>(n) * n * n);
    double sum = 0.0;
    for (int z = 0; z < n; ++z)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) v[static_cast<size_t>(x + n * (y + n * z))] = static_cast<float>(x) / (n - 1);
    for (int x = 0; x < n; ++x) sum += static_cast<double>(x) / (n - 1);
    auto asset = std::make_shared<VolumeAsset>();
    const float h = 0.1f;
    asset->grids.push_back(makeDenseGrid("density", n, n, n, v, Transform::scale(Vec3f(h))));
    const Transform node = Transform::translate(Vec3f(1, 2, 3)) * Transform::rotateY(0.5235988f) * Transform::scale(Vec3f(2.0f));
    VolumeParams p;
    p.density = 1.5f;
    GridVolume vol(asset, p, node);
    ASSERT_TRUE(vol.valid());
    // Nesne uzayında x ekseni boyunca, ızgaranın ortasından geçen ışın → dünyaya.
    const float mid = 0.5f * (n - 1) * h;
    const Vec3f o = node.transformPoint(Vec3f(-1.0f, mid, mid));
    const Vec3f e = node.transformPoint(Vec3f(2.0f, mid, mid));
    const Vec3f d = (e - o).normalized();
    const double tau = p.density * h * 2.0 * sum; // dünya uzunluğu ölçekle 2×
    RNG rng(19);
    const int N = 40000;
    double T = 0.0;
    for (int i = 0; i < N; ++i) T += vol.transmittance(o, d, 100.0f, rng);
    EXPECT_NEAR(T / N, std::exp(-tau), 0.01);
    EXPECT_GT(vol.majorantCells(), 0);
}

TEST(GridVolume, CollisionDistributionIsExponential) {
    const int n = 16;
    const float h = 0.125f; // 2 birim kalınlık
    VolumeParams p;
    p.density = 1.0f;
    GridVolume vol(constantAsset(n, h), p, Transform());
    const AxisRay r = throughCenter(n, h);
    // Sabit bölge x ∈ [0, (n−1)h]; ilk çarpışmanın oradaki konumu: P(x < a | ...) üstel.
    RNG rng(5);
    const int N = 60000;
    int beforeMid = 0, inside = 0;
    const float x0 = 0.0f, xMid = 0.5f * (n - 1) * h, x1 = (n - 1) * h;
    for (int i = 0; i < N; ++i) {
        const float t = vol.sampleCollision(r.o, r.d, r.tMax, rng);
        if (t >= r.tMax) continue;
        const float x = r.o.x + t;
        if (x < x0 || x > x1) continue;
        ++inside;
        if (x < xMid) ++beforeMid;
    }
    // Sabit bölgede koşullu dağılım: kesik üstel, P(x < mid | x ∈ [x0, x1]).
    const double a = 1.0 - std::exp(-(xMid - x0)), b = 1.0 - std::exp(-(x1 - x0));
    EXPECT_NEAR(static_cast<double>(beforeMid) / inside, a / b, 0.01);
}

TEST(GridVolume, EmissionIntegral) {
    const int n = 8;
    const float h = 0.25f;
    const AxisRay r = throughCenter(n, h);
    const int N = 40000;
    // Soğurucu + yayan (ε = s·v, σt = d·v): L = (ε/σt)(1 − e^{−τ}), τ = σt·n·h.
    {
        VolumeParams p;
        p.density = 1.0f;
        p.albedo = Color3f(0.0f);
        p.emissionStrength = 2.0f;
        p.emissionColor = Color3f(1.0f, 0.5f, 0.25f);
        auto vol = std::make_shared<GridVolume>(constantAsset(n, h), p, Transform());
        VolumeSet set;
        set.add(vol);
        double sum = 0.0;
        for (int i = 0; i < N; ++i) {
            Color3f e(0.0f);
            set.sample(r.o, r.d, r.tMax, static_cast<uint64_t>(i) * 7919u + 1u, &e);
            sum += e.r;
        }
        const double tau = slabDepth(n, h, p.density);
        EXPECT_NEAR(sum / N, 2.0 * (1.0 - std::exp(-tau)), 0.02);
    }
    // Sönümsüz alev (yoğunluk 0, emisyon ızgarası): L = ε · (n·h), deneme noktaları taban σ̄'dan.
    {
        auto asset = constantAsset(n, h, 1.0f, "flame");
        VolumeParams p;
        p.densityGrid.clear();
        p.emissionGrid = "flame";
        p.emissionStrength = 3.0f;
        auto vol = std::make_shared<GridVolume>(asset, p, Transform());
        ASSERT_TRUE(vol->valid());
        ASSERT_TRUE(vol->emissive());
        VolumeSet set;
        set.add(vol);
        double sum = 0.0;
        for (int i = 0; i < N; ++i) {
            Color3f e(0.0f);
            const VolumeSet::Hit hit = set.sample(r.o, r.d, r.tMax, static_cast<uint64_t>(i) * 104729u + 3u, &e);
            EXPECT_EQ(hit.volume, nullptr);
            sum += e.g;
        }
        EXPECT_NEAR(sum / N, 3.0 * n * h, 0.03 * 3.0 * n * h);
    }
}

TEST(GridVolume, OverlappingVolumesAdd) {
    const int n = 8;
    const float h = 0.25f;
    VolumeParams p;
    p.density = 0.5f;
    p.albedo = Color3f(0.0f);
    p.emissionStrength = 1.0f;
    VolumeSet set;
    set.add(std::make_shared<GridVolume>(constantAsset(n, h), p, Transform()));
    set.add(std::make_shared<GridVolume>(constantAsset(n, h), p, Transform()));
    const AxisRay r = throughCenter(n, h);
    const int N = 40000;
    const double tau2 = 2.0 * slabDepth(n, h, p.density);
    double T = 0.0, survive = 0.0, L = 0.0;
    for (int i = 0; i < N; ++i) {
        T += set.transmittance(r.o, r.d, r.tMax, static_cast<uint64_t>(i) + 11u);
        Color3f e(0.0f);
        survive += set.sample(r.o, r.d, r.tMax, static_cast<uint64_t>(i) * 31u + 5u, &e).volume ? 0.0 : 1.0;
        L += e.r;
    }
    EXPECT_NEAR(T / N, std::exp(-tau2), 0.01);
    EXPECT_NEAR(survive / N, std::exp(-tau2), 0.01);
    // İki hacim: ε toplamı 2·s·v, σt toplamı 2·d·v → L = (s/d)(1 − e^{−2τ}).
    EXPECT_NEAR(L / N, (1.0 / 0.5) * (1.0 - std::exp(-tau2)), 0.02);
}

TEST(GridVolume, BlackbodyColor) {
    for (float T : {1000.0f, 1500.0f, 3000.0f, 6500.0f, 12000.0f}) {
        const Color3f c = blackbodyColor(T);
        EXPECT_NEAR(c.luminance(), 1.0f, 1e-3f) << T;
        EXPECT_GE(c.r, 0.0f);
        EXPECT_GE(c.g, 0.0f);
        EXPECT_GE(c.b, 0.0f);
    }
    const Color3f fire = blackbodyColor(1500.0f);
    EXPECT_GT(fire.r, fire.g);
    EXPECT_GT(fire.g, fire.b);
    const Color3f d65 = blackbodyColor(6500.0f); // D65'e yakın: neredeyse beyaz
    EXPECT_NEAR(d65.r, 1.0f, 0.12f);
    EXPECT_NEAR(d65.g, 1.0f, 0.12f);
    EXPECT_NEAR(d65.b, 1.0f, 0.2f);
    const Color3f hot = blackbodyColor(12000.0f);
    EXPECT_GT(hot.b, hot.r);
}

TEST(GridVolume, DefaultParamsFromGridNames) {
    VolumeAsset a;
    a.grids.push_back(makeDenseGrid("density", 2, 2, 2, std::vector<float>(8, 1.0f)));
    a.grids.push_back(makeDenseGrid("temperature", 2, 2, 2, std::vector<float>(8, 1.0f)));
    a.grids.push_back(makeDenseGrid("flames", 2, 2, 2, std::vector<float>(8, 1.0f)));
    const VolumeParams p = defaultVolumeParams(a);
    EXPECT_EQ(p.densityGrid, "density");
    EXPECT_EQ(p.temperatureGrid, "temperature");
    EXPECT_EQ(p.emissionGrid, "flames");
    EXPECT_GT(p.blackbodyIntensity, 0.0f);

    VolumeAsset smoke;
    smoke.grids.push_back(makeDenseGrid("smoke", 2, 2, 2, std::vector<float>(8, 1.0f)));
    EXPECT_EQ(defaultVolumeParams(smoke).densityGrid, "smoke");
}

TEST(GridVolume, BlackbodyEmissionMatchesStefanBoltzmann) {
    // Sıcaklık 1.5 → T = 1500 K; ε = B̂(T) · σ·10⁻⁶/π · T⁴ (Cycles ölçeği).
    auto asset = constantAsset(4, 0.5f, 1.5f, "temperature");
    VolumeParams p;
    p.densityGrid.clear();
    p.temperatureGrid = "temperature";
    p.blackbodyIntensity = 1.0f;
    GridVolume vol(asset, p, Transform());
    ASSERT_TRUE(vol.emissive());
    const Color3f e = vol.emission(Vec3f(0.75f, 0.75f, 0.75f));
    const double T = 1500.0;
    const double expected = 5.670373e-8 * 1e-6 / 3.14159265358979 * T * T * T * T;
    EXPECT_NEAR(e.luminance(), expected, expected * 1e-3);
}

TEST(VdbFile, RoundTripAndTiles) {
    if (!vdbSupported()) GTEST_SKIP() << "built without OpenVDB";
    const auto dir = std::filesystem::temp_directory_path() / "photon_vdb_test";
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "roundtrip.vdb").string();

    // Yoğun rampa ızgarası + karolu ızgara (ayrı adlarla).
    const int n = 6;
    std::vector<float> v(static_cast<size_t>(n) * n * n);
    for (size_t i = 0; i < v.size(); ++i) v[i] = static_cast<float>(i % 7) * 0.25f;
    auto ramp = makeDenseGrid("ramp", n, n, n, v, Transform::translate(Vec3f(0.5f, 0, 0)) * Transform::scale(Vec3f(0.2f)));
    TileGrid tiles;
    std::string err;
    ASSERT_TRUE(writeVdb(path, {ramp.get(), &tiles}, &err)) << err;

    std::vector<std::string> warnings;
    auto asset = loadVdb(path, &err, &warnings);
    ASSERT_TRUE(asset) << err;
    ASSERT_EQ(asset->grids.size(), 2u);
    const VolumeGrid* r = asset->find("ramp");
    const VolumeGrid* t = asset->find("density");
    ASSERT_TRUE(r && t);
    EXPECT_EQ(r->activeBox().lo[0], 0);
    EXPECT_EQ(r->activeBox().hi[2], n - 1);
    for (const Vec3f& q : {Vec3f(0, 0, 0), Vec3f(1.5f, 2.25f, 3.0f), Vec3f(4.9f, 0.1f, 5.0f), Vec3f(-0.5f, 1, 1)})
        EXPECT_NEAR(r->sample(q), ramp->sample(q), 1e-5f);
    // Dönüşüm korunur.
    const Vec3f w = r->indexToObject().transformPoint(Vec3f(1, 2, 3));
    EXPECT_NEAR(w.x, 0.5f + 0.2f, 1e-5f);
    EXPECT_NEAR(w.y, 0.4f, 1e-5f);
    EXPECT_NEAR(w.z, 0.6f, 1e-5f);
    // Karo: içi 2, dolaşımda en az bir kutu 16³'ü kapsar, majorant doğru → geçirgenlik analitik.
    EXPECT_NEAR(t->sample(Vec3f(7.3f, 8.1f, 2.0f)), 2.0f, 1e-6f);
    size_t voxels = 0;
    t->forEachActive([&](const IndexBox& b, float val) {
        EXPECT_NEAR(val, 2.0f, 1e-6f);
        voxels += static_cast<size_t>(b.hi[0] - b.lo[0] + 1) * (b.hi[1] - b.lo[1] + 1) * (b.hi[2] - b.lo[2] + 1);
    });
    EXPECT_EQ(voxels, 16u * 16u * 16u);
    VolumeParams p;
    p.density = 0.25f;
    GridVolume vol(asset, p, Transform());
    RNG rng(3);
    double T = 0.0;
    const int N = 20000;
    for (int i = 0; i < N; ++i) T += vol.transmittance(Vec3f(-1.0f, 0.75f, 0.75f), Vec3f(1, 0, 0), 10.0f, rng);
    EXPECT_NEAR(T / N, std::exp(-0.25 * 2.0 * 16 * 0.1), 0.01);
    std::filesystem::remove_all(dir);
}

TEST(VdbFile, MissingFileReportsError) {
    std::string err;
    EXPECT_FALSE(loadVdb("/nonexistent/smoke.vdb", &err));
    EXPECT_FALSE(err.empty());
}

TEST(VolumeIntegrator, WhiteFurnaceConservesEnergy) {
    // Beyaz ortamda albedo 1 hacim: her yönden radyans 1 kalmalı (NEE + faz MIS + RR yansız).
    for (float g : {0.0f, 0.6f}) {
        Scene scene;
        VolumeParams p;
        p.density = 3.0f;
        p.albedo = Color3f(1.0f);
        p.anisotropy = g;
        scene.addVolume(std::make_shared<GridVolume>(constantAsset(10, 0.1f), p, Transform()));
        scene.setEnvironment(whiteFurnace());
        scene.buildAccelerator();
        ASSERT_TRUE(scene.hasVolumes());
        PathTracer pt(256, 8);
        IndependentSampler sampler(17);
        const Ray ray(Vec3f(-3.0f, 0.45f, 0.45f), Vec3f(1, 0, 0));
        Color3f sum(0.0f);
        const int N = 20000;
        for (int i = 0; i < N; ++i) sum += pt.Li(ray, scene, sampler);
        const Color3f avg = sum / static_cast<float>(N);
        EXPECT_NEAR(avg.r, 1.0f, 0.02f) << "g=" << g;
        EXPECT_NEAR(avg.b, 1.0f, 0.02f) << "g=" << g;
    }
}

TEST(VolumeIntegrator, AbsorbingVolumeAttenuatesBackground) {
    // Albedo 0: kamera ışını ortamı e^{−τ} ile görür (saçılma yok, yalnız soğurma).
    Scene scene;
    VolumeParams p;
    p.density = 1.0f;
    p.albedo = Color3f(0.0f);
    scene.addVolume(std::make_shared<GridVolume>(constantAsset(8, 0.25f), p, Transform()));
    scene.setEnvironment(whiteFurnace());
    scene.buildAccelerator();
    PathTracer pt(8, 3);
    IndependentSampler sampler(23);
    const Ray ray(Vec3f(-3.0f, 0.875f, 0.875f), Vec3f(1, 0, 0));
    Color3f sum(0.0f);
    const int N = 20000;
    for (int i = 0; i < N; ++i) sum += pt.Li(ray, scene, sampler);
    EXPECT_NEAR(sum.g / N, std::exp(-2.0f), 0.01f);
}

// .vdb içe aktarma (birim ve Z yukarı düğümün dönüşümünde, ayarlar ızgara adlarından), ayarların
// projeye yazılıp aynen geri okunması ve aynı dosyanın bellekte paylaşılması.
TEST(VolumeScene, ImportSaveLoadRoundTrip) {
    if (!vdbSupported()) GTEST_SKIP() << "built without OpenVDB";
    const auto dir = std::filesystem::temp_directory_path() / "photon_vdb_scene_test";
    std::filesystem::create_directories(dir);
    const std::string vdb = (dir / "ates.vdb").string();
    const int n = 4;
    const std::vector<float> ones(static_cast<size_t>(n) * n * n, 1.0f);
    auto dens = makeDenseGrid("density", n, n, n, ones, Transform::scale(Vec3f(0.1f)));
    auto temp = makeDenseGrid("temperature", n, n, n, ones, Transform::scale(Vec3f(0.1f)));
    std::string err;
    ASSERT_TRUE(writeVdb(vdb, {dens.get(), temp.get()}, &err)) << err;
    ASSERT_TRUE(isSupportedModelFile(vdb));

    ModelImportOptions opt;
    opt.zUp = true;
    opt.unitMeters = 0.01f; // santimetre
    auto node = importModelFile(vdb, &err, opt);
    ASSERT_TRUE(node) << err;
    ASSERT_EQ(node->type, SceneNodeType::Volume);
    ASSERT_TRUE(node->volume);
    EXPECT_EQ(node->volumeParams.densityGrid, "density");
    EXPECT_EQ(node->volumeParams.temperatureGrid, "temperature");
    EXPECT_FLOAT_EQ(node->volumeParams.blackbodyIntensity, 1.0f);
    // Z yukarı → Y yukarı ve cm → m: nesne uzayında +Z, dünyada +Y; boy 0.01 kat.
    const Vec3f up = node->localTransform.transformVector(Vec3f(0, 0, 1));
    EXPECT_NEAR(up.x, 0.0f, 1e-6f);
    EXPECT_NEAR(up.y, 0.01f, 1e-6f);
    EXPECT_NEAR(up.z, 0.0f, 1e-6f);

    node->volumeParams.density = 3.5f;
    node->volumeParams.albedo = Color3f(0.9f, 0.5f, 0.25f);
    node->volumeParams.anisotropy = -0.3f;
    node->volumeParams.temperatureScale = 1500.0f;
    SceneGraph graph;
    graph.root()->addChild(std::move(node));
    const std::string proj = (dir / "sahne.photon").string();
    ASSERT_TRUE(saveProject(proj, graph, ProjectData{}, &err)) << err;

    SceneGraph loaded;
    ProjectData data;
    ASSERT_TRUE(loadProject(proj, loaded, data, &err)) << err;
    ASSERT_EQ(loaded.root()->children.size(), 1u);
    const SceneNode& v = *loaded.root()->children[0];
    ASSERT_EQ(v.type, SceneNodeType::Volume);
    ASSERT_TRUE(v.volume);
    EXPECT_EQ(v.volume, graph.root()->children[0]->volume) << "aynı .vdb bellekte paylaşılmalı";
    EXPECT_EQ(v.volumeParams.temperatureGrid, "temperature");
    EXPECT_FLOAT_EQ(v.volumeParams.density, 3.5f);
    EXPECT_FLOAT_EQ(v.volumeParams.albedo.g, 0.5f);
    EXPECT_FLOAT_EQ(v.volumeParams.anisotropy, -0.3f);
    EXPECT_FLOAT_EQ(v.volumeParams.temperatureScale, 1500.0f);
    const Vec3f up2 = v.localTransform.transformVector(Vec3f(0, 0, 1));
    EXPECT_NEAR(up2.y, 0.01f, 1e-6f);
    // Derlenen sahnede hacim var ve sınırları dönüşümü izler (4 voksel × 0.1 × 0.01 = 4 mm boy).
    const AABB b = SceneGraph::nodeWorldBounds(v);
    EXPECT_GT(b.pMax.y - b.pMin.y, 0.003f);
    EXPECT_LT(b.pMax.y - b.pMin.y, 0.006f);
    std::filesystem::remove_all(dir);
}

// Hacimli sahneler artık Vulkan GPU'da (F7.22) doğrudan render edilir; yalnızca saç/kürk
// eğrileri (HairCurves) GPU'da desteklenmediği için CPU'ya düşer.
TEST(VolumeScene, GpuRequestFallsBackToCpu) {
    Scene empty;
    EXPECT_EQ(deviceForScene("vulkan:0", &empty), "vulkan:0");
    EXPECT_EQ(deviceForScene("auto", &empty), "auto");
    EXPECT_EQ(deviceForScene("vulkan:0", nullptr), "vulkan:0");

    Scene withVolume;
    withVolume.addVolume(std::make_shared<GridVolume>(constantAsset(4, 0.25f), VolumeParams{}, Transform()));
    ASSERT_TRUE(withVolume.hasVolumes());
    std::string note;
    EXPECT_EQ(deviceForScene("vulkan:0", &withVolume, &note), "vulkan:0");
    EXPECT_TRUE(note.empty());
    EXPECT_EQ(deviceForScene("hybrid", &withVolume), "hybrid");
    EXPECT_EQ(deviceForScene("auto", &withVolume), "auto");
    EXPECT_EQ(deviceForScene("cpu", &withVolume, &note), "cpu");
    EXPECT_TRUE(note.empty());

    Scene withHair;
    auto hair = std::make_shared<HairCurves>(nullptr);
    hair->addStrand({Vec3f(0, 0, 0), Vec3f(0, 1, 0)}, 0.01f, 0.005f);
    hair->build();
    withHair.addShape(hair);
    ASSERT_TRUE(withHair.hasHair());
    note.clear();
    EXPECT_EQ(deviceForScene("vulkan:0", &withHair, &note), "cpu");
    EXPECT_FALSE(note.empty());
    EXPECT_EQ(deviceForScene("hybrid", &withHair), "cpu");
    EXPECT_EQ(deviceForScene("auto", &withHair), "cpu");
    note.clear();
    EXPECT_EQ(deviceForScene("cpu", &withHair, &note), "cpu");
    EXPECT_TRUE(note.empty());

    // Gölge yakalayıcı, renkli cam ve dispersiyon ekran kartında izlenir (VulkanProduct testleri).
    note.clear();
    Scene product;
    auto tinted = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
    tinted->setAbsorption(Color3f(0.5f, 0.1f, 0.1f), 0.2f);
    tinted->setAbbe(30.0f);
    product.retainMaterial(tinted);
    auto ball = std::make_shared<Sphere>(Vec3f(0, 0, 0), 1.0f, tinted.get());
    product.addShape(ball);
    product.setShadowCatcher(ball.get());
    EXPECT_EQ(deviceForScene("vulkan:0", &product, &note), "vulkan:0") << note;
    EXPECT_TRUE(note.empty());

    // Duman/bulutla birlikte cam içi ortam ve sütlü camın içindeki nokta ışık: sessizce yanlış
    // görüntü yerine CPU.
    product.addVolume(std::make_shared<GridVolume>(constantAsset(4, 0.25f), VolumeParams{}, Transform()));
    EXPECT_EQ(deviceForScene("vulkan:0", &product, &note), "cpu");
    EXPECT_FALSE(note.empty());
    auto lampScene = [&](const Vec3f& lamp) {
        auto s = std::make_shared<Scene>();
        auto milky = std::make_shared<Dielectric>(1.5f, Color3f(1.0f), 0.0f);
        milky->setScattering(2.0f, Color3f(0.9f), 0.0f);
        s->retainMaterial(milky);
        s->addShape(std::make_shared<Sphere>(Vec3f(0, 0, 0), 1.0f, milky.get()));
        s->addLight(std::make_shared<PointLight>(lamp, Color3f(1.0f)));
        return s;
    };
    EXPECT_EQ(deviceForScene("vulkan:0", lampScene(Vec3f(0, 0, 0)).get()), "cpu");
    EXPECT_EQ(deviceForScene("vulkan:0", lampScene(Vec3f(0, 3, 0)).get()), "vulkan:0");
}
