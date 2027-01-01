// test_color_management.cpp — OCIO renk yönetimi: ACES 2.0 görünümü, LUT doğruluğu, OCIO ekran/görünüm
// seçimi ve hata durumu, doku renk uzayı sınıflandırması ve dönüşümü, dosyaya kaydın birebir yolu.
#include <gtest/gtest.h>

#include "core/color/color_management.h"
#include "core/color/transfer.h"
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/image/tone_mapping.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace photon;

TEST(ToneMapIds, RoundTripAndAliases) {
    for (int i = 0; i <= kToneMapOperatorMax; ++i) {
        const auto op = static_cast<ToneMapOperator>(i);
        ToneMapOperator back = ToneMapOperator::Linear;
        ASSERT_TRUE(toneMapFromId(toneMapId(op), back)) << toneMapId(op);
        EXPECT_EQ(back, op);
    }
    ToneMapOperator op = ToneMapOperator::Linear;
    EXPECT_TRUE(toneMapFromId("ACES", op));
    EXPECT_EQ(op, ToneMapOperator::ACES2); // "aces" en yeni standardı seçer
    EXPECT_FALSE(toneMapFromId("hable", op));
}

#ifdef PHOTON_HAS_OCIO

namespace {

Color3f exactAces2(const Color3f& c, float ev = 0.0f) {
    float px[3] = {c.r, c.g, c.b};
    toneMapRow(px, 1, ToneMapOperator::ACES2, ev);
    return Color3f(px[0], px[1], px[2]);
}

} // namespace

TEST(ColorManagement, Aces2MatchesOcioReferenceValues) {
    // OCIO 2.6, ACES 2.0 SDR 100 nit (Rec.709), sRGB ekran: orta gri 0.18 → 0.3492, 1.0 → 0.7067.
    EXPECT_NEAR(exactAces2(Color3f(0.18f)).r, 0.349188f, 1e-4f);
    EXPECT_NEAR(exactAces2(Color3f(1.0f)).r, 0.706683f, 1e-4f);
    EXPECT_NEAR(exactAces2(Color3f(100.0f)).r, 0.99895f, 1e-3f);
    // Nötr kalır, siyah siyahtır, NaN/negatif sıfırlanır.
    const Color3f g = exactAces2(Color3f(0.5f));
    EXPECT_NEAR(g.r, g.g, 1e-5f);
    EXPECT_NEAR(g.g, g.b, 1e-5f);
    EXPECT_NEAR(exactAces2(Color3f(0.0f)).r, 0.0f, 1e-3f);
    EXPECT_NEAR(exactAces2(Color3f(-1.0f, std::nanf(""), 0.0f)).g, 0.0f, 1e-3f);
    // Pozlama: +1 EV, yarı parlaklığı iki katına çıkarır.
    EXPECT_NEAR(exactAces2(Color3f(0.09f), 1.0f).r, exactAces2(Color3f(0.18f)).r, 1e-5f);
    // Doygun ve çok parlak ışık beyaza gider (ACES 2'nin "beyaza yolu").
    const Color3f hot = exactAces2(Color3f(1000.0f, 0.0f, 0.0f));
    EXPECT_GT(hot.g, 0.9f);
}

TEST(ColorManagement, FastPathTracksExactTransform) {
    // Viewport'un LUT'u: tipik sahne renklerinde (orta doygunluk, geniş parlaklık aralığı) 8 bit
    // ekranda ayırt edilemez.
    std::mt19937 rng(11);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    double sum = 0.0, worst = 0.0;
    const int n = 20000;
    for (int i = 0; i < n; ++i) {
        const float lum = std::exp2(u(rng) * 14.0f - 8.0f);
        const Color3f c(lum * (0.4f + 0.6f * u(rng)), lum * (0.4f + 0.6f * u(rng)), lum * (0.4f + 0.6f * u(rng)));
        const Color3f fast = toneMap(c, ToneMapOperator::ACES2);
        const Color3f exact = exactAces2(c);
        for (int k = 0; k < 3; ++k) {
            const double e = std::fabs(fast[k] - exact[k]) * 255.0;
            sum += e;
            worst = std::max(worst, e);
        }
    }
    EXPECT_LT(sum / (3.0 * n), 0.15);
    EXPECT_LT(worst, 1.5);
}

// Paketle gelen yapılandırma LUT'u kendi klasöründen okur, dışarıdakini (ağ paylaşımını) açmaz.
TEST(ColorManagement, PackagedConfigReadsOnlyItsOwnLuts) {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "photon_ocio_paket";
    fs::remove_all(root);
    fs::create_directories(root / "paket" / "ocio" / "luts");
    const auto write = [](const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; };
    const std::string lut = "Version 1\nFrom 0.0 1.0\nLength 2\nComponents 1\n{\n0.0\n0.5\n}\n"; // yarıya indirir
    write(root / "paket" / "ocio" / "luts" / "ic.spi1d", lut);
    write(root / "dis.spi1d", lut);
    const auto config = [&](const char* name, const std::string& src) {
        const fs::path p = root / "paket" / "ocio" / name;
        write(p, "ocio_profile_version: 2\nsearch_path: luts\nroles:\n  default: lin_rec709\n  scene_linear: lin_rec709\n"
                 "displays:\n  sRGB:\n    - !<View> {name: Film, colorspace: film}\n"
                 "colorspaces:\n  - !<ColorSpace>\n    name: lin_rec709\n"
                 "  - !<ColorSpace>\n    name: film\n    from_scene_reference: !<FileTransform> {src: \"" + src + "\", interpolation: linear}\n");
        return p.generic_string();
    };
    const auto half = [] { return toneMap(Color3f(0.5f), ToneMapOperator::Ocio).g; };
    const std::string inside = config("ic.ocio", "ic.spi1d");
    const std::string outside = config("dis.ocio", (root / "dis.spi1d").generic_string());
    const std::string above = config("ust.ocio", "../../../dis.spi1d");
    std::string err;
    EXPECT_TRUE(setOcioView({outside, "", "", ""}, &err)) << err; // kullanıcının kendi yapılandırması: serbest
    EXPECT_NEAR(half(), 0.25f, 0.01f);
    write(root / "paket" / ".photonpack-complete", "ok"); // artık açılmış bir paket
    setOcioView({});
    EXPECT_TRUE(setOcioView({inside, "", "", ""}, &err)) << err;
    EXPECT_NEAR(half(), 0.25f, 0.01f);
    EXPECT_FALSE(setOcioView({above, "", "", ""}, &err));
    EXPECT_NE(err.find("paketin dışındaki"), std::string::npos) << err;
    write(root / "dis2.spi1d", lut);
    EXPECT_FALSE(setOcioView({config("dis2.ocio", (root / "dis2.spi1d").generic_string()), "", "", ""}, &err));
    EXPECT_NE(err.find("paketin dışındaki"), std::string::npos) << err;
    setOcioView({});
}

TEST(ColorManagement, OcioViewSelectsDisplayAndFallsBack) {
    // Display P3 ekranı: Rec.709 kırmızısı P3'te daha az doygun kodlanır (yeşil kanal açılır).
    std::string err;
    ASSERT_TRUE(setOcioView({"", "Display P3 - Display", "", ""}, &err)) << err;
    const Color3f red(0.6f, 0.02f, 0.02f);
    const Color3f p3 = toneMap(red, ToneMapOperator::Ocio);
    const Color3f srgb = toneMap(red, ToneMapOperator::ACES2);
    EXPECT_GT(p3.g, srgb.g + 0.03f);

    // Aynı görünüm tekrar kurulmaz: sürüm sayacı değişmez.
    const uint64_t gen = ocioViewGeneration();
    EXPECT_TRUE(setOcioView({"", "Display P3 - Display", "", ""}));
    EXPECT_EQ(ocioViewGeneration(), gen);

    // Bilinmeyen ekran: hata, Ocio operatörü ACES 2'ye düşer.
    EXPECT_FALSE(setOcioView({"", "Yok Böyle Ekran", "", ""}, &err));
    EXPECT_NE(err.find("Yok Böyle Ekran"), std::string::npos) << err;
    EXPECT_NE(ocioViewGeneration(), gen);
    const Color3f fb = toneMap(red, ToneMapOperator::Ocio);
    EXPECT_NEAR(fb.r, srgb.r, 1e-6f);
    EXPECT_NEAR(fb.g, srgb.g, 1e-6f);

    // Look (yerleşik yapılandırmada ACES 1.3 gamut sıkıştırması) kurulabilir.
    EXPECT_TRUE(setOcioView({"", "", "", "ACES 1.3 Reference Gamut Compression"}, &err)) << err;
    // Okunamayan dosya.
    EXPECT_FALSE(setOcioView({"/yok/boyle/bir/config.ocio", "", "", ""}, &err));
    EXPECT_FALSE(err.empty());
    setOcioView({});
}

TEST(ColorManagement, BuiltinConfigListsAces2Views) {
    const OcioConfigInfo info = inspectOcioConfig(builtinOcioConfig());
    ASSERT_TRUE(info.error.empty()) << info.error;
    EXPECT_EQ(info.defaultDisplay, "sRGB - Display");
    ASSERT_EQ(info.displays.size(), info.views.size());
    bool aces2 = false, p3 = false;
    for (size_t i = 0; i < info.displays.size(); ++i) {
        p3 |= info.displays[i] == "Display P3 - Display";
        for (const std::string& v : info.views[i]) aces2 |= v == "ACES 2.0 - SDR 100 nits (Rec.709)";
    }
    EXPECT_TRUE(aces2);
    EXPECT_TRUE(p3);
    EXPECT_FALSE(info.looks.empty());
    EXPECT_FALSE(inspectOcioConfig("/yok/boyle.ocio").error.empty());
}

TEST(ColorManagement, TextureColorSpacesByMaterialXAndOcioNames) {
    EXPECT_EQ(classifyColorSpace("lin_rec709"), ColorSpaceKind::LinearRec709);
    EXPECT_EQ(classifyColorSpace("srgb_texture"), ColorSpaceKind::SrgbRec709);
    EXPECT_EQ(classifyColorSpace("raw"), ColorSpaceKind::Data);
    EXPECT_EQ(classifyColorSpace("acescg"), ColorSpaceKind::Other);
    EXPECT_EQ(classifyColorSpace("lin_displayp3"), ColorSpaceKind::Other);
    EXPECT_EQ(classifyColorSpace("adobergb"), ColorSpaceKind::Other);
    EXPECT_EQ(classifyColorSpace("böyle-bir-uzay-yok"), ColorSpaceKind::Unknown);
    EXPECT_EQ(colorSpaceToWorking("lin_rec709"), nullptr);

    // ACEScg (AP1) kırmızısı Rec.709'da gamın dışında: (1.705, -0.130, -0.024).
    const auto ap1 = colorSpaceToWorking("acescg");
    ASSERT_NE(ap1, nullptr);
    float px[6] = {1.0f, 0.0f, 0.0f, 0.18f, 0.18f, 0.18f};
    ap1->apply(px, 2);
    EXPECT_NEAR(px[0], 1.7051f, 2e-3f);
    EXPECT_NEAR(px[1], -0.1302f, 2e-3f);
    EXPECT_NEAR(px[2], -0.0240f, 2e-3f);
    for (int k = 3; k < 6; ++k) EXPECT_NEAR(px[k], 0.18f, 1e-3f); // aynı beyaz noktası: gri gri kalır

    // AdobeRGB (gama 2.2): kodlanmış 0.5 → doğrusal ~0.218.
    const auto adobe = colorSpaceToWorking("adobergb");
    ASSERT_NE(adobe, nullptr);
    float g[3] = {0.5f, 0.5f, 0.5f};
    adobe->apply(g, 1);
    EXPECT_NEAR(g[1], std::pow(0.5f, 563.0f / 256.0f), 3e-3f);
}

TEST(ColorManagement, SavedPngUsesExactTransform) {
    // Dosyaya kayıt LUT'u değil OCIO'nun kendisini kullanır: 0.18 gri → round(0.349188·255) = 89.
    const std::filesystem::path p = std::filesystem::temp_directory_path() / "photon_aces2_gray.png";
    Image img(4, 1);
    for (int x = 0; x < 4; ++x) img.setPixel(x, 0, Color3f(0.18f));
    ASSERT_TRUE(saveImagePNG(img, p.string(), ToneMapOperator::ACES2, 0.0f, false));
    std::optional<Image> back = loadImageLDR(p.string(), TextureEncoding::Linear);
    ASSERT_TRUE(back.has_value());
    EXPECT_NEAR(back->getPixel(1, 0).r * 255.0f, 89.0f, 0.51f);
    std::filesystem::remove(p);
}

#else

TEST(ColorManagement, WithoutOcioAces2FallsBackToAces1) {
    EXPECT_FALSE(colorManagementAvailable());
    const Color3f a = toneMap(Color3f(0.18f), ToneMapOperator::ACES2);
    const Color3f b = toneMap(Color3f(0.18f), ToneMapOperator::ACES);
    EXPECT_NEAR(a.r, b.r, 1e-6f);
}

#endif // PHOTON_HAS_OCIO
