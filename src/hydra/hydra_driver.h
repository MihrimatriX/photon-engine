// hydra_driver.h — Bir USD sahnesini Hydra üzerinden (UsdImaging → hdPhoton) başsız render eder.
//
// photon_render --hydra ve Hydra golden testleri kullanır. Eklenti (hdPhoton) ayrı bir paylaşımlı
// kütüphanedir ve PlugRegistry ile yüklenir: usdview, Houdini Solaris gibi uygulamaların izlediği
// yolun aynısı. Başlık pxr içermez.
#pragma once

#include "core/image/image.h"

#include <optional>
#include <string>
#include <vector>

namespace photon::hydra {

struct HydraRenderOptions {
    int width = 640, height = 480;
    int spp = 64;
    int maxBounces = 16;
    std::string camera;             ///< kamera prim yolu; boş = sahnedeki ilk UsdGeomCamera (yoksa sahneyi kadraja alan bir kamera)
    bool lightsVisibleToCamera = false;
    bool domeVisibleToCamera = true;
    std::string device = "auto";    ///< photon:device
    std::string pixelFilter;        ///< boş = varsayılan (Blackman-Harris)
    float pixelFilterWidth = 0.0f;
    double timeLimit = 0.0;         ///< saniye, 0 = sınırsız
    std::string pluginDir;          ///< hdPhoton'un plugInfo.json dizini; boş = <çalıştırılabilir>/hydra
};

struct HydraRenderResult {
    std::optional<Image> image;     ///< doğrusal HDR, satır 0 üstte
    std::vector<std::string> warnings;
    std::string error;              ///< image yoksa nedeni
    std::string device;             ///< kullanılan cihaz
    int samples = 0;
};

HydraRenderResult renderUsdWithHydra(const std::string& usdPath, const HydraRenderOptions& options);

} // namespace photon::hydra
