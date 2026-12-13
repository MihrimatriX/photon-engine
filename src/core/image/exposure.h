// exposure.h — Fotoğrafik (fiziksel) pozlama: diyafram (f-sayısı), enstantane süresi ve ISO'dan
// pozlama değeri (EV). Gerçek kameradaki pozlama üçgeninin karşılığıdır.
//
// Sensöre düşen ışık miktarı H ∝ L · t / N² (L sahne parlaklığı, t enstantane, N f-sayısı), ISO
// ise sensörün kazancıdır. Fotoğrafçılar bunu tek sayıda toplar:
//     EV100 = log2(N² / t) − log2(ISO / 100)
// EV100 bir büyürse görüntü bir durak (yarı yarıya) kararır. Motorun ışık birimleri görelidir
// (ışık "gücü" cd/m² değil), bu yüzden mutlak bir kalibrasyon yerine bir referans ayar seçilir:
// f/8, 1/125 sn, ISO 100 (EV100 ≈ 13) görüntüyü DEĞİŞTİRMEZ. Diğer ayarlar bu referansa göre
// durak olarak parlatır ya da karartır: ISO 200 → +1 EV, 1/250 sn → −1 EV, f/5.6 → +1 EV.
//
// Bu yalnız bir parlaklık çarpanı değildir; aynı üç sayı görüntünün başka özelliklerini de
// belirler ve uygulama bunları birlikte sürer: f-sayısı alan derinliğini (mercek açıklığı =
// odak uzaklığı / 2N), enstantane süresi hareket bulanıklığının uzunluğunu (shutterFraction).
// Pozlama ton eşlemeden önce uygulanan bir çarpandır: render birikimini sıfırlamaz.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace photon {

struct PhotoExposure {
    bool enabled = false;               ///< kapalıyken ev() = 0 (yalnız EV kaydırıcısı geçerli)
    float fNumber = 8.0f;               ///< diyafram, f/N
    float shutterSeconds = 1.0f / 125.0f; ///< enstantane süresi (sn)
    float iso = 100.0f;                 ///< sensör duyarlılığı

    static constexpr float kRefFNumber = 8.0f;
    static constexpr float kRefShutter = 1.0f / 125.0f;
    static constexpr float kRefIso = 100.0f;

    /// ISO 100'e indirgenmiş pozlama değeri; büyük = karanlık.
    static float ev100(float fNumber, float shutterSeconds, float iso) {
        const float n = std::max(fNumber, 0.1f), t = std::max(shutterSeconds, 1e-6f), s = std::max(iso, 1.0f);
        return std::log2(n * n / t) - std::log2(s / 100.0f);
    }
    float ev100() const { return ev100(fNumber, shutterSeconds, iso); }

    /// Görüntüye uygulanacak pozlama (durak): referans ayara göre fark. +1 = iki kat parlak.
    float ev() const { return enabled ? ev100(kRefFNumber, kRefShutter, kRefIso) - ev100() : 0.0f; }

    /// Hareket bulanıklığı için enstantanenin kare süresine oranı (0..1); @p fps kare hızı.
    /// 1/50 sn ve 25 kare/sn → 0.5 (180° enstantane açısı).
    float shutterFraction(float fps) const { return std::clamp(shutterSeconds * std::max(fps, 1e-3f), 0.0f, 1.0f); }

    bool operator==(const PhotoExposure& o) const {
        return enabled == o.enabled && fNumber == o.fNumber && shutterSeconds == o.shutterSeconds && iso == o.iso;
    }
};

/// "1/125", "0.008" ya da "2" (saniye) → saniye. Geçersizse false.
inline bool parseShutterSeconds(const std::string& text, float& seconds) {
    if (text.empty()) return false;
    char* end = nullptr;
    const size_t slash = text.find('/');
    double v = 0.0;
    if (slash != std::string::npos) {
        const double num = std::strtod(text.c_str(), &end);
        const double den = std::strtod(text.c_str() + slash + 1, &end);
        if (!(num > 0.0) || !(den > 0.0)) return false;
        v = num / den;
    } else {
        v = std::strtod(text.c_str(), &end);
        if (end == text.c_str()) return false;
    }
    if (!(v > 0.0) || !std::isfinite(v)) return false;
    seconds = static_cast<float>(v);
    return true;
}

/// Enstantaneyi fotoğrafçı gösterimiyle yazar: 1 sn'den kısa süreler "1/125", uzunlar "2 sn".
inline std::string formatShutterSeconds(float seconds) {
    if (!(seconds > 0.0f)) return "-";
    if (seconds < 0.9f) return "1/" + std::to_string(static_cast<int>(std::lround(1.0f / seconds)));
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f sn", static_cast<double>(seconds));
    return buf;
}

} // namespace photon
