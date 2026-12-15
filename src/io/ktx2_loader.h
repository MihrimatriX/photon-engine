// ktx2_loader.h — Yerel KTX2 (Khronos Texture 2.0) çözücüsü (F7.20).
// Harici libktx/BasisU bağımlılığı olmadan KTX2 v2.0 başlığını, düzey dizinini, ZLIB
// süper sıkıştırmasını ve yaygın piksel biçimlerini (R8, RG8, RGB8, RGBA8 sRGB/UNORM,
// RGBA16_SFLOAT, RGBA32_SFLOAT, BC1/DXT1, BC3/DXT5) çözer.
#pragma once

#include "core/image/image.h"

#include <cstdint>
#include <string>
#include <vector>

namespace photon {

struct Ktx2Image {
    int width = 0;
    int height = 0;
    bool isSrgb = false;
    bool isHdr = false;
    std::vector<uint8_t> rgba8; ///< LDR çıktısı (w * h * 4, üstten alta)
    Image hdr;                  ///< HDR çıktısı (isHdr == true iken)
};

/// Bayt dizisinin KTX2 2.0 imzasıyla başlayıp başlamadığını denetler.
bool isKtx2Bytes(const uint8_t* bytes, size_t size);

/// Bellekteki KTX2 verisinin 0. mip düzeyini çözer. Başarısızsa false ve @p error dolar.
bool decodeKtx2Memory(const uint8_t* bytes, size_t size, Ktx2Image& out, std::string* error = nullptr);

/// Diskten .ktx2 dosyasını çözer.
bool decodeKtx2File(const std::string& path, Ktx2Image& out, std::string* error = nullptr);

/// KTX2 belleğini/dosyasını çözüp motorun türetilmiş doku önbelleğine PNG (LDR) veya EXR (HDR)
/// olarak yazar ve önbellek yolunu döner (başarısızsa boş).
std::string cacheDecodedKtx2(const uint8_t* bytes, size_t size, std::string* error = nullptr);
std::string cacheDecodedKtx2File(const std::string& path, std::string* error = nullptr);

} // namespace photon
