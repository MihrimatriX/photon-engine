// render_job.h — Projeyi arayüz olmadan render etmenin kuralları (photon_render, başka bilgisayar).
//
// Masaüstü uygulaması render penceresindeki ayarları projeye yazar; buradaki işlevler onları okur ve
// denetler (paket başkasından gelebilir: yanlış türde ya da ölçüsüz değer varsayılana ya da sınıra
// çekilir). Kare numaraları uygulamanınkiyle aynıdır: 0 ilk kare, t = kare / fps, tohum = kare. Böylece
// birkaç bilgisayar aynı paketin kare aralıklarını bölüşebilir ve sonuç tek makinede alınmış gibi olur.
#pragma once

#include "scene/camera_animation.h"
#include "scene/project_io.h"

#include <cstdint>
#include <string>
#include <vector>

namespace photon {

enum class OutputFormat { Png = 0, Jpeg = 1, Exr = 2 };

/// Projede kayıtlı çıktı ayarları; alan yoksa photon_render'ın varsayılanı.
struct ProjectOutput {
    int width = 1280;
    int height = 720;
    int spp = 64;
    int frameSpp = 64;        ///< kare dizisinde örnek/kare (render penceresi: "Örnek / kare"); yoksa spp
    int maxBounces = 8;
    bool denoise = true;
    float noise = 0.0f;       ///< > 0: uyarlamalı örnekleme eşiği
    float timeLimit = 0.0f;   ///< saniye; 0 = yok (kare dizisinde uygulanmaz)
    OutputFormat format = OutputFormat::Png;
    bool passes = false;      ///< EXR: render geçişleri
    bool saved = false;       ///< projede çıktı ayarı var mı
};
ProjectOutput projectOutput(const ProjectData& data);

/// Uygulamada açık olan kamera izi (render.activeTrack); orada en az iki anahtar yoksa oynatılabilir ilk iz.
/// Animasyon yoksa nullptr.
const CameraTrack* activeTrack(const ProjectData& data);

/// Kare aralığı: "0-119", "0-119x2" (iki karede bir), "37", "all" (bütün iz).
struct FrameRange {
    int first = 0;
    int last = -1; ///< dahil; < 0: izin sonu
    int step = 1;
};
bool parseFrameRange(const std::string& text, FrameRange& out);
/// Aralığın @p frameCount kareli izde (0 … frameCount − 1) bulunan kareleri.
std::vector<int> framesInRange(const FrameRange& range, int frameCount);

/// "cikti/urun.png", 37 → "cikti/urun.0037.png".
std::string framePath(const std::string& outPath, int frame);
/// --out verilmemiş render'ın dosya adı: "klasör/urun.photonpack" → "urun.png" (projede JPEG ya da EXR
/// seçiliyse o uzantı).
std::string defaultOutputName(const std::string& inputPath, OutputFormat format = OutputFormat::Png);

/// photon_render --info ve paket özeti.
struct SceneInfo {
    size_t nodes = 0;         ///< kök hariç
    size_t meshes = 0;        ///< mesh düğümleri (kopyalar dahil)
    size_t geometries = 0;    ///< ayrı geometriler (kopyalar paylaşır)
    uint64_t triangles = 0;   ///< kopyalar dahil
    size_t textures = 0;      ///< ayrı doku dosyaları (UDIM seti bir doku)
    size_t otherFiles = 0;    ///< HDRI, IES, VDB
    std::vector<std::string> missing; ///< diskte bulunamayan dosyalar
};
SceneInfo sceneInfo(const SceneGraph& graph, const ProjectData& data);

} // namespace photon
