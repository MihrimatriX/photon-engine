// material_package.h — Tek dosyada malzeme (.photonmat): malzeme.json ve kullandığı dokular bir ZIP içinde.
// Malzemeyi başka bir bilgisayara ya da ekip arkadaşına vermek için.
#pragma once

#include "scene/material_library.h"

#include <string>

namespace photon {

bool isMaterialPackage(const std::string& path); ///< .photonmat uzantılı mı

bool exportMaterialPackage(const MaterialPreset& p, const std::string& path, std::string* error = nullptr);

/// Paketteki malzemeyi @p library'ye kullanıcı malzemesi olarak ekler (dosyaları @p materialsDir'in yanına
/// yazılır, bkz. saveUserPreset). Yalnız resim dosyaları çıkarılır. Yeni malzemenin kimliği; hatada boş.
std::string importMaterialPackage(const std::string& path, MaterialLibrary& library, const std::string& materialsDir, std::string* error = nullptr);

} // namespace photon
