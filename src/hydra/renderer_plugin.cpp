// renderer_plugin.cpp — hdPhoton eklenti kaydı.
#include "hydra/renderer_plugin.h"

#include "hydra/delegate_factory.h"

#include <pxr/imaging/hd/renderDelegateInfo.h>
#include <pxr/imaging/hd/rendererPluginRegistry.h>
#include <pxr/imaging/hd/retainedDataSource.h>
#include <pxr/imaging/hd/sceneIndexCreateArgsSchema.h>
#include <pxr/imaging/hd/tokens.h>

PXR_NAMESPACE_USING_DIRECTIVE

TF_REGISTRY_FUNCTION(TfType) { HdRendererPluginRegistry::Define<HdPhotonRendererPlugin>(); }

HdRenderDelegate* HdPhotonRendererPlugin::CreateRenderDelegate() { return photon::hydra::createRenderDelegate(nullptr); }

HdRenderDelegate* HdPhotonRendererPlugin::CreateRenderDelegate(const HdRenderSettingsMap& settings) {
    return photon::hydra::createRenderDelegate(&settings);
}

void HdPhotonRendererPlugin::DeleteRenderDelegate(HdRenderDelegate* delegate) { delete delegate; }

bool HdPhotonRendererPlugin::IsSupported(const HdRendererCreateArgsSchema&, std::string*) const {
    return true; // CPU yol izleyicisi her yerde çalışır; GPU yoksa cihaz seçimi CPU'ya düşer
}

HdContainerDataSourceHandle HdPhotonRendererPlugin::GetSceneIndexCreateArgs() const {
    // Delege bilgisi (RenderDelegate'in geçersiz kıldıklarıyla aynı): sahne dizinleri malzeme bağlamını
    // ve bağlama amacını buradan okur.
    static const HdContainerDataSourceHandle result = [] {
        HdRenderDelegateInfo info;
        info.materialBindingPurpose = HdTokens->full;
        info.materialRenderContexts = {TfToken("mtlx"), TfToken()};
        info.isPrimvarFilteringNeeded = false;
        info.isCoordSysSupported = false;
        return HdSceneIndexCreateArgsSchema::Builder()
            .SetMotionBlurSupport(HdRetainedTypedSampledDataSource<bool>::New(false))
            .SetCameraMotionBlurSupport(HdRetainedTypedSampledDataSource<bool>::New(false))
            .SetLegacyRenderDelegateInfo(HdRetainedTypedSampledDataSource<HdRenderDelegateInfo>::New(info))
            .Build();
    }();
    return result;
}
