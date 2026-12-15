// rhino_loader.h — Rhino (.3dm) yükleyicisi, openNURBS (McNeel, MIT benzeri izin) ile. Rhino 4–8
// dosyalarını okur.
//
// Rhino modeli kesin yüzeyler (NURBS çoklu yüzeyleri, ekstrüzyonlar), meshler ve SubD'ler taşır:
//   • NURBS (Brep, ekstrüzyon, yüzey): Open CASCADE varsa seçilen kalitede yeniden üçgenlenir
//     (STEP ile aynı kalite ayarı, normaller gerçek yüzeyden). Dosyada Rhino'nun kendi render meshi
//     varsa yüz yüze karşılaştırılır; alanı tutmayan (çevrilemeyen) yüzde o mesh kullanılır.
//     Open CASCADE yoksa yalnız dosyadaki render meshleri kullanılır.
//   • SubD: Catmull-Clark ile kaliteye göre 2–5 kez bölünür, köşeler limit yüzeyine oturtulur.
//   • Mesh: olduğu gibi (normaller ve doku koordinatlarıyla).
// Yapı korunur: katman ağacı (gizli katmanlar gizli düğüm), nesne adları, bloklar (aynı bloğun
// örnekleri geometriyi paylaşır), malzemeler (PBR ve klasik Rhino malzemesi, doku dosyaları ve
// gömülü dokular/bitmapler), yüz başına malzeme kanalları, ışıklar (nokta/yönlü/spot/dikdörtgen/
// çizgisel) ve kesme düzlemleri (ON_ClippingPlaneSurface). Malzemesiz ama nesne rengi verilmiş
// nesneler o rengi alır.
// Birim ve eksen dosyadan: kök düğüm metreye ve Y yukarıya çevirir (Rhino Z yukarıdır).
#pragma once

#include "io/cad_loader.h"
#include "io/imported_model.h"

#include <string>

namespace photon {

class RhinoLoader {
public:
    /// Derlemede Rhino desteği var mı (PHOTON_ENABLE_RHINO, openNURBS)?
    static bool available();

    static bool isRhinoExtension(const std::string& lowerExt) { return lowerExt == ".3dm"; }

    /// Başarısızsa boş model ve @p error dolar. @p unitMetersIfNone: dosyada birim yoksa ("Birim
    /// yok") 1 birimin metre karşılığı; 0 → metre.
    static ImportedModel load(const std::string& path, std::string* error = nullptr,
                              CadQuality quality = CadQuality::Normal, double unitMetersIfNone = 0.0);
};

} // namespace photon
