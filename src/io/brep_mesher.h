// brep_mesher.h — Kesin NURBS yüzeylerini (BrepData) Open CASCADE ile üçgenler.
//
// Kenarlar yüzler arasında paylaşılan Open CASCADE kenarlarına çevrilir, böylece komşu yüzlerin
// sınır üçgenleri aynı noktalarda buluşur (yüzeyler arasında çatlak kalmaz). Tüm B-rep'ler önce
// eklenir, sonra tek seferde paralel üçgenlenir (STEP yükleyicisindeki gibi).
//
// Yalnız Open CASCADE ile derlemede vardır (PHOTON_HAS_OCCT).
#pragma once

#include "io/brep_data.h"
#include "io/imported_model.h"

#include <memory>

namespace photon {

class BrepMesher {
public:
    BrepMesher();
    ~BrepMesher();
    BrepMesher(const BrepMesher&) = delete;
    BrepMesher& operator=(const BrepMesher&) = delete;

    /// B-rep'i Open CASCADE şekline çevirir; dönüş değeri sonraki çağrıların tutamacıdır. Hiçbir yüz
    /// çevrilemezse -1. Çevrilemeyen tek tek yüzler sonra faceArea() < 0 verir.
    int add(const BrepData& brep);

    /// Eklenen tüm yüzleri üçgenler. @p deflection kiriş sapması (model biriminde), @p angularRad
    /// komşu üçgen normalleri arasındaki en büyük açı.
    void mesh(double deflection, double angularRad);

    /// Yüzün üçgenlerinin toplam alanı (model birimi²); üçgen yoksa -1.
    double faceArea(int brep, int face) const;

    /// Yüzün üçgenlerini ekler: normaller gerçek yüzeyden, UV yüzey parametresinden [0, 1]'e
    /// (Rhino'nun varsayılan "yüzey parametresi" doku eşlemesi). Üçgen yoksa false.
    bool addFace(int brep, int face, MeshBuilder& out) const;

    /// Çevrilemeyen ya da üçgenlenemeyen yüz sayısı (mesh() sonrası).
    size_t failedFaces() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace photon
