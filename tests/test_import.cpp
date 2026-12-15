// test_import.cpp — Model içe aktarma testleri: glTF düğüm ağacındaki ebeveyn ötelemesinin
// konumlara uygulanması ve OBJ/MTL Kd renginin Lambertian malzemeye atanması.
// Küçük dosyalar geçici klasöre yazılıp yüklenir.
#include <gtest/gtest.h>
#include "io/gltf_loader.h"
#include "io/obj_loader.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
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
    auto* disney = dynamic_cast<DisneyMaterial*>(loaded.materials[0].get());
    ASSERT_NE(disney, nullptr);
    EXPECT_NEAR(disney->baseColor().r, 0.2f, 1e-4f);
    EXPECT_NEAR(disney->baseColor().g, 0.8f, 1e-4f);
    EXPECT_NEAR(disney->baseColor().b, 0.1f, 1e-4f);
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
            << "map_Bump bump.png\n"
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
