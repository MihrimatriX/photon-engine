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

/// Önizleme nesnesi. Sphere kütüphane kartlarının küresi; öteki şekiller atölyede seçilir. Tester ayrıntılı test
/// objesidir: düz, keskin, içbükey ve ince yüzeyler, içi görünen kabuk. Model kullanıcının kendi modeli.
enum class PreviewShape { Sphere, Tester, Ball, Cube, Sheet, Ring, Model };

/// Önizlemeye hazırlanmış model: tek ağ, 2 birimlik alana sığdırılmış, y = 0'da duruyor, UV'si var.
struct PreviewModel {
    std::string name;
    std::string path; ///< dosyadan geldiyse
    std::shared_ptr<const TriangleMesh> mesh;
    float height = 2.0f;
};
/// @p root altındaki görünen parçaları tek ağda birleştirir. UV'siz parçalara kutu UV üretilir. Parça yoksa mesh boş.
PreviewModel makePreviewModel(const SceneNode& root, const std::string& name);

/// Önizlemeye bakış. Nesne yerinde durur; dönen kamera, fon ve ışıklardır (kutu eşlemeli doku kaymaz).
struct PreviewView {
    PreviewShape shape = PreviewShape::Tester;
    std::shared_ptr<const PreviewModel> model; ///< shape Model ise
    float yaw = 0.0f, pitch = 0.0f;            ///< derece
    float zoom = 1.0f;                         ///< 1 = nesne kareye sığar
    float light = 0.0f;                        ///< ışıkların nesne çevresindeki dönüşü (derece)
};

/// Nötr gri, dikişsiz fon; sol üstten geniş softbox, sağ arkadan ince kenar ışığı, önden stüdyo HDRI'ı.
/// @p env boşsa yordamsal gök. @p mesh verilirse nesnenin hazır ağı (previewObject), yoksa burada kurulur.
std::shared_ptr<Scene> makeMaterialStage(const std::shared_ptr<Material>& material, const PreviewView& view, const std::shared_ptr<const Image>& env, std::shared_ptr<const TriangleMesh> mesh = nullptr);
/// Önizleme nesnesinin ağı; @p material yer değiştirme haritası taşıyorsa uygulanmış. Sphere'de boş.
std::shared_ptr<const TriangleMesh> previewObject(const PreviewView& view, const Material& material);
CameraParams materialStageCamera(const PreviewView& view);

/// Tek bir malzemenin canlı önizlemesi. request() her değişiklikte çağrılır; süren render bırakılıp yenisi
/// başlar, ilk görüntü ~0.1 sn'de gelir ve hedef örneğe kadar netleşir. GL yalnız UI iş parçacığında (upload).
class StudioPreview {
public:
    ~StudioPreview() { stop(); }
    void start(const std::string& studioHdr, EnvironmentCache* cache);
    void stop();
    /// @p material çağıranın değiştirmeyeceği bir kopya olmalı (cloneMaterial).
    void request(std::shared_ptr<Material> material, const PreviewView& view, int size, int spp);
    /// Yeni görüntü geldiyse dokuyu günceller.
    bool upload();
    unsigned int texture() const { return m_tex; }
    void clearTexture();
    /// 0..1; 1 = hedef örneğe ulaşıldı.
    float progress() const { return m_progress.load(); }

private:
    struct Request {
        std::shared_ptr<Material> material;
        PreviewView view;
        int size = 0, spp = 0;
    };
    void threadMain();
    void render(const Request& r);

    /// Son nesne: yalnız bakış ya da yüzey değişince geometri yeniden kurulmaz (ağır modelde belirgin).
    struct {
        PreviewShape shape = PreviewShape::Sphere;
        std::shared_ptr<const PreviewModel> model;
        std::shared_ptr<const Image> displacement;
        std::vector<float> key;
        std::shared_ptr<const TriangleMesh> mesh;
    } m_object;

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
