// ui_histogram.cpp — Viewport'un sağ üstünde histogram kartı ve kırpılma göstergesi.
//
// Değerler ekranda görülen (ton eşlenmiş) görüntünündür: pozlama ya da ton eğrisi değişince kart da
// değişir. Hesap render iş parçacığında, kareyle birlikte yapılır (render_controller.cpp).
#include "app/application.h"
#include "app/ui_common.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace photon {

void Application::toggleHistogram() {
    m_s.showHistogram = !m_s.showHistogram;
    if (!m_s.showHistogram) m_s.showClipping = false;
    else if (isRasterMode(m_s.viewMode)) setStatus("Histogram ışın izlenen görüntüde gösterilir (Render ya da Kil modu)");
}

float Application::drawHistogram(const ImVec2& topRight) {
    m_histogramWidget = ImVec2(0, 0);
    if (!m_s.showHistogram || isRasterMode(m_s.viewMode)) return topRight.y;
    const ui::Palette& pal = ui::palette();
    const float scale = m_s.dpiScale;
    const float w = 264.0f * scale, plotH = 84.0f * scale, pad = 10.0f, btn = ImGui::GetFrameHeight();
    const float lineH = ImGui::GetTextLineHeight();
    const ImVec2 a(topRight.x - w, topRight.y);
    const ImVec2 b(topRight.x, a.y + pad + btn + 4.0f + plotH + 6.0f + lineH + pad);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Kartın altına tıklama geçmesin.
    ImGui::SetCursorScreenPos(a);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##histcard", ImVec2(b.x - a.x, b.y - a.y));
    dl->AddRectFilled(a, b, ui::col(pal.bg1, 0.95f), 8.0f);
    dl->AddRect(a, b, ui::col(pal.border), 8.0f);
    dl->AddText(ImVec2(a.x + pad, a.y + pad + (btn - lineH) * 0.5f), ui::col(pal.text), "Histogram");
    ImGui::SetCursorScreenPos(ImVec2(b.x - pad - 2.0f * btn - 2.0f, a.y + pad));
    m_histogramWidget = ImVec2(b.x - pad - 1.5f * btn - 2.0f, a.y + pad + btn * 0.5f);
    if (ui::IconButton(ICON_CONTRAST, "Beyaza dayanan yerleri kırmızı, siyaha dayananları mavi göster", m_s.showClipping, btn))
        m_s.showClipping = !m_s.showClipping;
    ImGui::SetCursorScreenPos(ImVec2(b.x - pad - btn, a.y + pad));
    if (ui::IconButton(ICON_X, "Kapat (J)", false, btn)) toggleHistogram();

    const ImVec2 p0(a.x + pad, a.y + pad + btn + 4.0f), p1(b.x - pad, p0.y + plotH);
    dl->AddRectFilled(p0, p1, ui::col(pal.bg0), 4.0f);
    for (int i = 1; i < 4; ++i) {
        const float x = p0.x + (p1.x - p0.x) * static_cast<float>(i) / 4.0f;
        dl->AddLine(ImVec2(x, p0.y), ImVec2(x, p1.y), ui::col(pal.border, 0.6f));
    }
    const std::shared_ptr<const ImageHistogram> h = m_histogram;
    if (!h || h->pixels == 0) return b.y;

    // Ölçek: uçlardaki yığılma (düz siyah ya da beyaz zemin) eğriyi ezmesin diye iç kutuların tepesi.
    uint32_t peak = 1;
    for (int i = 2; i < ImageHistogram::kBins - 2; ++i) {
        const auto k = static_cast<size_t>(i);
        peak = std::max({peak, h->r[k], h->g[k], h->b[k]});
    }
    const float bw = (p1.x - p0.x) / static_cast<float>(ImageHistogram::kBins);
    const auto height = [&](uint32_t n) {
        return std::min(1.0f, std::sqrt(static_cast<float>(n) / static_cast<float>(peak))) * (plotH - 3.0f);
    };
    // Üst üste gelen kanallar karışır: üçünün ortak yeri gri görünür.
    const auto fill = [&](const std::array<uint32_t, ImageHistogram::kBins>& c, ImU32 col) {
        for (int i = 0; i < ImageHistogram::kBins; ++i) {
            const float x = p0.x + bw * static_cast<float>(i), y = height(c[static_cast<size_t>(i)]);
            if (y > 0.3f) dl->AddRectFilled(ImVec2(x, p1.y - y), ImVec2(x + bw, p1.y), col);
        }
    };
    const int alpha = pal.light ? 120 : 130;
    fill(h->r, IM_COL32(235, 70, 60, alpha));
    fill(h->g, IM_COL32(70, 190, 90, alpha));
    fill(h->b, IM_COL32(70, 120, 245, alpha));
    ImVec2 line[ImageHistogram::kBins];
    for (int i = 0; i < ImageHistogram::kBins; ++i)
        line[i] = ImVec2(p0.x + bw * (static_cast<float>(i) + 0.5f), p1.y - height(h->luma[static_cast<size_t>(i)]));
    dl->AddPolyline(line, ImageHistogram::kBins, ui::col(pal.text, 0.8f), 0, 1.2f);

    // Uçlara dayanan pay fazlaysa (siyah %2, beyaz %0,5) yazı uyarı rengini alır.
    char text[48];
    const float ty = p1.y + 6.0f;
    std::snprintf(text, sizeof(text), "Siyah %%%.1f", static_cast<double>(h->shadowRatio() * 100.0f));
    dl->AddText(ImVec2(p0.x, ty), ui::col(h->shadowRatio() > 0.02f ? pal.warning : pal.textDim), text);
    std::snprintf(text, sizeof(text), "Orta %%%d", static_cast<int>(std::lround(static_cast<float>(h->percentile(0.5f)) / 2.55f)));
    dl->AddText(ImVec2((p0.x + p1.x - ImGui::CalcTextSize(text).x) * 0.5f, ty), ui::col(pal.textDim), text);
    std::snprintf(text, sizeof(text), "Beyaz %%%.1f", static_cast<double>(h->highlightRatio() * 100.0f));
    dl->AddText(ImVec2(p1.x - ImGui::CalcTextSize(text).x, ty), ui::col(h->highlightRatio() > 0.005f ? pal.warning : pal.textDim), text);

    const ImVec2 m = ImGui::GetIO().MousePos;
    if (m.x >= p0.x && m.x < p1.x && m.y >= p0.y && m.y < p1.y && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
        const int i = std::clamp(static_cast<int>((m.x - p0.x) / bw), 0, ImageHistogram::kBins - 1);
        dl->AddLine(ImVec2(m.x, p0.y), ImVec2(m.x, p1.y), ui::col(pal.text, 0.5f));
        ImGui::SetTooltip("Parlaklık %d  (%%%.0f)\nPiksellerin %%%.2f kadarı", i, static_cast<double>(static_cast<float>(i) / 2.55f),
                          100.0 * h->luma[static_cast<size_t>(i)] / static_cast<double>(h->pixels));
    }
    return b.y;
}

} // namespace photon
