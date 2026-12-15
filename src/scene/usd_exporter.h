// usd_exporter.h — Yerel ASCII USD (.usda) sahne dışa aktarıcısı (F7.15).
// OpenUSD SDK bağımlılığı olmadan doğrudan USDA 1.0 metni üretir: düğüm hiyerarşisi
// (Xform/Mesh/Sphere), UsdPreviewSurface malzemeleri, UsdLux ışıkları (RectLight, DiskLight,
// SphereLight, CylinderLight, DistantLight, DomeLight), kamera ve zaman örnekli (timeSamples)
// dönüşüm / kamera animasyonu.
#pragma once

#include "scene/document.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <string>
#include <vector>

namespace photon {

struct UsdExportOptions {
    float metersPerUnit = 1.0f;
    float fps = 24.0f;
    bool exportHidden = false;
    bool exportMaterials = true;
    bool exportLights = true;
    bool exportCamera = true;
};

/// Sahne ağacı, ışıklar, ortam ve isteğe bağlı kamera/animasyon izlerini ASCII USDA (.usda)
/// metnine dönüştürür.
std::string exportSceneToUsdaText(const SceneGraph& graph, const ProjectData& data,
                                  const UsdExportOptions& options = {});

/// Sahneyi .usda dosyasına yazar. Başarısızsa false döner ve @p error doldurulur.
bool exportSceneToUsda(const std::string& path, const SceneGraph& graph, const ProjectData& data,
                       const UsdExportOptions& options = {}, std::string* error = nullptr);

} // namespace photon
