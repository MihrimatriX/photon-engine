// mtlx_exporter.h — Yerel MaterialX 1.39 (.mtlx) XML dışa aktarıcısı (F7.17).
// OpenUSD/MaterialX SDK bağımlılığı olmadan motorun DisneyMaterial, Dielectric, Lambertian
// ve Mirror malzemelerini open_pbr_surface veya standard_surface düğüm ağıyla geçerli
// MaterialX 1.39 XML belgesi olarak dışa aktarır.
#pragma once

#include "materials/material.h"

#include <functional>
#include <string>
#include <vector>

namespace photon {

enum class MtlxSurfaceModel {
    OpenPBR,         ///< MaterialX 1.39 open_pbr_surface (varsayılan)
    StandardSurface, ///< Autodesk standard_surface
};

struct MtlxExport {
    std::string xml;
    std::vector<std::string> notes; ///< MaterialX'te karşılığı olmadığı için yazılmayan özellikler
};

/// @p mapPath doku yolunu belgeye yazılacak hâline çevirir (boş: olduğu gibi).
MtlxExport buildMtlx(const Material& mat, const std::string& name, MtlxSurfaceModel model = MtlxSurfaceModel::OpenPBR,
                     const std::function<std::string(const std::string&)>& mapPath = {});

/// Tek bir malzemeyi MaterialX 1.39 XML metnine çevirir.
std::string exportMaterialToMtlxText(const Material& mat, const std::string& name,
                                     MtlxSurfaceModel model = MtlxSurfaceModel::OpenPBR);

/// Malzemeyi .mtlx dosyasına yazar; dokular yanındaki "<ad>_dokular" klasörüne kopyalanır. Başarısızsa
/// false döner ve @p error doldurulur.
bool exportMaterialToMtlx(const std::string& path, const Material& mat, const std::string& name,
                          MtlxSurfaceModel model = MtlxSurfaceModel::OpenPBR, std::string* error = nullptr,
                          std::vector<std::string>* notes = nullptr);

} // namespace photon
