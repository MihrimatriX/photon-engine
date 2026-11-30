// renderer_plugin.h — hdPhoton'un Hydra eklenti girişi (plugInfo.json'daki "HdPhotonRendererPlugin").
// TfType adı plugInfo'daki adla birebir eşleşmeli: sınıf bu yüzden genel ad alanındadır.
#pragma once

#include <pxr/pxr.h>
#include <pxr/imaging/hd/rendererPlugin.h>

class HdPhotonRendererPlugin final : public pxr::HdRendererPlugin {
public:
    HdPhotonRendererPlugin() = default;
    ~HdPhotonRendererPlugin() override = default;

    pxr::HdRenderDelegate* CreateRenderDelegate() override;
    pxr::HdRenderDelegate* CreateRenderDelegate(const pxr::HdRenderSettingsMap& settings) override;
    void DeleteRenderDelegate(pxr::HdRenderDelegate* delegate) override;
    bool IsSupported(const pxr::HdRendererCreateArgsSchema& args, std::string* reasonWhyNot = nullptr) const override;
    pxr::HdContainerDataSourceHandle GetSceneIndexCreateArgs() const override;
};
