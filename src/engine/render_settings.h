// render_settings.h — Render kalite ve çıktı ayarları: çözünürlük, örnek sayısı, sekme
// sayısı, ton eşleme, pozlama, gürültü giderme. Viewport ve son render aynı yapıyı kullanır.
#pragma once

/// @file render_settings.h
/// @brief Global render configuration structure for PhotonEngine.

#include "core/color/color_management.h"
#include "core/image/exposure.h"
#include "core/image/pixel_filter.h"
#include "core/image/tone_mapping.h"

#include <cstdint>
#include <string>

namespace photon {

/// GPU yürütme kipi: Auto donanıma göre en hızlı yolu seçer (RayQuery → Wavefront → Megakernel).
enum class GpuMode : uint8_t { Auto = 0, Megakernel = 1, Wavefront = 2, RayQuery = 3 };

/// Örnekleme deseni: örnek noktalarının pikseller arasında nasıl paylaştırıldığı.
///   Sobol      her piksel bağımsız karıştırılmış Owen-Sobol dizisi alır (hata beyaz gürültü).
///   BlueNoise  pikseller tek bir diziyi Morton sırasıyla paylaşır; hata ekran uzayında yüksek
///              frekanslara itilir (samplers/blue_noise_sampler.h). Aynı örnek sayısında daha temiz
///              görünür ve gürültü giderici daha az ayrıntı kaybeder. Yalnız CPU yolunda;
///              GPU çekirdekleri kendi örnekleyicisini kullanır.
enum class SamplingPattern : uint8_t { Sobol = 0, BlueNoise = 1 };
const char* samplingPatternName(SamplingPattern p);          ///< "sobol" / "blue-noise"
bool parseSamplingPattern(const char* name, SamplingPattern& out);

/// @brief Settings controlling the render quality and output processing.
struct RenderSettings {
    int width = 512;                   ///< Render image width in pixels
    int height = 512;                  ///< Render image height in pixels
    int samplesPerPixel = 64;          ///< Target samples per pixel (higher = less noise)
    int maxBounces = 8;                ///< Maximum ray depth (path length)
    int tileSize = 32;                 ///< Size of tile for multi-threaded rendering (e.g. 32x32)
    int numThreads = 0;                ///< 0 = hardware_concurrency (full-render dialog override)

    ToneMapOperator tmo = ToneMapOperator::PBRNeutral; ///< Ton eşleme operatörü
    float exposure = 0.0f;             ///< Pozlama telafisi (EV, durak): fotoğrafik pozlamanın üstüne eklenir
    PhotoExposure photo;               ///< Fotoğrafik pozlama: diyafram, enstantane, ISO (core/image/exposure.h)
    /// Görüntüye uygulanan toplam pozlama (EV): telafi + fotoğrafik pozlama. Ton eşleme,
    /// görüntüleyici ve dosyaya kayıt bunu kullanır.
    float displayEV() const { return exposure + photo.ev(); }
    OcioView ocio;                     ///< tmo == Ocio iken yapılandırma/ekran/görünüm/look

    bool adaptiveSampling = false;     ///< Temizlenen pikseller erken durur (gürültü eşiği)
    float noiseThreshold = 0.02f;      ///< Uyarlamalı: göreli standart hata hedefi (0.01 çok temiz)
    int minAdaptiveSamples = 16;       ///< Uyarlamalı: karar vermeden önce en az bu kadar örnek
    /// Dolaylı katkı sınırı (parlama/"firefly" kesici). 0 = kapalı (yansız). Örn. 10:
    /// ikinci ve sonraki sekmelerden gelen tek bir örnek en fazla bu parlaklıkta olur.
    float clampIndirect = 0.0f;
    bool denoiseEnabled = false;       ///< Apply OIDN when available; else soft blur fallback
    float aoStrength = 0.0f;           ///< Contact AO strength (short-range; not full GI)
    int shadowQuality = 1;             ///< NEE / AO sample multiplier (1–4)
    /// Piksel yeniden yapılandırma filtresi (filtre önem örneklemesi). Kutu/1 = eski davranış.
    PixelFilter filter;
    SamplingPattern samplingPattern = SamplingPattern::BlueNoise; ///< Örnekleme deseni
    /// BlueNoise: mavi gürültülü dizinin piksel başına örnek bütçesi. 0 = otomatik (yalnız ilk
    /// örnek; sınırsız ilerlemeli render için güvenli). RenderSession, örnek sayısı baştan belli
    /// olan son render'da bunu hedef örnek sayısına çeker; bütçeyi aşan örnekler Owen-Sobol'dur.
    int blueNoiseBudget = 0;
    /// Örnekleme tohumu: aynı tohum aynı görüntüyü verir (bit bit). Animasyon, turntable ve
    /// patlatma karelerinde kare numarasıdır: desen kareler arasında sabit kalırsa gürültü
    /// görüntünün üstünde duran bir "kirli cam" gibi görünür ve zamansal gürültü giderme onu
    /// ayrıntı sanar (F5.16). Tek karede 0 kalır ki sonuç yinelenebilir olsun.
    uint32_t seed = 0;

    // ── Prodüksiyon özellikleri (v0.4 / v0.5) ──
    bool motionBlur = false;           ///< Kamera ve nesne hareket bulanıklığı (t ∈ [0, 1])
    float shutterAngle = 180.0f;       ///< Enstantane açısı (derece, 180° = kare süresinin yarısı)
    bool pathGuiding = false;          ///< SD-Tree yol kılavuzluğu (Müller 2017)
    GpuMode gpuMode = GpuMode::Auto;   ///< GPU shader yürütme stratejisi
};

inline const char* samplingPatternName(SamplingPattern p) {
    return p == SamplingPattern::Sobol ? "sobol" : "blue-noise";
}

inline bool parseSamplingPattern(const char* name, SamplingPattern& out) {
    const std::string n = name ? name : "";
    if (n == "sobol") { out = SamplingPattern::Sobol; return true; }
    if (n == "blue-noise" || n == "bluenoise" || n == "blue") { out = SamplingPattern::BlueNoise; return true; }
    return false;
}

} // namespace photon
