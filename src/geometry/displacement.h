// displacement.h — Üçgen ağı yer değiştirme haritası (displacement mapping):
// Dikişsiz kenar ortası alt-bölümlemesi (düzgün veya kenar uzunluğu uyarlamalı, T-kavşaksız),
// dikiş-kaynaklı yumuşak normal boyunca skaler yükseklik veya teğet uzayı vektör yer değiştirmesi,
// ardından yumuşak normal ve MikkTSpace teğetlerinin yeniden hesabı.
#pragma once

/// @file displacement.h
/// @brief Crack-free mesh subdivision and height/vector displacement mapping in PhotonEngine.

#include "core/image/image.h"
#include "core/math/texture_placement.h"
#include "geometry/mesh.h"

#include <memory>

namespace photon {

/// Yer değiştirme haritası parametreleri.
struct DisplacementParams {
    std::shared_ptr<const Image> map; ///< Yükseklik (gri / R) veya teğet uzayı vektör haritası (doğrusal)
    float scale = 0.0f;               ///< Yer değiştirme genliği (yerel birim; 0 = kapalı)
    float midlevel = 0.5f;            ///< Sıfır yer değiştirmeye karşılık gelen doku değeri (genelde 0.5 veya 0.0)
    int subdivLevel = 2;              ///< Alt-bölümleme seviyesi (0..6; her seviye üçgenleri 4'e böler)
    float maxEdgeLength = 0.0f;       ///< > 0: yalnız bu uzunluktan büyük kenarları böl (T-kavşaksız uyarlamalı)
    bool vectorDisplacement = false;  ///< false: normal boyunca skaler; true: teğet uzayı (T, B, N) vektör
    TextureMatrix tex;                ///< Yüzey UV'si → doku (DisneyMaterial::textureTransform)
    bool boxMapping = false;          ///< UV yoksa kutu eşleme (triplanar)
    size_t maxTriangles = 500000;     ///< Bellek taşmasını önleyen güvenlik tavanı
};

/// @p mesh üzerinde alt-bölümleme ve yer değiştirme haritası uygular; yeni bir TriangleMesh döner.
/// @p params.map boş veya @p params.scale == 0 ise orijinal geometri kopyalanır (alt-bölümleme varsa uygulanır).
std::shared_ptr<TriangleMesh> applyDisplacement(const TriangleMesh& mesh, const DisplacementParams& params,
                                                const Material* overrideMaterial = nullptr);

} // namespace photon
