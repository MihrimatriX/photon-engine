// uv_projection.h — Bir üçgen ağına UV üretme (kutu, düzlem, silindir, küre) ve UV çözümlemesi.
// CAD/STL gibi UV'siz ya da UV'si bozuk parçalara doku konabilsin diye. Koordinatlar nesnenin yerel
// uzayında hesaplanıp köşelere yazılır: nesne taşınınca doku onunla gider (malzemedeki "Kutu"
// eşleme dünya uzayındadır, kayar). Dikişlerde köşeler çoğaltılır; normaller aynen kalır.
#pragma once

#include "core/math/vec.h"
#include "geometry/mesh.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace photon {

struct UvProjection {
    enum class Mode : uint8_t { Original, Box, Planar, Cylindrical, Spherical };
    Mode mode = Mode::Original; ///< Original: dosyadan gelen UV
    int axis = 1;               ///< düzlemde bakış yönü, silindir ve kürede dönme ekseni (0 X, 1 Y, 2 Z)
    float tile = 0.0f;          ///< bir karonun boyu, sahne birimi; 0 = parçaya sığdır (bir karo)
    Vec3f scale{1.0f};          ///< yerel → sahne ölçeği (uygulandığı andaki); karonun gerçek boyu için

    bool active() const { return mode != Mode::Original; }
    bool operator==(const UvProjection& o) const {
        return mode == o.mode && axis == o.axis && tile == o.tile && scale == o.scale;
    }
};

/// @p mesh'in aynı yüzeyi, yeni UV'lerle. Görüntünün üstü yukarı (+Y; üstten bakışta −Z) gelir ve
/// karşılıklı yüzlerde doku aynalanmaz. mode = Original ise nullptr.
std::shared_ptr<TriangleMesh> projectUvs(const TriangleMesh& mesh, const UvProjection& projection);

/// projectUvs, aynı mesh ve aynı ayar için sonucu paylaşarak: yüzlerce kopyası olan parçada (vida)
/// geometri bir kez üretilir, örnekleme (instancing) bozulmaz. İş parçacığı güvenli.
std::shared_ptr<TriangleMesh> projectUvsShared(const std::shared_ptr<TriangleMesh>& mesh, const UvProjection& projection);

/// UV çözümlemesi (UV penceresi ve uyarılar için).
struct UvStats {
    bool present = false;       ///< her köşede UV var
    size_t triangles = 0;
    size_t degenerate = 0;      ///< UV alanı sıfır üçgen (bu üçgenlerde doku tek renge çöker)
    Vec2f min{0.0f, 0.0f}, max{0.0f, 0.0f};
    size_t islands = 0;         ///< UV'de birbirine bağlı parça sayısı
    /// Doku düzgün görünür mü: UV var ve üçgenlerin çoğunun UV alanı var.
    bool usable() const { return present && triangles > 0 && degenerate * 2 < triangles; }
};
UvStats analyzeUvs(const TriangleMesh& mesh);
/// analyzeUvs().usable() için hızlı yol (ada sayımı yok).
bool hasUsableUvs(const TriangleMesh& mesh);

/// UV açılımının çizgileri: her kenar bir kez, uv0–uv1 çiftleri. @p boundaryOnly: yalnız ada kenarları.
std::vector<Vec2f> uvEdges(const TriangleMesh& mesh, bool boundaryOnly);

} // namespace photon
