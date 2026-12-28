// ui_region.cpp — Bölge render: viewport'ta dikdörtgen çizme, taşıma, boyutlandırma.
//
// Bölge açıkken örnekler yalnız dikdörtgenin içinde birikir; dışarıda hızlı bir taslak (ya da bölge
// çizilmeden önceki görüntü) kalır. Aynı dikdörtgen son render'da da kullanılabilir (ui_render.cpp).
#include "app/application.h"
#include "app/ui_common.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace photon {

namespace {

constexpr float kMinSide = 0.03f; ///< bölgenin en kısa kenarı (kare yüksekliği cinsinden)

} // namespace

void Application::toggleRegion() {
    if (isRasterMode(m_s.viewMode)) {
        setStatus("Bölge render ışın izlenen görüntüde çalışır (Render ya da Kil modu)", true);
        return;
    }
    if (m_s.region.on || m_s.regionDraw) {
        m_s.region.on = m_s.regionDraw = false;
        setStatus("Bölge render kapandı");
    } else {
        m_s.regionDraw = true;
        m_s.materialPick = 0;
        m_s.textureTool = false;
    }
}

bool Application::handleRegionDraw(const ImVec2& origin, const ImVec2& size, bool hovered) {
    if (!m_s.regionDraw) return false;
    if (isRasterMode(m_s.viewMode)) {
        m_s.regionDraw = false;
        return false;
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (hovered || m_regionDragging) ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    // Ekran → bölge düzlemi (render_region.h).
    const auto toPlane = [&](const ImVec2& p) {
        return ImVec2((std::clamp(p.x, origin.x, origin.x + size.x) - origin.x - size.x * 0.5f) / size.y,
                      std::clamp((p.y - origin.y) / size.y, 0.0f, 1.0f));
    };
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_regionDragging = true;
        m_regionAnchor = io.MousePos;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    if (m_regionDragging) {
        const ImVec2 a(std::min(m_regionAnchor.x, io.MousePos.x), std::min(m_regionAnchor.y, io.MousePos.y));
        const ImVec2 b(std::max(m_regionAnchor.x, io.MousePos.x), std::max(m_regionAnchor.y, io.MousePos.y));
        dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 28));
        dl->AddRect(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 140));
        dl->AddRect(a, b, IM_COL32(255, 255, 255, 240), 0.0f, 0, 1.5f);
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            m_regionDragging = m_s.regionDraw = false;
            const ImVec2 p0 = toPlane(a), p1 = toPlane(b);
            if (p1.x - p0.x >= kMinSide && p1.y - p0.y >= kMinSide) {
                m_s.region = {true, p0.x, p0.y, p1.x, p1.y};
                setStatus("Yalnız bölge render ediliyor. Kenarlarından boyutlandırın, başlığından taşıyın (B: kapat)");
            } else {
                setStatus("Bölge çok küçük: basılı tutup köşeden köşeye sürükleyin", true);
            }
        }
    } else if (hovered) {
        // Artı imleç: köşenin tam yeri görünsün.
        const ImVec2 m = io.MousePos;
        for (const auto& [col, off] : {std::pair{IM_COL32(0, 0, 0, 120), 1.0f}, std::pair{IM_COL32(255, 255, 255, 220), 0.0f}}) {
            dl->AddLine(ImVec2(origin.x, m.y + off), ImVec2(origin.x + size.x, m.y + off), col);
            dl->AddLine(ImVec2(m.x + off, origin.y), ImVec2(m.x + off, origin.y + size.y), col);
        }
    }
    dl->PopClipRect();
    return true;
}

void Application::drawRegion(const ImVec2& origin, const ImVec2& size) {
    m_viewWidgets.clear();
    if (!m_s.region.on || isRasterMode(m_s.viewMode) || size.y < 8.0f) return;
    RenderRegion& r = m_s.region;
    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    const float cx = origin.x + size.x * 0.5f, H = size.y, halfW = size.x * 0.5f / H;
    const auto screen = [&] {
        return ImVec4(cx + r.x0 * H, origin.y + r.y0 * H, cx + r.x1 * H, origin.y + r.y1 * H);
    };
    const ImVec2 delta(ImGui::GetIO().MouseDelta.x / H, ImGui::GetIO().MouseDelta.y / H);

    // Tutamaçlar: önce köşeler (üst üste gelince köşe kazanır), sonra kenarlar. İçerisi tutulmaz ki
    // sahnede seçim ve kamera çalışmayı sürdürsün.
    const ImVec4 s = screen();
    const float g = 7.0f * m_s.dpiScale;
    bool hot = false;
    struct Handle { const char* id; ImVec2 a, b; bool left, top, right, bottom; ImGuiMouseCursor cursor; };
    const Handle handles[] = {
        {"nw", {s.x - g, s.y - g}, {s.x + g, s.y + g}, true, true, false, false, ImGuiMouseCursor_ResizeNWSE},
        {"se", {s.z - g, s.w - g}, {s.z + g, s.w + g}, false, false, true, true, ImGuiMouseCursor_ResizeNWSE},
        {"ne", {s.z - g, s.y - g}, {s.z + g, s.y + g}, false, true, true, false, ImGuiMouseCursor_ResizeNESW},
        {"sw", {s.x - g, s.w - g}, {s.x + g, s.w + g}, true, false, false, true, ImGuiMouseCursor_ResizeNESW},
        {"w", {s.x - g, s.y + g}, {s.x + g, s.w - g}, true, false, false, false, ImGuiMouseCursor_ResizeEW},
        {"e", {s.z - g, s.y + g}, {s.z + g, s.w - g}, false, false, true, false, ImGuiMouseCursor_ResizeEW},
        {"n", {s.x + g, s.y - g}, {s.z - g, s.y + g}, false, true, false, false, ImGuiMouseCursor_ResizeNS},
        {"s", {s.x + g, s.w - g}, {s.z - g, s.w + g}, false, false, false, true, ImGuiMouseCursor_ResizeNS},
    };
    ImGui::PushID("region");
    for (const Handle& h : handles) {
        if (h.b.x - h.a.x < 1.0f || h.b.y - h.a.y < 1.0f) continue;
        ImGui::SetCursorScreenPos(h.a);
        ImGui::InvisibleButton(h.id, ImVec2(h.b.x - h.a.x, h.b.y - h.a.y));
        m_viewWidgets.emplace_back(h.id, ImVec2((h.a.x + h.b.x) * 0.5f, (h.a.y + h.b.y) * 0.5f));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            hot = true;
            ImGui::SetMouseCursor(h.cursor);
        }
        if (!ImGui::IsItemActive()) continue;
        if (h.left) r.x0 = std::clamp(r.x0 + delta.x, -halfW, r.x1 - kMinSide);
        if (h.right) r.x1 = std::clamp(r.x1 + delta.x, r.x0 + kMinSide, halfW);
        if (h.top) r.y0 = std::clamp(r.y0 + delta.y, 0.0f, r.y1 - kMinSide);
        if (h.bottom) r.y1 = std::clamp(r.y1 + delta.y, r.y0 + kMinSide, 1.0f);
    }

    // Dışı karartılır, çerçeve her zeminde görünsün diye çift çizgi.
    const ImVec4 q = screen();
    dl->PushClipRect(origin, end, true);
    const ImU32 dim = IM_COL32(0, 0, 0, 96);
    dl->AddRectFilled(origin, ImVec2(end.x, q.y), dim);
    dl->AddRectFilled(ImVec2(origin.x, q.w), end, dim);
    dl->AddRectFilled(ImVec2(origin.x, q.y), ImVec2(q.x, q.w), dim);
    dl->AddRectFilled(ImVec2(q.z, q.y), ImVec2(end.x, q.w), dim);
    dl->AddRect(ImVec2(q.x - 1, q.y - 1), ImVec2(q.z + 1, q.w + 1), IM_COL32(0, 0, 0, 150));
    dl->AddRect(ImVec2(q.x, q.y), ImVec2(q.z, q.w), hot ? ui::col(pal.accent) : IM_COL32(255, 255, 255, 235), 0.0f, 0, 1.5f);
    const float k = 3.5f * m_s.dpiScale;
    for (const ImVec2& c : {ImVec2(q.x, q.y), ImVec2(q.z, q.y), ImVec2(q.x, q.w), ImVec2(q.z, q.w)}) {
        dl->AddRectFilled(ImVec2(c.x - k - 1, c.y - k - 1), ImVec2(c.x + k + 1, c.y + k + 1), IM_COL32(0, 0, 0, 150));
        dl->AddRectFilled(ImVec2(c.x - k, c.y - k), ImVec2(c.x + k, c.y + k), IM_COL32(255, 255, 255, 245));
    }
    dl->PopClipRect();

    // Başlık: tutup taşınır; yanında son render ve kapatma. Üstte yer yoksa bölgenin içine iner.
    const PixelRect out = regionPixels(r, m_s.output.width, m_s.output.height);
    char label[96];
    if (out.empty()) std::snprintf(label, sizeof(label), ICON_CROP "  Çıktı karesinin dışında");
    else std::snprintf(label, sizeof(label), ICON_CROP "  %d × %d", out.w, out.h);
    const float btn = ImGui::GetFrameHeight();
    const float titleW = ImGui::CalcTextSize(label).x + 20.0f, barW = titleW + 2.0f * btn + 10.0f, barH = btn + 6.0f;
    const float topLimit = origin.y + 58.0f * m_s.dpiScale; // araç çubuklarının altı
    ImVec2 p(std::clamp(q.x, origin.x + 6.0f, std::max(origin.x + 6.0f, end.x - barW - 6.0f)), q.y - barH - 8.0f);
    if (p.y < topLimit) p.y = std::max(topLimit, q.y + 8.0f);
    dl->AddRectFilled(p, ImVec2(p.x + barW, p.y + barH), ui::col(pal.bg1, 0.95f), 7.0f);
    dl->AddRect(p, ImVec2(p.x + barW, p.y + barH), ui::col(pal.border), 7.0f);
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("move", ImVec2(titleW, barH));
    m_viewWidgets.emplace_back("move", ImVec2(p.x + titleW * 0.5f, p.y + barH * 0.5f));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    if (ImGui::IsItemActive()) {
        const float dx = std::clamp(delta.x, -halfW - r.x0, halfW - r.x1), dy = std::clamp(delta.y, -r.y0, 1.0f - r.y1);
        r.x0 += dx, r.x1 += dx, r.y0 += dy, r.y1 += dy;
    } else {
        ui::Tooltip("Son render'da bu bölgenin boyutu. Tutup sürükleyin: bölge taşınır");
    }
    dl->AddText(ImVec2(p.x + 10.0f, p.y + (barH - ImGui::GetFontSize()) * 0.5f), ui::col(out.empty() ? pal.warning : pal.text), label);
    ImGui::SetCursorScreenPos(ImVec2(p.x + titleW + 2.0f, p.y + 3.0f));
    ImGui::BeginDisabled(out.empty());
    if (ui::IconButton(ICON_CLAPPERBOARD, "Yalnız bu bölgeyi son kalitede render et…", false, btn)) {
        m_s.output.regionOnly = true;
        m_s.showRenderDialog = true;
    }
    ImGui::EndDisabled();
    ImGui::SetCursorScreenPos(ImVec2(p.x + titleW + 4.0f + btn, p.y + 3.0f));
    if (ui::IconButton(ICON_X, "Bölgeyi kaldır, tam kareye dön (B)", false, btn)) r.on = false;
    m_viewWidgets.emplace_back("close", ImVec2(p.x + titleW + 4.0f + btn * 1.5f, p.y + barH * 0.5f));
    ImGui::PopID();
}

} // namespace photon
