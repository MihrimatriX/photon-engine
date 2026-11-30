// hydra_driver.cpp — Başsız Hydra sürücüsü: render dizini + UsdImaging sahne dizini + tek bir görev.
#include "hydra/hydra_driver.h"

#include "core/platform/path.h"
#include "hydra/tokens.h"
#include "io/usd_convert.h"

#include <pxr/base/gf/bbox3d.h>
#include <pxr/base/gf/camera.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/errorMark.h>
#include <pxr/imaging/cameraUtil/conformWindow.h>
#include <pxr/imaging/cameraUtil/framing.h>
#include <pxr/imaging/hd/camera.h>
#include <pxr/imaging/hd/engine.h>
#include <pxr/imaging/hd/pluginRenderDelegateUniqueHandle.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/renderPass.h>
#include <pxr/imaging/hd/renderPassState.h>
#include <pxr/imaging/hd/rendererPlugin.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/rprimCollection.h>
#include <pxr/imaging/hd/task.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/bboxCache.h>
#include <pxr/usd/usdGeom/camera.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usdImaging/usdImaging/sceneIndex.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

namespace photon::hydra {

using namespace pxr;

constexpr double PI_D = 3.14159265358979323846;

namespace {

/// Tek render geçişini yürüten görev (hdx olmadan; GL gerekmez).
class PassTask final : public HdTask {
public:
    PassTask(HdRenderPassSharedPtr pass, HdRenderPassStateSharedPtr state, TfTokenVector tags, SdfPath camera)
        : HdTask(SdfPath("/__photonHydraTask")), m_pass(std::move(pass)), m_state(std::move(state)),
          m_tags(std::move(tags)), m_camera(std::move(camera)) {}

    void Sync(HdSceneDelegate*, HdTaskContext*, HdDirtyBits* bits) override {
        m_pass->Sync();
        *bits = HdChangeTracker::Clean;
    }
    void Prepare(HdTaskContext*, HdRenderIndex* index) override {
        m_state->SetCamera(static_cast<const HdCamera*>(index->GetSprim(HdPrimTypeTokens->camera, m_camera)));
        m_state->Prepare(index->GetResourceRegistry());
    }
    void Execute(HdTaskContext*) override { m_pass->Execute(m_state, m_tags); }
    const TfTokenVector& GetRenderTags() const override { return m_tags; }

private:
    HdRenderPassSharedPtr m_pass;
    HdRenderPassStateSharedPtr m_state;
    TfTokenVector m_tags;
    SdfPath m_camera;
};

/// Kamerasız sahne: oturum katmanına sınır kutusunu 35° dikey açıyla kadraja alan bir kamera eklenir.
SdfPath addFramingCamera(const UsdStageRefPtr& stage, UsdTimeCode time, double aspect) {
    UsdGeomBBoxCache cache(time, {UsdGeomTokens->default_, UsdGeomTokens->render}, true);
    const GfRange3d box = cache.ComputeWorldBound(stage->GetPseudoRoot()).ComputeAlignedRange();
    GfVec3d center(0.0), size(2.0);
    if (!box.IsEmpty()) {
        center = box.GetMidpoint();
        size = box.GetSize();
    }
    const double r = std::max(1e-3, 0.5 * size.GetLength());
    constexpr double vfov = 35.0 * PI_D / 180.0;
    const double fovMin = aspect < 1.0 ? 2.0 * std::atan(std::tan(0.5 * vfov) * aspect) : vfov;
    const double dist = r / std::sin(0.5 * fovMin) * 1.05;
    const bool zUp = UsdGeomGetStageUpAxis(stage) == UsdGeomTokens->z;
    const GfVec3d up = zUp ? GfVec3d(0, 0, 1) : GfVec3d(0, 1, 0);
    const GfVec3d dir = (zUp ? GfVec3d(0.55, -1.0, 0.45) : GfVec3d(0.55, 0.45, 1.0)).GetNormalized();
    const GfVec3d eye = center + dir * dist;
    const SdfPath path("/__PhotonHydraCamera");
    stage->SetEditTarget(stage->GetSessionLayer());
    UsdGeomCamera cam = UsdGeomCamera::Define(stage, path);
    GfMatrix4d view;
    view.SetLookAt(eye, center, up);
    cam.AddTransformOp().Set(view.GetInverse());
    const float vAp = 24.0f; // mm/10 kuralıyla birim fark etmez: yalnız oran
    cam.GetVerticalApertureAttr().Set(vAp);
    cam.GetHorizontalApertureAttr().Set(static_cast<float>(vAp * aspect));
    cam.GetFocalLengthAttr().Set(static_cast<float>(0.5 * vAp / std::tan(0.5 * vfov)));
    cam.GetClippingRangeAttr().Set(GfVec2f(static_cast<float>(dist * 1e-3), static_cast<float>(dist + 4.0 * r)));
    return path;
}

} // namespace

HydraRenderResult renderUsdWithHydra(const std::string& usdPath, const HydraRenderOptions& opt) {
    HydraRenderResult res;
    usdconv::registerPlugins();
    const std::string dir = opt.pluginDir.empty() ? pathToUtf8(executableDir() / "hydra") : opt.pluginDir;
    PlugRegistry::GetInstance().RegisterPlugins(dir);

    HdRendererPluginRegistry& registry = HdRendererPluginRegistry::GetInstance();
    const TfToken pluginId("HdPhotonRendererPlugin");
    HdRendererPluginHandle plugin = registry.GetOrCreateRendererPlugin(pluginId);
    if (!plugin) {
        res.error = "hdPhoton Hydra eklentisi yüklenemedi (" + dir + ")";
        return res;
    }
    const SettingsTokens& tk = settingsTokens();
    HdRenderSettingsMap settings;
    settings[HdRenderSettingsTokens->convergedSamplesPerPixel] = VtValue(opt.spp);
    settings[tk.maxBounces] = VtValue(opt.maxBounces);
    settings[tk.lightsVisibleToCamera] = VtValue(opt.lightsVisibleToCamera);
    settings[HdRenderSettingsTokens->domeLightCameraVisibility] = VtValue(opt.domeVisibleToCamera);
    settings[tk.timeLimit] = VtValue(opt.timeLimit);
    settings[tk.device] = VtValue(opt.device);
    settings[tk.pixelFilterWidth] = VtValue(opt.pixelFilterWidth);
    if (!opt.pixelFilter.empty()) settings[tk.pixelFilter] = VtValue(opt.pixelFilter);
    HdPluginRenderDelegateUniqueHandle delegate = plugin->CreateDelegate(settings);
    if (!delegate) {
        res.error = "hdPhoton render delegesi oluşturulamadı";
        return res;
    }

    TfErrorMark mark;
    UsdStageRefPtr stage = UsdStage::Open(usdPath, UsdStage::LoadAll);
    if (!stage) {
        res.error = "USD açılamadı: " + usdPath;
        return res;
    }
    // İçe aktarıcıyla aynı zaman: yazılmış aralığın başı, yoksa en erken örnek.
    const UsdTimeCode time =
        stage->HasAuthoredTimeCodeRange() ? UsdTimeCode(stage->GetStartTimeCode()) : UsdTimeCode::EarliestTime();
    const int W = std::max(1, opt.width), H = std::max(1, opt.height);

    SdfPath cameraPath;
    if (!opt.camera.empty()) {
        cameraPath = SdfPath(opt.camera);
        if (!cameraPath.IsAbsolutePath() || !UsdGeomCamera(stage->GetPrimAtPath(cameraPath))) {
            res.error = "kamera bulunamadı: " + opt.camera;
            return res;
        }
    } else {
        for (const UsdPrim& p : stage->Traverse())
            if (p.IsA<UsdGeomCamera>()) {
                cameraPath = p.GetPath();
                break;
            }
        if (cameraPath.IsEmpty()) {
            cameraPath = addFramingCamera(stage, time, static_cast<double>(W) / H);
            res.warnings.push_back("Sahnede kamera yok: sahneyi kadraja alan bir kamera kullanıldı");
        }
    }

    std::unique_ptr<HdRenderIndex> index(HdRenderIndex::New(delegate.Get(), {}, "photon", "photon_render"));
    UsdImagingSceneIndexRefPtr sceneIndex = UsdImagingSceneIndex::New(plugin->GetSceneIndexCreateArgs());
    sceneIndex->SetStage(stage);
    sceneIndex->SetTime(time);
    index->InsertSceneIndex(sceneIndex, SdfPath::AbsoluteRootPath());

    // Renk AOV'si: render dizinine eklenmeyen, doğrudan bağlanan bir tampon.
    HdRenderBuffer* buffer =
        static_cast<HdRenderBuffer*>(delegate->CreateBprim(HdPrimTypeTokens->renderBuffer, SdfPath("/__photonColor")));
    if (!buffer || !buffer->Allocate(GfVec3i(W, H, 1), HdFormatFloat32Vec4, false)) {
        res.error = "render tamponu ayrılamadı";
        if (buffer) delegate->DestroyBprim(buffer);
        return res;
    }
    HdRprimCollection collection(HdTokens->geometry, HdReprSelector(HdReprTokens->smoothHull));
    HdRenderPassSharedPtr pass = delegate->CreateRenderPass(index.get(), collection);
    auto state = std::make_shared<HdRenderPassState>();
    state->SetFraming(CameraUtilFraming(GfRect2i(GfVec2i(0), W, H)));
    // İçe aktarıcı gibi: dikey görüş açısı korunur, yatay görüntü oranına uyar.
    state->SetOverrideWindowPolicy(CameraUtilMatchVertically);
    HdRenderPassAovBinding color;
    color.aovName = HdAovTokens->color;
    color.renderBuffer = buffer;
    color.clearValue = VtValue(GfVec4f(0.0f));
    state->SetAovBindings({color});

    HdTaskSharedPtrVector tasks = {std::make_shared<PassTask>(
        pass, state, TfTokenVector{HdRenderTagTokens->geometry, HdRenderTagTokens->render}, cameraPath)};
    HdEngine engine;
    do {
        engine.Execute(index.get(), &tasks);
        if (!pass->IsConverged()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    } while (!pass->IsConverged());

    Image img(W, H);
    {
        const auto* px = static_cast<const float*>(buffer->Map());
        for (int y = 0; y < H; ++y) {
            const float* row = px + static_cast<size_t>(H - 1 - y) * W * 4; // Hydra: satır 0 altta
            for (int x = 0; x < W; ++x) img.setPixel(x, y, Color3f(row[4 * x], row[4 * x + 1], row[4 * x + 2]));
        }
        buffer->Unmap();
    }
    res.image = std::move(img);

    const VtDictionary stats = delegate->GetRenderStats();
    if (auto it = stats.find("warnings"); it != stats.end() && it->second.IsHolding<VtStringArray>())
        for (const std::string& w : it->second.UncheckedGet<VtStringArray>()) res.warnings.push_back(w);
    if (auto it = stats.find("device"); it != stats.end() && it->second.IsHolding<std::string>())
        res.device = it->second.UncheckedGet<std::string>();
    if (auto it = stats.find("samples"); it != stats.end() && it->second.IsHolding<int>())
        res.samples = it->second.UncheckedGet<int>();
    for (auto e = mark.begin(); e != mark.end(); ++e) res.warnings.push_back("USD: " + e->GetCommentary());
    mark.Clear();

    // Sıra: geçiş (iş parçacığını durdurur) → tampon → dizin → delege.
    tasks.clear();
    pass.reset();
    delegate->DestroyBprim(buffer);
    index.reset();
    return res;
}

} // namespace photon::hydra
