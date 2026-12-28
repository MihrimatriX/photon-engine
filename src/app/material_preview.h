// material_preview.h — Malzeme önizlemesi: kütüphane kartlarının ve malzeme atölyesinin ortak stüdyosu ve
// atölyedeki büyük, adım adım netleşen önizleme.
#pragma once

#include "app/render_controller.h"
#include "scene/document.h"
#include "scene/material_library.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace photon {

/// Önizleme nesnesi. Sphere kütüphane kartlarının küresi; öteki şekiller atölyede seçilir.
enum class PreviewShape { Sphere, Ball, Cube, Sheet, Ring };

/// Nötr gri, dikişsiz fon; sol üstten geniş softbox, sağ arkadan ince kenar ışığı, önden stüdyo HDRI'ı.
/// @p env boşsa yordamsal gök. @p yaw nesneyi döner tabladaki gibi çevirir (derece); ışıklar ve fon yerinde kalır.
std::shared_ptr<Scene> makeMaterialStage(const std::shared_ptr<Material>& material, PreviewShape shape, const std::shared_ptr<const Image>& env, float yaw = 0.0f);
/// Stüdyonun kamerası; @p pitch derece, yukarıdan bakış artar.
CameraParams materialStageCamera(PreviewShape shape, float pitch = 0.0f);

/// Tek bir malzemenin canlı önizlemesi. request() her değişiklikte çağrılır; süren render bırakılıp yenisi
/// başlar, ilk görüntü ~0.1 sn'de gelir ve hedef örneğe kadar netleşir. GL yalnız UI iş parçacığında (upload).
class StudioPreview {
public:
    ~StudioPreview() { stop(); }
    void start(const std::string& studioHdr, EnvironmentCache* cache);
    void stop();
    /// @p material çağıranın değiştirmeyeceği bir kopya olmalı (cloneMaterial).
    void request(std::shared_ptr<Material> material, PreviewShape shape, float yaw, float pitch, int size, int spp);
    /// Yeni görüntü geldiyse dokuyu günceller.
    bool upload();
    unsigned int texture() const { return m_tex; }
    void clearTexture();
    /// 0..1; 1 = hedef örneğe ulaşıldı.
    float progress() const { return m_progress.load(); }

private:
    struct Request {
        std::shared_ptr<Material> material;
        PreviewShape shape = PreviewShape::Ball;
        float yaw = 0.0f, pitch = 0.0f;
        int size = 0, spp = 0;
    };
    void threadMain();
    void render(const Request& r);

    std::string m_studioHdr;
    EnvironmentCache* m_envCache = nullptr;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    Request m_next;
    bool m_hasNext = false, m_quit = false;
    std::atomic<bool> m_cancel{false};
    std::atomic<float> m_progress{1.0f};
    std::vector<uint8_t> m_pixels; ///< hazır görüntü (m_mutex)
    int m_pixW = 0;
    bool m_pixNew = false;
    unsigned int m_tex = 0;
    int m_texW = 0;
};

} // namespace photon
