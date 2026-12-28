// material_starters.h — Malzeme atölyesinde "nereden başlayalım?" sorusunun yanıtları: her biri türünün doğru
// fiziksel ayarlarıyla gelir, kullanıcı rengi ve dokuyu değiştirerek kendi malzemesine ulaşır.
#pragma once

#include "scene/material_library.h"

#include <string>
#include <vector>

namespace photon {

struct MaterialStarter {
    std::string hint; ///< "Kasa, düğme, oyuncak"
    MaterialPreset preset;
};

/// @p textureDir: uygulamayla gelen dokular (assets/textures); bulunmayan dokulu başlangıç listeye girmez.
std::vector<MaterialStarter> materialStarters(const std::string& textureDir);

} // namespace photon
