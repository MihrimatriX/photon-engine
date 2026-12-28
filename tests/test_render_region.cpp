// test_render_region.cpp — Bölge render: kadraj penceresi tam karenin aynı pikselini çizmeli (CPU ve GPU);
// ayrıca bölge dikdörtgeninin piksele çevrilmesi ve ekran histogramı.
#include "camera/crop_camera.h"
#include "camera/orthographic_camera.h"
#include "camera/perspective_camera.h"
#include "camera/render_region.h"
#include "camera/thin_lens_camera.h"
#include "core/image/histogram.h"
#include "core/image/pixel_rect.h"
#include "engine/render_device.h"
#include "engine/render_session.h"
#include "engine/scene.h"
#include "geometry/sphere.h"
#include "lights/environment_light.h"
#include "materials/disney.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>

using namespace photon;

namespace {

constexpr int kW = 160, kH = 90;
const PixelRect kRect{48, 20, 64, 48};

std::shared_ptr<Camera> perspective() {
    auto cam = std::make_shared<PerspectiveCamera>(Vec3f(1.5f, 1.2f, 4.0f), Vec3f(0, 0.3f, 0), Vec3f(0, 1, 0), 35.0f,
                                                   static_cast<float>(kW) / static_cast<float>(kH));
    cam->setShift(0.05f, 0.1f);
    return cam;
}

std::shared_ptr<Scene> scene() {
    auto s = std::make_shared<Scene>();
    static std::vector<std::shared_ptr<DisneyMaterial>> materials; // sahne malzemenin sahibi değil
    int i = 0;
    for (const float x : {-1.2f, 0.0f, 1.2f}) {
        auto m = std::make_shared<DisneyMaterial>(Color3f(i == 0 ? 0.8f : 0.1f, i == 1 ? 0.8f : 0.1f, i == 2 ? 0.8f : 0.1f), i == 1 ? 1.0f : 0.0f, 0.4f, 0.5f);
        s->addShape(std::make_shared<Sphere>(Vec3f(x, 0.0f, 0.0f), 0.6f, m.get()));
        materials.push_back(m);
        ++i;
    }
    auto sky = std::make_shared<Image>(16, 8);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 16; ++x) sky->setPixel(x, y, y < 4 ? Color3f(0.6f, 0.7f, 0.9f) : Color3f(0.4f, 0.3f, 0.25f));
    s->setEnvironment(std::make_shared<EnvironmentLight>(sky, 0.0f, 1.0f));
    s->buildAccelerator();
    return s;
}

Image render(RenderDevice& dev, const std::shared_ptr<const Camera>& cam, int w, int h, int spp) {
    RenderSettings rs;
    rs.width = w;
    rs.height = h;
    rs.samplesPerPixel = spp;
    RenderSession session(dev);
    SessionConfig sc;
    sc.targetSpp = spp;
    sc.aovs = true;
    session.begin(cam, rs, sc);
    while (session.advance()) {
    }
    return session.resolve();
}

/// Bölge render'ı ile tam karenin aynı yerinin 8×8 blok ortalamaları arasındaki en büyük fark.
void expectSameAsFull(RenderDevice& dev, int spp, float tolerance) {
    dev.setScene(scene());
    const auto cam = perspective();
    const Image full = render(dev, cam, kW, kH, spp);
    const Image crop = render(dev, std::make_shared<CropCamera>(cam, kRect, kW, kH), kRect.w, kRect.h, spp);
    ASSERT_EQ(crop.width(), kRect.w);
    ASSERT_EQ(crop.height(), kRect.h);
    float worst = 0.0f, mean = 0.0f;
    for (int by = 0; by < kRect.h / 8; ++by)
        for (int bx = 0; bx < kRect.w / 8; ++bx) {
            Color3f a(0.0f), b(0.0f);
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    a += full.getPixel(kRect.x + bx * 8 + x, kRect.y + by * 8 + y);
                    b += crop.getPixel(bx * 8 + x, by * 8 + y);
                }
            worst = std::max({worst, std::abs(a.r - b.r) / 64.0f, std::abs(a.g - b.g) / 64.0f, std::abs(a.b - b.b) / 64.0f});
            mean += (a.r + a.g + a.b) / 192.0f;
        }
    EXPECT_GT(mean, 1.0f); // boş kare değil
    EXPECT_LT(worst, tolerance);
}

} // namespace

TEST(CropCamera, RaysMatchFullFrame) {
    const auto thin = std::make_shared<ThinLensCamera>(Vec3f(1, 1, 4), Vec3f(0, 0, 0), Vec3f(0, 1, 0), 40.0f,
                                                       static_cast<float>(kW) / static_cast<float>(kH), 0.08f, 4.0f);
    const auto ortho = std::make_shared<OrthographicCamera>(Vec3f(1, 1, 4), Vec3f(0, 0, 0), Vec3f(0, 1, 0), 3.0f,
                                                            static_cast<float>(kW) / static_cast<float>(kH));
    for (const std::shared_ptr<Camera>& cam : {perspective(), std::shared_ptr<Camera>(thin), std::shared_ptr<Camera>(ortho)}) {
        const CropCamera crop(cam, kRect, kW, kH);
        for (const Vec2f& px : {Vec2f(0.5f, 0.5f), Vec2f(17.25f, 40.75f), Vec2f(63.5f, 47.5f)}) {
            // Satır 0 üstte: v = 1 − y / yükseklik.
            const float fu = (static_cast<float>(kRect.x) + px.x) / kW, fv = 1.0f - (static_cast<float>(kRect.y) + px.y) / kH;
            const float cu = px.x / static_cast<float>(kRect.w), cv = 1.0f - px.y / static_cast<float>(kRect.h);
            const Vec2f lens(0.3f, 0.8f);
            const Ray a = cam->generateRay(fu, fv, lens), b = crop.generateRay(cu, cv, lens);
            EXPECT_LT((a.origin - b.origin).length(), 1e-5f);
            EXPECT_LT((a.direction - b.direction).length(), 2e-5f);
            // GPU aynı ışını düz tanımdan kurar.
            const CameraGpuDesc d = crop.describeGpu();
            const Vec3f target = d.lowerLeft + d.horizontal * cu + d.vertical * cv;
            const Vec3f full = cam->describeGpu().lowerLeft + cam->describeGpu().horizontal * fu + cam->describeGpu().vertical * fv;
            EXPECT_LT((target - full).length(), 1e-4f);
        }
        EXPECT_NEAR(crop.pixelConeSpread(kRect.h), cam->pixelConeSpread(kH), 1e-7f);
        EXPECT_NEAR(crop.pixelConeWidth(kRect.h), cam->pixelConeWidth(kH), 1e-7f);
    }
}

TEST(CropCamera, KeepsShutterEnd) {
    auto cam = perspective();
    cam->setShutterEnd(PerspectiveCamera(Vec3f(2.0f, 1.2f, 4.0f), Vec3f(0, 0.3f, 0), Vec3f(0, 1, 0), 35.0f, static_cast<float>(kW) / kH));
    const CropCamera crop(cam, kRect, kW, kH);
    ASSERT_TRUE(crop.hasShutterEnd());
    const Ray a = cam->generateRay((static_cast<float>(kRect.x) + 10.0f) / kW, 1.0f - (static_cast<float>(kRect.y) + 12.0f) / kH, Vec2f(0.5f, 0.5f), 0.7f);
    const Ray b = crop.generateRay(10.0f / static_cast<float>(kRect.w), 1.0f - 12.0f / static_cast<float>(kRect.h), Vec2f(0.5f, 0.5f), 0.7f);
    EXPECT_LT((a.origin - b.origin).length(), 1e-5f);
    EXPECT_LT((a.direction - b.direction).length(), 2e-5f);
}

TEST(RenderRegion, CpuMatchesFullFrame) {
    auto dev = createDevice("cpu");
    ASSERT_TRUE(dev);
    expectSameAsFull(*dev, 128, 0.02f);
}

TEST(RenderRegion, GpuMatchesFullFrame) {
    std::string err;
    auto dev = createDevice("vulkan:0", &err);
    if (!dev) GTEST_SKIP() << err;
    expectSameAsFull(*dev, 256, 0.02f);
}

TEST(RenderRegion, PixelsFollowFrameHeight) {
    RenderRegion r{true, -0.25f, 0.25f, 0.25f, 0.75f};
    // Farklı en-boy oranında bölge aynı nesnelerin üstünde kalır: merkezden uzaklık yüksekliğe bağlı.
    EXPECT_EQ(regionPixels(r, 1920, 1080), (PixelRect{690, 270, 540, 540}));
    EXPECT_EQ(regionPixels(r, 1080, 1080), (PixelRect{270, 270, 540, 540}));
    r.on = false;
    EXPECT_TRUE(regionPixels(r, 1920, 1080).empty());
    // Dar çıktıda taşan yan kırpılır; tümüyle dışarıda kalan bölge boştur.
    EXPECT_EQ(regionPixels({true, 0.3f, 0.0f, 0.8f, 1.0f}, 1000, 1000), (PixelRect{800, 0, 200, 1000}));
    EXPECT_TRUE(regionPixels({true, 0.6f, 0.0f, 0.8f, 1.0f}, 1000, 1000).empty());
    EXPECT_TRUE(regionPixels({true, 0.0f, 0.5f, 0.001f, 0.6f}, 1000, 1000).empty());
}

TEST(PixelRect, PasteClipsAndResizeKeepsFlatColor) {
    Image dst(8, 6), src(4, 4);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) src.setPixel(x, y, Color3f(1.0f + static_cast<float>(y * 4 + x)));
    pasteImage(dst, src, 6, -1);
    EXPECT_FLOAT_EQ(dst.getPixel(6, 0).r, src.getPixel(0, 1).r);
    EXPECT_FLOAT_EQ(dst.getPixel(7, 2).r, src.getPixel(1, 3).r);
    EXPECT_FLOAT_EQ(dst.getPixel(5, 0).r, 0.0f);
    EXPECT_FLOAT_EQ(dst.getPixel(6, 3).r, 0.0f);
    Image flat(5, 3);
    for (int y = 0; y < 3; ++y)
        for (int x = 0; x < 5; ++x) flat.setPixel(x, y, Color3f(0.25f, 0.5f, 2.0f));
    const Image big = resizeImage(flat, 13, 11);
    for (int y = 0; y < 11; ++y)
        for (int x = 0; x < 13; ++x) EXPECT_NEAR(big.getPixel(x, y).b, 2.0f, 1e-5f);
}

TEST(ImageHistogram, CountsAndClipping) {
    Image im(100, 10), alpha(100, 10);
    for (int y = 0; y < 10; ++y)
        for (int x = 0; x < 100; ++x) {
            im.setPixel(x, y, x < 10 ? Color3f(50.0f) : x < 30 ? Color3f(0.0f) : Color3f(0.2140411f)); // sRGB 0.5
            alpha.setPixel(x, y, Color3f(x < 90 ? 1.0f : 0.0f));
        }
    const ImageHistogram h = computeHistogram(im, nullptr, ToneMapOperator::Linear, 0.0f);
    EXPECT_EQ(h.pixels, 1000u);
    EXPECT_EQ(h.highlights, 100u);
    EXPECT_EQ(h.shadows, 200u);
    EXPECT_NEAR(h.highlightRatio(), 0.1f, 1e-6f);
    EXPECT_NEAR(h.percentile(0.5f), 128, 1);
    EXPECT_EQ(h.r[255], 100u);
    // Pozlama ekrandaki gibi uygulanır; saydam pikseller sayılmaz.
    const ImageHistogram dark = computeHistogram(im, &alpha, ToneMapOperator::Linear, -2.0f);
    EXPECT_EQ(dark.pixels, 900u);
    EXPECT_LT(dark.percentile(0.6f), 80);
    // Büyük görüntü seyreltilir, oranlar korunur.
    Image big(2000, 1000);
    for (int y = 0; y < 1000; ++y)
        for (int x = 0; x < 2000; ++x) big.setPixel(x, y, x < 500 ? Color3f(9.0f) : Color3f(0.1f));
    const ImageHistogram s = computeHistogram(big, nullptr, ToneMapOperator::Linear, 0.0f, 20000);
    EXPECT_LT(s.pixels, 25000u);
    EXPECT_NEAR(s.highlightRatio(), 0.25f, 0.01f);
}
