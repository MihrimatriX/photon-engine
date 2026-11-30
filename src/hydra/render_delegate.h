// render_delegate.h — hdPhoton render delegesi: prim fabrikası, render ayarları ve AOV varsayılanları.
#pragma once

#include "hydra/prims.h"

#include <pxr/pxr.h>
#include <pxr/imaging/hd/renderDelegate.h>

#include <memory>

namespace photon::hydra {

class RenderDelegate final : public pxr::HdRenderDelegate {
public:
    RenderDelegate();
    explicit RenderDelegate(const pxr::HdRenderSettingsMap& settings);
    ~RenderDelegate() override;

    pxr::HdRenderParam* GetRenderParam() const override { return m_param.get(); }
    const pxr::TfTokenVector& GetSupportedRprimTypes() const override;
    const pxr::TfTokenVector& GetSupportedSprimTypes() const override;
    const pxr::TfTokenVector& GetSupportedBprimTypes() const override;
    pxr::HdResourceRegistrySharedPtr GetResourceRegistry() const override;
    pxr::HdRenderSettingDescriptorList GetRenderSettingDescriptors() const override;
    pxr::VtDictionary GetRenderStats() const override;

    pxr::HdRenderPassSharedPtr CreateRenderPass(pxr::HdRenderIndex* index,
                                                const pxr::HdRprimCollection& collection) override;
    pxr::HdInstancer* CreateInstancer(pxr::HdSceneDelegate* delegate, const pxr::SdfPath& id) override;
    void DestroyInstancer(pxr::HdInstancer* instancer) override;
    pxr::HdRprim* CreateRprim(const pxr::TfToken& typeId, const pxr::SdfPath& rprimId) override;
    void DestroyRprim(pxr::HdRprim* rprim) override;
    pxr::HdSprim* CreateSprim(const pxr::TfToken& typeId, const pxr::SdfPath& sprimId) override;
    pxr::HdSprim* CreateFallbackSprim(const pxr::TfToken& typeId) override;
    void DestroySprim(pxr::HdSprim* sprim) override;
    pxr::HdBprim* CreateBprim(const pxr::TfToken& typeId, const pxr::SdfPath& bprimId) override;
    pxr::HdBprim* CreateFallbackBprim(const pxr::TfToken& typeId) override;
    void DestroyBprim(pxr::HdBprim* bprim) override;
    void CommitResources(pxr::HdChangeTracker* tracker) override;

    pxr::TfToken GetMaterialBindingPurpose() const override;
    /// Önce MaterialX (mtlx), sonra evrensel bağlam (UsdPreviewSurface): içe aktarıcıyla aynı sıra.
    pxr::TfTokenVector GetMaterialRenderContexts() const override;
    pxr::HdAovDescriptor GetDefaultAovDescriptor(const pxr::TfToken& name) const override;

    SceneState& state() { return m_state; }

private:
    void init();

    SceneState m_state;
    std::unique_ptr<RenderParam> m_param;
    pxr::HdRenderSettingDescriptorList m_descriptors;
};

} // namespace photon::hydra
