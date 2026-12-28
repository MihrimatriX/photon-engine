// Görüntü stilleri (scene/image_styles.h): ayarlardan stilin tanınması, kullanıcı dosyası, küçük resim.
#include <gtest/gtest.h>

#include "core/platform/path.h"
#include "engine/quality_preset.h"
#include "scene/image_styles.h"

#include <filesystem>
#include <fstream>
#include <set>

using namespace photon;

TEST(ImageStyles, BuiltinsAreDistinctAndRecognised) {
    const auto& s = builtinImageStyles();
    ASSERT_GE(s.size(), 6u);
    EXPECT_TRUE(s.front().imager.isIdentity());
    std::set<std::string> ids;
    for (int i = 0; i < static_cast<int>(s.size()); ++i) {
        EXPECT_TRUE(ids.insert(s[static_cast<size_t>(i)].id).second);
        EXPECT_EQ(findImageStyle(s, s[static_cast<size_t>(i)].tmo, s[static_cast<size_t>(i)].imager), i);
    }
    ImagerSettings im;
    im.contrast = 1.37f;
    EXPECT_EQ(findImageStyle(s, ToneMapOperator::PBRNeutral, im), -1);
    // Kapalı parıltının yarıçapı görüntüyü değiştirmez: hâlâ Nötr.
    ImagerSettings off;
    off.bloomRadius = 0.2f;
    EXPECT_EQ(findImageStyle(s, ToneMapOperator::PBRNeutral, off), 0);
}

TEST(ImageStyles, UserStylesSurviveSaveAndBadFiles) {
    const std::filesystem::path f = std::filesystem::temp_directory_path() / "photon_test_styles.json";
    std::vector<ImageStyle> in = {builtinImageStyles()[1], builtinImageStyles()[2]};
    in[0].user = true;
    in[0].name = "Çekim ışığı";
    ASSERT_TRUE(saveUserImageStyles(pathToUtf8(f), in)); // yalnız kullanıcınınki yazılır
    const auto back = loadUserImageStyles(pathToUtf8(f));
    ASSERT_EQ(back.size(), 1u);
    EXPECT_EQ(back[0].name, "Çekim ışığı");
    EXPECT_TRUE(back[0].user);
    EXPECT_EQ(findImageStyle(back, in[0].tmo, in[0].imager), 0);
    { std::ofstream(f) << R"([{"name":"a","toneMap":"x"},{"name":"b","toneMap":3},7])"; }
    const auto partial = loadUserImageStyles(pathToUtf8(f));
    ASSERT_EQ(partial.size(), 1u);
    EXPECT_EQ(partial[0].name, "b");
    { std::ofstream(f) << "{bozuk"; }
    EXPECT_TRUE(loadUserImageStyles(pathToUtf8(f)).empty());
    std::filesystem::remove(f);
}

TEST(ImageStyles, ThumbnailCropsCenterAndAverages) {
    // 40×10: sol ve sağ onar piksel kırmızı, orta 20×10 kareli siyah/beyaz (ortalaması 0.5).
    Image src(40, 10);
    for (int y = 0; y < 10; ++y)
        for (int x = 0; x < 40; ++x)
            src.setPixel(x, y, x < 10 || x >= 30 ? Color3f(5.0f, 0.0f, 0.0f) : Color3f((x + y) % 2 ? 1.0f : 0.0f));
    const Image t = cropDownsample(src, 10, 5);
    for (int y = 0; y < 5; ++y)
        for (int x = 0; x < 10; ++x) {
            EXPECT_NEAR(t.getPixel(x, y).r, 0.5f, 1e-5f);
            EXPECT_NEAR(t.getPixel(x, y).g, 0.5f, 1e-5f);
        }
    ImagerSettings gray;
    gray.saturation = 0.0f;
    Image red(2, 2);
    for (int i = 0; i < 4; ++i) red.setPixel(i % 2, i / 2, Color3f(0.6f, 0.1f, 0.1f));
    const auto px = styledThumbnail(red, ToneMapOperator::Linear, gray, 0.0f);
    ASSERT_EQ(px.size(), 16u);
    EXPECT_NEAR(px[0], px[1], 1);
    EXPECT_EQ(px[3], 255);
    EXPECT_EQ(cropDownsample(src, 100, 50).width(), 100); // büyütme de geçerli
}

TEST(QualityPreset, DefaultsAreStandardAndEditsAreCustom) {
    RenderSettings rs;
    int spp = 256; // OutputSettings'in varsayılanı
    EXPECT_EQ(findQualityPreset(rs, spp), 1);
    for (int i = 0; i < static_cast<int>(kQualityPresets.size()); ++i) {
        applyQualityPreset(i, rs, spp);
        EXPECT_EQ(findQualityPreset(rs, spp), i);
    }
    rs.maxBounces = 7;
    EXPECT_EQ(findQualityPreset(rs, spp), -1);
    applyQualityPreset(9, rs, spp); // geçersiz sıra: dokunulmaz
    EXPECT_EQ(rs.maxBounces, 7);
}
