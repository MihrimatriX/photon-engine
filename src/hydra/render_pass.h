// render_pass.h — hdPhoton render geçişi: sahne, ayar, kamera ya da AOV değişince arka plan
// iş parçacığında render'ı yeniden başlatır ve renk tamponunu her partide günceller (aşamalı).
#pragma once

#include "hydra/prims.h"
#include "scene/document.h"

#include <pxr/pxr.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/rect2i.h>
#include <pxr/imaging/hd/renderPass.h>
#include <pxr/imaging/hd/renderPassState.h>

#include <atomic>
#include <memory>
#include <thread>

namespace photon {
class Camera;
}

namespace photon::hydra {

/// Hydra'nın görüş ve izdüşüm matrislerinden (satır vektörü) motor kamerası. İzdüşüm veri penceresini
/// NDC'ye eşler; merkez dışı izdüşüm lens kaydırmasına, fStop > 0 ve odak > 0 alan derinliğine çevrilir.
std::shared_ptr<const Camera> cameraFromMatrices(const pxr::GfMatrix4d& worldToView, const pxr::GfMatrix4d& projection,
                                                 float fStop, float focusDistance);

/// Delegenin render ayarları → HydraSettings.
HydraSettings settingsFrom(const pxr::HdRenderDelegate& delegate);

class RenderPass final : public pxr::HdRenderPass {
public:
    RenderPass(pxr::HdRenderIndex* index, const pxr::HdRprimCollection& collection, SceneState& state);
    ~RenderPass() override;
    bool IsConverged() const override;

protected:
    void _Execute(const pxr::HdRenderPassStateSharedPtr& renderPassState, const pxr::TfTokenVector& renderTags) override;

private:
    struct Job {
        std::shared_ptr<const Camera> camera;
        HydraSettings settings;
        pxr::GfRect2i window; ///< veri penceresi (piksel, y aşağı)
        RenderBuffer* color = nullptr;
    };
    void stop();
    void run(Job job);

    SceneState& m_state;
    std::thread m_worker;
    std::atomic<bool> m_cancel{false};
    std::atomic<bool> m_converged{false};

    int m_sceneVersion = -1;
    unsigned m_settingsVersion = ~0u;
    pxr::GfMatrix4d m_view{0.0}, m_proj{0.0};
    float m_fStop = -1.0f, m_focus = -1.0f;
    pxr::GfRect2i m_window;
    pxr::HdRenderPassAovBindingVector m_bindings;
    RenderBuffer* m_color = nullptr;
    pxr::VtValue m_clear;
    RenderBuffer m_ownColor{pxr::SdfPath::EmptyPath()}; ///< AOV bağlanmamışsa (eski görünüm alanı API'si)
    EnvironmentCache m_envCache;                        ///< yalnız render iş parçacığı kullanır
};

} // namespace photon::hydra
