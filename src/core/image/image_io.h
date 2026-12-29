// image_io.h — Görüntü okuma/yazma: PNG/JPG (8-bit, ton eşlenmiş), EXR (half float, doğrusal),
// HDR/EXR/LDR yükleme. 8-bit dokular sRGB ya da doğrusal (veri) olarak çözülür.
// Kural: renk dokuları sRGB kodludur ve doğrusala çevrilir; normal/pürüzlülük haritaları
// "veri"dir, eğri uygulanmaz.
#pragma once

/// @file image_io.h
/// @brief Image loading and saving utilities for PhotonEngine.
///
/// All paths are UTF-8. All images are top row first.

#include "core/color/color_management.h"
#include "core/image/image.h"
#include "core/image/tone_mapping.h"
#include <string>
#include <optional>
#include <cstdint>
#include <vector>

namespace photon {

/// Doku olarak okunabilen dosyalar: dosya penceresi süzgeci, bırakılan dosyalar ve klasör taraması aynı listeyi
/// kullanır. PSD'nin birleştirilmiş görüntüsü okunur; TIFF yalnız Windows'ta.
inline constexpr const char* kImageFilePatterns = "*.png;*.jpg;*.jpeg;*.tga;*.tif;*.tiff;*.psd;*.bmp;*.webp;*.exr;*.hdr";
bool isImageFile(const std::string& path);

/// How the 8-bit values of an LDR file map to numbers.
enum class TextureEncoding {
    SRGB,   ///< Color: base color, emission. Decoded with the sRGB EOTF.
    Linear, ///< Data: normal, roughness, metalness, masks. Value / 255, no curve.
};

/// Save a resolved image as 8-bit PNG: exposure (EV) -> tone map -> sRGB encode
/// -> round to 8 bits. With @p dither, a deterministic ±1 LSB triangular dither
/// is added before rounding to hide banding.
bool saveImagePNG(const Image& img, const std::string& path,
                  ToneMapOperator tmo = ToneMapOperator::ACES, float exposureEV = 0.0f,
                  bool dither = true);

/// Şeffaf arka planlı 8-bit RGBA PNG. @p img önceden çarpılmış (premultiplied)
/// renk, @p alpha kapsama (r kanalı). Renk alfaya bölünüp ton eşlenir.
bool saveImagePNGAlpha(const Image& img, const Image& alpha, const std::string& path,
                       ToneMapOperator tmo, float exposureEV);

/// 8-bit JPEG (kalite 1–100). Alfa yok.
bool saveImageJPG(const Image& img, const std::string& path, ToneMapOperator tmo,
                  float exposureEV, int quality = 95);

/// Hazır RGBA8 tamponu PNG olarak yaz (ekran görüntüsü için). OpenGL'den okunan
/// tamponlar alttan başladığı için @p flipVertically genelde true verilir.
bool saveRGBA8PNG(const uint8_t* rgba, int w, int h, const std::string& path, bool flipVertically);

/// PNG/JPG dosyasını ham RGBA8 olarak oku (renk dönüşümü yok; küçük resim önbelleği için).
bool loadRGBA8(const std::string& path, std::vector<uint8_t>& out, int& w, int& h);
/// Bellekteki sıkıştırılmış dosyanın RGBA8 hali (.glb içine gömülü dokular).
bool loadRGBA8Memory(const unsigned char* bytes, int size, std::vector<uint8_t>& out, int& w, int& h);

/// RGBA8 tamponun alfa kanalı, doğrusal veri olarak (r = g = b). Bütün pikseller tam opaksa boş
/// döner: "alfa yok" demektir ve çağıran yavaş geçirgen gölge yolunu boşuna açmaz.
std::optional<Image> alphaImageFromRGBA8(const uint8_t* rgba, int w, int h);

/// Opaklık maskesi: dosyanın alfası doluysa o, değilse gri değer. Veri haritasıdır, sRGB eğrisi
/// uygulanmaz. Ağırlıkla opak ama alfalı PNG'lerde de maske alfadır (etiket, yaprak dokuları).
std::optional<Image> loadOpacityImage(const std::string& path);

/// Save scene-linear radiance as OpenEXR (half float RGB, ZIP compression).
/// EXR sıkıştırması: ZIP en küçük dosya, PIZ ~4 kat hızlı yazılır ve boyutu yakındır (önbellek dokuları).
enum class ExrCompression { Zip, Piz };
bool saveImageEXR(const Image& img, const std::string& path, ExrCompression compression = ExrCompression::Zip);

/// Çok katmanlı EXR'nin bir katmanı (render geçişi). Kanallar "<ad>.<son ek>" adını alır:
/// ör. "DiffDir.R", "Normal.X", "Depth.Z" (Nuke, Fusion, After Effects ve Blender'ın beklediği).
struct ExrLayer {
    std::string name;
    const Image* image = nullptr;
    const char* suffixes = "RGB"; ///< kanal başına bir harf; uzunluğu kanal sayısıdır ("Z" = tek kanal, "RGBA" = 4 kanal)
    bool fullFloat = false;       ///< 32-bit (konum, derinlik, Cryptomatte); renkler 16-bit half
    const std::vector<float>* rgba4 = nullptr; ///< Doluysa image yerine 4 kanallı (w*h*4) float tampon okunur
};

/// Beauty (R, G, B ve varsa A) + katmanlar + isteğe bağlı metin üstverisi (Cryptomatte manifest),
/// tek EXR dosyasında, sahne-doğrusal, ZIP sıkıştırmalı.
bool saveMultiLayerEXR(const std::string& path, const Image& beauty, const Image* alpha,
                       const std::vector<ExrLayer>& layers,
                       const std::vector<std::pair<std::string, std::string>>& stringAttributes = {});

/// EXR dosyasının kanal adları (sıralı). Okunamazsa boş.
std::vector<std::string> readExrChannelNames(const std::string& path);

/// EXR dosyasındaki metin üstverisini (custom string attributes) okur (Cryptomatte manifest testi için).
std::vector<std::pair<std::string, std::string>> readExrStringAttributes(const std::string& path);

/// Load a Radiance .hdr file. Fails for any non-HDR format.
std::optional<Image> loadImageHDR(const std::string& path);

/// Load EXR image (from OpenEXR .exr format)
std::optional<Image> loadImageEXR(const std::string& path);

/// Bu derleme WebP okuyabiliyor mu (libwebp)? WebP dosyaları uzantıdan değil imzadan tanınır.
bool webpSupported();

/// Load a PNG/JPG/TGA/BMP/PSD (on Windows also TIFF; when built with libwebp, WebP) file as 8 bits. Fails for .hdr (use
/// loadImageHDR).
std::optional<Image> loadImageLDR(const std::string& path,
                                  TextureEncoding encoding = TextureEncoding::SRGB);

/// Decode a PNG/JPG/TGA (or WebP) blob already in memory. Empty if it cannot be read.
std::optional<Image> loadImageLDRMemory(const unsigned char* bytes, int size,
                                        TextureEncoding encoding = TextureEncoding::SRGB);

/// PNG cICP (Coding-Independent Code Points) kutucuğu (F7.19).
struct PngCicp {
    uint8_t colorPrimaries = 1;    ///< 1=Rec.709/sRGB, 12=Display P3, 9=Rec.2020
    uint8_t transferFunction = 13; ///< 13=sRGB, 16=SMPTE ST.2084 PQ
    uint8_t matrixCoeffs = 0;      ///< 0=Identity (RGB)
    uint8_t fullRange = 1;         ///< 1=Full range
};

/// Geniş gamut / HDR PNG dışa aktarımı (Display P3, Rec.2100 PQ veya sRGB) + CRC32 doğrulamalı
/// PNG cICP kutucuğu (F7.19). @p peakNits PQ çıkışında 1.0 doğrusal beyazın nit karşılığıdır (vars. 100).
bool saveImagePNGColorSpace(const Image& img, const std::string& path,
                            ToneMapOperator tmo, float exposureEV,
                            OutputColorSpace outSpace, bool dither = true, float peakNits = 100.0f);

/// PNG dosyasındaki cICP kutucuğunu okur; yoksa std::nullopt döner.
std::optional<PngCicp> readPngCicp(const std::string& path);

/// Geniş gamut EXR dışa aktarımı (ACEScg / Rec.2020 / Rec.709): pikselleri hedef uzaya dönüştürür
/// ve EXR başlığına colorSpace metin özniteliği yazar (F7.19).
bool saveImageEXRColorSpace(const Image& img, const std::string& path,
                            OutputColorSpace outSpace, ExrCompression compression = ExrCompression::Zip);

} // namespace photon
