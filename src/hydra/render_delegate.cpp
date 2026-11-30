// render_delegate.cpp — hdPhoton render delegesi.
#include "hydra/render_delegate.h"

#include "hydra/delegate_factory.h"
#include "hydra/render_pass.h"
#include "hydra/tokens.h"

#include <pxr/imaging/hd/camera.h>
#include <pxr/imaging/hd/resourceRegistry.h>
#include <pxr/imaging/hd/tokens.h>

namespace photon::hydra {

using namespace pxr;

namespace {

const TfToken& openvdbAsset() {
    static const TfToken t("openvdbAsset");
    return t;
}

} // namespace

RenderDelegate::RenderDelegate() : HdRenderDelegate() { init(); }

RenderDelegate::RenderDelegate(const HdRenderSettingsMap& settings) : HdRenderDelegate(settings) { init(); }

RenderDelegate::~RenderDelegate() = default;

void RenderDelegate::init() {
    m_param = std::make_unique<RenderParam>(m_state);
    const SettingsTokens& tk = settingsTokens();
    const HydraSettings d;
    m_descriptors = {
        {"Samples per pixel", HdRenderSettingsTokens->convergedSamplesPerPixel, VtValue(d.spp)},
        {"Max bounces", tk.maxBounces, VtValue(d.maxBounces)},
        {"Lights visible to camera", tk.lightsVisibleToCamera, VtValue(d.lightsVisibleToCamera)},
        {"Dome light visible to camera", HdRenderSettingsTokens->domeLightCameraVisibility,
         VtValue(d.domeVisibleToCamera)},
        {"Time limit (s)", tk.timeLimit, VtValue(d.timeLimit)},
        {"Device", tk.device, VtValue(d.device)},
        {"Pixel filter", tk.pixelFilter, VtValue(std::string("blackmanHarris"))},
        {"Pixel filter width", tk.pixelFilterWidth, VtValue(1.5f)},
    };
    _PopulateDefaultSettings(m_descriptors);
}

const TfTokenVector& RenderDelegate::GetSupportedRprimTypes() const {
    static const TfTokenVector t = [] {
        TfTokenVector v{HdPrimTypeTokens->mesh, HdPrimTypeTokens->volume};
        v.insert(v.end(), Shape::types().begin(), Shape::types().end());
        return v;
    }();
    return t;
}

const TfTokenVector& RenderDelegate::GetSupportedSprimTypes() const {
    static const TfTokenVector t = [] {
        TfTokenVector v{HdPrimTypeTokens->camera, HdPrimTypeTokens->material};
        v.insert(v.end(), Light::types().begin(), Light::types().end());
        return v;
    }();
    return t;
}

const TfTokenVector& RenderDelegate::GetSupportedBprimTypes() const {
    static const TfTokenVector t = {HdPrimTypeTokens->renderBuffer, openvdbAsset()};
    return t;
}

HdResourceRegistrySharedPtr RenderDelegate::GetResourceRegistry() const {
    static const HdResourceRegistrySharedPtr r = std::make_shared<HdResourceRegistry>();
    return r;
}

HdRenderSettingDescriptorList RenderDelegate::GetRenderSettingDescriptors() const { return m_descriptors; }

VtDictionary RenderDelegate::GetRenderStats() const {
    SceneState::Status& s = const_cast<SceneState&>(m_state).status;
    VtDictionary d;
    const int target = s.target.load(), done = s.samples.load();
    d["percentDone"] = VtValue(target > 0 ? 100.0 * done / target : 0.0);
    d["samples"] = VtValue(done);
    d["totalClockTime"] = VtValue(s.seconds.load());
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        d["device"] = VtValue(s.device);
        d["warnings"] = VtValue(VtStringArray(s.warnings.begin(), s.warnings.end()));
    }
    return d;
}

HdRenderPassSharedPtr RenderDelegate::CreateRenderPass(HdRenderIndex* index, const HdRprimCollection& collection) {
    return std::make_shared<RenderPass>(index, collection, m_state);
}

HdInstancer* RenderDelegate::CreateInstancer(HdSceneDelegate* delegate, const SdfPath& id) {
    return new Instancer(delegate, id);
}

void RenderDelegate::DestroyInstancer(HdInstancer* instancer) { delete instancer; }

HdRprim* RenderDelegate::CreateRprim(const TfToken& typeId, const SdfPath& id) {
    if (typeId == HdPrimTypeTokens->mesh) return new Mesh(id);
    if (typeId == HdPrimTypeTokens->volume) return new Volume(id);
    for (const TfToken& t : Shape::types())
        if (typeId == t) return new Shape(typeId, id);
    return nullptr;
}

void RenderDelegate::DestroyRprim(HdRprim* rprim) { delete rprim; }

HdSprim* RenderDelegate::CreateSprim(const TfToken& typeId, const SdfPath& id) {
    if (typeId == HdPrimTypeTokens->camera) return new HdCamera(id);
    if (typeId == HdPrimTypeTokens->material) return new MaterialPrim(id);
    for (const TfToken& t : Light::types())
        if (typeId == t) return new Light(typeId, id);
    return nullptr;
}

HdSprim* RenderDelegate::CreateFallbackSprim(const TfToken& typeId) { return CreateSprim(typeId, SdfPath::EmptyPath()); }

void RenderDelegate::DestroySprim(HdSprim* sprim) { delete sprim; }

HdBprim* RenderDelegate::CreateBprim(const TfToken& typeId, const SdfPath& id) {
    if (typeId == HdPrimTypeTokens->renderBuffer) return new RenderBuffer(id);
    if (typeId == openvdbAsset()) return new Field(id);
    return nullptr;
}

HdBprim* RenderDelegate::CreateFallbackBprim(const TfToken& typeId) { return CreateBprim(typeId, SdfPath::EmptyPath()); }

void RenderDelegate::DestroyBprim(HdBprim* bprim) { delete bprim; }

void RenderDelegate::CommitResources(HdChangeTracker*) {}

TfToken RenderDelegate::GetMaterialBindingPurpose() const { return HdTokens->full; }

TfTokenVector RenderDelegate::GetMaterialRenderContexts() const {
    return {TfToken("mtlx"), TfToken()}; // TfToken() = evrensel bağlam
}

HdAovDescriptor RenderDelegate::GetDefaultAovDescriptor(const TfToken& name) const {
    if (name == HdAovTokens->color) return HdAovDescriptor(HdFormatFloat32Vec4, false, VtValue(GfVec4f(0.0f)));
    return HdAovDescriptor();
}

HdRenderDelegate* createRenderDelegate(const HdRenderSettingsMap* settings) {
    return settings ? new RenderDelegate(*settings) : new RenderDelegate();
}

} // namespace photon::hydra
