// BlueNoiseSampler testleri (Ahmed & Wonka 2020 sıralaması): [0,1) aralığı ve determinizm,
// piksel başına ağ (tabakalanma) özelliği, komşu piksel bloklarının birlikte ağ oluşturması,
// yansızlık, bütçe dolunca piksel başına Owen-Sobol'a geçiş ve asıl iddia: 1 örnekte hatanın
// düşük frekanslı enerjisi beyaz gürültülü Sobol'ünkinden belirgin küçüktür (mavi gürültü).
// Sonunda render düzeyinde F2.9: görüntü iş parçacığı sayısından bit bit bağımsızdır.

#include <gtest/gtest.h>
#include "camera/perspective_camera.h"
#include "engine/renderer.h"
#include "engine/scene.h"
#include "geometry/mesh.h"
#include "geometry/sphere.h"
#include "lights/area_light.h"
#include "lights/environment_light.h"
#include "materials/disney.h"
#include "materials/lambertian.h"
#include "samplers/blue_noise_sampler.h"
#include "samplers/sobol_sampler.h"

#include <cmath>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

using namespace photon;

namespace {

/// (0, m, 2)-ağı mı: 2^m noktanın her temel aralığında (2^a × 2^(m−a) ızgarasının her hücresinde)
/// tam bir nokta var mı?
bool isNet(const std::vector<Vec2f>& pts, int m) {
    if (static_cast<int>(pts.size()) != (1 << m)) return false;
    for (int a = 0; a <= m; ++a) {
        const int nx = 1 << a, ny = 1 << (m - a);
        std::vector<uint8_t> cell(static_cast<size_t>(nx) * ny, 0);
        for (const Vec2f& p : pts) {
            const int cx = std::min(nx - 1, static_cast<int>(p.x * static_cast<float>(nx)));
            const int cy = std::min(ny - 1, static_cast<int>(p.y * static_cast<float>(ny)));
            uint8_t& c = cell[static_cast<size_t>(cy) * nx + cx];
            if (c) return false;
            c = 1;
        }
    }
    return true;
}

Vec2f sampleAt(Sampler& s, int x, int y, int index, int dim) {
    s.startPixel(x, y);
    s.startSample(index);
    for (int d = 0; d < dim; ++d) (void)s.get2D();
    return s.get2D();
}

/// 1 örnekle tahmin edilen bir integralin hata görüntüsünün düşük frekanslı enerjisi: hata
/// 5×5 kutu filtresinden geçirilir ve varyansı alınır. Beyaz gürültüde bu σ²/25'tir; mavi
/// gürültüde komşu hatalar birbirini götürdüğü için çok daha küçüktür.
double lowFrequencyErrorEnergy(Sampler& s, int res, int dim, const std::function<float(Vec2f)>& f, double mean) {
    std::vector<double> err(static_cast<size_t>(res) * res);
    for (int y = 0; y < res; ++y)
        for (int x = 0; x < res; ++x)
            err[static_cast<size_t>(y) * res + x] = static_cast<double>(f(sampleAt(s, x, y, 0, dim))) - mean;
    const int r = 2;
    double sum2 = 0.0;
    int n = 0;
    for (int y = r; y < res - r; ++y)
        for (int x = r; x < res - r; ++x) {
            double a = 0.0;
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) a += err[static_cast<size_t>(y + dy) * res + (x + dx)];
            a /= static_cast<double>((2 * r + 1) * (2 * r + 1));
            sum2 += a * a;
            ++n;
        }
    return sum2 / n;
}

} // namespace

TEST(BlueNoiseSampler, ValuesInHalfOpenUnitIntervalAndDeterministic) {
    BlueNoiseSampler a(16, 64, 48, 7), b(16, 64, 48, 7);
    for (int px = 0; px < 24; ++px) {
        for (int i = 0; i < 40; ++i) { // bütçeyi (16) aşan örnekler de
            a.startPixel(px, 2 * px);
            a.startSample(i);
            b.startPixel(63 - px, 1); // araya başka piksel girer: taşınan durum yok
            b.startSample(3);
            (void)b.get2D();
            b.startPixel(px, 2 * px);
            b.startSample(i);
            for (int d = 0; d < 6; ++d) {
                const float u = a.get1D();
                const Vec2f v = a.get2D();
                ASSERT_GE(u, 0.0f);
                ASSERT_LT(u, 1.0f);
                ASSERT_GE(v.x, 0.0f);
                ASSERT_LT(v.x, 1.0f);
                ASSERT_GE(v.y, 0.0f);
                ASSERT_LT(v.y, 1.0f);
                ASSERT_EQ(u, b.get1D());
                const Vec2f w = b.get2D();
                ASSERT_EQ(v.x, w.x);
                ASSERT_EQ(v.y, w.y);
            }
        }
    }
}

// Her piksel, bütçesindeki 2^k örnekle her boyut çiftinde bir (0, k, 2)-ağı alır: piksel başına
// yakınsama Owen-Sobol ile aynıdır.
TEST(BlueNoiseSampler, EveryPixelGetsANet) {
    for (int budget : {16, 32}) { // çift ve tek log2
        BlueNoiseSampler s(budget, 100, 70, 3);
        const int m = budget == 16 ? 4 : 5;
        for (int px = 0; px < 12; ++px)
            for (int dim = 0; dim < 5; ++dim) {
                std::vector<Vec2f> pts;
                for (int i = 0; i < budget; ++i) pts.push_back(sampleAt(s, 7 * px + 1, 5 * px, i, dim));
                EXPECT_TRUE(isNet(pts, m)) << "bütçe " << budget << " piksel " << px << " boyut " << dim;
            }
    }
}

// Mavi gürültünün kaynağı: Morton hizalı 2×2 ve 4×4 piksel bloklarının örnekleri BİRLİKTE de ağdır.
TEST(BlueNoiseSampler, AlignedPixelBlocksFormNetsTogether) {
    BlueNoiseSampler one(1, 64, 64, 11);
    for (int dim = 0; dim < 4; ++dim)
        for (int by = 0; by < 64; by += 20)
            for (int bx = 0; bx < 64; bx += 12) {
                const int x0 = bx & ~3, y0 = by & ~3;
                std::vector<Vec2f> pts;
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) pts.push_back(sampleAt(one, x0 + x, y0 + y, 0, dim));
                EXPECT_TRUE(isNet(pts, 4)) << "4x4 blok " << x0 << "," << y0 << " boyut " << dim;
            }
    BlueNoiseSampler four(4, 64, 64, 11);
    for (int dim = 0; dim < 4; ++dim) {
        std::vector<Vec2f> pts;
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 2; ++x)
                for (int i = 0; i < 4; ++i) pts.push_back(sampleAt(four, 10 + x, 6 + y, i, dim));
        EXPECT_TRUE(isNet(pts, 4)) << "2x2 blok, 4 örnek, boyut " << dim;
    }
}

// Bütçe dolunca örnekler pikselin kendi Owen-Sobol dizisinden gelir (ilerlemeli render sürebilir).
TEST(BlueNoiseSampler, FallsBackToPerPixelSobolBeyondBudget) {
    BlueNoiseSampler s(1, 32, 32, 99);
    SobolSampler ref(99);
    EXPECT_EQ(s.budget(), 1);
    for (int i = 1; i < 20; ++i) {
        s.startPixel(5, 9);
        s.startSample(i);
        ref.startPixel(5, 9);
        ref.startSample(i - 1);
        for (int d = 0; d < 4; ++d) {
            const Vec2f a = s.get2D(), b = ref.get2D();
            ASSERT_EQ(a.x, b.x);
            ASSERT_EQ(a.y, b.y);
            ASSERT_EQ(s.get1D(), ref.get1D());
        }
    }
    EXPECT_EQ(BlueNoiseSampler(100, 8, 8).budget(), 128); // 2'nin kuvvetine yukarı yuvarlanır
}

// Yansızlık: farklı tohumlarla ortalama, integralin kesin değerine yakınsar.
TEST(BlueNoiseSampler, EstimatesAreUnbiased) {
    const auto f = [](Vec2f u) { return u.x * u.x + (u.y > 0.25f ? 1.0f : 0.0f); }; // ∫ = 1/3 + 3/4
    double sum = 0.0;
    int n = 0;
    for (uint64_t seed = 1; seed <= 24; ++seed) {
        BlueNoiseSampler s(4, 32, 32, seed);
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x)
                for (int i = 0; i < 4; ++i, ++n) sum += f(sampleAt(s, x, y, i, 2));
    }
    EXPECT_NEAR(sum / n, 1.0 / 3.0 + 0.75, 2e-3);
}

// Boyut çiftleri birbirinden bağımsızdır: tohumlar pikselden bağımsız olduğu için indeks boyut
// başına karıştırılmasaydı bir boyuttaki nokta diğerini belirlerdi (yol uzayı bir yüzeye çökerdi).
// Dört boyutlu ortak hücre sayımı düzgün dağılımla uyumlu olmalı.
TEST(BlueNoiseSampler, DimensionPairsAreIndependent) {
    for (int budget : {1, 4}) {
        BlueNoiseSampler s(budget, 128, 128, 5);
        for (auto [d0, d1] : {std::pair{0, 1}, std::pair{1, 2}, std::pair{0, 5}}) {
            int count[4][4] = {};
            int n = 0;
            for (int y = 0; y < 128; ++y)
                for (int x = 0; x < 128; ++x)
                    for (int i = 0; i < budget; ++i, ++n) {
                        const Vec2f a = sampleAt(s, x, y, i, d0), b = sampleAt(s, x, y, i, d1);
                        ++count[(a.x < 0.5f ? 0 : 1) + (a.y < 0.5f ? 0 : 2)][(b.x < 0.5f ? 0 : 1) + (b.y < 0.5f ? 0 : 2)];
                    }
            const double expected = n / 16.0;
            double chi2 = 0.0;
            for (auto& row : count)
                for (int c : row) chi2 += (c - expected) * (c - expected) / expected;
            EXPECT_LT(chi2, 45.0) << "bütçe " << budget << " boyutlar " << d0 << "," << d1; // 15 serbestlik, p ≈ 1e-4
        }
    }
}

// Asıl iddia: 1 örnekte hatanın düşük frekanslı enerjisi beyaz gürültülü (piksel başına bağımsız
// karıştırmalı) Sobol'ünkinden belirgin küçüktür. Piksel başına varyans aynıdır; fark dağılımdadır.
// Ölçülen oran (5×5 kutu): düzgün integrandda ≈ 0.27, 1B basamakta ≈ 0.31–0.35, köşegen
// kenarda ≈ 0.38–0.46 (süreksizlik ağın kazancını azaltır). Eşik 0.6: beyaz gürültü ≈ 1 verir.
TEST(BlueNoiseSampler, ErrorIsBlueNoiseInScreenSpace) {
    const int res = 128;
    struct Case { std::function<float(Vec2f)> f; double mean; const char* name; };
    const Case cases[] = {
        {[](Vec2f u) { return u.x + u.y < 1.0f ? 1.0f : 0.0f; }, 0.5, "kenar"},
        {[](Vec2f u) { return u.x * u.y; }, 0.25, "düzgün"},
        {[](Vec2f u) { return u.x < 0.3f ? 1.0f : 0.0f; }, 0.3, "1B basamak"},
    };
    for (const Case& c : cases)
        for (int dim : {0, 3, 7}) {
            double blue = 0.0, white = 0.0;
            for (uint64_t seed = 1; seed <= 4; ++seed) {
                BlueNoiseSampler b(1, res, res, seed);
                SobolSampler w(seed);
                blue += lowFrequencyErrorEnergy(b, res, dim, c.f, c.mean);
                white += lowFrequencyErrorEnergy(w, res, dim, c.f, c.mean);
            }
            std::printf("  %-10s boyut %d: düşük frekans enerjisi mavi/beyaz = %.3f\n", c.name, dim, blue / white);
            EXPECT_LT(blue, 0.6 * white) << c.name << " boyut " << dim;
        }
}

namespace {

std::shared_ptr<Scene> makeRenderScene() {
    static const Lambertian floorMat(Color3f(0.6f));
    static const DisneyMaterial plastic(Color3f(0.8f, 0.2f, 0.1f), 0.0f, 0.3f, 0.5f);
    auto scene = std::make_shared<Scene>();
    const Vec3f up(0, 1, 0);
    std::vector<Vec3f> fp = {{-3, 0, -3}, {3, 0, -3}, {3, 0, 3}, {-3, 0, 3}};
    scene->addShape(std::make_shared<TriangleMesh>(fp, std::vector<Vec3f>{up, up, up, up}, std::vector<Vec2f>{},
                                                   std::vector<uint32_t>{0, 2, 1, 0, 3, 2}, &floorMat));
    scene->addShape(std::make_shared<Sphere>(Vec3f(0, 0.6f, 0), 0.6f, &plastic));
    scene->addLight(std::make_shared<AreaLight>(Vec3f(-1.0f, 2.5f, 1.0f), Vec3f(1, 0, 0), Vec3f(0, 0, 1), Color3f(6.0f)));
    scene->setEnvironment(std::make_shared<EnvironmentLight>(nullptr, 0.0f, 0.3f));
    scene->buildAccelerator();
    return scene;
}

Image renderWith(const Scene& scene, SamplingPattern pattern, int spp, int threads, int tile, int res = 40) {
    const PerspectiveCamera cam(Vec3f(0, 1.2f, 3.5f), Vec3f(0, 0.5f, 0), Vec3f(0, 1, 0), 45.0f, 1.0f);
    RenderSettings rs;
    rs.width = rs.height = res;
    rs.samplesPerPixel = spp;
    rs.maxBounces = 4;
    rs.numThreads = threads;
    rs.tileSize = tile;
    rs.samplingPattern = pattern;
    Renderer renderer;
    return renderer.render(scene, cam, rs);
}

} // namespace

// F2.9: görüntü iş parçacığı sayısından ve karo boyutundan bit bit bağımsızdır (iki desende de).
TEST(RenderDeterminism, ImageIsIndependentOfThreadCountAndTileSize) {
    const auto scene = makeRenderScene();
    for (SamplingPattern p : {SamplingPattern::Sobol, SamplingPattern::BlueNoise}) {
        const Image a = renderWith(*scene, p, 4, 1, 32);
        const Image b = renderWith(*scene, p, 4, 3, 8);
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x)
                for (int c = 0; c < 3; ++c)
                    ASSERT_EQ(a.getPixel(x, y)[c], b.getPixel(x, y)[c])
                        << samplingPatternName(p) << " " << x << "," << y;
    }
}

// İki desen aynı görüntüye yakınsar: desen yalnız gürültünün dağılımını değiştirir.
TEST(RenderDeterminism, BothPatternsConvergeToTheSameImage) {
    const auto scene = makeRenderScene();
    const Image a = renderWith(*scene, SamplingPattern::Sobol, 256, 0, 32, 24);
    const Image b = renderWith(*scene, SamplingPattern::BlueNoise, 256, 0, 32, 24);
    double sa = 0.0, sb = 0.0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x) {
            sa += a.getPixel(x, y).luminance();
            sb += b.getPixel(x, y).luminance();
        }
    EXPECT_NEAR(sb / sa, 1.0, 0.01);
}

// F5.16: Çoklu sahne ve çoklu tohum (frameSeed) üzerinde BlueNoise vs Sobol düşük frekanslı
// (5×5 kutu filtreli) MSE karşılaştırması: mavi gürültü algısal/gürültü-giderici düşük frekans
// hatasını belirgin biçimde düşürür, piksel ortalaması yansız kalır.
TEST(RenderDeterminism, BlueNoiseLowFreqMseAcrossScenesAndSeeds) {
    auto makeBoxScene = []() {
        auto s = std::make_shared<Scene>();
        auto white = std::make_shared<Lambertian>(Color3f(0.72f));
        auto red = std::make_shared<Lambertian>(Color3f(0.75f, 0.15f, 0.12f));
        auto blue = std::make_shared<Lambertian>(Color3f(0.15f, 0.25f, 0.75f));
        auto metal = std::make_shared<DisneyMaterial>(Color3f(0.85f, 0.78f, 0.65f), 0.85f, 0.28f, 0.5f);
        s->retainMaterial(white);
        s->retainMaterial(red);
        s->retainMaterial(blue);
        s->retainMaterial(metal);
        auto quad = [&](Vec3f a, Vec3f b, Vec3f c, Vec3f d, const Material* m) {
            Vec3f n = (b - a).cross(c - a).normalized();
            s->addShape(std::make_shared<TriangleMesh>(
                std::vector<Vec3f>{a, b, c, d}, std::vector<Vec3f>{n, n, n, n},
                std::vector<Vec2f>{}, std::vector<uint32_t>{0, 1, 2, 0, 2, 3}, m));
        };
        quad(Vec3f(-2, 0, -2), Vec3f(-2, 0, 2), Vec3f(2, 0, 2), Vec3f(2, 0, -2), white.get());
        quad(Vec3f(-2, 0, -2), Vec3f(2, 0, -2), Vec3f(2, 3, -2), Vec3f(-2, 3, -2), white.get());
        quad(Vec3f(-2, 0, 2), Vec3f(-2, 0, -2), Vec3f(-2, 3, -2), Vec3f(-2, 3, 2), red.get());
        quad(Vec3f(2, 0, -2), Vec3f(2, 0, 2), Vec3f(2, 3, 2), Vec3f(2, 3, -2), blue.get());
        s->addShape(std::make_shared<Sphere>(Vec3f(-0.55f, 0.55f, -0.3f), 0.55f, metal.get()));
        s->addShape(std::make_shared<Sphere>(Vec3f(0.65f, 0.45f, 0.25f), 0.45f, white.get()));
        s->addLight(std::make_shared<AreaLight>(Vec3f(-0.7f, 2.85f, -0.7f), Vec3f(1.4f, 0.0f, 0.0f),
                                                Vec3f(0.0f, 0.0f, 1.4f), Color3f(12.0f)));
        s->buildAccelerator();
        return s;
    };

    auto lowFreqMse = [](const Image& img, const Image& ref) {
        const int w = img.width(), h = img.height(), r = 2;
        double sum2 = 0.0;
        int cnt = 0;
        for (int y = r; y < h - r; ++y) {
            for (int x = r; x < w - r; ++x) {
                Color3f acc(0.0f);
                for (int dy = -r; dy <= r; ++dy)
                    for (int dx = -r; dx <= r; ++dx)
                        acc += img.getPixel(x + dx, y + dy) - ref.getPixel(x + dx, y + dy);
                acc = acc / static_cast<float>((2 * r + 1) * (2 * r + 1));
                sum2 += static_cast<double>(acc.r * acc.r + acc.g * acc.g + acc.b * acc.b) / 3.0;
                ++cnt;
            }
        }
        return sum2 / std::max(1, cnt);
    };

    struct SceneCase {
        const char* name;
        std::shared_ptr<Scene> scene;
        PerspectiveCamera cam;
    };
    const SceneCase cases[] = {
        {"studio_sphere", makeRenderScene(),
         PerspectiveCamera(Vec3f(0, 1.2f, 3.5f), Vec3f(0, 0.5f, 0), Vec3f(0, 1, 0), 45.0f, 1.0f)},
        {"cornell_box", makeBoxScene(),
         PerspectiveCamera(Vec3f(0, 1.4f, 4.4f), Vec3f(0, 1.0f, 0), Vec3f(0, 1, 0), 42.0f, 1.0f)},
    };

    Renderer renderer;
    for (const auto& sc : cases) {
        RenderSettings refRs;
        refRs.width = refRs.height = 48;
        refRs.samplesPerPixel = 128;
        refRs.maxBounces = 4;
        refRs.samplingPattern = SamplingPattern::Sobol;
        const Image ref = renderer.render(*sc.scene, sc.cam, refRs);

        double blueMse = 0.0, sobolMse = 0.0;
        for (uint32_t seed = 0; seed < 4; ++seed) {
            RenderSettings rs = refRs;
            rs.samplesPerPixel = 2;
            rs.frameSeed = seed;
            rs.samplingPattern = SamplingPattern::BlueNoise;
            blueMse += lowFreqMse(renderer.render(*sc.scene, sc.cam, rs), ref);
            rs.samplingPattern = SamplingPattern::Sobol;
            sobolMse += lowFreqMse(renderer.render(*sc.scene, sc.cam, rs), ref);
        }
        std::printf("  [F5.16 %s @2spp] low-freq MSE blue/sobol = %.3f (%.5f vs %.5f)\n",
                    sc.name, blueMse / std::max(sobolMse, 1e-12), blueMse * 0.25, sobolMse * 0.25);
        EXPECT_LT(blueMse, sobolMse * 0.85) << sc.name;
    }
}
