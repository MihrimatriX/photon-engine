// test_material_library.cpp — Uygulamayla gelen malzeme kütüphanesi: boyut, kimliklerin tekliği, fiziksel
// değer aralıkları, her preset'ten malzeme kurulabilmesi ve kütüphane araması (Türkçe katlama, etiketler,
// çok sözcüklü sorgu).
#include <gtest/gtest.h>

#include "scene/material_library.h"

#include <set>
#include <string>

using namespace photon;

namespace {

void expectUnit(const Color3f& c, const std::string& what) {
    EXPECT_GE(c.r, 0.0f) << what;
    EXPECT_GE(c.g, 0.0f) << what;
    EXPECT_GE(c.b, 0.0f) << what;
    EXPECT_LE(c.r, 1.0f) << what;
    EXPECT_LE(c.g, 1.0f) << what;
    EXPECT_LE(c.b, 1.0f) << what;
}

} // namespace

TEST(MaterialLibraryContent, ShippedLibraryIsLargeAndPhysicallyValid) {
    MaterialLibrary lib;
    ASSERT_TRUE(lib.loadFromDirectory(PHOTON_ASSETS_DIR "/materials"));
    EXPECT_GE(lib.presets().size(), 240u);
    std::set<std::string> ids;
    for (const MaterialPreset& p : lib.presets()) {
        EXPECT_TRUE(ids.insert(p.id).second) << "tekrarlanan kimlik: " << p.id;
        EXPECT_FALSE(p.name.empty()) << p.id;
        expectUnit(p.baseColor, p.id + " baseColor");
        expectUnit(p.edgeTint, p.id + " edgeTint");
        expectUnit(p.absorbColor, p.id + " absorption");
        EXPECT_GE(p.roughness, 0.0f) << p.id;
        EXPECT_LE(p.roughness, 1.0f) << p.id;
        EXPECT_GE(p.metallic, 0.0f) << p.id;
        EXPECT_LE(p.metallic, 1.0f) << p.id;
        if (p.kind == MaterialKind::Glass) {
            EXPECT_GT(p.ior, 1.0f) << p.id;
            EXPECT_LT(p.ior, 2.6f) << p.id;
            EXPECT_GT(p.absorbDistance, 0.0f) << p.id;
        }
        EXPECT_NE(MaterialLibrary::createMaterial(p), nullptr) << p.id;
    }
    std::set<std::string> cats;
    for (const std::string& c : lib.categories()) cats.insert(c);
    for (const char* c : {"Plastik", "Metal", "Cam", "Boya", "Kumaş", "Kauçuk", "Yarı Saydam", "Seramik", "Işık"})
        EXPECT_EQ(cats.count(c), 1u) << c;
    // Üretilen preset'lerin İngilizce etiketleri var (arama için).
    const MaterialPreset* brushed = lib.findById("brushed_stainless");
    ASSERT_NE(brushed, nullptr);
    EXPECT_FALSE(brushed->tags.empty());
    EXPECT_GT(brushed->anisotropy, 0.0f);
}

TEST(MaterialLibraryContent, SearchFoldsTurkishAndUsesTags) {
    MaterialLibrary lib;
    ASSERT_TRUE(lib.loadFromDirectory(PHOTON_ASSETS_DIR "/materials"));
    const MaterialPreset* steel = lib.findById("brushed_stainless");
    ASSERT_NE(steel, nullptr);
    EXPECT_TRUE(presetMatchesSearch(*steel, ""));
    EXPECT_TRUE(presetMatchesSearch(*steel, "celik"));           // aksansız yazım
    EXPECT_TRUE(presetMatchesSearch(*steel, "ÇELİK"));           // büyük harf
    EXPECT_TRUE(presetMatchesSearch(*steel, "steel"));           // İngilizce etiket
    EXPECT_TRUE(presetMatchesSearch(*steel, "fırçalanmış  paslanmaz")); // çok sözcük, sıra serbest
    EXPECT_TRUE(presetMatchesSearch(*steel, "metal"));           // kategori
    EXPECT_FALSE(presetMatchesSearch(*steel, "paslanmaz krom"));
    EXPECT_FALSE(presetMatchesSearch(*steel, "plastik"));

    // Kimlik de aranır (elle yazılmış, etiketsiz preset'lerde İngilizce ad kimlikte).
    const MaterialPreset* chrome = lib.findById("chrome");
    ASSERT_NE(chrome, nullptr);
    EXPECT_TRUE(presetMatchesSearch(*chrome, "chrome"));

    int abs = 0, gems = 0;
    for (const MaterialPreset& p : lib.presets()) {
        if (presetMatchesSearch(p, "abs")) ++abs;
        if (presetMatchesSearch(p, "gem")) ++gems;
    }
    EXPECT_GE(abs, 10);
    EXPECT_GE(gems, 6);
}

TEST(MaterialLibraryContent, ThumbnailShowsTintedGlassColour) {
    MaterialLibrary lib;
    ASSERT_TRUE(lib.loadFromDirectory(PHOTON_ASSETS_DIR "/materials"));
    // Renkli cam: kartta küre çapı kadar yolda tam adındaki renk (gerçek değer mm ölçeğinde).
    const MaterialPreset* ruby = lib.findById("ruby");
    ASSERT_NE(ruby, nullptr);
    ASSERT_EQ(ruby->kind, MaterialKind::Glass);
    EXPECT_LT(ruby->absorbDistance, 0.05f);
    const MaterialPreset t = libraryThumbnailPreset(*ruby);
    EXPECT_FLOAT_EQ(t.absorbDistance, kThumbnailSphereDiameter);
    EXPECT_FLOAT_EQ(t.absorbColor.r, ruby->absorbColor.r);
    EXPECT_FLOAT_EQ(t.ior, ruby->ior);
    EXPECT_NE(presetSignature(t), presetSignature(*ruby)); // küçük resim önbelleği ayrı anahtar alır

    // Renksiz cam ve cam olmayan malzemeler aynen kalır (önbellekteki küçük resimleri geçerli).
    for (const char* id : {"clear_glass", "brushed_stainless", "wax"}) {
        const MaterialPreset* p = lib.findById(id);
        ASSERT_NE(p, nullptr) << id;
        EXPECT_EQ(presetSignature(libraryThumbnailPreset(*p)), presetSignature(*p)) << id;
    }
}
