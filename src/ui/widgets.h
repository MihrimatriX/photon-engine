// widgets.h — Uygulamaya özel, tutarlı görünümlü ImGui bileşenleri.
//
// Paneller ham ImGui çağrıları yerine bunları kullanır; böylece her yerde aynı
// hizalama (solda etiket, sağda kontrol), aynı boşluk ve aynı vurgu dili olur.
#pragma once

#include <imgui.h>
#include <string>
#include <vector>

namespace photon::ui {

// ── Özellik tablosu ──────────────────────────────────────────────────────
// Kullanım:
//   if (ui::BeginProps("kamera")) {
//       ui::Prop("Odak uzaklığı");  ImGui::SliderFloat("##fl", &v, 12, 200);
//       ui::EndProps();
//   }
// Prop() bir tablo satırı açar, etiketi sol sütuna yazar ve sağ sütuna geçip
// sonraki kontrolün genişliğini sütuna yayar.
bool BeginProps(const char* id, float labelFraction = 0.40f);
void Prop(const char* label, const char* tooltip = nullptr);
void EndProps();

/// Katlanabilir bölüm başlığı (ikon + kalın metin + ince ayraç).
bool Section(const char* icon, const char* label, bool defaultOpen = true);
/// Bir sonraki Section kapalıysa açılır (menüden gidilen ayar görünsün).
void OpenNextSection();

/// Kare ikon düğmesi. @p active: basılı/seçili görünüm.
bool IconButton(const char* icon, const char* tooltip, bool active = false, float size = 0.0f);

/// Üstte ikon, altta küçük ad: aracın ne yaptığı üzerine gelmeden okunur.
bool CaptionButton(const char* icon, const char* caption, const char* tooltip, bool active, const ImVec2& size);

/// Görüntünün üstünde yüzen araç kutusu. İçindekiler Begin/End arasında çizilir; zemin gerçek boyutlarına göre
/// arkalarına konur ve düğme aralarına yapılan tıklama alttaki görüntüye geçmez.
/// End kutunun ekran dikdörtgenini döndürür (x, y, sağ, alt).
void BeginOverlay(const ImVec2& pos);
ImVec4 EndOverlay(const char* id);

/// Yüzen kutuların düğmesi: ikon + ad; @p menu ise sonunda açılır menü oku. @p label boşsa yalnız ikon.
bool ToolButton(const char* icon, const char* label, const char* tooltip, bool active, float height, bool menu = false);

/// Dikey gezinme şeridi: üst üste ikon ve ad, seçilinin yanında vurgu çizgisi. Panelin bütün yüksekliğini
/// kaplar; bir sekmeye tıklanınca true. @p markRight: çizgi sağ kenarda (sağ panelin şeridi).
struct RailItem {
    const char* icon;
    const char* name;
    const char* tooltip;
};
/// @p rects verilirse sekmelerin ekran dikdörtgenleri yazılır (x, y, sağ, alt).
bool NavRail(const char* id, const RailItem* items, int count, int* current, bool markRight = false, std::vector<ImVec4>* rects = nullptr);
float NavRailWidth();

/// Bütün pencereyi karartan ve tıklamaları yutan katman; hemen ardından çizilen pencere üstünde kalır.
/// @p appearing: üstteki pencere bu karede açılıyor. Karartılan yere tıklanınca true.
bool Scrim(const char* id, bool appearing);

/// Yüzen pencerelerin ve menülerin çevresine kenarlık ve yumuşak gölge çizer: arkadaki panelden ayrılsınlar.
/// Kare sonunda, ImGui::Render'dan hemen önce bir kez çağrılır.
void DrawFloatingShadows();

/// Vurgu renkli ana eylem düğmesi.
bool PrimaryButton(const char* label, const ImVec2& size = ImVec2(0, 0));

/// Sınırsız (ghost) ikincil düğme.
bool GhostButton(const char* label, const ImVec2& size = ImVec2(0, 0));

/// Yan yana seçenekler; tıklanınca *current değişir.
bool Segmented(const char* id, int* current, const char* const* items, int count, float width = -1.0f);

/// "Doldurmalı" kaydırıcılar: değer çubuğun soldan dolan kısmıyla gösterilir,
/// sayı ortada okunur (ImGui'nin tutamacı metnin üstüne binmez). İmzalar
/// ImGui::SliderFloat/SliderInt ile aynı; Ctrl+tık ile değer yazılabilir.
bool SliderF(const char* id, float* v, float vMin, float vMax, const char* fmt = "%.2f", ImGuiSliderFlags flags = 0);
/// İki uçlu aralık. Yakın olan uç sürüklenir; uçlar yer değiştirebilir (*a > *b = ters aralık), çift tıklama tam aralığa döner.
bool RangeF(const char* id, float* a, float* b, float vMin = 0.0f, float vMax = 1.0f);
bool SliderI(const char* id, int* v, int vMin, int vMax, const char* fmt = "%d", ImGuiSliderFlags flags = 0);

/// Geniş renk alanı: rengi ve onaltılık kodunu gösterir, tıklanınca seçici açılır. @p srgb ekranda görülen
/// (sRGB kodlu) değerlerdir; doğrusal renklerin dönüşümü çağırana aittir. Renk sürükleyip bırakılabilir.
bool ColorField(const char* id, float srgb[3]);

/// Açık/kapalı anahtarı (iOS tarzı).
bool Toggle(const char* id, bool* value);

/// Metnin üzerine gelince açıklama gösteren soru işareti.
void Help(const char* text);

/// Gri, küçük açıklama metni.
void Hint(const char* text);

/// Küçük renkli rozet (ör. "OIDN", "4K").
void Badge(const char* text, const ImVec4& color);

/// Gecikmeli araç ipucu (son eklenen öğe için).
void Tooltip(const char* text);

/// Metni @p width piksele sığdırır; uzunsa sonu "…" olur (UTF-8 bölünmez).
std::string Elide(const std::string& text, float width);

/// Bir dosya yolunun yalnız dosya adı.
std::string fileName(const std::string& path);
/// Doku yolunun kullanıcıya görünen adı: "deri_<UDIM>.png" → "deri_UDIM.png".
std::string textureLabel(const std::string& path);

/// Saniyeyi "1 dk 05 sn" biçiminde yazar.
std::string formatDuration(double seconds);
/// Büyük sayıyı kısa yazar: 950, "12,4 bin", "1,2 milyon" (Türkçe ondalık virgülü).
std::string formatCount(size_t n);
/// Bayt sayısını kısa yazar: "820 KB", "1,4 GB" (Türkçe ondalık virgülü).
std::string formatBytes(size_t bytes);

} // namespace photon::ui
