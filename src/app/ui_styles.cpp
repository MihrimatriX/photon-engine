// ui_styles.cpp — Görüntü sekmesinin başındaki stil ızgarası: her stil, kullanıcının KENDİ görüntüsünün
// küçültülmüşüne uygulanmış olarak gösterilir; tıklayınca ton eğrisi ve görüntüleyici ayarları değişir,
// render sürer. Stil tanımları scene/image_styles.h'de.
#include "app/application.h"
#include "app/ui_common.h"
#include "core/platform/path.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>

namespace photon {

namespace {
constexpr int kThumbW = 128, kThumbH = 80;

std::string stylesFile(const std::string& userDir) { return pathToUtf8(pathFromUtf8(userDir) / "styles.json"); }
} // namespace

void Application::loadImageStyles() {
    m_styles = builtinImageStyles();
    for (ImageStyle& s : loadUserImageStyles(stylesFile(m_s.userDir))) m_styles.push_back(std::move(s));
    m_styleThumbs.assign(m_styles.size(), nullptr);
    m_styleNext = 0;
}

void Application::applyImageStyle(const ImageStyle& style) {
    // Elle yapılmış ayarlar bir stile tıklayınca kaybolmasın.
    if (findImageStyle(m_styles, m_s.settings.tmo, m_s.imager) < 0) {
        ImageStyle c;
        c.tmo = m_s.settings.tmo;
        c.imager = m_s.imager;
        m_styleCustom = c;
    }
    m_s.settings.tmo = style.tmo;
    m_s.imager = style.imager;
    m_s.documentDirty = true;
    setStatus("Görüntü stili: " + style.name);
}

void Application::drawImageStyles() {
    if (!ui::Section(ICON_IMAGES, "Görüntü stili")) return;
    const ui::Palette& pal = ui::palette();

    // Küçük resimler: viewport görüntüsü yenilendikçe (en çok 1.5 saniyede bir) ve pozlama değişince.
    const double now = ImGui::GetTime();
    const float ev = m_s.settings.displayEV();
    std::shared_ptr<const Image> hdr, alpha;
    m_s.viewport.lastImages(hdr, alpha);
    if (hdr && hdr->width() > 0 && hdr != m_styleHdr && now - m_styleTime > 1.5 && !m_s.viewport.stats().interactive) {
        m_styleHdr = hdr;
        m_styleSource = cropDownsample(*hdr, kThumbW, kThumbH);
        m_styleTime = now;
        m_styleNext = 0;
    }
    if (ev != m_styleEv) {
        m_styleEv = ev;
        m_styleNext = 0;
    }
    for (int k = 0; k < 3 && m_styleNext < m_styles.size() && m_styleSource.width() > 0; ++k, ++m_styleNext) {
        const ImageStyle& s = m_styles[m_styleNext];
        TexturePtr& t = m_styleThumbs[m_styleNext];
        if (!t) t = std::make_shared<GlTexture>();
        t->upload(styledThumbnail(m_styleSource, s.tmo, s.imager, ev).data(), kThumbW, kThumbH);
    }

    const int current = findImageStyle(m_styles, m_s.settings.tmo, m_s.imager);
    const float gap = 6.0f, w = ImGui::GetContentRegionAvail().x;
    const int cols = std::max(2, static_cast<int>((w + gap) / (84.0f + gap)));
    const float cell = std::floor((w - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols));
    int pick = -1, remove = -1;
    m_styleWidgets.clear();
    for (int i = 0; i < static_cast<int>(m_styles.size()); ++i) {
        const ImageStyle& s = m_styles[static_cast<size_t>(i)];
        if (i % cols) ImGui::SameLine(0, gap);
        const TexturePtr& t = m_styleThumbs[static_cast<size_t>(i)];
        if (ui::ThumbCard(s.id.c_str(), t ? t->id : 0, s.name.c_str(), ImVec2(cell, cell * 0.625f), i == current, pal.bg3, 2)) pick = i;
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        m_styleWidgets.emplace_back(s.id, ImVec4(a.x, a.y, b.x, b.y));
        if (s.user && ImGui::BeginPopupContextItem(("ctx" + s.id).c_str())) {
            if (ImGui::MenuItem(ICON_TRASH_2 "  Stili sil")) remove = i;
            ImGui::EndPopup();
        }
        ui::Tooltip((s.user ? s.hint + " (sağ tık: sil)" : s.hint).c_str());
    }
    if (pick >= 0) applyImageStyle(m_styles[static_cast<size_t>(pick)]);
    if (remove >= 0) {
        m_styles.erase(m_styles.begin() + remove);
        m_styleThumbs.erase(m_styleThumbs.begin() + remove);
        saveUserImageStyles(stylesFile(m_s.userDir), m_styles);
    }

    if (current < 0) {
        // Elle ayarlanmış: ad verip sakla.
        const float bw = 96.0f;
        ImGui::SetNextItemWidth(w - bw - gap);
        ImGui::InputTextWithHint("##stylename", "Özel ayarlar: ad verip saklayın", &m_styleName);
        ImGui::SameLine(0, gap);
        ImGui::BeginDisabled(m_styleName.empty());
        if (ui::GhostButton(ICON_SAVE "  Sakla", ImVec2(bw, 0))) {
            ImageStyle s;
            s.id = "user:" + m_styleName;
            s.name = m_styleName;
            s.hint = "Sizin stiliniz";
            s.tmo = m_s.settings.tmo;
            s.imager = m_s.imager;
            s.user = true;
            const auto same = std::find_if(m_styles.begin(), m_styles.end(), [&](const ImageStyle& o) { return o.id == s.id; });
            if (same != m_styles.end()) *same = s; // aynı ad: güncelle
            else m_styles.push_back(s);
            m_styleThumbs.resize(m_styles.size());
            m_styleNext = 0;
            const bool ok = saveUserImageStyles(stylesFile(m_s.userDir), m_styles);
            setStatus(ok ? "Stil saklandı: " + m_styleName : "Stil dosyası yazılamadı", !ok);
            m_styleName.clear();
        }
        ImGui::EndDisabled();
    } else if (m_styleCustom) {
        if (ui::GhostButton(ICON_UNDO_2 "  Önceki özel ayarlarıma dön", ImVec2(w, 0))) {
            m_s.settings.tmo = m_styleCustom->tmo;
            m_s.imager = m_styleCustom->imager;
            m_styleCustom.reset();
        }
    }
    ImGui::Spacing();
}

} // namespace photon
