// arrange.h — Sahnedeki nesneleri dizme yardımcıları: hizalama, eşit aralıklı dağıtma, dizi (sıra,
// ızgara, çember) ve taşırken komşulara yapışma (akıllı kılavuzlar). Hepsi sınır kutuları ve dünya
// matrisleri üzerinde saf işlevlerdir (arayüz yok); uygulama ui_arrange.cpp'de kullanır.
#pragma once

#include "core/math/aabb.h"
#include "core/math/mat.h"
#include "scene/scene_node.h"

#include <cstdint>
#include <vector>

namespace photon {

enum class AlignEdge : int { Min = 0, Center = 1, Max = 2 };

/// @p box'ı @p axis boyunca @p ref'in kenarına ya da ortasına getiren öteleme.
Vec3f alignShift(const AABB& box, const AABB& ref, int axis, AlignEdge edge);

/// Kutular arasındaki boşlukları @p axis boyunca eşitleyen ötelemeler (girdi sırasıyla). Uçtaki iki
/// kutu yerinde kalır; toplam boşluk eksiyse kutular eşit miktarda üst üste biner. Üçten az kutuda 0.
std::vector<Vec3f> distributeShifts(const std::vector<AABB>& boxes, int axis);

/// Dizi: seçimin kopyalarının nereye konacağı.
struct ArraySpec {
    enum class Mode : int { Line = 0, Grid = 1, Circle = 2 };
    Mode mode = Mode::Line;
    int count = 5;             ///< sıra ve çember: özgün dahil toplam; ızgara: X yönünde
    int countZ = 3;            ///< ızgara: Z yönünde
    int axis = 0;              ///< sıra: 0 X, 1 Y, 2 Z
    float gap = 0.25f;         ///< komşu kutular arasındaki boşluk (dünya birimi; eksi = üst üste)
    float radius = 1.0f;       ///< çember
    float angle = 360.0f;      ///< çemberin süpürdüğü açı; 360 = tam tur (son kopya ilkinin üstüne gelmez)
    bool faceOut = true;       ///< çemberde kopyalar da döner
    float jitterRotation = 0.0f; ///< Y ekseninde rastgele dönüş, ± derece
    float jitterScale = 0.0f;    ///< rastgele boy farkı, ± oran (0.2 = %20)
    uint32_t seed = 1;

    int total() const { return mode == Mode::Grid ? count * countZ : count; }
};

/// @p box kaplayan seçimin her kopyası için dünya uzayı değişimi (kopya' = D · kopya). Özgün sayılmaz:
/// total() − 1 matris. Rastgele dönüş ve boy kutunun taban ortası etrafındadır: kopyalar zeminde kalır.
std::vector<Mat4f> arrayTransforms(const ArraySpec& spec, const AABB& box);

/// Taşırken komşuya yapışma: bir eksende hizalanan kenar ya da ortalar.
struct SnapGuide {
    int axis = 0;
    float value = 0.0f; ///< hizalanan koordinat
    int other = -1;     ///< komşunun sırası; −1 = zemin (y = 0)
};
struct SnapResult {
    Vec3f shift{0.0f};
    std::vector<SnapGuide> guides;
};
/// @p moving kutusunu, yalnız @p axes'te açık eksenlerde, @p threshold'dan yakın hizalara çeker: aynı
/// kenarlar, ortalar ve değen kenarlar (yan yana dizmek için). Y ekseninde zemin de adaydır.
SnapResult snapToNeighbors(const AABB& moving, const std::vector<AABB>& others, const bool axes[3], float threshold);

/// Düğümü dünya uzayında @p delta ile çarpar (ebeveyn dönmüş ya da ölçekli olsa da doğru).
void transformNodeWorld(SceneNode& node, const Mat4f& delta);

/// Yönlü sınır kutusu: @p frame yerel → dünya, @p local o çerçevedeki kutu.
struct OrientedBox {
    Mat4f frame = Mat4f::identity();
    AABB local = AABB::empty();
    bool valid() const { return local.pMin.x <= local.pMax.x; }
    Vec3f corner(int i) const; ///< bit 0 X, bit 1 Y, bit 2 Z
};
/// Tek mesh'li nesnede mesh'in kendi eksenlerindeki kutu (döndürülmüş nesneyi sıkı sarar); birden çok
/// parçada düğümün kendi eksenlerinde, parçaların kutularının birleşimi.
OrientedBox nodeOrientedBox(const SceneNode& node);

} // namespace photon
