// video_mp4.h — Kare dizisinden MP4 (H.264) video.
//
// Windows'ta sistemin kendi kodlayıcısı (Media Foundation) kullanılır, ek program gerekmez. Diğer
// sistemlerde, bir de Media Foundation'ı olmayan Windows N sürümlerinde PATH'teki ffmpeg çalıştırılır.
// Video BT.709, sınırlı aralık, 4:2:0'dır ve dizin başta yazılır: tarayıcı dosya inerken oynatır.
#pragma once

#include <atomic>
#include <string>
#include <vector>

namespace photon {

struct VideoOptions {
    float fps = 30.0f;
    int quality = 80; ///< 1–100; kodlayıcı her kareye gereken kadar bit ayırır
};

/// @p frames (PNG/JPG, hepsi aynı boyutta, UTF-8 yollar) sırasıyla @p outPath'e yazılır. Tek sayılı en ya da boyda
/// son sütun ya da satır atılır (4:2:0 çift boyut ister). Başarısızlıkta false döner, @p error nedeni söyler ve
/// yarım dosya kalmaz. @p cancel true olursa durur.
bool encodeVideoMp4(const std::vector<std::string>& frames, const std::string& outPath, const VideoOptions& options,
                    std::string* error = nullptr, const std::atomic<bool>* cancel = nullptr);

/// Klasördeki PNG/JPG kareler, ada göre sıralı (uygulamanın frame_0000.png'si, photon_render'ın ad.0000.png'si).
std::vector<std::string> listVideoFrames(const std::string& folder);

} // namespace photon
