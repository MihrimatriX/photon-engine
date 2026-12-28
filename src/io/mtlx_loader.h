// mtlx_loader.h — MaterialX (.mtlx) malzemelerini OpenUSD olmadan okur.
//
// Yüzey modelleri (OpenPBR, Standard Surface, glTF PBR, UsdPreviewSurface, Disney Principled, surface_unlit)
// motorun malzemesine çevrilir. Dokuya giden ağ motorun kendi ayarlarıyla anlatılabiliyorsa (kanal, aralık,
// ters, renk çarpanı, AO, OpenGL/DirectX normal, tekrar/döndürme/kaydırma) özgün dosya o ayarlarla bağlanır ve
// malzeme panelde düzenlenebilir kalır. Anlatılamayan ağlar (gürültü, karışım, renk düzeltme) dokuya pişirilir
// (mtlx_graph.h).
#pragma once

#include "materials/material.h"

#include <memory>
#include <string>
#include <vector>

namespace photon {

struct MtlxMaterial {
    std::string name;
    std::shared_ptr<Material> material;
};

/// Dosyadaki bütün malzemeler. Okunamayan dosyada boş döner ve @p error dolar; eksik dokular, tanınmayan
/// düğümler ve karşılığı olmayan ayarlar @p warnings'e yazılır.
std::vector<MtlxMaterial> loadMtlxMaterials(const std::string& path, std::string* error = nullptr,
                                            std::vector<std::string>* warnings = nullptr);

} // namespace photon
