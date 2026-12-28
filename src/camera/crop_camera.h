// crop_camera.h — Kadraj penceresi: tam karenin bir dikdörtgenini tek başına çizen kamera.
//
// Bölge render'ı motorun hiçbir yerini değiştirmeden sağlar: cihazlar (CPU, GPU, hibrit), AOV'ler,
// geçişler ve gürültü giderme küçük bir kare görür. Bölgenin (x, y) pikseli, tam karenin
// (rect.x + x, rect.y + y) pikseliyle aynı ışınları gönderir (ışın konisi ve filtre boyu dahil).
#pragma once

#include "camera/camera.h"
#include "core/image/pixel_rect.h"

#include <memory>

namespace photon {

class CropCamera final : public Camera {
public:
    /// @p full kare fullW × fullH pikselken @p rect ile verilen kısmı.
    CropCamera(std::shared_ptr<const Camera> full, const PixelRect& rect, int fullW, int fullH)
        : m_full(std::move(full)),
          m_u0(static_cast<float>(rect.x) / static_cast<float>(fullW)),
          m_v0(static_cast<float>(fullH - rect.y - rect.h) / static_cast<float>(fullH)), // v yukarı artar
          m_du(static_cast<float>(rect.w) / static_cast<float>(fullW)),
          m_dv(static_cast<float>(rect.h) / static_cast<float>(fullH)) {
        if (m_full->hasShutterEnd()) setShutterEnd(crop(m_full->describeGpuEnd()));
    }

    using Camera::generateRay;
    Ray generateRay(float u, float v, const Vec2f& lensSample) const override {
        return m_full->generateRay(m_u0 + u * m_du, m_v0 + v * m_dv, lensSample);
    }
    CameraGpuDesc describeGpu() const override { return crop(m_full->describeGpu()); }

    // Piksel boyu tam kareninkidir: film yüksekliği tam kareye çevrilir.
    float pixelConeSpread(int filmHeight) const override { return m_full->pixelConeSpread(fullHeight(filmHeight)); }
    float pixelConeWidth(int filmHeight) const override { return m_full->pixelConeWidth(fullHeight(filmHeight)); }

private:
    CameraGpuDesc crop(CameraGpuDesc d) const {
        d.lowerLeft = d.lowerLeft + d.horizontal * m_u0 + d.vertical * m_v0;
        d.horizontal = d.horizontal * m_du;
        d.vertical = d.vertical * m_dv;
        return d;
    }
    int fullHeight(int filmHeight) const { return static_cast<int>(std::lround(static_cast<float>(filmHeight) / m_dv)); }

    std::shared_ptr<const Camera> m_full;
    float m_u0, m_v0, m_du, m_dv;
};

} // namespace photon
