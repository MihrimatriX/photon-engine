// widgets.cpp — Ortak arayüz bileşenlerinin çizimi.
#include "ui/widgets.h"
#include "ui/theme.h"
#include "ui/icons.h"
#include "core/platform/path.h"

#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>

namespace photon::ui {

bool BeginProps(const char* id, float labelFraction) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings))
        return false;
    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, labelFraction);
    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 1.0f - labelFraction);
    return true;
}

void Prop(const char* label, const char* tooltip) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, palette().textDim);
    ImGui::TextUnformatted(label);
    ImGui::PopStyleColor();
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", tooltip);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

void EndProps() {
    ImGui::EndTable();
}

static bool gOpenNextSection = false;
void OpenNextSection() { gOpenNextSection = true; }

bool Section(const char* icon, const char* label, bool defaultOpen) {
    ImGui::PushID(label);
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID id = ImGui::GetID("open");
    if (gOpenNextSection) storage->SetBool(id, true);
    gOpenNextSection = false;
    bool open = storage->GetBool(id, defaultOpen);

    ImGui::Spacing();
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const bool clicked = ImGui::InvisibleButton("hdr", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered();
    if (clicked) {
        open = !open;
        storage->SetBool(id, open);
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Palette& pal = palette();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col(hovered ? pal.bg3 : pal.bg2, hovered ? 1.0f : 0.6f), ImGui::GetStyle().FrameRounding);
    const float fs = ImGui::GetFontSize();
    const float ty = p.y + (h - fs) * 0.5f;
    float x = p.x + 5.0f;
    dl->AddText(ImVec2(x, ty), col(pal.textFaint), open ? ICON_CHEVRON_DOWN : ICON_CHEVRON_RIGHT);
    x += fs * 1.35f;
    ImGui::PushFont(fonts().semibold, 0.0f);
    dl->AddText(ImVec2(x, ty), col(open ? pal.text : pal.textDim), label);
    ImGui::PopFont();
    if (icon && *icon) dl->AddText(ImVec2(p.x + w - fs * 1.5f, ty), col(pal.textFaint), icon);
    ImGui::PopID();
    if (open) ImGui::Spacing();
    return open;
}

bool IconButton(const char* icon, const char* tooltip, bool active, float size) {
    const Palette& pal = palette();
    if (size <= 0.0f) size = ImGui::GetFrameHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_Button, active ? pal.accentSoft : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, 0.28f) : pal.bg3);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, 0.35f));
    ImGui::PushStyleColor(ImGuiCol_Text, active ? pal.accent : pal.text);
    const bool pressed = ImGui::Button(icon, ImVec2(size, size));
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();
    if (tooltip && *tooltip) Tooltip(tooltip);
    return pressed;
}

bool CaptionButton(const char* icon, const char* caption, const char* tooltip, bool active, const ImVec2& size) {
    const Palette& pal = palette();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(caption, size);
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 q(p.x + size.x, p.y + size.y);
    if (active || hovered)
        dl->AddRectFilled(p, q, active ? col(pal.accent, hovered ? 0.28f : 0.18f) : held ? col(pal.accent, 0.3f) : col(pal.bg3), 6.0f);
    const ImU32 fg = active ? col(pal.accent) : col(pal.text);
    ImFont* font = ImGui::GetFont();
    const float iconSize = ImGui::GetFontSize() * 1.15f, textSize = ImGui::GetFontSize() * 0.82f;
    const ImVec2 is = font->CalcTextSizeA(iconSize, FLT_MAX, 0.0f, icon), ts = font->CalcTextSizeA(textSize, FLT_MAX, 0.0f, caption);
    const float gap = 3.0f, top = p.y + (size.y - is.y - ts.y - gap) * 0.5f;
    dl->AddText(font, iconSize, ImVec2(p.x + (size.x - is.x) * 0.5f, top), fg, icon);
    dl->AddText(font, textSize, ImVec2(p.x + (size.x - ts.x) * 0.5f, top + is.y + gap), active ? fg : col(pal.textDim), caption);
    if (tooltip && *tooltip) Tooltip(tooltip);
    return pressed;
}

namespace {
constexpr float kOverlayPad = 4.0f;
}

void BeginOverlay(const ImVec2& pos) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::SetCursorScreenPos(ImVec2(pos.x + kOverlayPad, pos.y + kOverlayPad));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2, 2));
    ImGui::BeginGroup();
}

ImVec4 EndOverlay(const char* id) {
    ImGui::EndGroup();
    ImGui::PopStyleVar();
    const Palette& pal = palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(ImGui::GetItemRectMin().x - kOverlayPad, ImGui::GetItemRectMin().y - kOverlayPad);
    const ImVec2 b(ImGui::GetItemRectMax().x + kOverlayPad, ImGui::GetItemRectMax().y + kOverlayPad);
    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(ImVec2(a.x, a.y + 1.0f), ImVec2(b.x, b.y + 2.0f), IM_COL32(0, 0, 0, 50), 9.0f);
    dl->AddRectFilled(a, b, col(pal.bg1, 0.95f), 9.0f);
    dl->AddRect(a, b, col(pal.border), 9.0f);
    dl->ChannelsMerge();
    // Düğmeler fareyi zaten aldı; bu alan yalnız aralarda kalan tıklamaları tutar.
    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton(id, ImVec2(b.x - a.x, b.y - a.y), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    return ImVec4(a.x, a.y, b.x, b.y);
}

bool ToolButton(const char* icon, const char* label, const char* tooltip, bool active, float height, bool menu) {
    const Palette& pal = palette();
    std::string text = icon;
    if (label && *label) text += std::string("  ") + label;
    if (menu) text += std::string(label && *label ? "  " : " ") + ICON_CHEVRON_DOWN;
    ImGui::PushID(icon);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, std::floor((height - ImGui::GetFontSize()) * 0.5f)));
    ImGui::PushStyleColor(ImGuiCol_Button, active ? pal.accentSoft : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, 0.28f) : pal.bg3);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.track);
    ImGui::PushStyleColor(ImGuiCol_Text, active ? pal.accent : pal.text);
    const bool pressed = ImGui::Button(text.c_str());
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar();
    ImGui::PopID();
    if (tooltip && *tooltip) Tooltip(tooltip);
    return pressed;
}

float NavRailWidth() { return std::floor(ImGui::GetFontSize() * 4.7f); }

bool NavRail(const char* id, const RailItem* items, int count, int* current, bool markRight, std::vector<ImVec4>* rects) {
    const Palette& pal = palette();
    if (rects) rects->clear();
    bool changed = false;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bg0);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 2));
    if (ImGui::BeginChild(id, ImVec2(NavRailWidth(), 0), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float fs = ImGui::GetFontSize(), w = NavRailWidth();
        // Alçak panelde şerit sıkışır, sekme kaybolmaz.
        const float h = std::clamp((ImGui::GetContentRegionAvail().y - 6.0f) / static_cast<float>(count) - 2.0f, fs * 2.3f, fs * 3.7f);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f);
        for (int i = 0; i < count; ++i) {
            const ImVec2 p = ImGui::GetCursorScreenPos(), q(p.x + w, p.y + h);
            if (rects) rects->emplace_back(p.x, p.y, q.x, q.y);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("tab", ImVec2(w, h))) {
                changed = *current != i;
                *current = i;
            }
            ImGui::PopID();
            const bool on = *current == i, hovered = ImGui::IsItemHovered();
            if (on || hovered) dl->AddRectFilled(p, q, col(on ? pal.bg1 : pal.bg2));
            if (on) {
                const float x = markRight ? q.x - 3.0f : p.x;
                dl->AddRectFilled(ImVec2(x, p.y), ImVec2(x + 3.0f, q.y), col(pal.accent));
            }
            ImFont* font = on ? fonts().semibold : ImGui::GetFont();
            const float iconSize = fs * 1.3f, textSize = fs * 0.8f, gap = 3.0f;
            const ImVec2 is = font->CalcTextSizeA(iconSize, FLT_MAX, 0.0f, items[i].icon), ts = font->CalcTextSizeA(textSize, FLT_MAX, 0.0f, items[i].name);
            const float top = p.y + (h - is.y - ts.y - gap) * 0.5f;
            dl->AddText(font, iconSize, ImVec2(p.x + (w - is.x) * 0.5f, top), col(on ? pal.accent : hovered ? pal.text : pal.textDim), items[i].icon);
            dl->AddText(font, textSize, ImVec2(p.x + (w - ts.x) * 0.5f, top + is.y + gap), col(on || hovered ? pal.text : pal.textDim), items[i].name);
            if (items[i].tooltip) Tooltip(items[i].tooltip);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    return changed;
}

void DrawFloatingShadows() {
    const Palette& pal = palette();
    for (ImGuiWindow* w : ImGui::GetCurrentContext()->Windows) {
        if (!w->WasActive && !w->Active) continue;
        if (!w->Active || w->Hidden || w->DockIsActive || w->DockNodeAsHost) continue;
        const bool popup = (w->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip)) != 0;
        if ((w->Flags & ImGuiWindowFlags_ChildWindow) && !popup) continue;
        if ((w->Flags & (ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBackground)) && !popup) continue; // çubuklar, dockspace
        ImDrawList* dl = w->DrawList;
        const ImVec2 a = w->Pos, b(w->Pos.x + w->Size.x, w->Pos.y + w->Size.y);
        const float r = w->WindowRounding;
        dl->PushClipRectFullScreen();
        const int n = popup ? 8 : 18;
        const float strength = pal.light ? 0.10f : 0.22f;
        for (int i = 0; i < n; ++i) {
            const float t = 1.0f - static_cast<float>(i) / static_cast<float>(n), d = static_cast<float>(i) + 0.5f;
            dl->AddRect(ImVec2(a.x - d, a.y - d + 2.0f), ImVec2(b.x + d, b.y + d + 2.0f), ImGui::GetColorU32(ImVec4(0, 0, 0, strength * t * t)),
                        r + d, 0, 1.5f);
        }
        dl->AddRect(a, b, col(pal.border), r, 0, 1.0f);
        dl->PopClipRect();
    }
}

bool PrimaryButton(const char* label, const ImVec2& size) {
    const Palette& pal = palette();
    ImGui::PushStyleColor(ImGuiCol_Button, pal.accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.accentHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.accentActive);
    ImGui::PushStyleColor(ImGuiCol_Text, pal.onAccent);
    ImGui::PushFont(fonts().semibold, 0.0f);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopFont();
    ImGui::PopStyleColor(4);
    return pressed;
}

bool GhostButton(const char* label, const ImVec2& size) {
    const Palette& pal = palette();
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.bg3);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    return pressed;
}

bool Segmented(const char* id, int* current, const char* const* items, int count, float width) {
    const Palette& pal = palette();
    ImGui::PushID(id);
    if (width < 0.0f) width = ImGui::GetContentRegionAvail().x;
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), col(pal.bg2), 6.0f);
    // Eşit genişlik; adlardan biri sığmıyorsa genişlik adların uzunluğuna göre paylaşılır.
    float longest = 0.0f, total = 0.0f;
    for (int i = 0; i < count; ++i) {
        const float t = ImGui::CalcTextSize(items[i]).x;
        longest = std::max(longest, t);
        total += t;
    }
    const float equal = width / static_cast<float>(count);
    const bool even = longest + 12.0f <= equal;
    bool changed = false;
    float x = p.x;
    for (int i = 0; i < count; ++i) {
        const float segW = even ? equal : std::max(8.0f, ImGui::CalcTextSize(items[i]).x + (width - total) / static_cast<float>(count));
        ImGui::SetCursorScreenPos(ImVec2(x, p.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("seg", ImVec2(segW, h))) {
            if (*current != i) changed = true;
            *current = i;
        }
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        const ImVec2 a(x + 2.0f, p.y + 2.0f);
        x += segW;
        const ImVec2 b(a.x + segW - 4.0f, p.y + h - 2.0f);
        if (*current == i) {
            dl->AddRectFilled(a, b, pal.light ? IM_COL32_WHITE : col(pal.track), 5.0f);
            if (pal.light) dl->AddRect(a, b, col(pal.border), 5.0f);
        } else if (hovered) {
            dl->AddRectFilled(a, b, col(pal.bg3, 0.5f), 5.0f);
        }
        const ImVec2 ts = ImGui::CalcTextSize(items[i]);
        dl->AddText(ImVec2(a.x + (segW - 4.0f - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f),
                    col(*current == i ? pal.text : pal.textDim), items[i]);
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::Dummy(ImVec2(width, h));
    ImGui::PopID();
    return changed;
}

bool Toggle(const char* id, bool* value) {
    const Palette& pal = palette();
    const float h = ImGui::GetFrameHeight() * 0.78f;
    const float w = h * 1.8f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float yOff = (ImGui::GetFrameHeight() - h) * 0.5f;
    ImGui::PushID(id);
    const bool clicked = ImGui::InvisibleButton("tgl", ImVec2(w, ImGui::GetFrameHeight()));
    ImGui::PopID();
    if (clicked) *value = !*value;
    // Düğmenin kayması küçük bir animasyonla (ImGui'nin son tıklama zamanına göre).
    float t = *value ? 1.0f : 0.0f;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    if (g.LastActiveId == g.CurrentWindow->GetID(id) && g.LastActiveIdTimer < 0.12f) {
        const float k = g.LastActiveIdTimer / 0.12f;
        t = *value ? k : 1.0f - k;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a(p.x, p.y + yOff);
    const ImVec2 b(p.x + w, p.y + yOff + h);
    const ImVec4 off = pal.track;
    const ImVec4 on = pal.accent;
    const ImVec4 bg(off.x + (on.x - off.x) * t, off.y + (on.y - off.y) * t, off.z + (on.z - off.z) * t, 1.0f);
    dl->AddRectFilled(a, b, col(bg), h * 0.5f);
    const float r = h * 0.5f - 2.5f;
    dl->AddCircleFilled(ImVec2(a.x + h * 0.5f + t * (w - h), a.y + h * 0.5f), r, IM_COL32(245, 245, 247, 255));
    return clicked;
}

void Help(const char* text) {
    ImGui::SameLine();
    ImGui::TextColored(palette().textFaint, ICON_CIRCLE_HELP);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

void Hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, palette().textFaint);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void Badge(const char* text, const ImVec4& color) {
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float padX = 6.0f, padY = 2.0f;
    const float h = ImGui::GetTextLineHeight() + padY * 2.0f;
    const float y = p.y + (ImGui::GetFrameHeight() - h) * 0.5f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(p.x, y), ImVec2(p.x + ts.x + padX * 2.0f, y + h), col(color, 0.18f), 4.0f);
    dl->AddText(ImVec2(p.x + padX, y + padY), col(color), text);
    ImGui::Dummy(ImVec2(ts.x + padX * 2.0f, ImGui::GetFrameHeight()));
}

void Tooltip(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("%s", text);
    }
}

std::string Elide(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    std::string s = text;
    while (!s.empty()) {
        do s.pop_back();
        while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80);
        if (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0xC0) s.pop_back(); // yarım kalan baş bayt
        if (ImGui::CalcTextSize((s + "…").c_str()).x <= width) break;
    }
    return s + "…";
}

std::string fileName(const std::string& path) {
    return pathToUtf8(pathFromUtf8(path).filename());
}

std::string textureLabel(const std::string& path) {
    std::string name = fileName(path);
    if (const size_t at = name.find("<UDIM>"); at != std::string::npos) name.replace(at, 6, "UDIM");
    return name;
}

std::string formatCount(size_t n) {
    char buf[32];
    if (n < 1000) std::snprintf(buf, sizeof(buf), "%zu", n);
    else if (n < 1000000) std::snprintf(buf, sizeof(buf), "%.1f bin", static_cast<double>(n) / 1e3);
    else std::snprintf(buf, sizeof(buf), "%.1f milyon", static_cast<double>(n) / 1e6);
    std::string s = buf;
    for (char& c : s)
        if (c == '.') c = ',';
    return s;
}

std::string formatBytes(size_t bytes) {
    char buf[32];
    const double b = static_cast<double>(bytes);
    if (b < 1024.0) std::snprintf(buf, sizeof(buf), "%zu B", bytes);
    else if (b < 1024.0 * 1024.0) std::snprintf(buf, sizeof(buf), "%.0f KB", b / 1024.0);
    else if (b < 1024.0 * 1024.0 * 1024.0) std::snprintf(buf, sizeof(buf), "%.1f MB", b / (1024.0 * 1024.0));
    else std::snprintf(buf, sizeof(buf), "%.2f GB", b / (1024.0 * 1024.0 * 1024.0));
    std::string s = buf;
    for (char& c : s)
        if (c == '.') c = ',';
    return s;
}

std::string formatDuration(double seconds) {
    char buf[64];
    if (seconds < 60.0) {
        std::snprintf(buf, sizeof(buf), "%.1f sn", seconds);
    } else if (seconds < 3600.0) {
        const int m = static_cast<int>(seconds / 60.0);
        std::snprintf(buf, sizeof(buf), "%d dk %02d sn", m, static_cast<int>(seconds) % 60);
    } else {
        const int h = static_cast<int>(seconds / 3600.0);
        std::snprintf(buf, sizeof(buf), "%d sa %02d dk", h, (static_cast<int>(seconds) / 60) % 60);
    }
    return buf;
}

} // namespace photon::ui

namespace photon::ui {

namespace {

// Değerin çubuktaki oranı [0,1]. Logaritmik kaydırıcıda log ölçeğinde hesaplanır.
float sliderFraction(float v, float lo, float hi, bool logarithmic) {
    if (hi <= lo) return 0.0f;
    v = std::clamp(v, lo, hi);
    if (logarithmic) {
        if (lo > 0.0f) return std::log(v / lo) / std::log(hi / lo);
        return std::log1p(v - lo) / std::log1p(hi - lo);
    }
    return (v - lo) / (hi - lo);
}

template <typename Fn>
bool filledSlider(float fraction, Fn&& draw) {
    const Palette& pal = palette();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::CalcItemWidth();
    const float h = ImGui::GetFrameHeight();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Kanal 0: dolgu (arkada), kanal 1: ImGui kaydırıcısı (çerçeve + metin).
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(pal.text.x, pal.text.y, pal.text.z, 0.05f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(pal.text.x, pal.text.y, pal.text.z, 0.07f));
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImVec4(0, 0, 0, 0));
    const bool changed = draw();
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopStyleColor(5);
    dl->ChannelsSetCurrent(0);
    const float r = ImGui::GetStyle().FrameRounding;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col(pal.bg2), r);
    const float fx = p.x + w * std::clamp(fraction, 0.0f, 1.0f);
    if (fx > p.x + 1.0f) {
        dl->AddRectFilled(p, ImVec2(fx, p.y + h), active ? col(pal.accent, 0.45f) : col(pal.track), r,
                          fx >= p.x + w - r ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersLeft);
    }
    // İnce işaretçi: yalnız üzerine gelince/sürüklerken ve alt kenarda (sayının üstüne binmesin).
    if (active || hovered)
        dl->AddRectFilled(ImVec2(std::max(p.x, fx - 1.5f), p.y + h - 3.0f), ImVec2(std::min(p.x + w, fx + 1.5f), p.y + h),
                          col(pal.accent), 1.0f);
    dl->ChannelsMerge();
    return changed;
}

} // namespace

bool Scrim(const char* id, bool appearing) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    if (appearing) ImGui::SetNextWindowFocus();
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.02f, 0.025f, 0.035f, palette().light ? 0.28f : 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin(id, nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                                  ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
    const bool clicked = !appearing && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    if (appearing) ImGui::SetNextWindowFocus();
    return clicked;
}

bool ColorField(const char* id, float srgb[3]) {
    const Palette& pal = palette();
    ImGui::PushID(id);
    const float w = std::max(24.0f, ImGui::CalcItemWidth()), h = ImGui::GetFrameHeight();
    const ImVec4 shown(srgb[0], srgb[1], srgb[2], 1.0f);
    static float before[4];
    bool changed = false;
    if (ImGui::ColorButton("##swatch", shown, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder, ImVec2(w, h))) {
        std::copy(srgb, srgb + 3, before);
        before[3] = 1.0f;
        ImGui::OpenPopup("picker");
    }
    if (ImGui::BeginDragDropTarget()) {
        for (const char* type : {IMGUI_PAYLOAD_TYPE_COLOR_3F, IMGUI_PAYLOAD_TYPE_COLOR_4F})
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(type)) {
                std::copy(static_cast<const float*>(p->Data), static_cast<const float*>(p->Data) + 3, srgb);
                changed = true;
            }
        ImGui::EndDragDropTarget();
    }
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRect(a, b, col(ImGui::IsItemHovered() ? pal.textFaint : pal.border), ImGui::GetStyle().FrameRounding);
    auto byte = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    char hex[16];
    std::snprintf(hex, sizeof(hex), "#%02X%02X%02X", byte(srgb[0]), byte(srgb[1]), byte(srgb[2]));
    const ImVec2 ts = ImGui::CalcTextSize(hex);
    if (ts.x + 16.0f <= b.x - a.x) {
        const float luma = 0.299f * srgb[0] + 0.587f * srgb[1] + 0.114f * srgb[2];
        dl->AddText(ImVec2(a.x + 8.0f, a.y + (b.y - a.y - ts.y) * 0.5f), luma > 0.55f ? IM_COL32(20, 22, 26, 225) : IM_COL32(255, 255, 255, 225), hex);
    }
    if (ImGui::BeginPopup("picker")) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 15.0f);
        float v[4] = {srgb[0], srgb[1], srgb[2], 1.0f};
        if (ImGui::ColorPicker4("##wheel", v, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_PickerHueWheel | ImGuiColorEditFlags_NoLabel, before)) {
            std::copy(v, v + 3, srgb);
            changed = true;
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

bool SliderF(const char* id, float* v, float vMin, float vMax, const char* fmt, ImGuiSliderFlags flags) {
    const float f = sliderFraction(*v, vMin, vMax, (flags & ImGuiSliderFlags_Logarithmic) != 0);
    return filledSlider(f, [&] { return ImGui::SliderFloat(id, v, vMin, vMax, fmt, flags); });
}

bool RangeF(const char* id, float* a, float* b, float vMin, float vMax) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    const float w = std::max(24.0f, ImGui::CalcItemWidth()), h = ImGui::GetFrameHeight();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImRect bb(p, ImVec2(p.x + w, p.y + h));
    const ImGuiID gid = window->GetID(id);
    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, gid)) return false;
    bool hovered = false, held = false;
    ImGui::ButtonBehavior(bb, gid, &hovered, &held);
    const float pad = 4.0f, x0 = p.x + pad, x1 = p.x + w - pad, span = std::max(x1 - x0, 1.0f);
    auto at = [&](float v) { return x0 + std::clamp((v - vMin) / (vMax - vMin), 0.0f, 1.0f) * span; };
    bool changed = false;
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const float mouse = ImGui::GetIO().MousePos.x;
    if (ImGui::IsItemActivated()) {
        const float da = std::abs(mouse - at(*a)), db = std::abs(mouse - at(*b));
        // Uçlar üst üsteyse imlecin gittiği taraf seçilir.
        storage->SetInt(gid, da == db ? (mouse < at(*a) ? (*a <= *b ? 1 : 2) : (*a <= *b ? 2 : 1)) : (da < db ? 1 : 2));
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        const bool reversed = *a > *b;
        *a = reversed ? vMax : vMin;
        *b = reversed ? vMin : vMax;
        storage->SetInt(gid, 0);
        changed = true;
    } else if (held && storage->GetInt(gid) != 0) {
        float& v = storage->GetInt(gid) == 1 ? *a : *b;
        const float n = std::round((vMin + std::clamp((mouse - x0) / span, 0.0f, 1.0f) * (vMax - vMin)) * 100.0f) / 100.0f;
        if (n != v) v = n, changed = true;
    }
    const Palette& pal = palette();
    ImDrawList* dl = window->DrawList;
    const float round = ImGui::GetStyle().FrameRounding;
    dl->AddRectFilled(bb.Min, bb.Max, col(hovered || held ? pal.bg3 : pal.bg2), round);
    const float xa = at(*a), xb = at(*b);
    dl->AddRectFilled(ImVec2(std::min(xa, xb) - 2.0f, p.y), ImVec2(std::max(xa, xb) + 2.0f, p.y + h), col(pal.track), round);
    for (const float x : {xa, xb}) dl->AddRectFilled(ImVec2(x - 1.5f, p.y + 4.0f), ImVec2(x + 1.5f, p.y + h - 4.0f), col(pal.textDim), 1.5f);
    char text[48];
    std::snprintf(text, sizeof(text), "%.2f  –  %.2f", static_cast<double>(*a), static_cast<double>(*b));
    const ImVec2 ts = ImGui::CalcTextSize(text);
    dl->AddText(ImVec2(p.x + (w - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f), col(pal.text), text);
    if (changed) ImGui::MarkItemEdited(gid);
    return changed;
}

bool SliderI(const char* id, int* v, int vMin, int vMax, const char* fmt, ImGuiSliderFlags flags) {
    const float f = sliderFraction(static_cast<float>(*v), static_cast<float>(vMin), static_cast<float>(vMax),
                                   (flags & ImGuiSliderFlags_Logarithmic) != 0);
    return filledSlider(f, [&] { return ImGui::SliderInt(id, v, vMin, vMax, fmt, flags); });
}

} // namespace photon::ui
