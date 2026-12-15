// ktx2_loader.cpp — Yerel KTX2 (Khronos Texture 2.0) ayrıştırıcı ve piksel/BC1/BC3 çözücüsü (F7.20).
#include "io/ktx2_loader.h"

#include "core/image/image_io.h"
#include "core/io/zip.h"
#include "core/platform/path.h"
#include "io/imported_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace photon {
namespace {

constexpr uint8_t kKtx2Magic[12] = {0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n'};

// Vulkan VkFormat değerleri (KTX2 spesifikasyonu §3.3)
constexpr uint32_t kVkR8Unorm = 9;
constexpr uint32_t kVkR8Srgb = 15;
constexpr uint32_t kVkR8G8Unorm = 16;
constexpr uint32_t kVkR8G8Srgb = 22;
constexpr uint32_t kVkR8G8B8Unorm = 23;
constexpr uint32_t kVkR8G8B8Srgb = 29;
constexpr uint32_t kVkR8G8B8A8Unorm = 37;
constexpr uint32_t kVkR8G8B8A8Srgb = 43;
constexpr uint32_t kVkB8G8R8A8Unorm = 44;
constexpr uint32_t kVkB8G8R8A8Srgb = 50;
constexpr uint32_t kVkR16G16B16A16Sfloat = 97;
constexpr uint32_t kVkR32G32B32A32Sfloat = 109;
constexpr uint32_t kVkBc1RgbUnorm = 131;
constexpr uint32_t kVkBc1RgbSrgb = 132;
constexpr uint32_t kVkBc1RgbaUnorm = 133;
constexpr uint32_t kVkBc1RgbaSrgb = 134;
constexpr uint32_t kVkBc3Unorm = 137;
constexpr uint32_t kVkBc3Srgb = 138;

uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8u)); }
uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) | (static_cast<uint32_t>(p[3]) << 24u);
}
uint64_t rd64(const uint8_t* p) {
    return static_cast<uint64_t>(rd32(p)) | (static_cast<uint64_t>(rd32(p + 4)) << 32u);
}

float halfToFloat(uint16_t h) {
    const uint32_t sign = (static_cast<uint32_t>(h) & 0x8000u) << 16u;
    const uint32_t exp = (h >> 10u) & 0x1Fu;
    const uint32_t frac = h & 0x03FFu;
    uint32_t f = 0;
    if (exp == 0) {
        if (frac == 0) f = sign;
        else {
            float v = static_cast<float>(frac) / 1024.0f * std::ldexp(1.0f, -14);
            return sign ? -v : v;
        }
    } else if (exp == 31) {
        f = sign | 0x7F800000u | (frac << 13u);
    } else {
        f = sign | ((exp + 112u) << 23u) | (frac << 13u);
    }
    float out = 0.0f;
    std::memcpy(&out, &f, sizeof(out));
    return out;
}

void unpackRgb565(uint16_t c, uint8_t out[3]) {
    const uint8_t r5 = static_cast<uint8_t>((c >> 11u) & 0x1Fu);
    const uint8_t g6 = static_cast<uint8_t>((c >> 5u) & 0x3Fu);
    const uint8_t b5 = static_cast<uint8_t>(c & 0x1Fu);
    out[0] = static_cast<uint8_t>((r5 << 3u) | (r5 >> 2u));
    out[1] = static_cast<uint8_t>((g6 << 2u) | (g6 >> 4u));
    out[2] = static_cast<uint8_t>((b5 << 3u) | (b5 >> 2u));
}

void decodeBc1Block(const uint8_t* blk, uint8_t rgba[16][4], bool allowAlpha) {
    const uint16_t c0 = rd16(blk);
    const uint16_t c1 = rd16(blk + 2);
    const uint32_t bits = rd32(blk + 4);
    uint8_t pal[4][4]{};
    unpackRgb565(c0, pal[0]); pal[0][3] = 255;
    unpackRgb565(c1, pal[1]); pal[1][3] = 255;
    if (c0 > c1 || !allowAlpha) {
        for (int k = 0; k < 3; ++k) {
            pal[2][k] = static_cast<uint8_t>((2 * pal[0][k] + pal[1][k] + 1) / 3);
            pal[3][k] = static_cast<uint8_t>((pal[0][k] + 2 * pal[1][k] + 1) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; ++k) {
            pal[2][k] = static_cast<uint8_t>((pal[0][k] + pal[1][k]) / 2);
            pal[3][k] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    for (int i = 0; i < 16; ++i) {
        const uint32_t code = (bits >> (2u * static_cast<uint32_t>(i))) & 3u;
        std::memcpy(rgba[i], pal[code], 4);
    }
}

void decodeBc3Block(const uint8_t* blk, uint8_t rgba[16][4]) {
    const uint8_t a0 = blk[0], a1 = blk[1];
    uint8_t apal[8]{a0, a1};
    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i)
            apal[i + 1] = static_cast<uint8_t>(((7 - i) * a0 + i * a1 + 3) / 7);
    } else {
        for (int i = 1; i <= 4; ++i)
            apal[i + 1] = static_cast<uint8_t>(((5 - i) * a0 + i * a1 + 2) / 5);
        apal[6] = 0;
        apal[7] = 255;
    }
    uint64_t abits = 0;
    for (int i = 0; i < 6; ++i) abits |= static_cast<uint64_t>(blk[2 + i]) << (8u * static_cast<uint64_t>(i));
    decodeBc1Block(blk + 8, rgba, false);
    for (int i = 0; i < 16; ++i) {
        const uint32_t acode = static_cast<uint32_t>((abits >> (3u * static_cast<uint32_t>(i))) & 7u);
        rgba[i][3] = apal[acode];
    }
}

uint64_t fnv1aBytes(const uint8_t* p, size_t n) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

} // namespace

bool isKtx2Bytes(const uint8_t* bytes, size_t size) {
    return bytes && size >= 12 && std::memcmp(bytes, kKtx2Magic, 12) == 0;
}

bool decodeKtx2Memory(const uint8_t* bytes, size_t size, Ktx2Image& out, std::string* error) {
    out = Ktx2Image{};
    if (!isKtx2Bytes(bytes, size) || size < 80 + 24) {
        if (error) *error = "Geçersiz veya kesilmiş KTX2 başlığı";
        return false;
    }

    const uint32_t vkFormat = rd32(bytes + 12);
    const uint32_t pixelWidth = rd32(bytes + 20);
    const uint32_t pixelHeight = std::max(1u, rd32(bytes + 24));
    const uint32_t levelCount = std::max(1u, rd32(bytes + 40));
    const uint32_t supercomp = rd32(bytes + 44);

    if (pixelWidth == 0 || pixelWidth > 16384 || pixelHeight > 16384) {
        if (error) *error = "KTX2 boyutları geçersiz";
        return false;
    }
    if (size < 80u + static_cast<size_t>(levelCount) * 24u) {
        if (error) *error = "KTX2 düzey dizini eksik";
        return false;
    }

    // Düzey 0 (en yüksek çözünürlük)
    const uint64_t byteOffset = rd64(bytes + 80);
    const uint64_t byteLength = rd64(bytes + 88);
    const uint64_t uncompLen = rd64(bytes + 96);
    if (byteOffset > size || byteLength > size - byteOffset) {
        if (error) *error = "KTX2 düzey 0 tampon sınırı dışında";
        return false;
    }

    if (vkFormat == 0) {
        if (error) *error = "KTX2 BasisLZ/UASTC (vkFormat=0) bu derlemede yerleşik çözülemiyor";
        return false;
    }

    std::vector<uint8_t> inflated;
    const uint8_t* lvlData = bytes + byteOffset;
    size_t lvlSize = static_cast<size_t>(byteLength);
    if (supercomp == 0) {
        // Sıkıştırmasız
    } else if (supercomp == 3) {
        if (!zlibInflate(lvlData, lvlSize, inflated)) {
            if (error) *error = "KTX2 ZLIB süper sıkıştırması açılamadı";
            return false;
        }
        if (uncompLen > 0 && inflated.size() < uncompLen) {
            if (error) *error = "KTX2 ZLIB açılmış boyut eksik";
            return false;
        }
        lvlData = inflated.data();
        lvlSize = inflated.size();
    } else {
        if (error) *error = "KTX2 desteklenmeyen süper sıkıştırma şeması (" + std::to_string(supercomp) + ")";
        return false;
    }

    out.width = static_cast<int>(pixelWidth);
    out.height = static_cast<int>(pixelHeight);
    const size_t nPix = static_cast<size_t>(pixelWidth) * static_cast<size_t>(pixelHeight);

    switch (vkFormat) {
        case kVkR8Unorm:
        case kVkR8Srgb:
            if (lvlSize < nPix) { if (error) *error = "KTX2 R8 veri eksik"; return false; }
            out.isSrgb = (vkFormat == kVkR8Srgb);
            out.rgba8.resize(nPix * 4);
            for (size_t i = 0; i < nPix; ++i) {
                out.rgba8[i * 4 + 0] = out.rgba8[i * 4 + 1] = out.rgba8[i * 4 + 2] = lvlData[i];
                out.rgba8[i * 4 + 3] = 255;
            }
            return true;
        case kVkR8G8Unorm:
        case kVkR8G8Srgb:
            if (lvlSize < nPix * 2) { if (error) *error = "KTX2 RG8 veri eksik"; return false; }
            out.isSrgb = (vkFormat == kVkR8G8Srgb);
            out.rgba8.resize(nPix * 4);
            for (size_t i = 0; i < nPix; ++i) {
                out.rgba8[i * 4 + 0] = lvlData[i * 2 + 0];
                out.rgba8[i * 4 + 1] = lvlData[i * 2 + 1];
                out.rgba8[i * 4 + 2] = 0;
                out.rgba8[i * 4 + 3] = 255;
            }
            return true;
        case kVkR8G8B8Unorm:
        case kVkR8G8B8Srgb:
            if (lvlSize < nPix * 3) { if (error) *error = "KTX2 RGB8 veri eksik"; return false; }
            out.isSrgb = (vkFormat == kVkR8G8B8Srgb);
            out.rgba8.resize(nPix * 4);
            for (size_t i = 0; i < nPix; ++i) {
                out.rgba8[i * 4 + 0] = lvlData[i * 3 + 0];
                out.rgba8[i * 4 + 1] = lvlData[i * 3 + 1];
                out.rgba8[i * 4 + 2] = lvlData[i * 3 + 2];
                out.rgba8[i * 4 + 3] = 255;
            }
            return true;
        case kVkR8G8B8A8Unorm:
        case kVkR8G8B8A8Srgb:
            if (lvlSize < nPix * 4) { if (error) *error = "KTX2 RGBA8 veri eksik"; return false; }
            out.isSrgb = (vkFormat == kVkR8G8B8A8Srgb);
            out.rgba8.assign(lvlData, lvlData + nPix * 4);
            return true;
        case kVkB8G8R8A8Unorm:
        case kVkB8G8R8A8Srgb:
            if (lvlSize < nPix * 4) { if (error) *error = "KTX2 BGRA8 veri eksik"; return false; }
            out.isSrgb = (vkFormat == kVkB8G8R8A8Srgb);
            out.rgba8.resize(nPix * 4);
            for (size_t i = 0; i < nPix; ++i) {
                out.rgba8[i * 4 + 0] = lvlData[i * 4 + 2];
                out.rgba8[i * 4 + 1] = lvlData[i * 4 + 1];
                out.rgba8[i * 4 + 2] = lvlData[i * 4 + 0];
                out.rgba8[i * 4 + 3] = lvlData[i * 4 + 3];
            }
            return true;
        case kVkR16G16B16A16Sfloat: {
            if (lvlSize < nPix * 8) { if (error) *error = "KTX2 RGBA16F veri eksik"; return false; }
            out.isHdr = true;
            out.hdr = Image(out.width, out.height);
            for (int y = 0; y < out.height; ++y) {
                for (int x = 0; x < out.width; ++x) {
                    const size_t o = (static_cast<size_t>(y) * pixelWidth + static_cast<size_t>(x)) * 8;
                    out.hdr.setPixel(x, y, Color3f(halfToFloat(rd16(lvlData + o)),
                                                   halfToFloat(rd16(lvlData + o + 2)),
                                                   halfToFloat(rd16(lvlData + o + 4))));
                }
            }
            return true;
        }
        case kVkR32G32B32A32Sfloat: {
            if (lvlSize < nPix * 16) { if (error) *error = "KTX2 RGBA32F veri eksik"; return false; }
            out.isHdr = true;
            out.hdr = Image(out.width, out.height);
            for (int y = 0; y < out.height; ++y) {
                for (int x = 0; x < out.width; ++x) {
                    const size_t o = (static_cast<size_t>(y) * pixelWidth + static_cast<size_t>(x)) * 16;
                    float rgb[3];
                    std::memcpy(rgb, lvlData + o, sizeof(rgb));
                    out.hdr.setPixel(x, y, Color3f(rgb[0], rgb[1], rgb[2]));
                }
            }
            return true;
        }
        case kVkBc1RgbUnorm:
        case kVkBc1RgbSrgb:
        case kVkBc1RgbaUnorm:
        case kVkBc1RgbaSrgb:
        case kVkBc3Unorm:
        case kVkBc3Srgb: {
            const bool isBc3 = (vkFormat == kVkBc3Unorm || vkFormat == kVkBc3Srgb);
            const bool allowAlpha = (vkFormat == kVkBc1RgbaUnorm || vkFormat == kVkBc1RgbaSrgb);
            out.isSrgb = (vkFormat == kVkBc1RgbSrgb || vkFormat == kVkBc1RgbaSrgb || vkFormat == kVkBc3Srgb);
            const size_t bxCount = (pixelWidth + 3u) / 4u;
            const size_t byCount = (pixelHeight + 3u) / 4u;
            const size_t blkBytes = isBc3 ? 16u : 8u;
            if (lvlSize < bxCount * byCount * blkBytes) {
                if (error) *error = "KTX2 BC1/BC3 blok verisi eksik";
                return false;
            }
            out.rgba8.resize(nPix * 4);
            for (size_t by = 0; by < byCount; ++by) {
                for (size_t bx = 0; bx < bxCount; ++bx) {
                    uint8_t blkPx[16][4];
                    const uint8_t* blk = lvlData + (by * bxCount + bx) * blkBytes;
                    if (isBc3) decodeBc3Block(blk, blkPx);
                    else decodeBc1Block(blk, blkPx, allowAlpha);
                    for (size_t py = 0; py < 4; ++py) {
                        const size_t y = by * 4 + py;
                        if (y >= pixelHeight) continue;
                        for (size_t px = 0; px < 4; ++px) {
                            const size_t x = bx * 4 + px;
                            if (x >= pixelWidth) continue;
                            std::memcpy(&out.rgba8[(y * pixelWidth + x) * 4], blkPx[py * 4 + px], 4);
                        }
                    }
                }
            }
            return true;
        }
        default:
            if (error) *error = "KTX2 desteklenmeyen VkFormat (" + std::to_string(vkFormat) + ")";
            return false;
    }
}

bool decodeKtx2File(const std::string& path, Ktx2Image& out, std::string* error) {
    std::ifstream f(pathFromUtf8(path), std::ios::binary);
    if (!f) {
        if (error) *error = "KTX2 dosyası açılamadı: " + path;
        return false;
    }
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return decodeKtx2Memory(bytes.data(), bytes.size(), out, error);
}

std::string cacheDecodedKtx2(const uint8_t* bytes, size_t size, std::string* error) {
    Ktx2Image img;
    if (!decodeKtx2Memory(bytes, size, img, error)) return {};
    char keyBuf[64];
    std::snprintf(keyBuf, sizeof(keyBuf), "ktx2_%016llx_%zu",
                  static_cast<unsigned long long>(fnv1aBytes(bytes, size)), size);
    if (img.isHdr) {
        return cacheDerivedImage(img.hdr, keyBuf);
    }
    const std::string outPath = derivedTexturePath(keyBuf, ".png");
    if (outPath.empty()) return {};
    std::error_code ec;
    if (std::filesystem::exists(pathFromUtf8(outPath), ec)) return outPath;
    const std::string tmp = outPath + ".tmp.png";
    if (!saveRGBA8PNG(img.rgba8.data(), img.width, img.height, tmp, false)) return {};
    std::filesystem::rename(pathFromUtf8(tmp), pathFromUtf8(outPath), ec);
    return ec ? std::string() : outPath;
}

std::string cacheDecodedKtx2File(const std::string& path, std::string* error) {
    std::ifstream f(pathFromUtf8(path), std::ios::binary);
    if (!f) {
        if (error) *error = "KTX2 dosyası açılamadı: " + path;
        return {};
    }
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return cacheDecodedKtx2(bytes.data(), bytes.size(), error);
}

} // namespace photon
