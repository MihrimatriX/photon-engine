// Fotoğrafik pozlama testleri (core/image/exposure.h): referans ayar (f/8, 1/125 sn, ISO 100)
// görüntüyü değiştirmez; ISO, enstantane ve diyaframın her durağı tam bir EV'dir; kapalıyken
// etkisizdir; toplam pozlama telafiyle toplanır; enstantane yazımı ("1/125") okunur ve hareket
// bulanıklığı oranı kare süresini aşmaz.
#include <gtest/gtest.h>
#include "core/image/exposure.h"
#include "core/image/tone_mapping.h"
#include "engine/render_settings.h"

#include <cmath>

using namespace photon;

TEST(PhotoExposure, ReferenceSettingIsNeutralAndDisabledIsZero) {
    PhotoExposure p;
    EXPECT_FLOAT_EQ(p.ev(), 0.0f); // kapalı
    p.enabled = true;
    EXPECT_NEAR(p.ev(), 0.0f, 1e-6f); // f/8, 1/125, ISO 100
    EXPECT_NEAR(p.ev100(), std::log2(64.0f * 125.0f), 1e-4f); // ≈ 12.97
    p.iso = 800.0f;
    p.enabled = false;
    EXPECT_FLOAT_EQ(p.ev(), 0.0f);
}

TEST(PhotoExposure, EachStopIsOneEV) {
    PhotoExposure p;
    p.enabled = true;
    p.iso = 200.0f;
    EXPECT_NEAR(p.ev(), 1.0f, 1e-5f);
    p.iso = 100.0f;
    p.shutterSeconds = 1.0f / 250.0f;
    EXPECT_NEAR(p.ev(), -1.0f, 1e-5f);
    p.shutterSeconds = 1.0f / 125.0f;
    p.fNumber = 8.0f / std::sqrt(2.0f); // f/5.6: açıklık alanı iki katı
    EXPECT_NEAR(p.ev(), 1.0f, 1e-5f);
    p.fNumber = 16.0f;
    EXPECT_NEAR(p.ev(), -2.0f, 1e-5f);
    // Eşdeğer pozlamalar: f/4 + 1/500 = f/8 + 1/125 (karşılıklılık yasası).
    p.fNumber = 4.0f;
    p.shutterSeconds = 1.0f / 500.0f;
    EXPECT_NEAR(p.ev(), 0.0f, 1e-5f);
}

// Görüntüye uygulanan pozlama = telafi + fotoğrafik; ton eşleme öncesi çarpan 2^EV'dir.
TEST(PhotoExposure, DisplayEvAddsCompensationAndScalesLinearly) {
    RenderSettings rs;
    rs.exposure = 0.5f;
    EXPECT_FLOAT_EQ(rs.displayEV(), 0.5f);
    rs.photo.enabled = true;
    rs.photo.iso = 400.0f;
    EXPECT_NEAR(rs.displayEV(), 2.5f, 1e-5f);
    const Color3f a = toneMap(Color3f(0.01f), ToneMapOperator::Linear, rs.displayEV());
    const Color3f b = toneMap(Color3f(0.01f * std::exp2(2.5f)), ToneMapOperator::Linear, 0.0f);
    EXPECT_NEAR(a.r, b.r, 1e-4f);
}

TEST(PhotoExposure, ShutterParsingFormattingAndMotionBlurFraction) {
    float t = 0.0f;
    ASSERT_TRUE(parseShutterSeconds("1/125", t));
    EXPECT_NEAR(t, 0.008f, 1e-7f);
    ASSERT_TRUE(parseShutterSeconds("0.5", t));
    EXPECT_FLOAT_EQ(t, 0.5f);
    ASSERT_TRUE(parseShutterSeconds("2", t));
    EXPECT_FLOAT_EQ(t, 2.0f);
    EXPECT_FALSE(parseShutterSeconds("", t));
    EXPECT_FALSE(parseShutterSeconds("abc", t));
    EXPECT_FALSE(parseShutterSeconds("1/0", t));
    EXPECT_FALSE(parseShutterSeconds("-1", t));
    EXPECT_EQ(formatShutterSeconds(1.0f / 125.0f), "1/125");
    EXPECT_EQ(formatShutterSeconds(2.0f), "2.0 sn");

    PhotoExposure p;
    p.shutterSeconds = 1.0f / 50.0f;
    EXPECT_NEAR(p.shutterFraction(25.0f), 0.5f, 1e-6f); // 180° enstantane açısı
    p.shutterSeconds = 1.0f;
    EXPECT_FLOAT_EQ(p.shutterFraction(25.0f), 1.0f); // kare süresini aşamaz
}
