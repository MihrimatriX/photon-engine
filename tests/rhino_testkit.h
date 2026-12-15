// rhino_testkit.h — Rhino (.3dm) test dosyalarını openNURBS ile yazar. Ayrı statik hedeftir
// (photon_rhino_testkit): openNURBS başlıkları Windows'ta kendi derleme tanımlarını (WIN64, UNICODE)
// ister, test programının geri kalanına yayılmasın diye yalnız bu birimde içerilir.
#pragma once

#include <string>

namespace photon::rhino_test {

/// Test sahnesi (model birimi mm ya da inç, Rhino gibi Z yukarı):
///   Katmanlar: "Gövde" (render malzemesi "Kırmızı metal": PBR, taban (0.8, 0.1, 0.1) sRGB, metalik 1,
///   pürüzlülük 0.3), onun alt katmanı "Vidalar", gizli "Gizli".
///   Gövde'de: "Kutu" (0,0,0)–(10,20,30) B-rep kutu; "Küre" merkez (50,0,0) r = 5 (nesne malzemesi "Mavi
///   cam": klasik, mavi, %50 saydam, IOR 1.5); "Plaka" z = −10'da 100×100 düzlem, ortasında r = 20 delik;
///   "Boru" (0,40,0)'da r = 3, h = 10 kapaklı ekstrüzyon; "Yastık" birim küpten SubD; "Yüzey" z = 50'de
///   10×10 tek başına düzlem yüzeyi.
///   Gizli'de: "Ağ" 1×1 dörtgen mesh, nesne rengi yeşil.
///   Vidalar'da: "Vida" bloğunun iki örneği (blok: r = 1, h = 5 kapaklı silindir "Vida gövdesi",
///   malzemesi ebeveynden): "Vida 1" (20,0,0)'da, malzemesi "Mavi cam"; adsız örnek (25,0,0)'da.
/// Dosyada render meshi yoktur (Rhino dışında yazılmış dosyalar gibi). Başarısızsa false.
bool writeScene(const std::string& path, bool inches = false);

/// Tek yüzlü düzlem B-rep (10×10) ve ona eklenmiş, alanı tutmayan (yarım) bir render meshi:
/// yükleyici yeniden üçgenlemeyi reddedip dosyadaki meshe düşmeli.
bool writeMismatchedRenderMesh(const std::string& path);

/// Işıklar (nokta, yönlü, spot, dikdörtgen, çizgisel), kesme düzlemi (ON_ClippingPlaneSurface) ve
/// gömülü PNG dokusu (ON_EmbeddedFile) içeren Rhino sahnesi (OCCT gerektirmez — düz mesh kullanır).
bool writeLightsClippingAndEmbedded(const std::string& path, const unsigned char* pngBytes, size_t pngSize);

} // namespace photon::rhino_test
