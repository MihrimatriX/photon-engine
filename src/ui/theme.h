// theme.h — Arayüzün renk paleti, yazı tipleri ve ImGui stil ayarları.
//
// Tüm renkler tek yerde (Palette) tanımlıdır; paneller sabit renk yazmak yerine
// buradaki adlandırılmış renkleri kullanır. Tek vurgu rengi (turuncu, "foton")
// yalnız ana eylemde ve seçili olanda görünür; başlık ve süs için kullanılmaz.
// Yüzeyler dört basamaktır: çerçeve (bg0) < panel (bg1) < girdi ve kart (bg2) < üzerine gelme (bg3).
#pragma once

#include <imgui.h>
#include <string>

namespace photon::ui {

enum class Theme { Dark, Light };

struct Palette {
    ImVec4 bg0;        ///< Çerçeve: üst çubuk, yan şeritler, durum çubuğu
    ImVec4 bg1;        ///< Panel arka planı
    ImVec4 bg2;        ///< Girdi kutuları, kartlar
    ImVec4 bg3;        ///< Üzerine gelme (hover)
    ImVec4 border;
    ImVec4 text;
    ImVec4 textDim;    ///< Etiketler, ikincil bilgi
    ImVec4 textFaint;  ///< İpuçları; panel zemininde yine de rahat okunur (en az 4,5:1)
    ImVec4 accent;
    ImVec4 accentHover;
    ImVec4 accentActive;
    ImVec4 accentSoft;  ///< Seçim zemini (yarı saydam vurgu)
    ImVec4 success;
    ImVec4 warning;
    ImVec4 danger;
    ImVec4 track;       ///< Kaydırıcının dolu kısmı
    ImVec4 onAccent;    ///< Vurgu renginin üstündeki yazı
    bool light = false;
};

const Palette& palette();

/// Etkin paleti değiştirir. Stil için ardından applyTheme çağrılmalıdır (kare arasında).
void setTheme(Theme theme);
Theme theme();

/// ImU32 kısayolu: col(palette().accent, 0.5f)
ImU32 col(const ImVec4& c, float alphaMul = 1.0f);

/// Yazı tipleri. Hepsinde Lucide ikonları birleşik (ICON_* makroları çalışır).
struct Fonts {
    ImFont* regular = nullptr;
    ImFont* medium = nullptr;
    ImFont* semibold = nullptr;
    float baseSize = 14.0f;   ///< DPI ölçeksiz gövde metni boyutu
};

Fonts& fonts();

/// Inter + Lucide yükler. Dosyalar yoksa ImGui varsayılan fontuna düşer.
void loadFonts(const std::string& assetsRoot);

/// Stil ve renkleri uygular. @p dpiScale: monitör ölçeği (1.0 = %100).
void applyTheme(float dpiScale);

} // namespace photon::ui
