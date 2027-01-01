// viewport_math.h — Viewport'un kamera matrisleri ve dünya → ekran izdüşümü (çizilen bindirmeler,
// tutamaçlar ve yerleştirme araçları aynı işlevleri kullanır).
#pragma once

#include "core/math/constants.h"
#include "core/math/mat.h"
#include "core/math/vec.h"
#include "scene/orbit_camera.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace photon {

// Mat4f satır-öncelikli (m(r,c)); OpenGL/ImGuizmo sütun-öncelikli dizi bekler.
inline void toColumnMajor(const Mat4f& m, float out[16]) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[c * 4 + r] = m(r, c);
}

inline Mat4f fromColumnMajor(const float in[16]) {
    Mat4f m = Mat4f::identity();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) m(r, c) = in[c * 4 + r];
    return m;
}

struct ViewProj {
    Mat4f view;
    Mat4f proj;
};

inline ViewProj viewProj(const OrbitCamera& cam, float aspect) {
    ViewProj vp;
    vp.view = Mat4f::lookAt(cam.position(), cam.targetVec(), Vec3f(0, 1, 0));
    const float zNear = std::max(1e-3f, cam.radius * 0.01f);
    const float zFar = std::max(zNear * 10.0f, cam.radius * 100.0f);
    const float orthoH = 2.0f * std::tan(cam.fov * DEG_TO_RAD * 0.5f) * cam.radius;
    vp.proj = cam.orthographic ? Mat4f::ortho(orthoH, aspect, zNear, zFar)
                               : Mat4f::perspective(cam.fov * DEG_TO_RAD, aspect, zNear, zFar);
    if (!cam.orthographic) {
        // Lens kaydırma (ışın izleyiciyle aynı): kare yüksekliği cinsinden kayma NDC'de 2·shift'tir;
        // z ile çarpılan terim eksen dışı (off-axis) izdüşüm verir.
        vp.proj.data[0][2] = 2.0f * cam.shiftX / aspect;
        vp.proj.data[1][2] = 2.0f * cam.shiftY;
    }
    return vp;
}

// Dünya noktası → ekran pikseli. Kameranın arkasındaysa false.
inline bool project(const ViewProj& vp, const Vec3f& p, const ImVec2& origin, const ImVec2& size, ImVec2& out) {
    const Vec4f c = (vp.proj * vp.view) * Vec4f(p.x, p.y, p.z, 1.0f);
    if (c.w <= 1e-6f) return false;
    const float x = c.x / c.w, y = c.y / c.w;
    out = ImVec2(origin.x + (x * 0.5f + 0.5f) * size.x, origin.y + (1.0f - (y * 0.5f + 0.5f)) * size.y);
    return true;
}

/// @p at noktasında bir ekran pikselinin dünya uzayındaki boyu (yapışma eşikleri için).
inline float worldPerPixel(const OrbitCamera& cam, const Vec3f& at, float viewportH) {
    const float dist = cam.orthographic ? cam.radius : (at - cam.position()).length();
    return 2.0f * std::tan(cam.fov * DEG_TO_RAD * 0.5f) * dist / std::max(1.0f, viewportH);
}

} // namespace photon
