// gltf_loader.h — glTF 2.0 (.gltf / .glb) sahne yükleyicisinin arayüzü.
//
// loadModel ortak içe aktarma katmanını (ImportedModel) doldurur: düğüm ağacı ve adlar korunur,
// aynı mesh'i kullanan düğümler geometriyi paylaşır, KHR_lights_punctual ışıkları ve kameralar
// alınır, iskeletli ve morf hedefli mesh'ler varsayılan duruşlarıyla gelir. Malzemeler
// pbrMetallicRoughness + KHR_materials_* uzantılarından motorun Disney/OpenPBR malzemesine (tam
// geçirgen yalıtkanlarda cam malzemesine) çevrilir; faktör × doku çarpımları dokuya pişirilir,
// KHR_texture_transform mesh UV'lerine uygulanır. Sıkıştırma: EXT_meshopt_compression ve
// (derlemede varsa) KHR_draco_mesh_compression; WebP dokular (EXT_texture_webp) libwebp ile.
//
// load eski düz biçimdir: her primitive dünya uzayına gömülü ayrı bir mesh. Hiyerarşiden önce
// kaydedilmiş projeler parçalarını bu sırayla eşler.
#pragma once

#include "geometry/mesh.h"
#include "io/imported_model.h"
#include "materials/material.h"
#include <memory>
#include <string>
#include <vector>

namespace photon {

struct GltfLoadResult {
    std::vector<std::shared_ptr<Material>> materials;
    std::vector<std::shared_ptr<TriangleMesh>> meshes;
    std::vector<std::string> warnings;
};

class GltfLoader {
public:
    /// Hiyerarşik içe aktarma. Başarısızsa boş model döner ve @p error dolar.
    static ImportedModel loadModel(const std::string& path, std::string* error = nullptr);
    /// Eski düz biçim (loadModel'in dünya uzayına gömülmüş hali, aynı parça sırası). Malzemesiz
    /// primitive'in malzemesi nullptr'dır ve mesh @p defaultMaterial'i gösterir (o da yoksa gri).
    static GltfLoadResult load(const std::string& path, const Material* defaultMaterial);
};

/// Bu derleme Draco ile sıkıştırılmış glTF'i açabiliyor mu?
bool gltfDracoAvailable();

} // namespace photon
