// looks.cpp — Varyasyonlar (renk seçenekleri, model setleri) ve toplu render. Bkz. scene/look.h.
//
// Varyasyon, sahnenin kaydedilmiş bir hâlidir (renk seçeneği, model seti); Özellikler → Varyasyonlar
// sekmesinden kaydedilir, tıklanınca uygulanır (geri alınabilir). Toplu render her varyasyonu sırayla
// (istenirse her çekimle, bkz. ui_shots.cpp) ayrı dosyaya yazar: varyasyon yalnız render sahnesi kurulurken (startFinalRender'ın ilk adımı, UI
// thread'inde) geçici olarak uygulanır ve hemen birebir geri alınır; kullanıcının sahnesi render
// boyunca değişmez.
#include "app/application.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdio>

namespace photon {

namespace {

/// "Varyasyon N": kullanılmayan ilk numara.
std::string nextLookName(const std::vector<Look>& looks) {
    for (size_t n = looks.size() + 1;; ++n) {
        const std::string name = "Varyasyon " + std::to_string(n);
        if (std::none_of(looks.begin(), looks.end(), [&](const Look& l) { return l.name == name; })) return name;
    }
}

std::string partsSummary(const Look& l) {
    std::string s;
    auto add = [&](Look::Part p, const char* text) {
        if (!l.has(p)) return;
        s += s.empty() ? "" : ", ";
        s += text;
    };
    add(Look::Materials, "malzemeler");
    add(Look::Visibility, "görünürlük");
    add(Look::Camera, "kamera");
    add(Look::Environment, "ortam ve ışıklar");
    return s.empty() ? "boş" : s;
}

} // namespace

std::string batchSummary(const AppState::RenderBatch& b) {
    if (b.done == b.total) return std::to_string(b.total) + " görüntü render edildi";
    return "Toplu render durdu: " + std::to_string(b.done) + " / " + std::to_string(b.total) + " görüntü render edildi";
}

void Application::resetLooks(std::vector<Look> looks) {
    m_s.looks = std::move(looks);
    m_s.lookRenderPick.assign(m_s.looks.size(), 1);
    m_s.activeLook = -1;
    // Sıradakiler önceki belgenin varyasyonları ve çekimleri: kalanlar render edilmez, sürmekte
    // olan (yalıtılmış sahnesi kurulmuş) iş biter.
    m_s.batch.queue.clear();
}

void Application::addLook() {
    Look look = captureLook(*m_s.graph.root(), m_s.lights, m_s.environment, nextLookName(m_s.looks),
                            Look::Materials | Look::Visibility);
    look.camera = cameraJson(m_s.camera);
    m_s.looks.push_back(std::move(look));
    m_s.lookRenderPick.resize(m_s.looks.size(), 1);
    m_s.activeLook = static_cast<int>(m_s.looks.size()) - 1;
    m_s.documentDirty = true;
    setStatus("Varyasyon kaydedildi: " + m_s.looks.back().name + ". Sahneyi değiştirip yenisini kaydedin");
}

void Application::updateLook(int index) {
    if (index < 0 || index >= static_cast<int>(m_s.looks.size())) return;
    Look& old = m_s.looks[static_cast<size_t>(index)];
    Look look = captureLook(*m_s.graph.root(), m_s.lights, m_s.environment, old.name, old.parts);
    look.camera = cameraJson(m_s.camera);
    old = std::move(look);
    m_s.activeLook = index;
    m_s.documentDirty = true;
    setStatus("Varyasyon güncellendi: " + old.name);
}

void Application::deleteLook(int index) {
    if (index < 0 || index >= static_cast<int>(m_s.looks.size())) return;
    m_s.looks.erase(m_s.looks.begin() + index);
    if (index < static_cast<int>(m_s.lookRenderPick.size()))
        m_s.lookRenderPick.erase(m_s.lookRenderPick.begin() + index);
    if (m_s.activeLook == index) m_s.activeLook = -1;
    else if (m_s.activeLook > index) --m_s.activeLook;
    m_s.documentDirty = true;
}

void Application::applyLookAt(int index) {
    if (index < 0 || index >= static_cast<int>(m_s.looks.size())) return;
    const Look& look = m_s.looks[static_cast<size_t>(index)];
    pushUndo();
    const LookApplyResult r = applyLook(look, *m_s.graph.root(), m_s.lights, m_s.environment);
    if (look.has(Look::Camera)) readCamera(look.camera, m_s.camera);
    m_s.activeLook = index;
    markDocumentChanged();
    std::string msg = "Varyasyon: " + look.name;
    if (r.missing > 0) msg += " (" + std::to_string(r.missing) + " parça artık sahnede yok, atlandı)";
    setStatus(msg);
}

void Application::startBatch(const std::vector<int>& looks, const std::vector<int>& shots) {
    if (m_s.finalJob.active || batchActive()) return;
    AppState::RenderBatch& b = m_s.batch;
    b = AppState::RenderBatch{};
    auto validLook = [&](int i) { return i >= 0 && i < static_cast<int>(m_s.looks.size()); };
    auto validShot = [&](int i) { return i >= 0 && i < static_cast<int>(m_s.savedCameras.size()); };
    // Yalnız biri seçiliyse öteki "şu anki hâl"dir (-1); ikisi de seçiliyse her varyasyon her çekimde.
    const std::vector<int> none = {-1};
    for (int l : looks.empty() ? none : looks)
        for (int c : shots.empty() ? none : shots) {
            AppState::RenderBatch::Item item;
            if (validLook(l)) item.look = m_s.looks[static_cast<size_t>(l)];
            if (validShot(c)) item.shot = m_s.savedCameras[static_cast<size_t>(c)].cam;
            if (!item.look && !item.shot) continue;
            if (item.look) item.name = item.look->name;
            if (item.shot) item.name += (item.name.empty() ? "" : " ") + m_s.savedCameras[static_cast<size_t>(c)].name;
            b.queue.push_back(std::move(item));
        }
    if (b.queue.empty()) return;
    // Tüm dosyalar aynı adın türevleri: render_<tarih-saat>_Kırmızı.png, ..._Mavi.png.
    std::vector<std::string> names;
    for (const auto& item : b.queue) names.push_back(item.name);
    const std::string base = m_s.output.path.empty() ? defaultRenderPath(m_s.output.format) : m_s.output.path;
    const std::vector<std::string> paths = lookOutputPaths(base, names);
    for (size_t i = 0; i < paths.size(); ++i) b.queue[i].path = paths[i];
    b.total = static_cast<int>(b.queue.size());
    b.running = true;
    tickBatch();
}

void Application::cancelBatch() {
    m_s.batch.queue.clear();
    if (m_s.finalJob.active) cancelFinalRender();
}

void Application::tickBatch() {
    AppState::RenderBatch& b = m_s.batch;
    if (!b.running || m_s.finalJob.active) return;
    if (!b.current.empty()) {
        // Önceki iş bitti. Hata olduysa sıradakiler de aynı hatayı verir: dur.
        bool ok = false;
        {
            std::lock_guard<std::mutex> lk(m_s.finalJob.mutex);
            ok = m_s.finalJob.succeeded;
        }
        b.current.clear();
        if (ok) ++b.done;
        else b.queue.clear();
    }
    if (b.queue.empty()) {
        b.running = false; // sayaçlar pencerede özet için kalır
        if (b.started > 0) setStatus(batchSummary(b), b.done < b.total);
        return;
    }
    const AppState::RenderBatch::Item item = std::move(b.queue.front());
    b.queue.erase(b.queue.begin());
    ++b.started;
    b.lastOutput = item.path;
    b.current = item.name;

    // Geçici uygula → render sahnesini kur (malzemeler kopyalanır) → birebir geri al.
    const OrbitCamera savedCamera = m_s.camera;
    const OutputSettings savedOutput = m_s.output;
    std::optional<Look> savedLook;
    if (item.look) {
        const Look& look = *item.look;
        savedLook = captureLook(*m_s.graph.root(), m_s.lights, m_s.environment, {}, look.parts, false);
        applyLook(look, *m_s.graph.root(), m_s.lights, m_s.environment, false);
        if (look.has(Look::Camera)) readCamera(look.camera, m_s.camera);
        if (look.renderOverride.enabled) {
            if (look.renderOverride.width >= 16) m_s.output.width = look.renderOverride.width;
            if (look.renderOverride.height >= 16) m_s.output.height = look.renderOverride.height;
            if (look.renderOverride.spp >= 1) m_s.output.spp = look.renderOverride.spp;
        }
    }
    if (item.shot) m_s.camera = *item.shot;
    m_s.output.path = item.path;
    startFinalRender();
    m_s.output = savedOutput;
    m_s.camera = savedCamera;
    if (savedLook) applyLook(*savedLook, *m_s.graph.root(), m_s.lights, m_s.environment, false);
}

void Application::drawLooksPanel() {
    const ui::Palette& pal = ui::palette();
    const float w = ImGui::GetContentRegionAvail().x;
    if (ui::PrimaryButton(ICON_PLUS "  Şu anki sahneyi kaydet", ImVec2(w, 30))) addLook();
    ui::Tooltip("Parça malzemelerini ve görünürlüğünü yeni bir varyasyon olarak kaydeder");
    if (m_s.looks.empty()) {
        ImGui::Spacing();
        ui::Hint("Ürünün renk seçeneklerini ya da parça setlerini (ör. kapaklı / kapaksız) varyasyon olarak "
                 "kaydedin: malzemeleri veya görünürlüğü değiştirip yenisini kaydedin. Tıklayınca o varyasyona "
                 "geçilir; Render penceresinden hepsi sırayla ayrı dosyalara render edilir.");
        return;
    }
    ImGui::Spacing();

    // Satır: ad ve içerik özeti iki satırda; sağda güncelle / sil. Tık uygular, sağ tık düzenler.
    const float lineH = ImGui::GetTextLineHeight();
    const float rowH = lineH * 2.0f + 10.0f;
    const float bs = ImGui::GetFrameHeight();
    const float textIndent = ImGui::CalcTextSize(ICON_SWATCH_BOOK "  ").x;
    int remove = -1;
    for (int i = 0; i < static_cast<int>(m_s.looks.size()); ++i) {
        Look& look = m_s.looks[static_cast<size_t>(i)];
        ImGui::PushID(i);
        const bool active = m_s.activeLook == i;
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        if (ImGui::Selectable("##look", active, ImGuiSelectableFlags_AllowOverlap, ImVec2(w, rowH))) applyLookAt(i);
        if (ImGui::IsItemHovered()) ui::Tooltip("Uygula (geri alınabilir). Sağ tık: ad, içerik ve render geçersiz kılma");
        if (ImGui::BeginPopupContextItem("lookctx")) {
            ImGui::SetNextItemWidth(220.0f);
            if (ImGui::InputText("##lookname", &look.name)) {
                look.thumbnailKey = computeLookThumbnailKey(look);
                m_s.documentDirty = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_CHECK "  Uygula")) applyLookAt(i);
            if (ImGui::MenuItem(ICON_REFRESH_CW "  Şu anki sahneyle güncelle")) updateLook(i);
            ImGui::Separator();
            ImGui::TextColored(pal.textDim, "İçerik");
            auto part = [&](Look::Part p, const char* text) {
                bool on = look.has(p);
                if (ImGui::MenuItem(text, nullptr, &on)) {
                    // Yeni eklenen kısım şu anki sahneden alınır (kaydedildiği anın verisi yoksa).
                    look.parts = static_cast<uint8_t>(on ? look.parts | p : look.parts & ~p);
                    if (on) {
                        const Look now = captureLook(*m_s.graph.root(), m_s.lights, m_s.environment, {}, p);
                        if (p == Look::Materials) look.materials = now.materials;
                        if (p == Look::Visibility) look.visibility = now.visibility;
                        if (p == Look::Environment) {
                            look.environment = now.environment;
                            look.lights = now.lights;
                        }
                        if (p == Look::Camera) look.camera = cameraJson(m_s.camera);
                    }
                    look.thumbnailKey = computeLookThumbnailKey(look);
                    m_s.documentDirty = true;
                }
            };
            part(Look::Materials, ICON_PALETTE "  Malzemeler");
            part(Look::Visibility, ICON_EYE "  Parça görünürlüğü");
            part(Look::Camera, ICON_CAMERA "  Kamera");
            part(Look::Environment, ICON_GLOBE "  Ortam ve ışıklar");
            ImGui::Separator();
            if (ImGui::Checkbox("Özel çözünürlük / SPP", &look.renderOverride.enabled)) {
                if (look.renderOverride.enabled) {
                    if (look.renderOverride.width <= 0) look.renderOverride.width = m_s.output.width;
                    if (look.renderOverride.height <= 0) look.renderOverride.height = m_s.output.height;
                    if (look.renderOverride.spp <= 0) look.renderOverride.spp = m_s.output.spp;
                }
                m_s.documentDirty = true;
            }
            if (look.renderOverride.enabled) {
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::DragInt("Genişlik##lw", &look.renderOverride.width, 8.0f, 64, 8192)) m_s.documentDirty = true;
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::DragInt("Yükseklik##lh", &look.renderOverride.height, 8.0f, 64, 8192)) m_s.documentDirty = true;
                ImGui::SetNextItemWidth(90.0f);
                if (ImGui::DragInt("SPP##lspp", &look.renderOverride.spp, 4.0f, 1, 16384)) m_s.documentDirty = true;
            }
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_TRASH_2 "  Sil")) remove = i;
            ImGui::EndPopup();
        }

        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float textRight = p0.x + w - 2.0f * bs - 10.0f;
        dl->PushClipRect(p0, ImVec2(textRight, p0.y + rowH), true);
        const std::string title = std::string(ICON_SWATCH_BOOK "  ") + look.name;
        dl->AddText(ImVec2(p0.x + 6.0f, p0.y + 4.0f), ImGui::GetColorU32(active ? pal.accent : pal.text), title.c_str());
        dl->AddText(ImVec2(p0.x + 6.0f + textIndent, p0.y + 6.0f + lineH), ImGui::GetColorU32(pal.textDim),
                    partsSummary(look).c_str());
        dl->PopClipRect();

        ImGui::SetCursorScreenPos(ImVec2(p0.x + w - 2.0f * bs - 4.0f, p0.y + (rowH - bs) * 0.5f));
        if (ui::IconButton(ICON_REFRESH_CW, "Şu anki sahneyle güncelle")) updateLook(i);
        ImGui::SameLine(0, 4);
        if (ui::IconButton(ICON_TRASH_2, "Sil")) remove = i;
        ImGui::SetCursorScreenPos(ImVec2(p0.x, p0.y + rowH + 2.0f));
        ImGui::Dummy(ImVec2(w, 0.0f));
        ImGui::PopID();
    }
    if (remove >= 0) deleteLook(remove);

    ImGui::Spacing();
    if (batchActive()) {
        const AppState::RenderBatch& b = m_s.batch;
        ImGui::TextColored(pal.textDim, "Toplu render: %d / %d  %s", b.started, b.total, b.current.c_str());
        if (ui::GhostButton(ICON_CIRCLE_STOP "  Durdur", ImVec2(w, 0))) cancelBatch();
    } else if (ui::GhostButton(ICON_CLAPPERBOARD "  Hepsini render et…", ImVec2(w, 0))) {
        m_s.renderLooks = true;
        m_s.showRenderDialog = true;
    }
    ImGui::Spacing();
    ui::Hint("Varyasyon kaydederken malzemeler kopyalanır: sahnede sonradan yapılan düzenleme kayıtlı "
             "varyasyonu değiştirmez. Silinen parçalar uygulanırken atlanır.");
}

} // namespace photon
