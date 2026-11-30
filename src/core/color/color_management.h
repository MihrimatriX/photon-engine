// color_management.h — OpenColorIO (OCIO) ile renk yönetimi: ACES 2 görünüm dönüşümü, stüdyo
// yapılandırmalarından ekran/görünüm/look seçimi ve dokuların renk uzaylarının çalışma uzayına
// çevrilmesi.
//
// Motor doğrusal Rec.709 (sRGB ana renkleri, D65) ile render eder. Ekrana giden yol iki türlüdür:
//   - Yerleşik eğriler (AgX, PBR Nötr, Filmic, ...): tone_mapping.cpp, OCIO gerekmez.
//   - OCIO görünümleri: ToneMapOperator::ACES2 (OCIO'nun yerleşik ACES 2.1 yapılandırması, sRGB
//     ekran, "ACES 2.0 - SDR 100 nits (Rec.709)") ve ToneMapOperator::Ocio (kullanıcının seçtiği
//     yapılandırma + ekran + görünüm + look; setOcioView).
// Viewport ve küçük resimler piksel başına hızlı yolu (OCIO'dan pişirilmiş 97³ 3B LUT, log2 biçimli
// eksen, dört yüzlü aradeğerleme) kullanır; dosyaya kayıt OCIO'nun kendisini (displayViewExact):
// ACES 2'nin gamut sıkıştırması çok doygun renklerde LUT'la birebir yakalanamaz.
//
// OCIO bu derlemede yoksa (PHOTON_HAS_OCIO tanımsız) OCIO görünümleri yaklaşık ACES eğrisine döner
// ve doku renk uzayı dönüşümü yapılmaz (çağıranın sRGB/doğrusal sezgisi kalır).
#pragma once

#include "core/color/spectrum.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace photon {

enum class ToneMapOperator;

/// OCIO derlemede var mı?
bool colorManagementAvailable();

/// Yerleşik yapılandırma (sabit sürüm: aynı proje her makinede aynı görünür).
const char* builtinOcioConfig();

/// ToneMapOperator::Ocio'nun ayarı. Boş alanlar yapılandırmanın varsayılanıdır.
struct OcioView {
    std::string config;  ///< dosya yolu ya da ocio:// URI; boş: OCIO ortam değişkeni, o da yoksa yerleşik
    std::string display;
    std::string view;
    std::string look;    ///< boş: yok
    bool operator==(const OcioView&) const = default;
};

/// Süreç genelinde etkin OCIO görünümü. Çözülemezse (dosya yok, ekran/görünüm adı yanlış) false
/// döner, @p error doldurulur ve Ocio operatörü ACES 2'ye düşer. İş parçacığı güvenli.
bool setOcioView(const OcioView& view, std::string* error = nullptr);
OcioView ocioView();
/// Son setOcioView hatası (boş: sorun yok).
std::string ocioViewError();
/// Görünüm her değiştiğinde artar: ekran görüntüsünü ya da LUT'u yeniden üretmek için.
uint64_t ocioViewGeneration();

/// Arayüz için yapılandırmanın içeriği.
struct OcioConfigInfo {
    std::string source;       ///< okunan yapılandırma (çözülmüş yol ya da URI)
    std::string description;
    std::string defaultDisplay;
    std::vector<std::string> displays;
    std::vector<std::vector<std::string>> views; ///< displays ile aynı sırada
    std::vector<std::string> looks;
    std::string error;        ///< boş değilse okunamadı
};
OcioConfigInfo inspectOcioConfig(const std::string& config);

namespace color_detail {
/// Pozlanmış doğrusal Rec.709 → ekran kodlu [0, 1] (LUT; ACES2 ve Ocio operatörleri).
Color3f displayViewFast(ToneMapOperator op, const Color3f& exposed);
/// Aynısı, OCIO'nun kendisiyle, yerinde (rgb sıralı, @p count piksel).
void displayViewExact(ToneMapOperator op, float* rgb, size_t count);
} // namespace color_detail

/// Dokunun renk uzayı adı (OCIO, MaterialX ya da USD adı: "srgb_texture", "acescg",
/// "lin_displayp3", "adobergb", "ACES2065-1", ...) hangi sınıfta?
enum class ColorSpaceKind {
    Unknown,      ///< OCIO yok ya da ad tanınmıyor: çağıranın sezgisi
    Data,         ///< renk değil (raw, data): dönüşüm yok
    LinearRec709, ///< çalışma uzayının kendisi
    SrgbRec709,   ///< sRGB kodlu Rec.709: motorun kendi sRGB çözücüsü yeter
    Other,        ///< başka ana renkler ya da eğri: colorSpaceToWorking ile çevrilir
};
ColorSpaceKind classifyColorSpace(const std::string& name);

/// Renk uzayından doğrusal Rec.709'a dönüştürücü (Other için; diğerlerinde nullptr). Girdi dosyadaki
/// kodlanmış değerlerdir (8 bit dosyada değer/255, eğri çözülmemiş).
class ColorConverter {
public:
    virtual ~ColorConverter() = default;
    virtual void apply(float* rgb, size_t count) const = 0;
    /// Önbellek anahtarı için kanonik ad.
    virtual const std::string& name() const = 0;
};
std::shared_ptr<const ColorConverter> colorSpaceToWorking(const std::string& name);

} // namespace photon
