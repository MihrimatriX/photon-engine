// test_stage4_interop.cpp — Aşama 4 birlikte çalışabilirlik (USD dışa aktarımı, geniş gamut renk
// yönetimi / cICP PNG / ACEScg EXR / OCIO paketleme, KTX2 & glTF 2.0 uzantıları, MaterialX 3B
// prosedürler / Porter-Duff / UDIM / .mtlx dışa aktarıcısı) birim testleri.
#include <gtest/gtest.h>

#include "core/color/color_management.h"
#include "core/color/transfer.h"
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/io/zip.h"
#include "core/math/constants.h"
#include "core/math/transform.h"
#include "core/platform/path.h"
#include "geometry/mesh.h"
#include "io/gltf_loader.h"
#include "io/imported_model.h"
#include "io/ktx2_loader.h"
#include "io/mtlx_exporter.h"
#include "io/mtlx_graph.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "scene/camera_animation.h"
#include "scene/document.h"
#include "scene/package.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"
#include "scene/scene_node.h"
#include "scene/usd_exporter.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace photon;
namespace fs = std::filesystem;

namespace {

fs::path stage4TmpDir() {
    fs::path d = fs::temp_directory_path() / "photon_stage4_interop_test";
    fs::create_directories(d);
    return d;
}

std::string base64Encode(const uint8_t* data, size_t len) {
    static const char* kTbl = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0u;
        const uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0u;
        const uint32_t v = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kTbl[(v >> 18) & 63]);
        out.push_back(kTbl[(v >> 12) & 63]);
        out.push_back((i + 1 < len) ? kTbl[(v >> 6) & 63] : '=');
        out.push_back((i + 2 < len) ? kTbl[v & 63] : '=');
    }
    return out;
}

void pushU32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xff));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xff));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xff));
}

void pushU64(std::vector<uint8_t>& buf, uint64_t v) {
    pushU32(buf, static_cast<uint32_t>(v & 0xffffffffu));
    pushU32(buf, static_cast<uint32_t>((v >> 32) & 0xffffffffu));
}

/// Yapay KTX2 v2.0 belleği üretir (1 mip düzeyi, süper sıkıştırmasız veya ZLIB).
std::vector<uint8_t> makeSyntheticKtx2(uint32_t vkFormat, uint32_t width, uint32_t height,
                                       const std::vector<uint8_t>& levelPayload,
                                       uint32_t supercompression = 0,
                                       uint64_t uncompressedLen = 0) {
    static const uint8_t kMagic[12] = {0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<uint8_t> out(kMagic, kMagic + 12);
    pushU32(out, vkFormat);
    pushU32(out, 1); // typeSize
    pushU32(out, width);
    pushU32(out, height);
    pushU32(out, 0); // pixelDepth
    pushU32(out, 0); // layerCount
    pushU32(out, 1); // faceCount
    pushU32(out, 1); // levelCount
    pushU32(out, supercompression);
    // Index (32 bayt): dfdOffset, dfdLength, kvdOffset, kvdLength, sgdOffset, sgdLength
    pushU32(out, 0); pushU32(out, 0);
    pushU32(out, 0); pushU32(out, 0);
    pushU64(out, 0); pushU64(out, 0);
    // Level 0 index (24 bayt): byteOffset (80 + 24 = 104), byteLength, uncompressedByteLength
    const uint64_t dataOffset = 104;
    pushU64(out, dataOffset);
    pushU64(out, static_cast<uint64_t>(levelPayload.size()));
    pushU64(out, uncompressedLen > 0 ? uncompressedLen : static_cast<uint64_t>(levelPayload.size()));
    out.insert(out.end(), levelPayload.begin(), levelPayload.end());
    return out;
}

/// Minimal geçerli ZLIB (RFC 1950) saklanmış blok (uncompressed stored deflate block + Adler32).
std::vector<uint8_t> wrapZlibStored(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> z;
    z.push_back(0x78); // CMF: deflate, 32K window
    z.push_back(0x01); // FLG: FCHECK geçerli (0x7801 % 31 == 0)
    const uint16_t len = static_cast<uint16_t>(raw.size());
    const uint16_t nlen = static_cast<uint16_t>(~len);
    z.push_back(0x01); // BFINAL=1, BTYPE=00 (stored)
    z.push_back(static_cast<uint8_t>(len & 0xff));
    z.push_back(static_cast<uint8_t>((len >> 8) & 0xff));
    z.push_back(static_cast<uint8_t>(nlen & 0xff));
    z.push_back(static_cast<uint8_t>((nlen >> 8) & 0xff));
    z.insert(z.end(), raw.begin(), raw.end());
    uint32_t s1 = 1, s2 = 0;
    for (uint8_t b : raw) {
        s1 = (s1 + b) % 65521u;
        s2 = (s2 + s1) % 65521u;
    }
    const uint32_t adler = (s2 << 16) | s1;
    z.push_back(static_cast<uint8_t>((adler >> 24) & 0xff));
    z.push_back(static_cast<uint8_t>((adler >> 16) & 0xff));
    z.push_back(static_cast<uint8_t>((adler >> 8) & 0xff));
    z.push_back(static_cast<uint8_t>(adler & 0xff));
    return z;
}

uint16_t floatToHalfBits(float v) {
    // Yalnız pozitif sonlu test değerleri için IEEE 754 binary16
    uint32_t f = 0;
    std::memcpy(&f, &v, 4);
    const uint16_t sign = static_cast<uint16_t>((f >> 16) & 0x8000u);
    int exp = static_cast<int>((f >> 23) & 0xffu) - 127 + 15;
    uint32_t mant = (f >> 13) & 0x3ffu;
    if (exp <= 0) return sign;
    if (exp >= 31) return static_cast<uint16_t>(sign | 0x7c00u);
    return static_cast<uint16_t>(sign | (exp << 10) | mant);
}

} // namespace

// ── F7.15: Yerel USDA Dışa Aktarıcısı ────────────────────────────────────────────────────────

TEST(Stage4Interop, UsdaExporterHierarchyMaterialsLightsAndTimeSamples) {
    SceneGraph graph;
    auto grp = std::make_unique<SceneNode>("UrunGrubu", SceneNodeType::Group);
    grp->localTransform = Transform::translate(Vec3f(1.0f, 2.0f, 3.0f));

    auto mat = std::make_shared<DisneyMaterial>(Color3f(0.8f, 0.2f, 0.1f), 0.7f, 0.25f, 0.5f);
    mat->setAlbedoMap("/tmp/albedo_test.png");
    mat->setClearCoat(0.5f);

    std::vector<Vec3f> pos = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    std::vector<Vec3f> nrm = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}};
    std::vector<Vec2f> uv = {{0, 0}, {1, 0}, {0, 1}};
    std::vector<uint32_t> idx = {0, 1, 2};
    auto meshNode = std::make_unique<SceneNode>("UcgenParca", SceneNodeType::Mesh);
    meshNode->mesh = std::make_shared<TriangleMesh>(pos, nrm, uv, idx, mat.get());
    meshNode->material = mat;
    meshNode->transformTrack.setKey(TransformKey{0.0f, Vec3f(0, 0, 0), Vec3f(0), Vec3f(1)});
    meshNode->transformTrack.setKey(TransformKey{1.0f, Vec3f(2, 0, 0), Vec3f(0), Vec3f(1)});
    grp->addChild(std::move(meshNode));

    auto glass = std::make_shared<Dielectric>(1.52f, Color3f(0.95f, 0.98f, 1.0f), 0.05f);
    auto sphereNode = std::make_unique<SceneNode>("CamKure", SceneNodeType::Sphere);
    sphereNode->sphereRadius = 0.75f;
    sphereNode->material = glass;
    grp->addChild(std::move(sphereNode));

    graph.root()->addChild(std::move(grp));

    ProjectData data;
    // Tüm ışık türleri + DomeLight ortamı
    {
        LightDesc rect;
        rect.type = LightDesc::Type::Area;
        rect.areaShape = LightDesc::AreaShape::Rectangle;
        rect.name = "Softbox";
        rect.width = 2.0f;
        rect.height = 1.0f;
        rect.intensity = 15.0f;
        data.lights.push_back(rect);

        LightDesc disk = rect;
        disk.areaShape = LightDesc::AreaShape::Disk;
        disk.name = "DiskPanel";
        data.lights.push_back(disk);

        LightDesc tube = rect;
        tube.areaShape = LightDesc::AreaShape::Tube;
        tube.name = "TupLamba";
        data.lights.push_back(tube);

        LightDesc spot;
        spot.type = LightDesc::Type::Spot;
        spot.name = "SpotIsik";
        spot.coneAngleDeg = 40.0f;
        spot.intensity = 25.0f;
        data.lights.push_back(spot);

        LightDesc sun;
        sun.type = LightDesc::Type::Directional;
        sun.name = "Gunes";
        sun.intensity = 4.0f;
        data.lights.push_back(sun);
    }
    data.environment.kind = EnvironmentDesc::Kind::Image;
    data.environment.hdrPath = "/tmp/studio_test.hdr";
    data.environment.intensity = 1.2f;

    CameraTrack ct;
    ct.name = "AnaKamera";
    ct.fps = 24.0f;
    ct.keys.push_back(CameraKey{0.0f, Vec3f(0, 1, 5), Vec3f(0, 0, 0), 40.0f, 5.0f, 2.8f});
    ct.keys.push_back(CameraKey{1.0f, Vec3f(2, 1, 5), Vec3f(0, 0, 0), 40.0f, 5.0f, 2.8f});
    data.cameraTracks.push_back(ct);

    const std::string usda = exportSceneToUsdaText(graph, data);
    EXPECT_NE(usda.find("#usda 1.0"), std::string::npos);
    EXPECT_NE(usda.find("upAxis = \"Y\""), std::string::npos);
    // Öteleme (1, 2, 3) satır-vektör matrix4d'de 4. satırda olmalı
    EXPECT_NE(usda.find("(1, 2, 3, 1)"), std::string::npos);
    EXPECT_NE(usda.find("def Mesh \"UcgenParca\""), std::string::npos);
    EXPECT_NE(usda.find("def Sphere \"CamKure\""), std::string::npos);
    EXPECT_NE(usda.find("xformOp:transform.timeSamples"), std::string::npos);
    EXPECT_NE(usda.find("UsdPreviewSurface"), std::string::npos);
    EXPECT_NE(usda.find("UsdUVTexture"), std::string::npos);
    EXPECT_NE(usda.find("def RectLight"), std::string::npos);
    EXPECT_NE(usda.find("def DiskLight"), std::string::npos);
    EXPECT_NE(usda.find("def CylinderLight"), std::string::npos);
    EXPECT_NE(usda.find("def SphereLight"), std::string::npos);
    EXPECT_NE(usda.find("ShapingAPI"), std::string::npos);
    EXPECT_NE(usda.find("def DistantLight"), std::string::npos);
    EXPECT_NE(usda.find("def DomeLight"), std::string::npos);
    EXPECT_NE(usda.find("float xformOp:rotateY = 90\n"), std::string::npos); // motorun 0°'si USD kubbesinin 90°'si
    EXPECT_NE(usda.find("def Camera"), std::string::npos);

    const fs::path outPath = stage4TmpDir() / "scene_export.usda";
    std::string err;
    ASSERT_TRUE(exportSceneToUsda(pathToUtf8(outPath), graph, data, {}, &err)) << err;
    EXPECT_TRUE(fs::is_regular_file(outPath));
}

// ── F7.19: Geniş Gamut Matrisler, PQ, cICP PNG, ACEScg EXR, OCIO Paketleme ───────────────────

TEST(Stage4Interop, WideGamutMatricesPqAndNativeColorClassification) {
    // 1. Bradford matris tersleri ve akromatik beyaz nokta korunumu
    const Color3f samples[] = {
        Color3f(1.0f, 1.0f, 1.0f),
        Color3f(0.8f, 0.2f, 0.1f),
        Color3f(0.15f, 0.65f, 0.35f),
        Color3f(0.05f, 0.12f, 0.90f),
    };
    for (const Color3f& s : samples) {
        const Color3f rtAces = acescgToRec709(rec709ToAcescg(s));
        const Color3f rtP3 = displayP3ToRec709(rec709ToDisplayP3(s));
        const Color3f rt2020 = rec2020ToRec709(rec709ToRec2020(s));
        EXPECT_NEAR(rtAces.r, s.r, 1e-4f);
        EXPECT_NEAR(rtAces.g, s.g, 1e-4f);
        EXPECT_NEAR(rtAces.b, s.b, 1e-4f);
        EXPECT_NEAR(rtP3.r, s.r, 1e-4f);
        EXPECT_NEAR(rtP3.g, s.g, 1e-4f);
        EXPECT_NEAR(rtP3.b, s.b, 1e-4f);
        EXPECT_NEAR(rt2020.r, s.r, 1e-4f);
        EXPECT_NEAR(rt2020.g, s.g, 1e-4f);
        EXPECT_NEAR(rt2020.b, s.b, 1e-4f);
    }
    const Color3f wAces = rec709ToAcescg(Color3f(1.0f));
    EXPECT_NEAR(wAces.r, 1.0f, 1e-3f);
    EXPECT_NEAR(wAces.g, 1.0f, 1e-3f);
    EXPECT_NEAR(wAces.b, 1.0f, 1e-3f);

    // 2. SMPTE ST.2084 PQ EOTF/OETF terslenebilirliği
    for (float lin : {0.0f, 0.001f, 0.01f, 0.1f, 0.5f, 1.0f}) {
        const float enc = pqEncode(lin);
        const float dec = pqDecode(enc);
        EXPECT_NEAR(dec, lin, 1e-5f) << "lin=" << lin;
    }

    // 3. OCIO olmadan bile yerel renk uzayı sınıflandırması ve dönüştürücü
    const WorkingColorSpace prev = workingColorSpace();
    setWorkingColorSpace(WorkingColorSpace::LinearRec709);
    EXPECT_EQ(classifyColorSpace("srgb_texture"), ColorSpaceKind::SrgbRec709);
    EXPECT_EQ(classifyColorSpace("raw"), ColorSpaceKind::Data);
    EXPECT_EQ(classifyColorSpace("acescg"), ColorSpaceKind::Other);
    auto conv = colorSpaceToWorking("acescg");
    ASSERT_NE(conv, nullptr);
    float px[3] = {1.0f, 0.0f, 0.0f};
    conv->apply(px, 1);
    const Color3f expected = acescgToRec709(Color3f(1.0f, 0.0f, 0.0f));
    EXPECT_NEAR(px[0], expected.r, 1e-4f);
    EXPECT_NEAR(px[1], expected.g, 1e-4f);
    EXPECT_NEAR(px[2], expected.b, 1e-4f);

    setWorkingColorSpace(WorkingColorSpace::ACEScg);
    EXPECT_STREQ(workingColorSpaceName(workingColorSpace()), "ACEScg (AP1)");
    setWorkingColorSpace(prev);
}

TEST(Stage4Interop, CicpPngWideGamutExrAndOcioPackageBundling) {
    Image img(4, 4);
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) img.setPixel(x, y, Color3f(0.8f, 0.25f, 0.1f));

    // 1. Display P3 ve Rec.2100 PQ PNG + cICP kutucuğu doğrulaması
    const fs::path p3Path = stage4TmpDir() / "out_p3.png";
    const fs::path pqPath = stage4TmpDir() / "out_pq.png";
    ASSERT_TRUE(saveImagePNGColorSpace(img, pathToUtf8(p3Path), ToneMapOperator::AgX, 0.0f, OutputColorSpace::DisplayP3));
    ASSERT_TRUE(saveImagePNGColorSpace(img, pathToUtf8(pqPath), ToneMapOperator::Linear, 0.0f, OutputColorSpace::Rec2100PQ, true, 100.0f));

    const auto p3Cicp = readPngCicp(pathToUtf8(p3Path));
    ASSERT_TRUE(p3Cicp.has_value());
    EXPECT_EQ(p3Cicp->colorPrimaries, 12u);
    EXPECT_EQ(p3Cicp->transferFunction, 13u);
    EXPECT_EQ(p3Cicp->matrixCoeffs, 0u);
    EXPECT_EQ(p3Cicp->fullRange, 1u);

    const auto pqCicp = readPngCicp(pathToUtf8(pqPath));
    ASSERT_TRUE(pqCicp.has_value());
    EXPECT_EQ(pqCicp->colorPrimaries, 9u);
    EXPECT_EQ(pqCicp->transferFunction, 16u);

    // 2. ACEScg EXR + colorSpace özniteliği
    const fs::path exrPath = stage4TmpDir() / "out_acescg.exr";
    ASSERT_TRUE(saveImageEXRColorSpace(img, pathToUtf8(exrPath), OutputColorSpace::LinearACEScg));
    const auto attrs = readExrStringAttributes(pathToUtf8(exrPath));
    bool foundAcesAttr = false;
    for (const auto& [k, v] : attrs)
        if (k == "colorSpace" && v == "ACEScg") foundAcesAttr = true;
    EXPECT_TRUE(foundAcesAttr);
    const auto reloaded = loadImageEXR(pathToUtf8(exrPath));
    ASSERT_TRUE(reloaded.has_value());
    const Color3f expAces = rec709ToAcescg(Color3f(0.8f, 0.25f, 0.1f));
    EXPECT_NEAR(reloaded->getPixel(1, 1).r, expAces.r, 1e-3f);
    EXPECT_NEAR(reloaded->getPixel(1, 1).g, expAces.g, 1e-3f);

    // 3. .photonpack OCIO yapılandırma + .cube LUT paketleme döngüsü
    const fs::path ocioDir = stage4TmpDir() / "custom_ocio";
    fs::create_directories(ocioDir / "luts");
    const fs::path cfgPath = ocioDir / "studio.ocio";
    const fs::path lutPath = ocioDir / "luts" / "film_look.cube";
    {
        std::ofstream f(cfgPath);
        f << "ocio_profile_version: 2\nsearch_path: luts\n";
        std::ofstream l(lutPath);
        l << "TITLE \"Test\"\nLUT_1D_SIZE 2\n0 0 0\n1 1 1\n";
    }
    SceneGraph graph;
    auto sp = std::make_unique<SceneNode>("Kure", SceneNodeType::Sphere);
    sp->material = std::make_shared<DisneyMaterial>(Color3f(0.5f), 0.0f, 0.5f, 0.5f);
    graph.root()->addChild(std::move(sp));

    ProjectData data;
    OcioView view;
    view.config = pathToUtf8(cfgPath);
    view.display = "sRGB";
    view.view = "ACES";
    data.render["ocio"] = ocioViewToJson(view);

    const fs::path packPath = stage4TmpDir() / "ocio_bundle.photonpack";
    const fs::path extractDir = stage4TmpDir() / "ocio_extracted";
    fs::remove_all(extractDir);
    std::string err;
    ASSERT_TRUE(savePackage(pathToUtf8(packPath), graph, data, &err)) << err;

    SceneGraph outGraph;
    ProjectData outData;
    ASSERT_TRUE(loadPackage(pathToUtf8(packPath), outGraph, outData, &err, pathToUtf8(extractDir))) << err;
    const OcioView loadedView = ocioViewFromJson(outData.render.value("ocio", nlohmann::json::object()));
    EXPECT_FALSE(loadedView.config.empty());
    EXPECT_TRUE(fs::is_regular_file(pathFromUtf8(loadedView.config)));
    EXPECT_TRUE(fs::is_regular_file(pathFromUtf8(loadedView.config).parent_path() / "luts" / "film_look.cube"));
}

// ── F7.20: Yerel KTX2 Çözücüsü ve glTF 2.0 Uzantıları ────────────────────────────────────────

TEST(Stage4Interop, Ktx2DecoderUncompressedZlibHdrAndBc1) {
    // 1. Sıkıştırmasız 2x2 RGBA8 UNORM (VK_FORMAT_R8G8B8A8_UNORM = 37)
    const std::vector<uint8_t> rgbaRaw = {
        255, 0, 0, 255,    0, 255, 0, 255,
        0, 0, 255, 255,    255, 255, 0, 255,
    };
    const auto ktxRaw = makeSyntheticKtx2(37, 2, 2, rgbaRaw, 0);
    EXPECT_TRUE(isKtx2Bytes(ktxRaw.data(), ktxRaw.size()));
    Ktx2Image img;
    std::string err;
    ASSERT_TRUE(decodeKtx2Memory(ktxRaw.data(), ktxRaw.size(), img, &err)) << err;
    EXPECT_EQ(img.width, 2);
    EXPECT_EQ(img.height, 2);
    EXPECT_FALSE(img.isHdr);
    ASSERT_EQ(img.rgba8.size(), 16u);
    EXPECT_EQ(img.rgba8[0], 255u);
    EXPECT_EQ(img.rgba8[5], 255u);

    // 2. ZLIB süper sıkıştırmalı (scheme = 3) RGBA8 SRGB (VK_FORMAT_R8G8B8A8_SRGB = 43)
    const auto zPayload = wrapZlibStored(rgbaRaw);
    const auto ktxZlib = makeSyntheticKtx2(43, 2, 2, zPayload, 3, rgbaRaw.size());
    Ktx2Image imgZ;
    ASSERT_TRUE(decodeKtx2Memory(ktxZlib.data(), ktxZlib.size(), imgZ, &err)) << err;
    EXPECT_TRUE(imgZ.isSrgb);
    EXPECT_EQ(imgZ.rgba8, rgbaRaw);

    // 3. HDR RGBA16_SFLOAT (VK_FORMAT_R16G16B16A16_SFLOAT = 97)
    std::vector<uint8_t> hdrBytes;
    const uint16_t hVals[4] = {floatToHalfBits(2.5f), floatToHalfBits(0.5f), floatToHalfBits(0.25f), floatToHalfBits(1.0f)};
    for (uint16_t h : hVals) {
        hdrBytes.push_back(static_cast<uint8_t>(h & 0xff));
        hdrBytes.push_back(static_cast<uint8_t>((h >> 8) & 0xff));
    }
    const auto ktxHdr = makeSyntheticKtx2(97, 1, 1, hdrBytes, 0);
    Ktx2Image imgHdr;
    ASSERT_TRUE(decodeKtx2Memory(ktxHdr.data(), ktxHdr.size(), imgHdr, &err)) << err;
    EXPECT_TRUE(imgHdr.isHdr);
    EXPECT_NEAR(imgHdr.hdr.getPixel(0, 0).r, 2.5f, 1e-2f);
    EXPECT_NEAR(imgHdr.hdr.getPixel(0, 0).g, 0.5f, 1e-2f);

    // 4. BC1/DXT1 4x4 blok (VK_FORMAT_BC1_RGBA_UNORM_BLOCK = 133): saf kırmızı RGB565=0xF800, c1=0x0000, idx=0
    const std::vector<uint8_t> bc1Block = {0x00, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const auto ktxBc1 = makeSyntheticKtx2(133, 4, 4, bc1Block, 0);
    Ktx2Image imgBc1;
    ASSERT_TRUE(decodeKtx2Memory(ktxBc1.data(), ktxBc1.size(), imgBc1, &err)) << err;
    ASSERT_EQ(imgBc1.rgba8.size(), 4u * 4u * 4u);
    EXPECT_EQ(imgBc1.rgba8[0], 255u);
    EXPECT_EQ(imgBc1.rgba8[1], 0u);
    EXPECT_EQ(imgBc1.rgba8[2], 0u);
}

TEST(Stage4Interop, GltfVariantsAnimationsBasisuKtx2AndMirroredNode) {
    // 1x1 mavi KTX2 + üçgen tamponu + zaman/konum animasyon tamponu
    const std::vector<uint8_t> ktx = makeSyntheticKtx2(43, 1, 1, {16, 48, 240, 255}, 0);
    const std::string ktxUri = "data:image/ktx2;base64," + base64Encode(ktx.data(), ktx.size());

    // Tampon: [0..35]: 3 pozisyon (36B), [36..59]: 3 UV (24B), [60..67]: 2 zaman (8B), [68..91]: 2 öteleme (24B) = 92B
    std::vector<uint8_t> bin(92, 0);
    const float pos[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const float uv[6] = {0, 0, 1, 0, 0, 1};
    const float times[2] = {0.0f, 1.0f};
    const float trans[6] = {0, 0, 0, 3, 0, 0};
    std::memcpy(bin.data() + 0, pos, sizeof(pos));
    std::memcpy(bin.data() + 36, uv, sizeof(uv));
    std::memcpy(bin.data() + 60, times, sizeof(times));
    std::memcpy(bin.data() + 68, trans, sizeof(trans));
    const std::string binUri = "data:application/octet-stream;base64," + base64Encode(bin.data(), bin.size());

    const std::string gltfJson =
        "{\n"
        "  \"asset\": {\"version\": \"2.0\"},\n"
        "  \"extensionsUsed\": [\"KHR_texture_basisu\", \"KHR_materials_variants\", \"KHR_materials_anisotropy\"],\n"
        "  \"extensions\": {\"KHR_materials_variants\": {\"variants\": [{\"name\": \"Kirmizi\"}, {\"name\": \"Mavi\"}]}},\n"
        "  \"buffers\": [{\"uri\": \"" + binUri + "\", \"byteLength\": 92}],\n"
        "  \"bufferViews\": [\n"
        "    {\"buffer\": 0, \"byteOffset\": 0, \"byteLength\": 36},\n"
        "    {\"buffer\": 0, \"byteOffset\": 36, \"byteLength\": 24},\n"
        "    {\"buffer\": 0, \"byteOffset\": 60, \"byteLength\": 8},\n"
        "    {\"buffer\": 0, \"byteOffset\": 68, \"byteLength\": 24}\n"
        "  ],\n"
        "  \"accessors\": [\n"
        "    {\"bufferView\": 0, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\", \"min\": [0,0,0], \"max\": [1,1,0]},\n"
        "    {\"bufferView\": 1, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC2\"},\n"
        "    {\"bufferView\": 2, \"componentType\": 5126, \"count\": 2, \"type\": \"SCALAR\", \"min\": [0], \"max\": [1]},\n"
        "    {\"bufferView\": 3, \"componentType\": 5126, \"count\": 2, \"type\": \"VEC3\"}\n"
        "  ],\n"
        "  \"images\": [{\"uri\": \"" + ktxUri + "\", \"mimeType\": \"image/ktx2\"}],\n"
        "  \"textures\": [{\"extensions\": {\"KHR_texture_basisu\": {\"source\": 0}}}],\n"
        "  \"materials\": [\n"
        "    {\"name\": \"MatKirmizi\", \"pbrMetallicRoughness\": {\"baseColorFactor\": [0.9, 0.1, 0.1, 1.0], \"baseColorTexture\": {\"index\": 0}, \"roughnessFactor\": 0.3}, \"extensions\": {\"KHR_materials_anisotropy\": {\"anisotropyStrength\": 0.75}}},\n"
        "    {\"name\": \"MatMavi\", \"pbrMetallicRoughness\": {\"baseColorFactor\": [0.1, 0.2, 0.9, 1.0], \"roughnessFactor\": 0.4}}\n"
        "  ],\n"
        "  \"meshes\": [{\"name\": \"Panel\", \"primitives\": [{\"attributes\": {\"POSITION\": 0, \"TEXCOORD_0\": 1}, \"material\": 0, \"extensions\": {\"KHR_materials_variants\": {\"mappings\": [{\"material\": 0, \"variants\": [0]}, {\"material\": 1, \"variants\": [1]}]}}}]}],\n"
        "  \"nodes\": [{\"name\": \"AynaliDugum\", \"mesh\": 0, \"scale\": [-1, 1, 1]}],\n"
        "  \"scenes\": [{\"nodes\": [0]}],\n"
        "  \"scene\": 0,\n"
        "  \"animations\": [{\"name\": \"Kaydir\", \"samplers\": [{\"input\": 2, \"output\": 3, \"interpolation\": \"LINEAR\"}], \"channels\": [{\"sampler\": 0, \"target\": {\"node\": 0, \"path\": \"translation\"}}]}]\n"
        "}\n";

    const fs::path gltfPath = stage4TmpDir() / "f720_test.gltf";
    {
        std::ofstream f(gltfPath);
        f << gltfJson;
    }

    std::string err;
    const ImportedModel model = GltfLoader::loadModel(pathToUtf8(gltfPath), &err);
    ASSERT_TRUE(err.empty()) << err;
    ASSERT_EQ(model.materialVariants.size(), 2u);
    EXPECT_EQ(model.materialVariants[0], "Kirmizi");
    EXPECT_EQ(model.materialVariants[1], "Mavi");
    ASSERT_EQ(model.meshes.size(), 1u);
    EXPECT_EQ(model.meshes[0].variantMaterials.size(), 2u);

    auto mat0 = std::dynamic_pointer_cast<DisneyMaterial>(model.meshes[0].material);
    ASSERT_NE(mat0, nullptr);
    EXPECT_FALSE(mat0->albedoMap().empty());
    EXPECT_TRUE(fs::is_regular_file(pathFromUtf8(mat0->albedoMap())));
    EXPECT_NEAR(mat0->anisotropy(), 0.75f, 1e-3f);

    ASSERT_EQ(model.nodeAnimations.size(), 1u);
    EXPECT_EQ(model.nodeAnimations[0].clipName, "Kaydir");
    EXPECT_EQ(model.nodeAnimations[0].nodeName, "AynaliDugum");
    ASSERT_GE(model.nodeAnimations[0].keys.size(), 2u);
    EXPECT_NEAR(model.nodeAnimations[0].keys.back().translation.x, 3.0f, 1e-3f);

    // GltfLoader::load (düzleştirilmiş dünya uzayı): aynalı (-1,1,1) düğümde sarma yönü çevrilmeli → geometrik normal -Z değil +Z
    const GltfLoadResult flat = GltfLoader::load(pathToUtf8(gltfPath), nullptr);
    ASSERT_EQ(flat.meshes.size(), 1u);
    const auto& fp = flat.meshes[0]->positions();
    const auto& fi = flat.meshes[0]->indices();
    ASSERT_EQ(fi.size(), 3u);
    const Vec3f gNorm = (fp[fi[1]] - fp[fi[0]]).cross(fp[fi[2]] - fp[fi[0]]);
    // x -> -x aynasında (0,0,0),(-1,0,0),(0,1,0) normali tersine döner; sarma çevrimiyle tekrar +Z olmalı
    EXPECT_GT(gNorm.z, 0.0f);
}

// ── F7.17: MaterialX 3B Prosedürler, Porter-Duff, UDIM ve Yerel .mtlx Dışa Aktarımı ──────────

TEST(Stage4Interop, MaterialX3DProceduralsPorterDuffUdimAndExporter) {
    // 1. 3B prosedürel grafik (Position, Noise3d, Fractal3d, CellNoise3d, WorleyNoise3d) + Porter-Duff Over
    {
        mtlx::Graph g;
        const int p = g.add(mtlx::Op::Position, 3, {});
        const int amp = g.constant(mtlx::Value::splat(1.0f), 1);
        const int pivot = g.constant(mtlx::Value::splat(0.0f), 1);
        const int n3 = g.add(mtlx::Op::Noise3d, 1, {amp, pivot, p});
        const int f3 = g.add(mtlx::Op::Fractal3d, 1, {amp, g.constant(mtlx::Value::splat(2.0f), 1), g.constant(mtlx::Value::splat(0.5f), 1), p}, 3);
        const int c3 = g.add(mtlx::Op::CellNoise3d, 1, {p});
        const int w3 = g.add(mtlx::Op::WorleyNoise3d, 1, {p, g.constant(mtlx::Value::splat(1.0f), 1)}, 0);
        EXPECT_TRUE(g.uses3D(n3));
        EXPECT_TRUE(g.uses3D(f3));
        EXPECT_TRUE(g.uses3D(c3));
        EXPECT_TRUE(g.uses3D(w3));

        const mtlx::Value va = g.eval3D(n3, Vec3f(0.25f, 0.5f, 0.75f), Vec3f(0, 1, 0));
        const mtlx::Value vb = g.eval3D(n3, Vec3f(2.75f, -1.3f, 4.1f), Vec3f(0, 1, 0));
        EXPECT_TRUE(std::isfinite(va[0]) && std::isfinite(vb[0]));
        EXPECT_NE(va[0], vb[0]);
        EXPECT_GE(g.eval3D(c3, Vec3f(1.2f, 3.4f, 5.6f), Vec3f(0, 1, 0))[0], 0.0f);
        EXPECT_GE(g.eval3D(w3, Vec3f(1.2f, 3.4f, 5.6f), Vec3f(0, 1, 0))[0], 0.0f);

        // Porter-Duff Over: fg=(0.5, 0, 0, 0.5) premult over bg=(0, 0.4, 0, 1.0) → (0.5, 0.2, 0, 1.0)
        const int fg = g.constant(mtlx::Value{{0.5f, 0.0f, 0.0f, 0.5f}}, 4);
        const int bg = g.constant(mtlx::Value{{0.0f, 0.4f, 0.0f, 1.0f}}, 4);
        const int ov = g.add(mtlx::Op::Over, 4, {fg, bg});
        const mtlx::Value res = g.eval(ov, Vec2f(0.5f, 0.5f));
        EXPECT_NEAR(res[0], 0.5f, 1e-4f);
        EXPECT_NEAR(res[1], 0.2f, 1e-4f);
        EXPECT_NEAR(res[3], 1.0f, 1e-4f);
    }

    // 2. UDIM karo çözümleme ve örnekleme (<UDIM> → 1001 kırmızı, 1002 yeşil)
    {
        const fs::path udimDir = stage4TmpDir() / "udim";
        fs::create_directories(udimDir);
        Image redImg(2, 2), greenImg(2, 2);
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 2; ++x) {
                redImg.setPixel(x, y, Color3f(1.0f, 0.0f, 0.0f));
                greenImg.setPixel(x, y, Color3f(0.0f, 1.0f, 0.0f));
            }
        const fs::path t1001 = udimDir / "albedo_1001.png";
        const fs::path t1002 = udimDir / "albedo_1002.png";
        ASSERT_TRUE(saveImagePNG(redImg, pathToUtf8(t1001), ToneMapOperator::Linear, 0.0f, false));
        ASSERT_TRUE(saveImagePNG(greenImg, pathToUtf8(t1002), ToneMapOperator::Linear, 0.0f, false));

        const std::string pattern = pathToUtf8(udimDir / "albedo_<UDIM>.png");
        const auto tiles = mtlx::resolveUdimTiles(pattern);
        ASSERT_EQ(tiles.size(), 2u);
        EXPECT_EQ(tiles[0].first, 1001);
        EXPECT_EQ(tiles[1].first, 1002);

        mtlx::GraphImage gi;
        gi.udimTiles.push_back(mtlx::UdimTile{0, 0, std::make_shared<Image>(redImg), nullptr});
        gi.udimTiles.push_back(mtlx::UdimTile{1, 0, std::make_shared<Image>(greenImg), nullptr});
        const mtlx::Value s0 = gi.sample(0.5f, 0.5f);
        const mtlx::Value s1 = gi.sample(1.5f, 0.5f);
        EXPECT_GT(s0[0], 0.9f);
        EXPECT_LT(s0[1], 0.1f);
        EXPECT_GT(s1[1], 0.9f);
        EXPECT_LT(s1[0], 0.1f);
    }

    // 3. Yerel MaterialX 1.39 (.mtlx) XML dışa aktarıcısı (open_pbr_surface & standard_surface)
    {
        DisneyMaterial dm(Color3f(0.2f, 0.6f, 0.8f), 0.9f, 0.2f, 0.5f);
        dm.setClearCoat(0.4f);
        dm.setAlbedoMap("/textures/car_paint.png");
        dm.setNormalMap("/textures/car_normal.png");

        const std::string openPbr = exportMaterialToMtlxText(dm, "ArabaBoyasi", MtlxSurfaceModel::OpenPBR);
        EXPECT_NE(openPbr.find("version=\"1.39\""), std::string::npos);
        EXPECT_NE(openPbr.find("<open_pbr_surface"), std::string::npos);
        EXPECT_NE(openPbr.find("car_paint.png"), std::string::npos);
        EXPECT_NE(openPbr.find("car_normal.png"), std::string::npos);

        const std::string stdSurf = exportMaterialToMtlxText(dm, "ArabaBoyasi", MtlxSurfaceModel::StandardSurface);
        EXPECT_NE(stdSurf.find("<standard_surface"), std::string::npos);
        EXPECT_NE(stdSurf.find("<surfacematerial"), std::string::npos);
    }
}

// Malzemenin PBR ayarları MaterialX düğümleri olarak yazılır: kanal, aralık, ters, çarpan, tekrar ve döndürme,
// AO, DirectX normal, Specular/Glossiness. Aynı dokunun aynı okunuşu bir kez yer alır; dokular kopyalanır.
TEST(Stage4Interop, MaterialXExportKeepsPbrSettings) {
    namespace fs = std::filesystem;
    // PHOTON_KEEP_MTLX verilirse dosyalar orada kalır (dış doğrulayıcı için).
    const char* keep = std::getenv("PHOTON_KEEP_MTLX");
    const fs::path dir = keep ? fs::path(keep) : fs::temp_directory_path() / "photon_mtlx_export_test";
    std::error_code ec;
    fs::create_directories(dir / "a", ec);
    fs::create_directories(dir / "b", ec);
    auto png = [&](const fs::path& p, uint8_t alpha) {
        std::vector<uint8_t> px(4 * 4 * 4, 128);
        for (size_t i = 3; i < px.size(); i += 4) px[i] = alpha;
        EXPECT_TRUE(saveRGBA8PNG(px.data(), 4, 4, pathToUtf8(p), false));
        return pathToUtf8(p);
    };
    const std::string color = png(dir / "a" / "doku.png", 255), orm = png(dir / "b" / "doku.png", 255);
    const std::string normal = png(dir / "a" / "normal.png", 255), mask = png(dir / "a" / "maske.png", 90);
    auto count = [](const std::string& s, const std::string& what) {
        int n = 0;
        for (size_t p = s.find(what); p != std::string::npos; p = s.find(what, p + 1)) ++n;
        return n;
    };
    auto read = [](const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), {});
    };

    DisneyMaterial m(Color3f(1.0f), 1.0f, 0.4f, 0.5f);
    PbrMaps maps;
    maps.tint = Color3f(0.9f, 0.5f, 0.25f);
    maps.roughnessMin = 0.2f;
    maps.roughnessMax = 0.7f;
    maps.normalDirectX = true;
    maps.normalStrength = 0.8f;
    maps.ao.path = orm;
    maps.aoStrength = 0.5f;
    m.setPbrMaps(maps);
    m.setAlbedoMap(color);
    m.setRoughnessMap(orm);
    m.setMetalnessMap(orm);
    m.setNormalMap(normal);
    m.setOpacityMap(mask);
    m.setTextureScale(3.0f);
    TexturePlacement turned;
    turned.rotation = 30.0f;
    m.setTexturePlacement(turned);
    m.setFlakes(2.0f, 0.004f, 0.3f, Color3f(0.9f));

    for (const MtlxSurfaceModel model : {MtlxSurfaceModel::OpenPBR, MtlxSurfaceModel::StandardSurface}) {
        const fs::path file = dir / (model == MtlxSurfaceModel::OpenPBR ? "orm.mtlx" : "orm_std.mtlx");
        std::string error;
        std::vector<std::string> notes;
        ASSERT_TRUE(exportMaterialToMtlx(pathToUtf8(file), m, "Boyalı Metal", model, &error, &notes)) << error;
        const std::string xml = read(file);
        // İki klasördeki aynı adlı doku çakışmaz; ORM'in üç kanalı tek görüntüden okunur.
        EXPECT_EQ(count(xml, "<image "), 4) << xml;
        EXPECT_NE(xml.find("_dokular/doku.png"), std::string::npos);
        EXPECT_NE(xml.find("_dokular/doku_2.png"), std::string::npos);
        EXPECT_TRUE(fs::exists(dir / (pathToUtf8(file.stem()) + "_dokular") / "doku_2.png"));
        EXPECT_NE(xml.find("name=\"outlow\" type=\"float\" value=\"0.2\""), std::string::npos);
        EXPECT_NE(xml.find("name=\"outhigh\" type=\"float\" value=\"0.7\""), std::string::npos);
        EXPECT_NE(xml.find("value=\"0.9, 0.5, 0.25\""), std::string::npos);
        EXPECT_NE(xml.find("name=\"index\" type=\"integer\" value=\"3\""), std::string::npos); // maske alfadan
        EXPECT_NE(xml.find("<normalmap "), std::string::npos);
        EXPECT_NE(xml.find("<combine2 name=\"uv_rotate\""), std::string::npos);
        // MaterialX'in v'si yukarı bakar: motorun matrisindeki (2.598, -1.5) burada (2.598, +1.5) olur.
        EXPECT_NE(xml.find("value=\"2.59808, 1.5\""), std::string::npos) << xml;
        EXPECT_NE(xml.find("value=\"-1.5, 2.59808\""), std::string::npos);
        ASSERT_EQ(notes.size(), 1u);
        EXPECT_EQ(notes[0], "Metalik pullar");
    }

    DisneyMaterial sg(Color3f(0.5f), 0.0f, 1.0f, 0.5f);
    PbrMaps gloss;
    gloss.specGloss = true;
    gloss.specularFactor = Color3f(0.9f, 0.7f, 0.4f);
    gloss.specularColorMap = color;
    gloss.roughnessMin = 1.0f;
    gloss.roughnessMax = 0.0f;
    sg.setPbrMaps(gloss);
    sg.setAlbedoMap(color);
    sg.setRoughnessMap(orm);
    ASSERT_TRUE(exportMaterialToMtlx(pathToUtf8(dir / "specgloss.mtlx"), sg, "SpecGloss"));
    const std::string xml = read(dir / "specgloss.mtlx");
    EXPECT_NE(xml.find("name=\"base_metalness\" type=\"float\" nodegraph="), std::string::npos);
    EXPECT_NE(xml.find("<ifgreatereq name=\"metalness\""), std::string::npos); // F0 < 0.04 metal sayılmaz
    EXPECT_EQ(xml.find("\"raw\""), std::string::npos);                          // MaterialX'te adı "none"
    EXPECT_EQ(count(xml, "<image "), 2);

    // Cam: hacim rengi ve mesafesi geçirgenliğe yazılır.
    Dielectric glass(1.5f, Color3f(1.0f), 0.0f);
    glass.setAbsorption(Color3f(0.9f, 0.4f, 0.1f), 0.02f);
    ASSERT_TRUE(exportMaterialToMtlx(pathToUtf8(dir / "cam.mtlx"), glass, "Cam"));
    EXPECT_NE(read(dir / "cam.mtlx").find("name=\"transmission_depth\" type=\"float\" value=\"0.02\""), std::string::npos);
    if (!keep) fs::remove_all(dir, ec);
}
