// cad_loader.h — CAD yükleyicisi: STEP (.stp, .step; AP203/AP214/AP242) ve IGES (.igs, .iges),
// Open CASCADE Technology (OCCT, LGPL-2.1 + OCCT istisnası, paylaşılan kitaplık) ile.
//
// CAD dosyası üçgen değil kesin yüzey (B-rep: NURBS, silindir, ...) taşır; yükleyici yüzeyleri
// seçilen kalitede üçgenler (BRepMesh) ve köşe normallerini gerçek yüzeyden alır, böylece düz
// gölgelemede bile eğriler pürüzsüz görünür. XCAF belge yapısı korunur:
//   • montaj ağacı, parça ve örnek (instance) adları; aynı parçanın örnekleri geometriyi paylaşır,
//   • renkler (parça, örnek ve yüz düzeyinde) ve STEP görüntü malzemeleri → malzeme; aynı renk aynı
//     malzeme nesnesidir, farklı renkli yüzler ayrı parçalara bölünür (her birine ayrı malzeme),
//   • çok gövdeli parçada her gövde ayrı bir düğüm,
//   • gizli parçalar gizli düğüm olarak gelir,
//   • çok sayıda serbest yüzeyden oluşan dosyalar (çoğu IGES) katmana ve renge göre birleştirilir.
// Birim dosyadan okunur (STEP/IGES her zaman birim taşır); geometri milimetrede okunur, kök düğüm
// metreye çevirir.
#pragma once

#include "io/imported_model.h"

#include <string>

namespace photon {

/// Üçgenleme kalitesi: kiriş sapması modelin köşegenine göre, açı sapması mutlak.
enum class CadQuality { Draft = 0, Normal = 1, Fine = 2, Ultra = 3 };

/// Kalitenin sapma değerleri. Kiriş sapması küçük parçalarda değil açı sapması belirleyicidir:
/// vida başı da büyük gövde de eğriliğine göre bölünür.
struct CadTessellation {
    double linearRelative; ///< kiriş sapması / model köşegeni
    double angularRad;     ///< komşu üçgen normalleri arası en büyük açı
};
inline CadTessellation cadTessellation(CadQuality quality) {
    switch (quality) {
    case CadQuality::Draft: return {2.0e-3, 0.50};  // ~29°: hızlı önizleme
    case CadQuality::Fine: return {1.0e-4, 0.13};   // ~7.5°
    case CadQuality::Ultra: return {3.0e-5, 0.065}; // ~3.7°: yakın çekim, kıvrımlı yansımalar
    case CadQuality::Normal:
    default: return {4.0e-4, 0.26}; // ~15°
    }
}

class CadLoader {
public:
    /// Derlemede CAD desteği var mı (PHOTON_ENABLE_CAD ve Open CASCADE bulundu)?
    static bool available();

    /// .stp, .step, .igs, .iges (küçük harfli uzantı).
    static bool isCadExtension(const std::string& lowerExt) {
        return lowerExt == ".stp" || lowerExt == ".step" || lowerExt == ".igs" || lowerExt == ".iges";
    }

    /// Başarısızsa boş model ve @p error dolar. Bozuk dosya yakalanır (Standard_Failure), çökmez.
    static ImportedModel load(const std::string& path, std::string* error = nullptr,
                              CadQuality quality = CadQuality::Normal);
};

} // namespace photon
