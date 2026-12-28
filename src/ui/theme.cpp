// theme.cpp — Renk paleti, font yükleme ve ImGui stilinin uygulanması.
#include "ui/theme.h"
#include "ui/icons.h"

#include <filesystem>

namespace photon::ui {

namespace {

constexpr ImVec4 rgb(int r, int g, int b, float a = 1.0f) {
    return ImVec4(static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f,
                  static_cast<float>(b) / 255.0f, a);
}

ImFont* loadWithIcons(const std::filesystem::path& text, const std::filesystem::path& icons, float size) {
    ImGuiIO& io = ImGui::GetIO();
    if (!std::filesystem::exists(text)) return nullptr;
    // Inter'in kendisi de Özel Kullanım Alanı'nda (U+E000–F8FF) glifler taşıyor;
    // ImGui birleşik fontta ilk bulduğu glifi kullandığı için ikonlar yerine
    // Inter'in harfleri çıkıyordu. Bu aralık metin fontundan dışlanır.
    static const ImWchar kExcludePUA[] = {ICON_MIN_LUCIDE, ICON_MAX_LUCIDE, 0};
    ImFontConfig textCfg;
    textCfg.GlyphExcludeRanges = kExcludePUA;
    ImFont* f = io.Fonts->AddFontFromFileTTF(text.string().c_str(), size, &textCfg);
    if (!f) return nullptr;
    if (std::filesystem::exists(icons)) {
        ImFontConfig cfg;
        cfg.MergeMode = true;
        cfg.PixelSnapH = true;
        // İkonları metnin x-yüksekliğine hizala; Lucide çizgileri ince, biraz büyüt.
        cfg.GlyphOffset = ImVec2(0.0f, 2.0f);
        cfg.GlyphMinAdvanceX = size * 1.1f;
        io.Fonts->AddFontFromFileTTF(icons.string().c_str(), size * 1.05f, &cfg);
    }
    return f;
}

} // namespace

namespace {

Palette makePalette(Theme theme) {
    if (theme == Theme::Light)
        return Palette{
            rgb(222, 225, 230),       // bg0
            rgb(246, 247, 249),       // bg1
            rgb(232, 234, 239),       // bg2
            rgb(214, 218, 226),       // bg3
            rgb(203, 207, 216),       // border
            rgb(26, 28, 33),          // text
            rgb(74, 80, 91),          // textDim
            rgb(98, 104, 116),        // textFaint
            rgb(200, 82, 10),         // accent
            rgb(219, 98, 24),         // accentHover
            rgb(176, 70, 6),          // accentActive
            rgb(200, 82, 10, 0.14f),  // accentSoft
            rgb(28, 128, 78),         // success
            rgb(158, 100, 0),         // warning
            rgb(196, 48, 44),         // danger
            rgb(196, 202, 213),       // track
            rgb(255, 255, 255),       // onAccent
            true,
        };
    return Palette{
        rgb(17, 18, 21),          // bg0
        rgb(27, 28, 32),          // bg1
        rgb(39, 41, 47),          // bg2
        rgb(53, 56, 64),          // bg3
        rgb(54, 57, 65),          // border
        rgb(236, 237, 240),       // text
        rgb(174, 178, 188),       // textDim
        rgb(136, 141, 153),       // textFaint
        rgb(255, 138, 61),        // accent
        rgb(255, 160, 96),        // accentHover
        rgb(232, 116, 42),        // accentActive
        rgb(255, 138, 61, 0.16f), // accentSoft
        rgb(76, 195, 138),        // success
        rgb(245, 185, 74),        // warning
        rgb(240, 96, 93),         // danger
        rgb(74, 79, 91),          // track
        rgb(20, 16, 12),          // onAccent
        false,
    };
}

Theme gTheme = Theme::Dark;
Palette gPalette = makePalette(Theme::Dark);

} // namespace

const Palette& palette() { return gPalette; }

void setTheme(Theme theme) {
    gTheme = theme;
    gPalette = makePalette(theme);
}

Theme theme() { return gTheme; }

ImU32 col(const ImVec4& c, float alphaMul) {
    return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x, c.y, c.z, c.w * alphaMul));
}

Fonts& fonts() {
    static Fonts f;
    return f;
}

void loadFonts(const std::string& assetsRoot) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(assetsRoot) / "fonts";
    const fs::path icons = dir / "lucide.ttf";
    Fonts& f = fonts();
    // ImGui 1.92 glifleri ihtiyaç anında, istenen boyutta rasterleştirir: Türkçe
    // karakterler (ş, ğ, İ) için glif aralığı vermeye gerek yok.
    f.regular = loadWithIcons(dir / "Inter-Regular.ttf", icons, f.baseSize);
    f.medium = loadWithIcons(dir / "Inter-Medium.ttf", icons, f.baseSize);
    f.semibold = loadWithIcons(dir / "Inter-SemiBold.ttf", icons, f.baseSize);
    if (!f.regular) {
#ifdef _WIN32
        if (fs::exists("C:\\Windows\\Fonts\\segoeui.ttf"))
            f.regular = loadWithIcons("C:\\Windows\\Fonts\\segoeui.ttf", icons, f.baseSize);
#endif
        if (!f.regular) f.regular = ImGui::GetIO().Fonts->AddFontDefault();
    }
    if (!f.medium) f.medium = f.regular;
    if (!f.semibold) f.semibold = f.medium;
    ImGui::GetIO().FontDefault = f.regular;
}

void applyTheme(float dpiScale) {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    const Palette& p = palette();

    // Geometri: sıkı (kompakt) ızgara, yumuşak köşeler; yerleşik (docked) paneller köşesiz.
    // Profesyonel araçlar gibi yoğun: daha çok bilgi, daha az kaydırma.
    s.WindowRounding = 0.0f;
    s.ChildRounding = 8.0f;
    s.FrameRounding = 6.0f;
    s.PopupRounding = 9.0f;
    s.ScrollbarRounding = 9.0f;
    s.GrabRounding = 6.0f;
    s.TabRounding = 6.0f;
    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 1.0f;
    s.PopupBorderSize = 1.0f;
    s.FrameBorderSize = 0.0f;
    s.TabBorderSize = 0.0f;
    s.TabBarBorderSize = 1.0f;
    s.WindowPadding = ImVec2(12, 10);
    s.FramePadding = ImVec2(8, 4);
    s.ItemSpacing = ImVec2(6, 6);
    s.ItemInnerSpacing = ImVec2(5, 4);
    s.CellPadding = ImVec2(5, 3);
    s.IndentSpacing = 14.0f;
    s.ScrollbarSize = 9.0f;
    s.GrabMinSize = 12.0f;
    s.WindowTitleAlign = ImVec2(0.0f, 0.5f);
    s.WindowMenuButtonPosition = ImGuiDir_None; // panel başlığındaki üçgen menü kapalı
    s.SeparatorTextBorderSize = 1.0f;
    s.SeparatorTextPadding = ImVec2(0, 3);
    s.DockingSeparatorSize = 2.0f;
    s.DisabledAlpha = 0.45f;
    s.HoverDelayNormal = 0.45f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = p.text;
    c[ImGuiCol_TextDisabled] = p.textDim;
    c[ImGuiCol_WindowBg] = p.bg1;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = p.light ? rgb(255, 255, 255) : rgb(33, 35, 40);
    c[ImGuiCol_Border] = p.border;
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = p.bg2;
    c[ImGuiCol_FrameBgHovered] = p.bg3;
    c[ImGuiCol_FrameBgActive] = p.track;
    c[ImGuiCol_TitleBg] = p.bg0;
    c[ImGuiCol_TitleBgActive] = p.bg0;
    c[ImGuiCol_TitleBgCollapsed] = p.bg0;
    c[ImGuiCol_MenuBarBg] = p.bg0;
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = p.track;
    c[ImGuiCol_ScrollbarGrabHovered] = p.textFaint;
    c[ImGuiCol_ScrollbarGrabActive] = p.accent;
    c[ImGuiCol_CheckMark] = p.accent;
    c[ImGuiCol_SliderGrab] = p.textDim;
    c[ImGuiCol_SliderGrabActive] = p.accent;
    c[ImGuiCol_Button] = p.bg2;
    c[ImGuiCol_ButtonHovered] = p.bg3;
    c[ImGuiCol_ButtonActive] = p.track;
    c[ImGuiCol_Header] = p.accentSoft;
    c[ImGuiCol_HeaderHovered] = p.light ? rgb(0, 0, 0, 0.07f) : rgb(255, 255, 255, 0.08f);
    c[ImGuiCol_HeaderActive] = ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.26f);
    c[ImGuiCol_Separator] = p.border;
    c[ImGuiCol_SeparatorHovered] = p.accent;
    c[ImGuiCol_SeparatorActive] = p.accent;
    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = p.accent;
    c[ImGuiCol_ResizeGripActive] = p.accent;
    c[ImGuiCol_InputTextCursor] = p.accent;
    c[ImGuiCol_Tab] = p.bg1;
    c[ImGuiCol_TabHovered] = p.bg3;
    c[ImGuiCol_TabSelected] = p.bg2;
    c[ImGuiCol_TabSelectedOverline] = p.accent;
    c[ImGuiCol_TabDimmed] = p.bg1;
    c[ImGuiCol_TabDimmedSelected] = p.bg2;
    c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_DockingPreview] = ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.35f);
    c[ImGuiCol_DockingEmptyBg] = p.bg0;
    c[ImGuiCol_PlotLines] = p.accent;
    c[ImGuiCol_PlotLinesHovered] = p.accentHover;
    c[ImGuiCol_PlotHistogram] = p.accent;
    c[ImGuiCol_PlotHistogramHovered] = p.accentHover;
    c[ImGuiCol_TableHeaderBg] = p.bg2;
    c[ImGuiCol_TableBorderStrong] = p.border;
    c[ImGuiCol_TableBorderLight] = p.bg2;
    c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = p.light ? rgb(0, 0, 0, 0.03f) : rgb(255, 255, 255, 0.025f);
    c[ImGuiCol_TextLink] = p.accent;
    c[ImGuiCol_TextSelectedBg] = ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.30f);
    c[ImGuiCol_TreeLines] = p.border;
    c[ImGuiCol_DragDropTarget] = p.accent;
    c[ImGuiCol_NavCursor] = p.accent;
    c[ImGuiCol_NavWindowingHighlight] = ImVec4(1, 1, 1, 0.5f);
    c[ImGuiCol_NavWindowingDimBg] = ImVec4(0, 0, 0, 0.4f);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.02f, 0.02f, 0.03f, p.light ? 0.35f : 0.62f);

    s.ScaleAllSizes(dpiScale);
    s.FontScaleDpi = dpiScale;
}

} // namespace photon::ui
