// test_import.cpp — Model içe aktarma testleri: glTF düğüm ağacındaki ebeveyn ötelemesinin
// konumlara uygulanması ve OBJ/MTL Kd renginin Lambertian malzemeye atanması.
// Küçük dosyalar geçici klasöre yazılıp yüklenir.
#include <gtest/gtest.h>
#include <cmath>
#include "core/image/image_io.h"
#include "core/image/image.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "io/gltf_loader.h"
#include "io/obj_loader.h"
#include "materials/lambertian.h"
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace photon;

TEST(GltfLoader, ParentTranslationMovesPositions) {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "photon_gltf_xform";
    fs::create_directories(dir);
    fs::path binPath = dir / "buf.bin";
    fs::path gltfPath = dir / "box.gltf";

    std::vector<unsigned char> bytes(42, 0);
    float verts[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    std::memcpy(bytes.data(), verts, sizeof(verts));
    uint16_t idx[3] = {0, 1, 2};
    std::memcpy(bytes.data() + 36, idx, sizeof(idx));
    {
        std::ofstream out(binPath, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    {
        std::ofstream out(gltfPath);
        out << R"({
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [
    {"children": [1], "translation": [1.0, 0.0, 0.0]},
    {"mesh": 0, "translation": [2.0, 0.0, 0.0]}
  ],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"},
    {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 36, "byteLength": 6}
  ],
  "buffers": [{"uri": "buf.bin", "byteLength": 42}]
})";
    }

    auto loaded = GltfLoader::load(gltfPath.string(), nullptr);
    fs::remove_all(dir);
    ASSERT_EQ(loaded.meshes.size(), 1u);
    ASSERT_FALSE(loaded.meshes[0]->positions().empty());
    EXPECT_NEAR(loaded.meshes[0]->positions()[0].x, 3.0f, 1e-3f);
    EXPECT_NEAR(loaded.meshes[0]->positions()[0].y, 0.0f, 1e-3f);
}

TEST(ObjLoader, MtlDiffuseIsAssigned) {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "photon_obj_mtl";
    fs::create_directories(dir);
    fs::path objPath = dir / "tri.obj";
    fs::path mtlPath = dir / "tri.mtl";
    {
        std::ofstream mtl(mtlPath);
        mtl << "newmtl red\nKd 0.2 0.8 0.1\n";
    }
    {
        std::ofstream obj(objPath);
        obj << "mtllib tri.mtl\nusemtl red\n";
        obj << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    }
    auto loaded = ObjLoader::load(objPath.string(), nullptr);
    fs::remove_all(dir);
    ASSERT_EQ(loaded.meshes.size(), 1u);
    ASSERT_EQ(loaded.materials.size(), 1u);
    // Yalnız Kd verilmiş: speküleri kapalı (Ks = 0) saf difüz, düzenlenebilir malzeme.
    auto* d = dynamic_cast<DisneyMaterial*>(loaded.materials[0].get());
    ASSERT_NE(d, nullptr);
    EXPECT_NEAR(d->baseColor().r, 0.2f, 1e-4f);
    EXPECT_NEAR(d->baseColor().g, 0.8f, 1e-4f);
    EXPECT_NEAR(d->baseColor().b, 0.1f, 1e-4f);
    EXPECT_NEAR(d->specular(), 0.0f, 1e-6f);
    EXPECT_NEAR(d->metallic(), 0.0f, 1e-6f);
    EXPECT_EQ(loaded.meshes[0]->numTriangles(), 1u);
}

TEST(ObjLoader, FullMtlPbrTexturesAndGlass) {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "photon_obj_mtl_f417";
    fs::create_directories(dir);
    // 1x1 geçerli PNG doku
    static const unsigned char kPng[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53,
        0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41, 0x54, 0x08, 0xD7, 0x63, 0xF8, 0xCF, 0xC0, 0x00,
        0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xDD, 0x8D, 0xB0, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E,
        0x44, 0xAE, 0x42, 0x60, 0x82};
    for (const char* name : {"albedo.png", "bump.png", "rough.png", "metal.png", "emit.png"}) {
        std::ofstream t(dir / name, std::ios::binary);
        t.write(reinterpret_cast<const char*>(kPng), sizeof(kPng));
    }
    fs::path objPath = dir / "scene.obj";
    fs::path mtlPath = dir / "scene.mtl";
    {
        std::ofstream mtl(mtlPath);
        mtl << "newmtl car_paint\n"
            << "Kd 0.8 0.1 0.1\n"
            << "Pm 0.85\n"
            << "Pr 0.25\n"
            << "Pc 0.6\n"
            << "Pcr 0.08\n"
            << "Ke 0.2 0.05 0.0\n"
            << "map_Kd albedo.png\n"
            << "norm bump.png\n" // PBR uzantısı: normal haritası (map_Bump'ta içerik mavimsi olmalı)
            << "map_Pr rough.png\n"
            << "map_Pm metal.png\n"
            << "map_Ke emit.png\n\n"
            << "newmtl crystal_glass\n"
            << "illum 7\n"
            << "d 0.0\n"
            << "Ni 1.52\n"
            << "Tf 0.9 0.95 1.0\n";
    }
    {
        std::ofstream obj(objPath);
        obj << "mtllib scene.mtl\n"
            << "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
            << "vt 0 0\nvt 1 0\nvt 0 1\n"
            << "o Body\nusemtl car_paint\nf 1/1 2/2 3/3\n"
            << "o Glass\nusemtl crystal_glass\nf 1/1 2/2 3/3\n";
    }
    auto loaded = ObjLoader::load(objPath.string(), nullptr);
    fs::remove_all(dir);
    ASSERT_EQ(loaded.materials.size(), 2u);
    auto* paint = dynamic_cast<DisneyMaterial*>(loaded.materials[0].get());
    ASSERT_NE(paint, nullptr);
    EXPECT_NEAR(paint->metallic(), 0.85f, 1e-4f);
    EXPECT_NEAR(paint->roughness(), 0.25f, 1e-4f);
    EXPECT_NEAR(paint->clearCoat(), 0.6f, 1e-4f);
    EXPECT_NEAR(paint->clearCoatRoughness(), 0.08f, 1e-4f);
    EXPECT_NEAR(paint->emission().r, 0.2f, 1e-4f);
    EXPECT_FALSE(paint->albedoMap().empty());
    EXPECT_FALSE(paint->normalMap().empty());
    EXPECT_FALSE(paint->roughnessMap().empty());
    EXPECT_FALSE(paint->metalnessMap().empty());
    EXPECT_FALSE(paint->emissionMap().empty());

    auto* glass = dynamic_cast<Dielectric*>(loaded.materials[1].get());
    ASSERT_NE(glass, nullptr);
    EXPECT_NEAR(glass->ior(), 1.52f, 1e-4f);
    EXPECT_NEAR(glass->tint().b, 1.0f, 1e-4f);
}

// F4.17: MTL'nin tamamı eşlenir (parlaklık, PBR uzantısı, dokular, saydamlık, ışıma, cam) ve aynı
// malzemeyi kullanan parçalar onu paylaşır.
TEST(ObjLoader, MtlMapsToEditableMaterials) {
    namespace fs = std::filesystem;
    fs::path dir = fs::temp_directory_path() / "photon_obj_mtl_full";
    fs::remove_all(dir);
    fs::create_directories(dir / "tex");
    {
        Image albedo(4, 4), normal(4, 4), bump(4, 4);
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x) {
                albedo.setPixel(x, y, Color3f(0.9f, 0.1f, 0.1f));
                normal.setPixel(x, y, Color3f(0.5f, 0.5f, 1.0f));
                bump.setPixel(x, y, Color3f(0.5f));
            }
        ASSERT_TRUE(saveImagePNG(albedo, (dir / "tex" / "wood.png").string(), ToneMapOperator::Linear, 0.0f));
        ASSERT_TRUE(saveImagePNG(normal, (dir / "tex" / "wood_n.png").string(), ToneMapOperator::Linear, 0.0f));
        ASSERT_TRUE(saveImagePNG(bump, (dir / "tex" / "gray_bump.png").string(), ToneMapOperator::Linear, 0.0f));
    }
    {
        std::ofstream mtl(dir / "m.mtl");
        mtl << "newmtl phong\nKd 0.5 0.4 0.3\nKs 0.5 0.5 0.5\nNs 198\n"
               // Windows'tan taşınmış mutlak yol: dosya adı OBJ'nin yanındaki tex/ altında değil,
               // ama göreli yol ters eğik çizgiyle yazılmış olan bulunur.
               "map_Kd tex\\wood.png\nmap_Bump tex/wood_n.png\n"
               "newmtl pbr\nKd 0.9 0.9 0.9\nPr 0.35\nPm 1.0\nPc 0.6\nPcr 0.1\nmap_Bump tex/gray_bump.png\n"
               "newmtl glass\nKd 0.2 0.6 0.3\nNi 1.45\nNs 900\nillum 7\n"
               "newmtl ghost\nKd 0.7 0.7 0.7\nd 0.25\nKe 2 1 0.5\n";
    }
    {
        std::ofstream obj(dir / "m.obj");
        obj << "mtllib m.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nv 1 1 0\nvt 0 0\nvt 1 0\nvt 0 1\n"
               "o a\nusemtl phong\nf 1/1 2/2 3/3\n"
               "o b\nusemtl pbr\nf 2/1 4/2 3/3\n"
               "o c\nusemtl glass\nf 1/1 2/2 4/3\n"
               "o d\nusemtl ghost\nf 1/1 4/2 3/3\n"
               "o e\nusemtl phong\nf 4/1 2/2 3/3\n";
    }
    auto loaded = ObjLoader::load((dir / "m.obj").string(), nullptr);
    ASSERT_EQ(loaded.materials.size(), 5u);

    auto* phong = dynamic_cast<DisneyMaterial*>(loaded.materials[0].get());
    ASSERT_NE(phong, nullptr);
    EXPECT_NEAR(phong->specular(), 0.5f, 1e-3f);
    EXPECT_NEAR(phong->roughness(), std::pow(2.0f / 200.0f, 0.25f), 1e-3f); // α = √(2/(Ns+2)) = 0.1
    EXPECT_FALSE(phong->albedoMap().empty());
    EXPECT_NEAR(phong->baseColor().r, 1.0f, 1e-6f); // doku rengin kendisi
    EXPECT_FALSE(phong->normalMap().empty()) << "mavimsi map_Bump normal haritasıdır";
    EXPECT_EQ(loaded.materials[4].get(), loaded.materials[0].get()) << "aynı usemtl aynı malzemeyi paylaşır";

    auto* pbr = dynamic_cast<DisneyMaterial*>(loaded.materials[1].get());
    ASSERT_NE(pbr, nullptr);
    EXPECT_NEAR(pbr->roughness(), 0.35f, 1e-4f);
    EXPECT_NEAR(pbr->metallic(), 1.0f, 1e-4f);
    EXPECT_NEAR(pbr->clearCoat(), 0.6f, 1e-4f);
    EXPECT_TRUE(pbr->normalMap().empty()) << "gri kabartma haritası normal haritası sanılmaz";

    auto* glass = dynamic_cast<Dielectric*>(loaded.materials[2].get());
    ASSERT_NE(glass, nullptr);
    EXPECT_NEAR(glass->ior(), 1.45f, 1e-4f);
    EXPECT_NEAR(glass->tint().g, 0.6f, 1e-4f);

    auto* ghost = dynamic_cast<DisneyMaterial*>(loaded.materials[3].get());
    ASSERT_NE(ghost, nullptr);
    EXPECT_NEAR(ghost->baseOpacity(), 0.25f, 1e-4f);
    EXPECT_NEAR(ghost->emission().r, 2.0f, 1e-4f);
    EXPECT_NEAR(ghost->emission().b, 0.5f, 1e-4f);
    fs::remove_all(dir);
}
