// project_camera.cpp — Proje kamerası: JSON, motor kamerası, animasyon karesi.
#include "scene/project_camera.h"
#include "camera/orthographic_camera.h"
#include "camera/perspective_camera.h"
#include "camera/thin_lens_camera.h"
#include "core/math/constants.h"

#include <algorithm>
#include <cmath>

namespace photon {

using json = nlohmann::json;

CameraParams cameraParamsFor(const OrbitCamera& c) {
    CameraParams p;
    p.eye = c.position();
    p.target = c.targetVec();
    p.fovDeg = c.fov;
    p.orthographic = c.orthographic;
    p.orthoHeight = 2.0f * std::tan(c.fov * DEG_TO_RAD * 0.5f) * std::max(c.radius, 1e-3f);
    p.apertureRadius = c.aperture;
    p.focusDistance = effectiveFocusDistance(c);
    p.apertureBlades = c.apertureBlades;
    p.bladeRotationDeg = c.bladeRotationDeg;
    p.shiftX = c.orthographic ? 0.0f : c.shiftX;
    p.shiftY = c.orthographic ? 0.0f : c.shiftY;
    return p;
}

std::unique_ptr<Camera> makeCamera(const CameraParams& p, float aspect) {
    const Vec3f up(0, 1, 0);
    if (p.orthographic)
        return std::make_unique<OrthographicCamera>(p.eye, p.target, up, p.orthoHeight, aspect);
    if (p.apertureRadius > 0.0f) {
        auto cam = std::make_unique<ThinLensCamera>(p.eye, p.target, up, p.fovDeg, aspect, p.apertureRadius,
                                                    std::max(1e-3f, p.focusDistance));
        cam->setApertureShape(p.apertureBlades, p.bladeRotationDeg);
        cam->setShift(p.shiftX, p.shiftY);
        return cam;
    }
    auto cam = std::make_unique<PerspectiveCamera>(p.eye, p.target, up, p.fovDeg, aspect);
    cam->setShift(p.shiftX, p.shiftY);
    return cam;
}

json cameraJson(const OrbitCamera& c) {
    return {{"target", {c.target[0], c.target[1], c.target[2]}}, {"radius", c.radius}, {"theta", c.theta},
            {"phi", c.phi}, {"fov", c.fov}, {"focalLengthMm", c.focalLengthMm}, {"orthographic", c.orthographic},
            {"aperture", c.aperture}, {"fStop", c.fStop}, {"focusDistance", c.focusDistance},
            {"focusExplicit", c.focusExplicit}, {"apertureBlades", c.apertureBlades},
            {"bladeRotation", c.bladeRotationDeg}, {"shiftX", c.shiftX}, {"shiftY", c.shiftY}};
}

void readCamera(const json& j, OrbitCamera& c) {
    if (auto t = j.find("target"); t != j.end() && t->is_array() && t->size() == 3)
        for (int i = 0; i < 3; ++i) c.target[i] = (*t)[static_cast<size_t>(i)].get<float>();
    c.radius = j.value("radius", c.radius);
    c.theta = j.value("theta", c.theta);
    c.phi = j.value("phi", c.phi);
    c.fov = j.value("fov", c.fov);
    c.focalLengthMm = j.value("focalLengthMm", c.focalLengthMm);
    c.orthographic = j.value("orthographic", c.orthographic);
    c.aperture = j.value("aperture", c.aperture);
    c.fStop = j.value("fStop", c.fStop);
    c.focusDistance = j.value("focusDistance", c.focusDistance);
    c.focusExplicit = j.value("focusExplicit", c.focusExplicit);
    c.apertureBlades = j.value("apertureBlades", c.apertureBlades);
    c.bladeRotationDeg = j.value("bladeRotation", c.bladeRotationDeg);
    c.shiftX = std::clamp(j.value("shiftX", 0.0f), -2.0f, 2.0f);
    c.shiftY = std::clamp(j.value("shiftY", 0.0f), -2.0f, 2.0f);
}

OrbitCamera orbitFromKey(const CameraKey& k, const OrbitCamera& base) {
    OrbitCamera c = base;
    const Vec3f d = k.eye - k.target;
    const float r = std::max(1e-4f, d.length());
    c.target[0] = k.target.x;
    c.target[1] = k.target.y;
    c.target[2] = k.target.z;
    c.radius = r;
    c.theta = std::acos(std::clamp(d.y / r, -1.0f, 1.0f));
    c.phi = std::atan2(d.z, d.x);
    c.fov = std::clamp(k.fovDeg, 1.0f, 170.0f);
    c.focalLengthMm = focalMmFromFovDegrees(c.fov);
    if (k.fStop > 0.0f) {
        c.fStop = k.fStop;
        c.aperture = apertureFromFStop(c.focalLengthMm, c.fStop);
    } else {
        c.aperture = 0.0f;
    }
    c.focusExplicit = k.focusDistance > 0.0f;
    if (c.focusExplicit) c.focusDistance = k.focusDistance;
    return c;
}

CameraKey keyFromOrbit(const OrbitCamera& c, float time) {
    CameraKey k;
    k.time = time;
    k.eye = c.position();
    k.target = c.targetVec();
    k.fovDeg = c.fov;
    k.fStop = c.aperture > 0.0f ? c.fStop : 0.0f;
    k.focusDistance = (c.aperture > 0.0f && c.focusExplicit) ? c.focusDistance : 0.0f;
    return k;
}

std::unique_ptr<Camera> trackFrameCamera(const CameraTrack& track, int frame, const OrbitCamera& base,
                                         const RenderSettings& rs, RenderSettings& frameSettings) {
    const float fps = std::max(1.0f, track.fps), t = static_cast<float>(frame) / fps;
    const float aspect = static_cast<float>(rs.width) / static_cast<float>(rs.height);
    auto cam = makeCamera(cameraParamsFor(orbitFromKey(track.evaluate(t), base)), aspect);
    // Fotoğrafik pozlama açıksa bulanıklığın uzunluğu enstantane süresinden gelir (kare süresini
    // aşamaz); değilse enstantane açısından.
    const float shutter = rs.photo.enabled ? rs.photo.shutterFraction(fps) : rs.shutterAngle / 360.0f;
    if (rs.motionBlur && shutter > 0.0f)
        cam->setShutterEnd(*makeCamera(cameraParamsFor(orbitFromKey(track.evaluate(t + shutter / fps), base)), aspect));
    frameSettings = rs;
    frameSettings.frameSeed = static_cast<uint32_t>(frame);
    return cam;
}

} // namespace photon
