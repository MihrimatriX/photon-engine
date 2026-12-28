// ui_light_mix.cpp — Işıklar sekmesindeki "Işık karışımı": her ışığın şiddeti ve rengi render sürerken,
// birikim sıfırlanmadan ayarlanır (Corona ve V-Ray'in LightMix'i). Hesap scene/light_mix.h ve
// RenderController::setLightMix'te; burada yalnız satırlar ve düğmeler var.
#include "app/application.h"
#include "scene/light_mix.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <string>
#include <vector>

namespace photon {

void Application::drawLightMix() {
    const ui::Palette& pal = ui::palette();
    const bool active = lightMixActive(m_s.lights, m_s.environment);
    m_mixWidgets.clear();
    if (m_mixReveal) ui::OpenNextSection(); // menüden açıldı: kaydırıcılar görünsün
    m_mixReveal = false;
    if (!ui::Section(ICON_SLIDERS_VERTICAL, "Işık karışımı (LightMix)", m_s.lightMix)) return;
    auto remember = [&](const std::string& id) {
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        m_mixWidgets.emplace_back(id, ImVec4(a.x, a.y, b.x, b.y));
    };
    if (ui::BeginProps("mixon")) {
        ui::Prop("Canlı karışım", "Açıkken her ışık ayrı biriktirilir: şiddetini ve rengini değiştirmek render'ı baştan "
                                  "başlatmaz. Biraz daha çok bellek kullanır");
        bool on = m_s.lightMix;
        if (ui::Toggle("mix", &on)) setLightMix(on);
        remember("toggle");
        ui::EndProps();
    }
    if (m_s.lightMix) {
        const std::vector<LightMixChannel> channels = lightMixChannels(m_s.lights, m_s.environment);
        const float btn = ImGui::GetFrameHeight();
        const float gap = 4.0f;
        for (int c = 0; c < static_cast<int>(channels.size()); ++c) {
            const LightMixChannel& ch = channels[static_cast<size_t>(c)];
            ImGui::PushID(ch.group.c_str());
            const float gain = lightMixGain(ch, m_s.lights, m_s.environment);
            const bool solo = m_s.lightMixSolo == c;
            const bool silent = gain <= 0.0f || (m_s.lightMixSolo >= 0 && !solo);
            const float w = ImGui::GetContentRegionAvail().x;
            const float nameW = std::floor(w * 0.34f);
            // Ad: tıklayınca ışık seçilir (ortamda Ortam sekmesi açılır).
            const char* icon = ch.environment ? ICON_GLOBE : ch.lights.size() > 1 ? ICON_LAYERS : ICON_LIGHTBULB;
            ImGui::PushStyleColor(ImGuiCol_Text, silent ? pal.textFaint : pal.text);
            const bool picked = ImGui::Selectable((std::string(icon) + "  " + ch.name).c_str(),
                                                  !ch.environment && m_s.selKind == SelectionKind::Light && ch.lights.front() == m_s.selLight,
                                                  ImGuiSelectableFlags_None, ImVec2(nameW, btn));
            ImGui::PopStyleColor();
            ui::Tooltip(ch.lights.size() > 1 ? (ch.name + ": " + std::to_string(ch.lights.size()) + " ışık (aynı ışık grubu)").c_str()
                                             : ch.name.c_str());
            if (picked) {
                if (ch.environment) m_s.rightTab = 2;
                else selectLight(ch.lights.front());
            }
            // Şiddet.
            ImGui::SameLine(0, gap);
            const float swatch = ch.environment ? 0.0f : btn + gap;
            ImGui::SetNextItemWidth(std::max(40.0f, w - nameW - swatch - 2.0f * (btn + gap) - gap));
            float g = gain;
            const bool edited = ui::SliderF("##gain", &g, 0.0f, 10.0f, "× %.2f", ImGuiSliderFlags_Logarithmic);
            remember("gain:" + ch.name);
            if (edited) {
                coalescedUndo(ImGui::GetID("##gain"));
                setLightMixGain(ch, g, m_s.lights, m_s.environment);
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && gain != 1.0f) {
                pushUndo();
                setLightMixGain(ch, 1.0f, m_s.lights, m_s.environment);
            }
            ui::Tooltip("Işığın özgün şiddetinin kaç katı. Çift tık: × 1. Ctrl+tık: değer yaz");
            // Renk.
            if (!ch.environment) {
                ImGui::SameLine(0, gap);
                const Color3f t = lightMixTint(ch, m_s.lights);
                float col[3] = {t.r, t.g, t.b};
                if (ImGui::ColorEdit3("##tint", col, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_Float)) {
                    coalescedUndo(ImGui::GetID("##tint"));
                    setLightMixTint(ch, Color3f(col[0], col[1], col[2]), m_s.lights);
                }
                ui::Tooltip("Işığın rengiyle çarpılır (beyaz: değişmez)");
            }
            ImGui::SameLine(0, gap);
            if (ui::IconButton(ICON_FOCUS, "Yalnız bu ışığı göster. Yalnız bu ekranda: son render'da bütün ışıklar vardır", solo))
                m_s.lightMixSolo = solo ? -1 : c;
            remember("solo:" + ch.name);
            ImGui::SameLine(0, gap);
            if (ui::IconButton(gain > 0.0f ? ICON_EYE : ICON_EYE_OFF, gain > 0.0f ? "Işığı kapat" : "Işığı aç", gain <= 0.0f)) {
                pushUndo();
                float& before = m_mixMuted[ch.group];
                if (gain > 0.0f) before = gain;
                setLightMixGain(ch, gain > 0.0f ? 0.0f : (before > 0.0f ? before : 1.0f), m_s.lights, m_s.environment);
            }
            remember("mute:" + ch.name);
            ImGui::PopID();
        }
        if (channels.empty()) ui::Hint("Karıştırılacak ışık yok: ortam ve bütün ışıklar kapalı.");
        else ui::Hint("Işıyan malzemeler karışıma girmez; onları Malzeme sekmesinden ayarlayın.");
        if (m_s.environment.groundShadowOnly)
            ui::Hint("Gölge yakalayıcı açık: zemindeki gölgenin koyuluğu yalnız ışıklara işleyince tam doğru olur.");
    } else if (active) {
        ui::Hint("Işıklar bir karışımla çarpılıyor (son render dahil).");
    } else {
        ui::Hint("Açın, render biraz temizlensin, sonra ışıkları görüntü bozulmadan karıştırın.");
    }
    if (active) {
        const float bw = (ImGui::GetContentRegionAvail().x - 6.0f) * 0.5f;
        if (ui::GhostButton(ICON_REFRESH_CW "  Sıfırla", ImVec2(bw, 0))) {
            pushUndo();
            resetLightMix(m_s.lights, m_s.environment);
            m_s.lightMixSolo = -1;
            if (!m_s.lightMix) markDocumentChanged();
        }
        remember("reset");
        ImGui::SameLine(0, 6);
        if (ui::GhostButton(ICON_CHECK "  Işıklara işle", ImVec2(bw, 0))) {
            pushUndo();
            bakeLightMix(m_s.lights, m_s.environment);
            m_s.lightMixSolo = -1;
            markDocumentChanged();
            setStatus("Karışım ışıkların kendi şiddet ve rengine yazıldı");
        }
        remember("bake");
        ui::Tooltip("Karışımı ışıkların kendi şiddetine ve rengine yazar; görüntü aynı kalır, çarpanlar 1 olur");
    }
}

} // namespace photon
