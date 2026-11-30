// render_pass.cpp — hdPhoton render geçişi.
#include "hydra/render_pass.h"

#include "camera/orthographic_camera.h"
#include "camera/perspective_camera.h"
#include "camera/thin_lens_camera.h"
#include "core/image/image.h"
#include "engine/render_device.h"
#include "engine/render_session.h"
#include "engine/scene.h"
#include "hydra/tokens.h"

#include <pxr/imaging/hd/camera.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/tokens.h>

#include <chrono>
#include <cmath>

namespace photon::hydra {

using namespace pxr;

constexpr double PI_D = 3.14159265358979323846;

std::shared_ptr<const Camera> cameraFromMatrices(const GfMatrix4d& worldToView, const GfMatrix4d& proj, float fStop,
                                                 float focusDistance) {
    const GfMatrix4d toWorld = worldToView.GetInverse();
    const GfVec3d p = toWorld.Transform(GfVec3d(0.0));
    const GfVec3d f = toWorld.TransformDir(GfVec3d(0, 0, -1)).GetNormalized();
    const GfVec3d u = toWorld.TransformDir(GfVec3d(0, 1, 0)).GetNormalized();
    const Vec3f pos(static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2]));
    const Vec3f fwd(static_cast<float>(f[0]), static_cast<float>(f[1]), static_cast<float>(f[2]));
    const Vec3f up(static_cast<float>(u[0]), static_cast<float>(u[1]), static_cast<float>(u[2]));
    // Satır vektörü: clip = [x y z 1]·P. Dikey: P[1][1] = 1/tan(θ/2) (perspektif) ya da 2/yükseklik (dik).
    const double sx = proj[0][0], sy = proj[1][1];
    if (sx == 0.0 || sy == 0.0) return std::make_shared<PerspectiveCamera>(pos, pos + fwd, up, 45.0f, 1.0f);
    const auto aspect = static_cast<float>(sy / sx);
    if (std::abs(proj[3][3] - 1.0) < 1e-9) {
        // Dik izdüşüm: merkez dışı pencere konum kaydırmasıdır (birebir).
        const double cx = -proj[3][0] / sx, cy = -proj[3][1] / sy;
        const GfVec3d r = toWorld.TransformDir(GfVec3d(1, 0, 0)).GetNormalized();
        const GfVec3d c = p + r * cx + u * cy;
        const Vec3f cpos(static_cast<float>(c[0]), static_cast<float>(c[1]), static_cast<float>(c[2]));
        return std::make_shared<OrthographicCamera>(cpos, cpos + fwd, up, static_cast<float>(2.0 / sy), aspect);
    }
    const auto vfov = static_cast<float>(2.0 * std::atan(1.0 / sy) * 180.0 / PI_D);
    // NDC'de eksen üstündeki nokta −P[2][0], −P[2][1]'e düşer: pencere merkezi kare yüksekliği cinsinden kayar.
    const auto shiftX = static_cast<float>(proj[2][0] * sy / (2.0 * sx));
    const auto shiftY = static_cast<float>(proj[2][1] / 2.0);
    const bool dof = fStop > 0.0f && focusDistance > 0.0f;
    if (!dof && std::abs(shiftX) < 1e-7f && std::abs(shiftY) < 1e-7f)
        return std::make_shared<PerspectiveCamera>(pos, pos + fwd, up, vfov, aspect);
    // Açıklık içe aktarıcı ve arayüzle aynı kuralla: 24 mm sensör yüksekliğinde f = 12 / tan(θ/2) mm.
    float aperture = 0.0f, focus = 1.0f;
    if (dof) {
        const float focalMm = 12.0f / std::tan(0.5f * vfov * static_cast<float>(PI_D) / 180.0f);
        aperture = focalMm * 0.001f / (2.0f * fStop);
        focus = focusDistance;
    }
    auto cam = std::make_shared<ThinLensCamera>(pos, pos + fwd * focus, up, vfov, aspect, aperture, focus);
    cam->setShift(shiftX, shiftY);
    return cam;
}

HydraSettings settingsFrom(const HdRenderDelegate& d) {
    const SettingsTokens& tk = settingsTokens();
    HydraSettings s;
    s.spp = std::max(1, d.GetRenderSetting<int>(HdRenderSettingsTokens->convergedSamplesPerPixel, s.spp));
    s.maxBounces = std::max(1, d.GetRenderSetting<int>(tk.maxBounces, s.maxBounces));
    s.lightsVisibleToCamera = d.GetRenderSetting<bool>(tk.lightsVisibleToCamera, s.lightsVisibleToCamera);
    s.domeVisibleToCamera = d.GetRenderSetting<bool>(HdRenderSettingsTokens->domeLightCameraVisibility, s.domeVisibleToCamera);
    s.timeLimit = std::max(0.0, d.GetRenderSetting<double>(tk.timeLimit, s.timeLimit));
    auto str = [&](const TfToken& key, const std::string& def) {
        const VtValue v = d.GetRenderSetting(key);
        if (v.IsHolding<std::string>()) return v.UncheckedGet<std::string>();
        if (v.IsHolding<TfToken>()) return v.UncheckedGet<TfToken>().GetString();
        return def;
    };
    s.device = str(tk.device, s.device);
    s.pixelFilter = str(tk.pixelFilter, s.pixelFilter);
    s.pixelFilterWidth = std::max(0.0f, d.GetRenderSetting<float>(tk.pixelFilterWidth, 0.0f));
    return s;
}

namespace {

PixelFilter pixelFilterOf(const HydraSettings& s) {
    PixelFilter f;
    const std::string n = TfStringToLower(s.pixelFilter);
    if (n == "box") f = {PixelFilterType::Box, 1.0f};
    else if (n == "triangle") f.type = PixelFilterType::Triangle;
    else if (n == "gaussian") f.type = PixelFilterType::Gaussian;
    else if (n == "blackmanharris" || n == "blackman-harris") f.type = PixelFilterType::BlackmanHarris;
    if (s.pixelFilterWidth > 0.0f) f.width = s.pixelFilterWidth;
    return f;
}

GfRect2i dataWindowOf(const HdRenderPassStateSharedPtr& st) {
    const CameraUtilFraming& framing = st->GetFraming();
    if (framing.IsValid()) return framing.dataWindow;
    const GfVec4f vp = st->GetViewport();
    return GfRect2i(GfVec2i(0), static_cast<int>(vp[2]), static_cast<int>(vp[3]));
}

} // namespace

RenderPass::RenderPass(HdRenderIndex* index, const HdRprimCollection& collection, SceneState& state)
    : HdRenderPass(index, collection), m_state(state) {}

RenderPass::~RenderPass() { stop(); }

void RenderPass::stop() {
    m_cancel.store(true);
    if (m_worker.joinable()) m_worker.join();
    m_cancel.store(false);
}

bool RenderPass::IsConverged() const { return m_converged.load(); }

void RenderPass::_Execute(const HdRenderPassStateSharedPtr& st, const TfTokenVector&) {
    bool restart = false;
    const int sceneVersion = m_state.version.load();
    if (sceneVersion != m_sceneVersion) {
        m_sceneVersion = sceneVersion;
        restart = true;
    }
    HdRenderDelegate* delegate = GetRenderIndex()->GetRenderDelegate();
    const unsigned settingsVersion = delegate->GetRenderSettingsVersion();
    if (settingsVersion != m_settingsVersion) {
        m_settingsVersion = settingsVersion;
        restart = true;
    }
    const GfMatrix4d view = st->GetWorldToViewMatrix(), proj = st->GetProjectionMatrix();
    float fStop = 0.0f, focus = 0.0f;
    if (const HdCamera* cam = st->GetCamera()) {
        fStop = cam->GetFStop();
        focus = cam->GetFocusDistance();
    }
    if (view != m_view || proj != m_proj || fStop != m_fStop || focus != m_focus) {
        m_view = view;
        m_proj = proj;
        m_fStop = fStop;
        m_focus = focus;
        restart = true;
    }
    const GfRect2i window = dataWindowOf(st);
    if (window != m_window) {
        m_window = window;
        restart = true;
    }
    const HdRenderPassAovBindingVector& bindings = st->GetAovBindings();
    if (bindings != m_bindings || (!m_color && bindings.empty())) {
        m_bindings = bindings;
        m_color = nullptr;
        m_clear = VtValue();
        for (const HdRenderPassAovBinding& b : bindings) {
            if (b.aovName != HdAovTokens->color) continue;
            HdRenderBuffer* rb = b.renderBuffer;
            if (!rb && !b.renderBufferId.IsEmpty())
                rb = static_cast<HdRenderBuffer*>(GetRenderIndex()->GetBprim(HdPrimTypeTokens->renderBuffer, b.renderBufferId));
            m_color = static_cast<RenderBuffer*>(rb);
            m_clear = b.clearValue;
        }
        if (bindings.empty()) {
            stop();
            m_ownColor.Allocate(GfVec3i(std::max(1, window.GetWidth()), std::max(1, window.GetHeight()), 1),
                                HdFormatFloat32Vec4, false);
            m_color = &m_ownColor;
        }
        restart = true;
    }
    if (!restart || !m_color || window.IsEmpty()) return;

    stop();
    m_converged.store(false);
    m_color->clear(m_clear);
    Job job;
    job.camera = cameraFromMatrices(view, proj, fStop, focus);
    job.settings = settingsFrom(*delegate);
    job.window = window;
    job.color = m_color;
    m_worker = std::thread([this, job = std::move(job)]() mutable { run(std::move(job)); });
}

void RenderPass::run(Job job) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    SceneState::Status& status = m_state.status;
    status.samples.store(0);
    status.target.store(job.settings.spp);
    std::vector<std::string> warnings;
    std::shared_ptr<Scene> scene = m_state.build(job.settings, m_envCache, &warnings);
    if (m_cancel.load() || !scene) return;

    std::string note, err;
    std::string id = deviceForScene(job.settings.device, scene.get(), &note);
    std::unique_ptr<RenderDevice> dev = createDevice(id, &err);
    if (!dev) {
        warnings.push_back("Cihaz açılamadı (" + id + "): " + err + "; CPU kullanılıyor");
        id = "cpu";
        dev = createDevice(id, &err);
    }
    if (!note.empty()) warnings.push_back(note);
    if (!dev) return;
    dev->setScene(scene);

    RenderSettings rs;
    rs.width = job.window.GetWidth();
    rs.height = job.window.GetHeight();
    rs.maxBounces = job.settings.maxBounces;
    rs.filter = pixelFilterOf(job.settings);
    rs.denoiseEnabled = false;
    SessionConfig sc;
    sc.mode = RenderMode::Final;
    sc.targetSpp = job.settings.spp;
    sc.timeLimit = job.settings.timeLimit;
    sc.batchSeconds = 0.25; // aşamalı: görüntü saniyede birkaç kez tazelenir
    RenderSession session(*dev);
    session.begin(job.camera, rs, sc);
    for (const std::string& w : session.warnings()) warnings.push_back(w);
    {
        std::lock_guard<std::mutex> lock(status.mutex);
        status.warnings = std::move(warnings);
        status.device = id;
    }
    const int x0 = job.window.GetMinX(), y0 = job.window.GetMinY();
    while (!m_cancel.load()) {
        const bool more = session.advance(&m_cancel);
        if (m_cancel.load()) return;
        const bool done = !more || session.finished();
        job.color->write(session.resolve(), x0, y0, done);
        status.samples.store(session.samples());
        status.seconds.store(std::chrono::duration<double>(Clock::now() - t0).count());
        if (done) break;
    }
    m_converged.store(true);
}

} // namespace photon::hydra
