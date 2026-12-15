// Renk (Color3f) aritmetiği ve sRGB aktarım eğrisi testleri.

#include "gtest/gtest.h"
#include "core/color/spectrum.h"
#include "core/image/film.h"
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/image/tone_mapping.h"
#include "core/profiling/profiler.h"

#include <cmath>
#include <filesystem>
#include <thread>
#include <vector>

using namespace photon;

TEST(ColorTest, Construction) {
    Color3f c1;
    EXPECT_FLOAT_EQ(c1.r, 0.0f);
    EXPECT_FLOAT_EQ(c1.g, 0.0f);
    EXPECT_FLOAT_EQ(c1.b, 0.0f);

    Color3f c2(1.0f, 0.5f, 0.25f);
    EXPECT_FLOAT_EQ(c2.r, 1.0f);
    EXPECT_FLOAT_EQ(c2.g, 0.5f);
    EXPECT_FLOAT_EQ(c2.b, 0.25f);
}

TEST(ColorTest, Arithmetic) {
    Color3f a(1.0f, 0.5f, 0.2f);
    Color3f b(0.5f, 0.5f, 0.8f);

    Color3f sum = a + b;
    EXPECT_FLOAT_EQ(sum.r, 1.5f);
    EXPECT_FLOAT_EQ(sum.g, 1.0f);
    EXPECT_FLOAT_EQ(sum.b, 1.0f);

    Color3f prod = a * b;
    EXPECT_FLOAT_EQ(prod.r, 0.5f);
    EXPECT_FLOAT_EQ(prod.g, 0.25f);
    EXPECT_FLOAT_EQ(prod.b, 0.16f);
}

TEST(ColorTest, Luminance) {
    Color3f white(1.0f);
    EXPECT_NEAR(white.luminance(), 1.0f, 1e-4f);

    Color3f black(0.0f);
    EXPECT_FLOAT_EQ(black.luminance(), 0.0f);
}

TEST(ColorTest, ValidityAndClamping) {
    Color3f c1(1.5f, -0.5f, 0.5f);
    EXPECT_FALSE(c1.isValid()); // Negative value is invalid

    Color3f clamped = c1.clamp(0.0f, 1.0f);
    EXPECT_FLOAT_EQ(clamped.r, 1.0f);
    EXPECT_FLOAT_EQ(clamped.g, 0.0f);
    EXPECT_FLOAT_EQ(clamped.b, 0.5f);
    EXPECT_TRUE(clamped.isValid());
}

// sRGB OETF (IEC 61966-2-1): encode, decode'un tam tersi olmalı ve siyaha yakın
// doğrusal ayağı (12.92·x) kullanmalı. Eski gamma 2.2: encode(0.001) = 0.043.
TEST(ColorTest, SrgbEncodeIsExactPiecewiseCurve) {
    EXPECT_NEAR(srgbEncode(0.001f), 0.01292f, 1e-5f);
    EXPECT_NEAR(srgbEncode(0.0f), 0.0f, 1e-7f);
    EXPECT_NEAR(srgbEncode(1.0f), 1.0f, 1e-5f);
    EXPECT_NEAR(srgbEncode(0.18f), 0.46135f, 1e-4f); // orta gri
    for (float v : {0.0f, 0.04045f, 0.5f, 1.0f}) {
        EXPECT_NEAR(srgbEncode(srgbDecode(v)), v, 2e-5f) << "srgb->lin->srgb v=" << v;
        EXPECT_NEAR(srgbDecode(srgbEncode(v)), v, 2e-5f) << "lin->srgb->lin v=" << v;
    }
    for (int i = 0; i <= 1000; ++i) {
        float v = static_cast<float>(i) / 1000.0f;
        EXPECT_NEAR(srgbEncode(srgbDecode(v)), v, 2e-5f) << "v=" << v;
    }
}

// F2.11: Tüm yerleşik ton eşleme operatörlerinin siyah, orta gri (0.18), beyaz (1.0),
// HDR (10.0), tekdüzelik ve EV pozlama davranışı.
TEST(ColorTest, ToneMapOperatorsMidGreyAndWhite) {
    const ToneMapOperator ops[] = {
        ToneMapOperator::Reinhard, ToneMapOperator::ACES, ToneMapOperator::Filmic,
        ToneMapOperator::AgX,      ToneMapOperator::PBRNeutral, ToneMapOperator::Linear,
    };
    for (ToneMapOperator op : ops) {
        const Color3f blk = toneMapLinear(Color3f(0.0f), op, 0.0f);
        const Color3f mid = toneMapLinear(Color3f(0.18f), op, 0.0f);
        const Color3f midPlus = toneMapLinear(Color3f(0.18f), op, 1.0f);
        const Color3f wht = toneMapLinear(Color3f(1.0f), op, 0.0f);
        const Color3f hdr = toneMapLinear(Color3f(10.0f), op, 0.0f);

        EXPECT_NEAR(blk.r, 0.0f, 1e-4f) << toneMapId(op);
        EXPECT_GT(mid.r, 0.05f) << toneMapId(op);
        EXPECT_LT(mid.r, 0.35f) << toneMapId(op);
        EXPECT_GT(midPlus.r, mid.r) << toneMapId(op);
        EXPECT_GE(wht.r, mid.r) << toneMapId(op);
        EXPECT_LE(wht.r, 1.0f + 1e-5f) << toneMapId(op);
        EXPECT_GE(hdr.r, wht.r - 1e-5f) << toneMapId(op);
        EXPECT_LE(hdr.r, 1.0f + 1e-5f) << toneMapId(op);

        // NaN/negatif girdiler güvenli biçimde siyaha çekilmeli (AgX kanallar arası karıştırma yapar)
        const Color3f bad = toneMapLinear(Color3f(-2.0f, std::nanf(""), -1.0f), op, 0.0f);
        EXPECT_NEAR(bad.r, 0.0f, 1e-4f) << toneMapId(op);
        EXPECT_NEAR(bad.g, 0.0f, 1e-4f) << toneMapId(op);
        EXPECT_NEAR(bad.b, 0.0f, 1e-4f) << toneMapId(op);
    }
    // Khronos PBR Neutral: [0.08..0.8] aralığında 0.04 Fresnel ofsetiyle doğrusal (0.18 -> 0.14)
    EXPECT_NEAR(toneMapLinear(Color3f(0.18f), ToneMapOperator::PBRNeutral, 0.0f).r, 0.14f, 2e-3f);
    EXPECT_NEAR(toneMapLinear(Color3f(0.18f), ToneMapOperator::Linear, 0.0f).r, 0.18f, 1e-5f);
}

// F2.11: Film -> PNG -> loadImageLDR (sRGB ve Linear veri haritası) ve EXR HDR gidiş-dönüş kanıtı.
TEST(ColorTest, FilmToPngAndExrRoundTrip) {
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "photon_color_f211";
    std::filesystem::create_directories(tmpDir);
    const std::string pngPath = (tmpDir / "film_srgb.png").string();
    const std::string dataPath = (tmpDir / "linear_data.png").string();
    const std::string exrPath = (tmpDir / "hdr_linear.exr").string();

    // 1) Film::addSample x4 -> resolve -> Linear TMO PNG -> loadImageLDR(SRGB)
    Film film(4, 4);
    const Color3f expected(0.18f, 0.50f, 0.80f);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            for (int s = 0; s < 4; ++s) film.addSample(x, y, expected);

    const Image resolved = film.resolve();
    ASSERT_TRUE(saveImagePNG(resolved, pngPath, ToneMapOperator::Linear, 0.0f, false));
    auto loadedSrgb = loadImageLDR(pngPath, TextureEncoding::SRGB);
    ASSERT_TRUE(loadedSrgb.has_value());
    const Color3f pxSrgb = loadedSrgb->getPixel(2, 2);
    EXPECT_NEAR(pxSrgb.r, expected.r, 0.01f);
    EXPECT_NEAR(pxSrgb.g, expected.g, 0.01f);
    EXPECT_NEAR(pxSrgb.b, expected.b, 0.01f);

    // 2) TextureEncoding::Linear ham veri gidiş-dönüşü (sRGB eğrisi uygulanmaz!)
    const uint8_t rgba[4] = {128, 64, 255, 255};
    ASSERT_TRUE(saveRGBA8PNG(rgba, 1, 1, dataPath, false));
    auto loadedLin = loadImageLDR(dataPath, TextureEncoding::Linear);
    ASSERT_TRUE(loadedLin.has_value());
    const Color3f pxLin = loadedLin->getPixel(0, 0);
    EXPECT_NEAR(pxLin.r, 128.0f / 255.0f, 1e-4f);
    EXPECT_NEAR(pxLin.g, 64.0f / 255.0f, 1e-4f);
    EXPECT_NEAR(pxLin.b, 1.0f, 1e-4f);

    // 3) EXR HDR (>1.0 kırpılmadan) gidiş-dönüşü
    Image hdr(4, 4);
    const Color3f hdrVal(0.05f, 4.25f, 18.5f);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) hdr.setPixel(x, y, hdrVal);
    ASSERT_TRUE(saveImageEXR(hdr, exrPath));
    auto loadedExr = loadImageEXR(exrPath);
    ASSERT_TRUE(loadedExr.has_value());
    const Color3f pxExr = loadedExr->getPixel(1, 1);
    EXPECT_NEAR(pxExr.r, hdrVal.r, 2e-3f);
    EXPECT_NEAR(pxExr.g, hdrVal.g, 2e-2f);
    EXPECT_NEAR(pxExr.b, hdrVal.b, 5e-2f);

    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
}

// F2.12: Dahili kapsam profilleyici iş parçacığı güvenli kayıt, tablo ve JSON raporu.
TEST(ProfilerTest, ScopedZonesAggregateAndFormat) {
    Profiler::reset();
    Profiler::setEnabled(false);
    {
        PHOTON_PROFILE_SCOPE("IgnoredWhenDisabled");
    }
    EXPECT_TRUE(Profiler::snapshot().empty());

    Profiler::setEnabled(true);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([] {
            for (int i = 0; i < 10; ++i) {
                PHOTON_PROFILE_SCOPE("WorkerZone");
                volatile double acc = 0.0;
                for (int k = 0; k < 200; ++k) acc += k * 0.1;
                (void)acc;
            }
        });
    }
    for (auto& th : threads) th.join();
    Profiler::setEnabled(false);

    const auto snap = Profiler::snapshot();
    ASSERT_EQ(snap.size(), 1u);
    EXPECT_EQ(snap[0].name, "WorkerZone");
    EXPECT_EQ(snap[0].calls, 40u);
    EXPECT_GE(snap[0].totalMs, 0.0);
    EXPECT_NE(Profiler::formatTable().find("WorkerZone"), std::string::npos);
    EXPECT_NE(Profiler::formatJson().find("\"WorkerZone\""), std::string::npos);
    Profiler::reset();
}
