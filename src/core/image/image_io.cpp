// image_io.cpp — Görüntü dosyası G/Ç uygulaması: stb_image (PNG/JPG/HDR okuma),
// stb_image_write (PNG/JPG yazma), tinyexr (EXR okuma/yazma) ve (derlemede varsa) libwebp (WebP
// okuma). Bu dosya üç tek-başlık kütüphanenin uygulamasını (IMPLEMENTATION makroları) derleyen tek
// yerdir.
// Akış (yazma): doğrusal radyans → pozlama (EV) → ton eşleme → sRGB → dither → 8-bit.
// Narrow paths are UTF-8 on every platform; on Windows stb converts them to UTF-16.
#define STBI_WINDOWS_UTF8
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STBIW_WINDOWS_UTF8
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#define TINYEXR_USE_MINIZ 0
#define TINYEXR_USE_STB_ZLIB 1
#define TINYEXR_IMPLEMENTATION
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4702) // tinyexr'de erişilemez kod; /WX altında derlemeyi kırmasın
#endif
#include "tinyexr.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#ifdef PHOTON_HAS_WEBP
#include <webp/decode.h>
#endif

#include "core/image/image_io.h"
#include "core/color/transfer.h"
#include "core/platform/path.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
#include <vector>

namespace photon {
namespace {

// ponytail: ceiling — 512MB file, 16384 on a side. A larger texture needs tiling.
constexpr uintmax_t kMaxImageFileBytes = 512ull * 1024ull * 1024ull;
constexpr int kMaxImageDim = 16384;

bool imageFileOk(const std::string& path) {
    std::error_code ec;
    auto sz = std::filesystem::file_size(pathFromUtf8(path), ec);
    return !ec && sz <= kMaxImageFileBytes;
}

bool imageDimsOk(int w, int h) {
    return w > 0 && h > 0 && w <= kMaxImageDim && h <= kMaxImageDim;
}

bool isWebP(const unsigned char* p, size_t n) {
    return n >= 12 && std::memcmp(p, "RIFF", 4) == 0 && std::memcmp(p + 8, "WEBP", 4) == 0;
}

bool fileIsWebP(const std::string& path) {
    std::ifstream f(pathFromUtf8(path), std::ios::binary);
    unsigned char head[12] = {};
    return f.read(reinterpret_cast<char*>(head), sizeof(head)) && isWebP(head, sizeof(head));
}

std::vector<unsigned char> readWholeFile(const std::string& path) {
    std::vector<unsigned char> bytes;
    if (!imageFileOk(path)) return bytes;
    std::ifstream f(pathFromUtf8(path), std::ios::binary);
    bytes.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return bytes;
}

/// WebP → 8 bit RGB (channels 3) ya da RGBA (4). stb_image WebP okumaz; glTF'te EXT_texture_webp,
/// glTF-Transform/gltfpack çıktıları ve web'den inen dokular bu yoldan gelir. Kayıplı ve kayıpsız
/// WebP aynı çağrıyla açılır; canlandırılmış WebP'nin yalnız ilk karesi okunur.
bool decodeWebP(const unsigned char* bytes, size_t size, int channels, std::vector<uint8_t>& out, int& w, int& h) {
#ifdef PHOTON_HAS_WEBP
    if (!bytes || !isWebP(bytes, size) || size > kMaxImageFileBytes) return false;
    if (!WebPGetInfo(bytes, size, &w, &h) || !imageDimsOk(w, h)) return false;
    out.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * static_cast<size_t>(channels));
    const int stride = w * channels;
    const uint8_t* ok = channels == 4 ? WebPDecodeRGBAInto(bytes, size, out.data(), out.size(), stride)
                                      : WebPDecodeRGBInto(bytes, size, out.data(), out.size(), stride);
    if (!ok) out.clear();
    return ok != nullptr;
#else
    (void)bytes, (void)size, (void)channels, (void)out, (void)w, (void)h;
    return false;
#endif
}

bool decodeWebPFile(const std::string& path, int channels, std::vector<uint8_t>& out, int& w, int& h) {
    const std::vector<unsigned char> bytes = readWholeFile(path);
    return decodeWebP(bytes.data(), bytes.size(), channels, out, w, h);
}

/// Kaydedilecek görüntünün ekran değerleri (rgb sıralı, [0, 1]). OCIO operatörlerinde toneMapRow
/// OCIO'nun kendisini kullanır (piksel başına ~0.5 µs): satırlar ayrı iş parçacıklarına dağıtılır.
/// Ortak havuz değil: kayıt bir havuz işinin içinden çağrılabilir. @p alpha verilirse renk ona bölünür
/// (önceden çarpılmış → düz alfa).
std::vector<float> displayValues(const Image& img, const Image* alpha, ToneMapOperator tmo, float exposureEV) {
    const int w = img.width(), h = img.height();
    std::vector<float> out(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
    std::atomic<int> next{0};
    auto work = [&] {
        for (int y; (y = next.fetch_add(1)) < h;) {
            float* row = out.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 3;
            for (int x = 0; x < w; ++x) {
                Color3f c = img.getPixel(x, y);
                if (alpha) {
                    const float a = std::clamp(alpha->getPixel(x, y).r, 0.0f, 1.0f);
                    c = a > 1e-4f ? c / a : Color3f::black();
                }
                row[x * 3] = c.r;
                row[x * 3 + 1] = c.g;
                row[x * 3 + 2] = c.b;
            }
            toneMapRow(row, static_cast<size_t>(w), tmo, exposureEV);
        }
    };
    const unsigned threads = isOcioToneMap(tmo) ? std::clamp(std::thread::hardware_concurrency(), 1u, 32u) : 1u;
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads && static_cast<int>(t) < h; ++t) pool.emplace_back(work);
    work();
    for (std::thread& t : pool) t.join();
    return out;
}

} // namespace


// Her piksel: toneMap() pozlama + ton eşleme + sRGB kodlamayı yapar (sonuç [0,1] ekran
// değeri); ardından kanal başına deterministik TPDF dither ile 8-bit'e yuvarlanır.
// Dither piksel konumunun saf fonksiyonu olduğu için aynı render aynı dosyayı üretir.
bool saveImagePNG(const Image& img, const std::string& path, ToneMapOperator tmo, float exposureEV,
                  bool dither) {
    const int w = img.width();
    const int h = img.height();
    if (w <= 0 || h <= 0) return false;

    const std::vector<float> display = displayValues(img, nullptr, tmo, exposureEV);
    std::vector<uint8_t> ldrData(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
            for (int c = 0; c < 3; ++c) {
                const float d = dither ? tpdfDither(x, y, c) : 0.0f;
                ldrData[idx + static_cast<size_t>(c)] = quantizeUnorm8(display[idx + static_cast<size_t>(c)], d);
            }
        }
    }

    // Image rows are top first, which is also PNG's order.
    return stbi_write_png(path.c_str(), w, h, 3, ldrData.data(), w * 3) != 0;
}

// Şeffaf arka planlı PNG. Film'deki renk "önceden çarpılmış" (premultiplied)
// birikir: kenardaki bir pikselin örneklerinin yarısı nesneye çarptıysa renk
// toplamı da yarı yarıya siyah arka planla karışır. PNG düz (straight) alfa
// beklediği için renk alfa'ya bölünür, sonra ton eşlenir.
bool saveImagePNGAlpha(const Image& img, const Image& alpha, const std::string& path,
                       ToneMapOperator tmo, float exposureEV) {
    const int w = img.width();
    const int h = img.height();
    if (w <= 0 || h <= 0 || alpha.width() != w || alpha.height() != h) return false;
    const std::vector<float> display = displayValues(img, &alpha, tmo, exposureEV);
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const float a = std::clamp(alpha.getPixel(x, y).r, 0.0f, 1.0f);
            const size_t p = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
            for (int c = 0; c < 3; ++c)
                rgba[p * 4 + static_cast<size_t>(c)] = quantizeUnorm8(display[p * 3 + static_cast<size_t>(c)], tpdfDither(x, y, c));
            rgba[p * 4 + 3] = quantizeUnorm8(a);
        }
    }
    return stbi_write_png(path.c_str(), w, h, 4, rgba.data(), w * 4) != 0;
}

bool saveImageJPG(const Image& img, const std::string& path, ToneMapOperator tmo, float exposureEV,
                  int quality) {
    const int w = img.width();
    const int h = img.height();
    if (w <= 0 || h <= 0) return false;
    const std::vector<float> display = displayValues(img, nullptr, tmo, exposureEV);
    std::vector<uint8_t> rgb(static_cast<size_t>(w) * static_cast<size_t>(h) * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
            for (int c = 0; c < 3; ++c)
                rgb[idx + static_cast<size_t>(c)] = quantizeUnorm8(display[idx + static_cast<size_t>(c)], tpdfDither(x, y, c));
        }
    }
    return stbi_write_jpg(path.c_str(), w, h, 3, rgb.data(), std::clamp(quality, 1, 100)) != 0;
}

bool saveRGBA8PNG(const uint8_t* rgba, int w, int h, const std::string& path, bool flipVertically) {
    if (!rgba || w <= 0 || h <= 0) return false;
    if (!flipVertically) return stbi_write_png(path.c_str(), w, h, 4, rgba, w * 4) != 0;
    std::vector<uint8_t> flipped(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    const size_t row = static_cast<size_t>(w) * 4;
    for (int y = 0; y < h; ++y)
        std::memcpy(&flipped[static_cast<size_t>(y) * row], rgba + static_cast<size_t>(h - 1 - y) * row, row);
    return stbi_write_png(path.c_str(), w, h, 4, flipped.data(), static_cast<int>(row)) != 0;
}

bool saveImageEXR(const Image& img, const std::string& path, ExrCompression compression) {
    const int w = img.width();
    const int h = img.height();
    if (w <= 0 || h <= 0) return false;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);

    // EXR stores planar channels; readers expect them sorted by name: B, G, R.
    // EXR ton eşleme/sRGB uygulanmamış sahne-doğrusal (scene-linear) radyansı saklar;
    // 1'in üstündeki değerler kırpılmaz, sonradan kompozisyon/renk düzeltmede kullanılabilir.
    // Image iç içe RGB tutar → burada kanal başına ayrı düzlemlere (planar) ayrılır.
    std::vector<float> r(n), g(n), b(n);
    if (!img.isCompact8()) {
        const float* px = img.data();
        for (size_t i = 0; i < n; ++i) {
            r[i] = px[i * 3 + 0];
            g[i] = px[i * 3 + 1];
            b[i] = px[i * 3 + 2];
        }
    } else {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const Color3f c = img.getPixel(x, y);
                const size_t i = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
                r[i] = c.r;
                g[i] = c.g;
                b[i] = c.b;
            }
        }
    }

    EXRHeader header;
    InitEXRHeader(&header);
    EXRImage exrImage;
    InitEXRImage(&exrImage);

    float* planes[3] = {b.data(), g.data(), r.data()};
    exrImage.num_channels = 3;
    exrImage.images = reinterpret_cast<unsigned char**>(planes);
    exrImage.width = w;
    exrImage.height = h;

    EXRChannelInfo channels[3];
    std::memset(channels, 0, sizeof(channels));
    channels[0].name[0] = 'B';
    channels[1].name[0] = 'G';
    channels[2].name[0] = 'R';
    header.num_channels = 3;
    header.channels = channels;

    // Input is float; stored as half (ample for radiance, half the size).
    // half = 16-bit float: ~3 ondalık basamak hassasiyet, ~6·10⁻⁸ … 65504 aralığı; HDR
    // radyans için yeterli. ZIP kayıpsız sıkıştırmadır.
    int pixelTypes[3] = {TINYEXR_PIXELTYPE_FLOAT, TINYEXR_PIXELTYPE_FLOAT, TINYEXR_PIXELTYPE_FLOAT};
    int storedTypes[3] = {TINYEXR_PIXELTYPE_HALF, TINYEXR_PIXELTYPE_HALF, TINYEXR_PIXELTYPE_HALF};
    header.pixel_types = pixelTypes;
    header.requested_pixel_types = storedTypes;
    header.compression_type = compression == ExrCompression::Piz ? TINYEXR_COMPRESSIONTYPE_PIZ : TINYEXR_COMPRESSIONTYPE_ZIP;

    const char* err = nullptr;
    int ret = SaveEXRImageToFile(&exrImage, &header, path.c_str(), &err);
    if (ret != TINYEXR_SUCCESS) {
        std::cerr << "EXR Save Error: " << (err ? err : "unknown") << std::endl;
        FreeEXRErrorMessage(err);
        return false;
    }
    return true;
}

bool saveMultiLayerEXR(const std::string& path, const Image& beauty, const Image* alpha,
                       const std::vector<ExrLayer>& layers,
                       const std::vector<std::pair<std::string, std::string>>& stringAttributes) {
    const int w = beauty.width(), h = beauty.height();
    if (w <= 0 || h <= 0) return false;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    struct Channel {
        std::string name;
        std::vector<float> plane;
        bool full = false;
    };
    std::vector<Channel> channels;
    auto addPlane = [&](const std::string& name, const Image& img, int c, bool full) {
        if (img.width() != w || img.height() != h) return;
        Channel ch{name, std::vector<float>(n), full};
        if (!img.isCompact8()) {
            const float* px = img.data();
            for (size_t i = 0; i < n; ++i) ch.plane[i] = px[i * 3 + static_cast<size_t>(c)];
        } else {
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    ch.plane[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
                        img.getPixel(x, y)[c];
        }
        channels.push_back(std::move(ch));
    };
    addPlane("R", beauty, 0, false);
    addPlane("G", beauty, 1, false);
    addPlane("B", beauty, 2, false);
    if (alpha) addPlane("A", *alpha, 0, false);
    for (const ExrLayer& l : layers) {
        const int count = static_cast<int>(std::strlen(l.suffixes));
        if (l.rgba4 && l.rgba4->size() == n * 4) {
            for (int c = 0; c < count && c < 4; ++c) {
                Channel ch{l.name + "." + l.suffixes[c], std::vector<float>(n), l.fullFloat};
                const float* src = l.rgba4->data();
                for (size_t i = 0; i < n; ++i) ch.plane[i] = src[i * 4 + static_cast<size_t>(c)];
                channels.push_back(std::move(ch));
            }
            continue;
        }
        if (!l.image) continue;
        for (int c = 0; c < count && c < 3; ++c) addPlane(l.name + "." + l.suffixes[c], *l.image, c, l.fullFloat);
    }
    // OpenEXR kanalları ada göre sıralı saklar; okuyucular sıralı başlık bekler.
    std::sort(channels.begin(), channels.end(), [](const Channel& a, const Channel& b) { return a.name < b.name; });

    std::vector<EXRChannelInfo> infos(channels.size());
    std::vector<int> pixelTypes(channels.size(), TINYEXR_PIXELTYPE_FLOAT), stored(channels.size());
    std::vector<unsigned char*> planes(channels.size());
    for (size_t i = 0; i < channels.size(); ++i) {
        std::memset(&infos[i], 0, sizeof(EXRChannelInfo));
        std::strncpy(infos[i].name, channels[i].name.c_str(), sizeof(infos[i].name) - 1);
        stored[i] = channels[i].full ? TINYEXR_PIXELTYPE_FLOAT : TINYEXR_PIXELTYPE_HALF;
        planes[i] = reinterpret_cast<unsigned char*>(channels[i].plane.data());
    }
    EXRHeader header;
    InitEXRHeader(&header);
    EXRImage exrImage;
    InitEXRImage(&exrImage);
    exrImage.num_channels = static_cast<int>(channels.size());
    exrImage.images = planes.data();
    exrImage.width = w;
    exrImage.height = h;
    header.num_channels = static_cast<int>(channels.size());
    header.channels = infos.data();
    header.pixel_types = pixelTypes.data();
    header.requested_pixel_types = stored.data();
    header.compression_type = TINYEXR_COMPRESSIONTYPE_ZIP;

    // İsteğe bağlı metin üstverisi (Psyop Cryptomatte 1.2.0 manifest + hash başlıkları).
    std::vector<EXRAttribute> attrs;
    std::vector<std::vector<unsigned char>> attrStorage;
    if (!stringAttributes.empty()) {
        attrs.resize(stringAttributes.size());
        attrStorage.resize(stringAttributes.size());
        for (size_t i = 0; i < stringAttributes.size(); ++i) {
            EXRAttribute& a = attrs[i];
            std::memset(&a, 0, sizeof(EXRAttribute));
            std::strncpy(a.name, stringAttributes[i].first.c_str(), sizeof(a.name) - 1);
            std::strncpy(a.type, "string", sizeof(a.type) - 1);
            const std::string& val = stringAttributes[i].second;
            attrStorage[i].assign(val.begin(), val.end());
            a.size = static_cast<int>(attrStorage[i].size());
            a.value = attrStorage[i].empty() ? nullptr : attrStorage[i].data();
        }
        header.num_custom_attributes = static_cast<int>(attrs.size());
        header.custom_attributes = attrs.data();
    }

    // Belleğe yaz, sonra UTF-8 yolla dosyaya (Türkçe karakterli klasörler Windows'ta da çalışsın).
    unsigned char* mem = nullptr;
    const char* err = nullptr;
    const size_t size = SaveEXRImageToMemory(&exrImage, &header, &mem, &err);
    if (size == 0 || !mem) {
        std::cerr << "EXR Save Error: " << (err ? err : "unknown") << std::endl;
        FreeEXRErrorMessage(err);
        return false;
    }
    std::ofstream out(pathFromUtf8(path), std::ios::binary);
    out.write(reinterpret_cast<const char*>(mem), static_cast<std::streamsize>(size));
    std::free(mem);
    return static_cast<bool>(out);
}

std::vector<std::string> readExrChannelNames(const std::string& path) {
    std::vector<std::string> names;
    std::ifstream in(pathFromUtf8(path), std::ios::binary);
    if (!in) return names;
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXRVersion version;
    if (ParseEXRVersionFromMemory(&version, bytes.data(), bytes.size()) != TINYEXR_SUCCESS || version.multipart)
        return names;
    EXRHeader header;
    InitEXRHeader(&header);
    const char* err = nullptr;
    if (ParseEXRHeaderFromMemory(&header, &version, bytes.data(), bytes.size(), &err) != TINYEXR_SUCCESS) {
        FreeEXRErrorMessage(err);
        return names;
    }
    for (int i = 0; i < header.num_channels; ++i) names.emplace_back(header.channels[i].name);
    FreeEXRHeader(&header);
    return names;
}

std::vector<std::pair<std::string, std::string>> readExrStringAttributes(const std::string& path) {
    std::vector<std::pair<std::string, std::string>> out;
    std::ifstream in(pathFromUtf8(path), std::ios::binary);
    if (!in) return out;
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXRVersion version;
    if (ParseEXRVersionFromMemory(&version, bytes.data(), bytes.size()) != TINYEXR_SUCCESS || version.multipart)
        return out;
    EXRHeader header;
    InitEXRHeader(&header);
    const char* err = nullptr;
    if (ParseEXRHeaderFromMemory(&header, &version, bytes.data(), bytes.size(), &err) != TINYEXR_SUCCESS) {
        FreeEXRErrorMessage(err);
        return out;
    }
    for (int i = 0; i < header.num_custom_attributes; ++i) {
        const EXRAttribute& a = header.custom_attributes[i];
        if (std::strcmp(a.type, "string") == 0) {
            std::string val;
            if (a.value && a.size > 0) val.assign(reinterpret_cast<const char*>(a.value), static_cast<size_t>(a.size));
            out.emplace_back(a.name, std::move(val));
        }
    }
    FreeEXRHeader(&header);
    return out;
}

std::optional<Image> loadImageHDR(const std::string& path) {
    if (!imageFileOk(path)) {
        std::cerr << "HDR Load Error: missing or oversized file: " << path << std::endl;
        return std::nullopt;
    }
    int w = 0, h = 0, channels = 0;
    if (!stbi_info(path.c_str(), &w, &h, &channels)) {
        std::cerr << "HDR Load Error: " << stbi_failure_reason() << " for path: " << path << std::endl;
        return std::nullopt;
    }
    // stbi_loadf would also accept a PNG and decode it with a pow-2.2 guess.
    if (!stbi_is_hdr(path.c_str())) {
        std::cerr << "HDR Load Error: not a Radiance HDR file: " << path << std::endl;
        return std::nullopt;
    }
    if (!imageDimsOk(w, h)) {
        std::cerr << "HDR Load Error: dimensions exceed limit for path: " << path << std::endl;
        return std::nullopt;
    }
    float* data = stbi_loadf(path.c_str(), &w, &h, &channels, 3); // force 3 channels (RGB)
    
    if (!data) {
        std::cerr << "HDR Load Error: " << stbi_failure_reason() << " for path: " << path << std::endl;
        return std::nullopt;
    }
    if (!imageDimsOk(w, h)) {
        stbi_image_free(data);
        return std::nullopt;
    }
    
    Image img(w, h);
    // Copy data
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int idx = (y * w + x) * 3;
            img.setPixel(x, y, Color3f(data[idx + 0], data[idx + 1], data[idx + 2]));
        }
    }
    
    stbi_image_free(data);
    return img;
}

std::optional<Image> loadImageEXR(const std::string& path) {
    if (!imageFileOk(path)) {
        std::cerr << "EXR Load Error: missing or oversized file: " << path << std::endl;
        return std::nullopt;
    }
    EXRVersion version{};
    if (ParseEXRVersionFromFile(&version, path.c_str()) != TINYEXR_SUCCESS || version.multipart || version.non_image) {
        std::cerr << "EXR Load Error: unreadable or unsupported: " << path << std::endl;
        return std::nullopt;
    }
    EXRHeader header;
    InitEXRHeader(&header);
    const char* hdrErr = nullptr;
    if (ParseEXRHeaderFromFile(&header, &version, path.c_str(), &hdrErr) != TINYEXR_SUCCESS) {
        std::cerr << "EXR Load Error: " << (hdrErr ? hdrErr : "unknown") << std::endl;
        FreeEXRErrorMessage(hdrErr);
        FreeEXRHeader(&header);
        return std::nullopt;
    }
    int64_t w64 = static_cast<int64_t>(header.data_window.max_x) - header.data_window.min_x + 1;
    int64_t h64 = static_cast<int64_t>(header.data_window.max_y) - header.data_window.min_y + 1;
    FreeEXRHeader(&header);
    if (w64 <= 0 || h64 <= 0 || w64 > kMaxImageDim || h64 > kMaxImageDim) {
        std::cerr << "EXR Load Error: dimensions exceed limit: " << path << std::endl;
        return std::nullopt;
    }

    float* out_rgba = nullptr;
    int w = 0;
    int h = 0;
    const char* err = nullptr;
    
    int ret = LoadEXR(&out_rgba, &w, &h, path.c_str(), &err);
    if (ret != TINYEXR_SUCCESS) {
        std::cerr << "EXR Load Error: " << (err ? err : "unknown") << std::endl;
        FreeEXRErrorMessage(err);
        return std::nullopt;
    }
    if (!imageDimsOk(w, h)) {
        free(out_rgba);
        return std::nullopt;
    }
    
    Image img(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int idx = (y * w + x) * 4; // LoadEXR returns RGBA
            img.setPixel(x, y, Color3f(out_rgba[idx + 0], out_rgba[idx + 1], out_rgba[idx + 2]));
        }
    }
    
    free(out_rgba);
    return img;
}

namespace {

// 8-bit LDR dokular kompakt 24-bit uint8 (U8Srgb / U8Linear) olarak saklanır (~4× RAM kazancı)
// ve ışın konisi mipmap LOD için doğrusal ışıkta mipmap piramidi otomatik kurulur.
std::optional<Image> imageFromRgb8(const uint8_t* data, int w, int h, TextureEncoding encoding) {
    if (!data || !imageDimsOk(w, h)) return std::nullopt;
    const Image::StorageFormat fmt =
        encoding == TextureEncoding::SRGB ? Image::StorageFormat::U8Srgb : Image::StorageFormat::U8Linear;
    Image img = Image::createCompact8(w, h, data, fmt);
    img.buildMipmaps();
    return img;
}

} // namespace

std::optional<Image> loadImageLDR(const std::string& path, TextureEncoding encoding) {
    if (!imageFileOk(path)) {
        std::cerr << "LDR Load Error: missing or oversized file: " << path << std::endl;
        return std::nullopt;
    }
    if (fileIsWebP(path)) {
        std::vector<uint8_t> px;
        int w = 0, h = 0;
        if (decodeWebPFile(path, 3, px, w, h)) return imageFromRgb8(px.data(), w, h, encoding);
        std::cerr << "LDR Load Error: " << (webpSupported() ? "corrupt WebP" : "WebP support not built")
                  << " for path: " << path << std::endl;
        return std::nullopt;
    }
    int w = 0, h = 0, channels = 0;
    if (!stbi_info(path.c_str(), &w, &h, &channels)) {
        std::cerr << "LDR Load Error: " << stbi_failure_reason() << " for path: " << path << std::endl;
        return std::nullopt;
    }
    // stbi_load would clip an .hdr to 8 bits; HDR goes through loadImageHDR.
    if (stbi_is_hdr(path.c_str())) {
        std::cerr << "LDR Load Error: HDR file, use loadImageHDR: " << path << std::endl;
        return std::nullopt;
    }
    if (!imageDimsOk(w, h)) {
        std::cerr << "LDR Load Error: dimensions exceed limit for path: " << path << std::endl;
        return std::nullopt;
    }
    uint8_t* data = stbi_load(path.c_str(), &w, &h, &channels, 3); // force RGB

    if (!data) {
        std::cerr << "LDR Load Error: " << stbi_failure_reason() << " for path: " << path << std::endl;
        return std::nullopt;
    }
    auto img = imageFromRgb8(data, w, h, encoding);
    stbi_image_free(data);
    return img;
}

std::optional<Image> loadImageLDRMemory(const unsigned char* bytes, int size, TextureEncoding encoding) {
    if (!bytes || size <= 0) return std::nullopt;
    if (static_cast<uint64_t>(size) > kMaxImageFileBytes) return std::nullopt;
    int w = 0, h = 0, channels = 0;
    if (isWebP(bytes, static_cast<size_t>(size))) {
        std::vector<uint8_t> px;
        if (!decodeWebP(bytes, static_cast<size_t>(size), 3, px, w, h)) return std::nullopt;
        return imageFromRgb8(px.data(), w, h, encoding);
    }
    if (!stbi_info_from_memory(bytes, size, &w, &h, &channels) || !imageDimsOk(w, h)) return std::nullopt;
    if (stbi_is_hdr_from_memory(bytes, size)) return std::nullopt;
    uint8_t* data = stbi_load_from_memory(bytes, size, &w, &h, &channels, 3);
    if (!data) return std::nullopt;
    auto img = imageFromRgb8(data, w, h, encoding);
    stbi_image_free(data);
    return img;
}

} // namespace photon

namespace photon {

bool webpSupported() {
#ifdef PHOTON_HAS_WEBP
    return true;
#else
    return false;
#endif
}

bool loadRGBA8(const std::string& path, std::vector<uint8_t>& out, int& w, int& h) {
    int channels = 0;
    if (!imageFileOk(path)) return false;
    if (fileIsWebP(path)) return decodeWebPFile(path, 4, out, w, h);
    uint8_t* data = stbi_load(path.c_str(), &w, &h, &channels, 4);
    if (!data) return false;
    if (!imageDimsOk(w, h)) {
        stbi_image_free(data);
        return false;
    }
    out.assign(data, data + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(data);
    return true;
}

bool loadRGBA8Memory(const unsigned char* bytes, int size, std::vector<uint8_t>& out, int& w, int& h) {
    if (!bytes || size <= 0 || static_cast<uint64_t>(size) > kMaxImageFileBytes) return false;
    if (isWebP(bytes, static_cast<size_t>(size))) return decodeWebP(bytes, static_cast<size_t>(size), 4, out, w, h);
    int channels = 0;
    if (!stbi_info_from_memory(bytes, size, &w, &h, &channels) || !imageDimsOk(w, h)) return false;
    uint8_t* data = stbi_load_from_memory(bytes, size, &w, &h, &channels, 4);
    if (!data) return false;
    out.assign(data, data + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(data);
    return true;
}

std::optional<Image> alphaImageFromRGBA8(const uint8_t* rgba, int w, int h) {
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    bool anyTransparent = false;
    for (size_t i = 0; i < n && !anyTransparent; ++i) anyTransparent = rgba[i * 4 + 3] != 255;
    if (!anyTransparent) return std::nullopt;
    Image img(w, h);
    float* dst = img.data();
    for (size_t i = 0; i < n; ++i) dst[i * 3] = dst[i * 3 + 1] = dst[i * 3 + 2] = rgba[i * 4 + 3] / 255.0f;
    return img;
}

std::optional<Image> loadOpacityImage(const std::string& path) {
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (!loadRGBA8(path, px, w, h)) return std::nullopt;
    if (auto alpha = alphaImageFromRGBA8(px.data(), w, h)) return alpha;
    return loadImageLDR(path, TextureEncoding::Linear);
}

} // namespace photon
