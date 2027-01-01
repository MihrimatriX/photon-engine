// project_camera.h — Projedeki kameradan motor kamerasına giden tek yol.
//
// Masaüstü uygulaması ve photon_render aynı işlevleri kullanır: paketlenen sahne başka bir
// bilgisayarda aynı kadrajla, animasyon kareleri aynı kamerayla render edilir.
//   proje JSON'u ↔ OrbitCamera → CameraParams → Camera
//   CameraKey (göz ve hedef noktası; DCC kameraları da böyle gelir) ↔ OrbitCamera
// Anahtar dönüşümü kayıpsızdır; yuvarlanma (roll) yoktur, yukarı her zaman +Y.
#pragma once

#include "camera/camera.h"
#include "engine/render_settings.h"
#include "scene/camera_animation.h"
#include "scene/orbit_camera.h"

#include <nlohmann/json.hpp>

#include <memory>

namespace photon {

/// Kamerayı tanımlayan değerler (en-boy oranı hariç; o render boyutundan gelir).
struct CameraParams {
    Vec3f eye{0, 0, 5};
    Vec3f target{0, 0, 0};
    float fovDeg = 35.0f;
    bool orthographic = false;
    float orthoHeight = 2.0f;
    float apertureRadius = 0.0f;
    float focusDistance = 5.0f;
    int apertureBlades = 0;
    float bladeRotationDeg = 0.0f;
    float shiftX = 0.0f; ///< lens kaydırma, kare yüksekliği cinsinden
    float shiftY = 0.0f;

    bool operator==(const CameraParams& o) const {
        return eye.x == o.eye.x && eye.y == o.eye.y && eye.z == o.eye.z && target.x == o.target.x &&
               target.y == o.target.y && target.z == o.target.z && fovDeg == o.fovDeg &&
               orthographic == o.orthographic && orthoHeight == o.orthoHeight &&
               apertureRadius == o.apertureRadius && focusDistance == o.focusDistance &&
               apertureBlades == o.apertureBlades && bladeRotationDeg == o.bladeRotationDeg && shiftX == o.shiftX &&
               shiftY == o.shiftY;
    }
    bool operator!=(const CameraParams& o) const { return !(*this == o); }
};

CameraParams cameraParamsFor(const OrbitCamera& c);

/// Parametrelerden somut kamera nesnesi (pinhole / ince mercek / ortografik).
std::unique_ptr<Camera> makeCamera(const CameraParams& p, float aspect);

/// Kameranın proje JSON'u: projede, kayıtlı kameralarda ve varyasyonlarda ortak. Dosyada olmayan alan
/// @p c'de ne ise o kalır.
nlohmann::json cameraJson(const OrbitCamera& c);
void readCamera(const nlohmann::json& j, OrbitCamera& c);

/// Anahtardaki göz/hedef/görüş açısı/odak → yörünge kamerası. Anahtarda olmayan alanlar
/// (bokeh kanatları, ortografik) @p base'den kalır. fStop 0 ise alan derinliği kapanır.
OrbitCamera orbitFromKey(const CameraKey& k, const OrbitCamera& base);
/// Yörünge kamerası → anahtar (zaman @p time).
CameraKey keyFromOrbit(const OrbitCamera& c, float time);

/// İzin @p frame numaralı karesinin (0 = ilk) kamerası; hareket bulanıklığı açıksa enstantane sonu
/// pozuyla. @p frameSettings karenin ayarlarıdır: @p rs ve kare başına ayrı gürültü tohumu (F5.16).
std::unique_ptr<Camera> trackFrameCamera(const CameraTrack& track, int frame, const OrbitCamera& base,
                                         const RenderSettings& rs, RenderSettings& frameSettings);

} // namespace photon
