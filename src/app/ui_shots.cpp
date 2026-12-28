// ui_shots.cpp — Çekim şeridi, görüntü geçmişi ve A/B karşılaştırma.
//
// Çekim = kayıtlı kamera + küçük resim (Lumion ve Twinmotion'ın çekim şeridi, KeyShot'ın kamera listesi).
// Küçük resimler gerçek zamanlı GPU görünümüyle, çıktının en-boy oranında çizilir: sahne değişince
// kendiliğinden tazelenir, render'ı bekletmez. Geçmiş, saklanan viewport görüntülerini ve biten son
// render'ları tutar ve kullanıcı klasörüne yazar (render_history.h): program kapanıp açılınca durur. Seçilen
// görüntü canlı görüntüyle ya da bir başkasıyla sürüklenen bir çizgiyle, istenirse dördü birden kesişen iki
// çizgiyle karşılaştırılır (Corona ve V-Ray'in kare penceresi gibi).
#include "app/application.h"
#include "app/ui_common.h"
#include "core/color/transfer.h"
#include "core/platform/path.h"
#include "core/image/image_io.h"
#include "ui/file_dialog.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace photon {

namespace {

constexpr const char* kPayloadShot = "PHOTON_SHOT";

uint64_t hashBytes(uint64_t h, const void* data, size_t n) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

/// HDR → ekran pikselleri (görüntüleyici, ton eğrisi, düz alfa). Uzun kenar @p maxSide'ı aşmaz.
std::vector<uint8_t> encodeForScreen(const Image& hdr, const Image* alpha, const ImagerSettings& imager, ToneMapOperator tmo,
                                     float ev, int maxSide, int& w, int& h) {
    const float s = std::min(1.0f, static_cast<float>(maxSide) / static_cast<float>(std::max(hdr.width(), hdr.height())));
    w = std::max(1, static_cast<int>(std::lround(static_cast<float>(hdr.width()) * s)));
    h = std::max(1, static_cast<int>(std::lround(static_cast<float>(hdr.height()) * s)));
    Image im = s < 1.0f ? cropDownsample(hdr, w, h) : hdr;
    Image al;
    if (alpha && alpha->width() == hdr.width() && alpha->height() == hdr.height()) al = s < 1.0f ? cropDownsample(*alpha, w, h) : *alpha;
    if (!imager.isIdentity()) applyImager(im, imager, ev);
    std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            Color3f c = im.getPixel(x, y);
            float a = 1.0f;
            if (al.width() > 0) {
                a = std::clamp(al.getPixel(x, y).r, 0.0f, 1.0f);
                c = a > 1e-4f ? c / a : Color3f::black();
            }
            const Color3f d = toneMap(c, tmo, ev);
            uint8_t* p = &px[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4];
            p[0] = quantizeUnorm8(d.r);
            p[1] = quantizeUnorm8(d.g);
            p[2] = quantizeUnorm8(d.b);
            p[3] = quantizeUnorm8(a);
        }
    return px;
}

std::string sizeAndSamples(int w, int h, int spp, double seconds) {
    return std::to_string(w) + " × " + std::to_string(h) + "  ·  " + std::to_string(spp) + " örnek  ·  " + ui::formatDuration(seconds);
}

/// Koyu yuvarlak zemin üstünde kısa yazı (kart numarası, A / B).
void tag(ImDrawList* dl, const ImVec2& at, const char* text, ImU32 bg, ImU32 fg) {
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const float w = std::max(ts.x + 8.0f, ts.y + 2.0f);
    dl->AddRectFilled(at, ImVec2(at.x + w, at.y + ts.y + 2.0f), bg, 5.0f);
    dl->AddText(ImVec2(at.x + (w - ts.x) * 0.5f, at.y + 1.0f), fg, text);
}

} // namespace

void Application::touchDocument() {
    ++m_docRev;
    m_docChangedAt = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
}

// ── Çekimler ─────────────────────────────────────────────────────────────

void Application::storeShot(int index) {
    auto& shots = m_s.savedCameras;
    OrbitCamera cam = m_s.camera;
    cam.turntable = false;
    if (index >= 0 && index < static_cast<int>(shots.size())) {
        shots[static_cast<size_t>(index)].cam = cam;
        setStatus("Çekim güncellendi: " + shots[static_cast<size_t>(index)].name);
    } else {
        std::string name;
        for (size_t n = shots.size() + 1;; ++n) {
            name = "Çekim " + std::to_string(n);
            if (std::none_of(shots.begin(), shots.end(), [&](const auto& s) { return s.name == name; })) break;
        }
        shots.push_back({name, cam, nullptr, 0});
        index = static_cast<int>(shots.size()) - 1;
        if (shots.size() == 1) m_s.showShots = true; // ilk çekimde şerit açılır: nereye kaydedildiği görünsün
        setStatus("Çekim eklendi: " + name);
    }
    m_s.shotRenderPick.resize(shots.size(), 1);
    m_s.activeShot = index;
    m_s.documentDirty = true;
}

void Application::recallShot(int index) {
    if (index < 0 || index >= static_cast<int>(m_s.savedCameras.size())) return;
    const AppState::SavedCamera& s = m_s.savedCameras[static_cast<size_t>(index)];
    m_s.camera = s.cam;
    m_s.camera.turntable = false;
    m_s.animPlaying = false;
    m_s.activeShot = index;
    setStatus("Çekim: " + s.name);
}

void Application::deleteShot(int index) {
    auto& shots = m_s.savedCameras;
    if (index < 0 || index >= static_cast<int>(shots.size())) return;
    setStatus("Çekim silindi: " + shots[static_cast<size_t>(index)].name);
    shots.erase(shots.begin() + index);
    if (index < static_cast<int>(m_s.shotRenderPick.size())) m_s.shotRenderPick.erase(m_s.shotRenderPick.begin() + index);
    if (m_s.activeShot == index) m_s.activeShot = -1;
    else if (m_s.activeShot > index) --m_s.activeShot;
    m_s.documentDirty = true;
}

void Application::renderShotThumb() {
    // Düzenleme sürerken bekle: her fare hareketinde bütün küçük resimler yeniden çizilmesin.
    if (!m_s.showShots || m_s.shotsTab != 0 || m_modeBlend > 0.0f || ImGui::IsAnyMouseDown() ||
        ImGui::GetTime() - m_docChangedAt < 0.35)
        return;
    const float aspect = std::clamp(static_cast<float>(m_s.output.width) / static_cast<float>(std::max(1, m_s.output.height)), 0.5f, 2.4f);
    const float ev = m_s.settings.displayEV();
    uint64_t base = hashBytes(1469598103934665603ull, &m_docRev, sizeof(m_docRev));
    base = hashBytes(base, &aspect, sizeof(aspect));
    base = hashBytes(base, &ev, sizeof(ev));
    base = hashBytes(base, &m_s.settings.tmo, sizeof(m_s.settings.tmo));
    base = hashBytes(base, &m_s.imager, sizeof(m_s.imager));
    for (AppState::SavedCamera& s : m_s.savedCameras) {
        const uint64_t key = hashBytes(base, &s.cam, sizeof(s.cam));
        if (s.thumb && s.thumbKey == key) continue;
        const int h = 216, w = static_cast<int>(std::lround(static_cast<float>(h) * aspect));
        const unsigned int tex = renderRaster(s.cam, w, h, ViewMode::Realtime, false, false);
        s.thumbKey = key;
        if (!tex) return;
        int tw = 0, th = 0;
        std::vector<uint8_t> px = readTexture(tex, tw, th, true);
        for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
        if (!s.thumb) s.thumb = std::make_shared<GlTexture>();
        s.thumb->upload(px.data(), tw, th);
        return; // kare başına bir tane
    }
}

void Application::drawShots() {
    m_shotWidgets.clear();
    if (!m_s.showShots || !m_shotsDocked) return; // ilk açılışta önce yeri hazırlanır (drawDockspace)
    ImGui::SetNextWindowSize(ImVec2(920, 190), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(ICON_FILM "  Çekimler ve geçmiş###shots", &m_s.showShots, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    auto remember = [&](const std::string& id) {
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        m_shotWidgets.emplace_back(id, ImVec4(a.x, a.y, b.x, b.y));
    };
    const ui::Palette& pal = ui::palette();

    // ── Sol sütun: sekme ve eylemler ──
    const float side = 176.0f;
    ImGui::BeginGroup();
    const char* tabs[] = {"Çekimler", "Geçmiş"};
    ui::Segmented("shotstab", &m_s.shotsTab, tabs, 2, side);
    if (m_s.shotsTab == 0) {
        if (ui::PrimaryButton(ICON_PLUS "  Görünümü ekle", ImVec2(side, 0))) storeShot(-1);
        remember("add");
        ui::Tooltip("Şu anki kamerayı yeni çekim olarak saklar (Ctrl+1 … Ctrl+9: o sıraya yazar)");
        ImGui::BeginDisabled(m_s.savedCameras.empty());
        if (ui::GhostButton(ICON_CLAPPERBOARD "  Hepsini render et…", ImVec2(side, 0))) {
            m_s.renderShots = true;
            m_s.showRenderDialog = true;
        }
        ImGui::EndDisabled();
    } else {
        if (ui::PrimaryButton(ICON_IMAGE_PLUS "  Görüntüyü sakla", ImVec2(side, 0))) takeSnapshot();
        remember("snap");
        ui::Tooltip("Viewport'taki görüntüyü geçmişe ekler (K). Biten son render'lar kendiliğinden eklenir");
        ImGui::BeginDisabled(m_s.snapshots.empty());
        if (ui::GhostButton(m_s.compare.on ? ICON_X "  Karşılaştırmayı kapat" : ICON_COLUMNS_2 "  Karşılaştır (X)", ImVec2(side, 0)))
            toggleCompare();
        ImGui::EndDisabled();
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, 12);

    // ── Kartlar: yatay kayan şerit (tekerlek yana kaydırır) ──
    if (ImGui::BeginChild("cards", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        if (ImGui::IsWindowHovered() && ImGui::GetIO().MouseWheel != 0.0f)
            ImGui::SetScrollX(ImGui::GetScrollX() - ImGui::GetIO().MouseWheel * 90.0f);
        const float cardH = std::clamp(ImGui::GetContentRegionAvail().y - ImGui::GetTextLineHeight() - ImGui::GetStyle().ScrollbarSize - 8.0f,
                                       44.0f, 220.0f);
        if (m_s.shotsTab == 1) {
            drawSnapshotCards(cardH);
        } else if (m_s.savedCameras.empty()) {
            ui::Hint("Beğendiğiniz açıyı bulup \"Görünümü ekle\" deyin. Çekimler projeyle saklanır; tıklayınca o açıya "
                     "geçilir (Shift+1 … Shift+9), hepsi sırayla render edilebilir ve aralarında kamera turu yapılabilir.");
        } else {
            const float aspect = std::clamp(static_cast<float>(m_s.output.width) / static_cast<float>(std::max(1, m_s.output.height)), 0.5f, 2.4f);
            const ImVec2 card(cardH * aspect, cardH);
            int remove = -1, from = -1, to = -1;
            for (int i = 0; i < static_cast<int>(m_s.savedCameras.size()); ++i) {
                AppState::SavedCamera& s = m_s.savedCameras[static_cast<size_t>(i)];
                if (i) ImGui::SameLine(0, 8);
                ImGui::PushID(i);
                const ImVec2 at = ImGui::GetCursorScreenPos();
                const bool active = i == m_s.activeShot;
                if (ui::ThumbCard("shot", s.thumb ? s.thumb->id : 0, s.name.c_str(), card, active, pal.bg3)) recallShot(i);
                remember("shot:" + std::to_string(i));
                if (ImGui::BeginDragDropSource()) {
                    ImGui::SetDragDropPayload(kPayloadShot, &i, sizeof(i));
                    ImGui::TextUnformatted(s.name.c_str());
                    ImGui::EndDragDropSource();
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadShot)) {
                        from = *static_cast<const int*>(p->Data);
                        to = i;
                    }
                    ImGui::EndDragDropTarget();
                }
                if (ImGui::BeginPopupContextItem("shotctx")) {
                    ImGui::SetNextItemWidth(200.0f);
                    if (ImGui::InputText("##shotname", &s.name)) m_s.documentDirty = true;
                    ImGui::Separator();
                    if (ImGui::MenuItem(ICON_REFRESH_CW "  Şu anki görünümle güncelle")) storeShot(i);
                    if (ImGui::MenuItem(ICON_COPY "  Çoğalt")) {
                        AppState::SavedCamera copy{s.name + " kopya", s.cam, nullptr, 0};
                        m_s.savedCameras.insert(m_s.savedCameras.begin() + i + 1, std::move(copy));
                        m_s.shotRenderPick.resize(m_s.savedCameras.size(), 1);
                        m_s.documentDirty = true;
                        ImGui::EndPopup();
                        ImGui::PopID();
                        break; // liste değişti: kalan kartlar sonraki karede
                    }
                    if (ImGui::MenuItem(ICON_CLAPPERBOARD "  Yalnız bunu render et", nullptr, false, !batchActive() && !m_s.finalJob.active)) {
                        m_s.showRenderDialog = true;
                        startBatch({}, {i});
                    }
                    ImGui::Separator();
                    if (ImGui::MenuItem(ICON_TRASH_2 "  Sil")) remove = i;
                    ImGui::EndPopup();
                }
                char tip[160];
                if (i < 9) std::snprintf(tip, sizeof(tip), "Bu açıya geç (Shift+%d)\nSağ tık: ad, güncelle, render, sil\nSürükle: sırala", i + 1);
                else std::snprintf(tip, sizeof(tip), "Bu açıya geç\nSağ tık: ad, güncelle, render, sil\nSürükle: sırala");
                ui::Tooltip(tip);
                if (i < 9) {
                    const char number[2] = {static_cast<char>('1' + i), 0};
                    tag(ImGui::GetWindowDrawList(), ImVec2(at.x + 5.0f, at.y + 5.0f), number, IM_COL32(0, 0, 0, 150), IM_COL32(255, 255, 255, 230));
                }
                ImGui::PopID();
            }
            if (remove >= 0) deleteShot(remove);
            if (from >= 0 && from != to) {
                auto& v = m_s.savedCameras;
                m_s.shotRenderPick.resize(v.size(), 1);
                auto moveItem = [&](auto& list) {
                    auto item = std::move(list[static_cast<size_t>(from)]);
                    list.erase(list.begin() + from);
                    list.insert(list.begin() + to, std::move(item));
                };
                moveItem(v);
                moveItem(m_s.shotRenderPick);
                // Seçili çekim taşınanla birlikte ya da kayan komşularla yer değiştirir.
                int& act = m_s.activeShot;
                if (act == from) act = to;
                else if (from < act && act <= to) --act;
                else if (to <= act && act < from) ++act;
                m_s.documentDirty = true;
            }
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// ── Görüntü geçmişi ──────────────────────────────────────────────────────

AppState::Snapshot* Application::findSnapshot(int id) {
    for (AppState::Snapshot& s : m_s.snapshots)
        if (s.id == id) return &s;
    return nullptr;
}

bool Application::inCompare(int id) const {
    const AppState::Compare& c = m_s.compare;
    return c.on && (id == c.a || id == c.b || (c.quad && (id == c.c || id == c.d)));
}

void Application::addSnapshot(const std::string& name, const std::string& info, std::vector<uint8_t> px, int w, int h, const OrbitCamera& cam, bool final) {
    AppState::Snapshot s;
    s.id = m_s.nextSnapshotId++;
    s.name = name;
    for (int n = 1; s.name.empty(); ++n) {
        const std::string candidate = "Görüntü " + std::to_string(n);
        if (std::none_of(m_s.snapshots.begin(), m_s.snapshots.end(), [&](const AppState::Snapshot& o) { return o.name == candidate; })) s.name = candidate;
    }
    s.info = info;
    s.tex = makeTexture(px, w, h);
    int tw = 0, th = 0;
    const std::vector<uint8_t> small = RenderHistory::thumbnail(px, w, h, tw, th);
    s.thumb = makeTexture(small, tw, th);
    s.cam = cam;
    s.final = final;
    const int id = s.id;
    HistoryEntry e;
    e.id = m_history.newId();
    e.name = s.name;
    e.info = s.info;
    e.project = m_s.projectPath.empty() ? std::string() : ui::fileName(m_s.projectPath);
    e.final = final;
    e.camera = cameraJson(cam);
    m_s.snapshots.insert(m_s.snapshots.begin(), std::move(s));
    // En eskiler düşer (diskten de); karşılaştırılanlar kalır.
    while (m_s.snapshots.size() > RenderHistory::kMaxEntries) {
        auto it = std::find_if(m_s.snapshots.rbegin(), m_s.snapshots.rend(), [&](const AppState::Snapshot& o) { return !inCompare(o.id); });
        if (it == m_s.snapshots.rend()) break;
        m_s.snapshots.erase(std::next(it).base());
    }
    if (!m_historyOnDisk) return;
    runAsync("Geçmişe yazılıyor…", [this, e, id, w, h, px = std::move(px)]() -> std::function<void()> {
        const bool ok = m_history.save(e, px, w, h);
        return [this, e, id, ok] {
            const auto it = std::find_if(m_s.snapshots.begin(), m_s.snapshots.end(), [&](const AppState::Snapshot& o) { return o.id == id; });
            if (it == m_s.snapshots.end()) { // yazılırken silindi
                m_history.remove(e.id);
            } else if (ok) {
                it->disk = e;
                if (it->name != e.name) saveSnapshotName(*it); // yazılırken adı değişti
            } else {
                setStatus("Görüntü geçmiş klasörüne yazılamadı; program kapanınca silinecek", true);
            }
        };
    });
}

void Application::loadHistory() {
    if (!m_historyOnDisk) return;
    runAsync("Geçmiş okunuyor…", [this]() -> std::function<void()> {
        struct Item { HistoryEntry e; std::vector<uint8_t> px; int w = 0, h = 0; };
        auto items = std::make_shared<std::vector<Item>>();
        for (HistoryEntry& e : m_history.list()) {
            Item it;
            if (!loadRGBA8(m_history.thumbPath(e.id), it.px, it.w, it.h)) continue;
            it.e = std::move(e);
            items->push_back(std::move(it));
        }
        return [this, items] {
            for (Item& it : *items) {
                AppState::Snapshot s;
                s.id = m_s.nextSnapshotId++;
                s.name = it.e.name;
                s.info = it.e.info;
                s.final = it.e.final;
                s.thumb = makeTexture(it.px, it.w, it.h);
                try {
                    if (it.e.camera.is_object()) readCamera(it.e.camera, s.cam);
                } catch (const nlohmann::json::exception&) {
                    s.cam = m_s.camera;
                }
                s.disk = std::move(it.e);
                m_s.snapshots.push_back(std::move(s));
            }
        };
    });
}

const TexturePtr& Application::snapshotTexture(AppState::Snapshot& s) {
    if (s.tex) return s.tex;
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (!s.disk.id.empty() && loadRGBA8(m_history.imagePath(s.disk.id), px, w, h)) s.tex = makeTexture(px, w, h);
    else s.tex = s.thumb; // dosya elle silinmiş: küçük resimle idare et
    return s.tex;
}

void Application::saveSnapshotName(AppState::Snapshot& s) {
    s.disk.name = s.name;
    if (!s.disk.id.empty()) m_history.writeInfo(s.disk);
}

void Application::removeSnapshots(const std::vector<int>& ids) {
    std::erase_if(m_s.snapshots, [&](const AppState::Snapshot& s) {
        if (std::find(ids.begin(), ids.end(), s.id) == ids.end()) return false;
        if (!s.disk.id.empty()) m_history.remove(s.disk.id);
        return true;
    });
}

void Application::takeSnapshot() {
    const ViewportStats st = m_s.viewport.stats();
    const OrbitCamera cam = m_s.camera;
    const std::string done = "Görüntü saklandı. X ile canlı görüntüyle karşılaştırın";
    if (isRasterMode(m_s.viewMode)) {
        if (!m_rasterTex) return;
        int w = 0, h = 0;
        std::vector<uint8_t> px = readTexture(m_rasterTex, w, h, true);
        if (px.empty()) return;
        for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
        addSnapshot({}, std::string(viewModeName(m_s.viewMode)) + "  ·  " + std::to_string(w) + " × " + std::to_string(h),
                    std::move(px), w, h, cam, false);
        setStatus(done);
        return;
    }
    std::shared_ptr<const Image> hdr, alpha;
    m_s.viewport.lastImages(hdr, alpha);
    if (!hdr || hdr->width() <= 0) {
        setStatus("Henüz saklanacak görüntü yok", true);
        return;
    }
    if (m_s.environment.background.mode != Background::Mode::Transparent) alpha.reset();
    const std::string info = sizeAndSamples(hdr->width(), hdr->height(), st.spp, st.seconds);
    const ImagerSettings imager = m_s.imager;
    const ToneMapOperator tmo = m_s.settings.tmo;
    const float ev = m_s.settings.displayEV();
    runAsync("Görüntü saklanıyor…", [=, this]() -> std::function<void()> {
        int w = 0, h = 0;
        std::vector<uint8_t> px = encodeForScreen(*hdr, alpha.get(), imager, tmo, ev, 1920, w, h);
        return [this, px = std::move(px), w, h, info, cam, done] {
            addSnapshot({}, info, px, w, h, cam, false);
            setStatus(done);
        };
    });
}

void Application::tickFinalSnapshot() {
    // Karşılaştırılmayan görüntülerin tam boyu bellekte durmaz; dosyası varsa gerekince yine okunur.
    for (AppState::Snapshot& s : m_s.snapshots)
        if (s.tex && !s.disk.id.empty() && !inCompare(s.id)) s.tex.reset();
    FinalRenderJob& job = m_s.finalJob;
    if (!m_finalPending || job.active) return;
    const FinalPending f = std::move(*m_finalPending);
    m_finalPending.reset();
    std::shared_ptr<const Image> shown, alpha;
    std::string info;
    {
        std::lock_guard<std::mutex> lk(job.mutex);
        if (!job.succeeded || !job.preview) return;
        shown = job.preview;
        alpha = job.previewAlpha;
        info = sizeAndSamples(shown->width(), shown->height(), job.spp.load(), job.seconds);
    }
    runAsync("Render geçmişe ekleniyor…", [=, this]() -> std::function<void()> {
        int w = 0, h = 0;
        // Görüntüleyici render sırasında uygulandı: burada yalnız ton eğrisi.
        std::vector<uint8_t> px = encodeForScreen(*shown, alpha.get(), ImagerSettings{}, f.tmo, f.ev, 1920, w, h);
        return [this, px = std::move(px), w, h, info, f] { addSnapshot(f.name, info, px, w, h, f.cam, true); };
    });
}

void Application::drawSnapshotCards(float height) {
    const ui::Palette& pal = ui::palette();
    if (m_s.snapshots.empty()) {
        ui::Hint("K ile viewport'taki görüntüyü saklayın, bir şeyi değiştirin, X ile ikisini yan yana karşılaştırın. Biten son "
                 "render'lar buraya kendiliğinden eklenir. Son 60 görüntü program kapanınca da durur.");
        return;
    }
    std::vector<int> remove;
    AppState::Compare& cmp = m_s.compare;
    for (size_t i = 0; i < m_s.snapshots.size(); ++i) {
        AppState::Snapshot& s = m_s.snapshots[i];
        if (i) ImGui::SameLine(0, 8);
        ImGui::PushID(s.id);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float w = height * std::clamp(static_cast<float>(s.thumb->w) / static_cast<float>(std::max(1, s.thumb->h)), 0.5f, 2.4f);
        const char* side = !inCompare(s.id) ? nullptr : cmp.a == s.id ? "A" : cmp.b == s.id ? "B" : cmp.c == s.id ? "C" : "D";
        if (ui::ThumbCard("snap", s.thumb->id, s.name.c_str(), ImVec2(w, height), side != nullptr, pal.bg3)) {
            for (int* other : {&cmp.b, &cmp.c, &cmp.d})
                if (*other == s.id) *other = 0;
            cmp.a = s.id;
            cmp.on = true;
        }
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        m_shotWidgets.emplace_back("snap:" + std::to_string(i), ImVec4(a.x, a.y, b.x, b.y));
        if (ImGui::BeginPopupContextItem("snapctx")) {
            ImGui::SetNextItemWidth(220.0f);
            ImGui::InputText("##snapname", &s.name);
            if (ImGui::IsItemDeactivatedAfterEdit()) saveSnapshotName(s);
            ImGui::TextColored(pal.textDim, "%s", s.info.c_str());
            if (!s.disk.project.empty()) ImGui::TextColored(pal.textDim, "Proje: %s", s.disk.project.c_str());
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_COLUMNS_2 "  Canlı görüntüyle karşılaştır")) {
                cmp.on = true;
                cmp.a = s.id;
                cmp.b = 0;
            }
            if (ImGui::MenuItem("      Karşılaştırmada B tarafına koy", nullptr, cmp.on && cmp.b == s.id, cmp.on && cmp.a != s.id)) cmp.b = s.id;
            if (cmp.on && cmp.quad && cmp.a != s.id) {
                if (ImGui::MenuItem("      C tarafına koy", nullptr, cmp.c == s.id)) cmp.c = s.id;
                if (ImGui::MenuItem("      D tarafına koy", nullptr, cmp.d == s.id)) cmp.d = s.id;
            }
            if (ImGui::MenuItem(ICON_CAMERA "  Kamerasına dön")) {
                m_s.camera = s.cam;
                m_s.camera.turntable = false;
            }
            if (ImGui::MenuItem(ICON_IMAGE_DOWN "  PNG olarak kaydet…")) {
                std::string path = s.name + ".png";
                FileDialogFilter f[] = {{"PNG", "*.png"}};
                if (showFileDialog(path, FileDialogMode::Save, "Görüntüyü kaydet", f, 1)) {
                    int tw = 0, th = 0;
                    const std::vector<uint8_t> px = readTexture(snapshotTexture(s)->id, tw, th, false);
                    const bool ok = saveRGBA8PNG(px.data(), tw, th, path, false);
                    setStatus(ok ? "Kaydedildi: " + path : "Kaydedilemedi: " + path, !ok);
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_TRASH_2 "  Sil")) remove.push_back(s.id);
            if (ImGui::BeginMenu("      Geçmişi temizle")) {
                if (ImGui::MenuItem(("Evet, " + std::to_string(m_s.snapshots.size()) + " görüntüyü de sil").c_str()))
                    for (const AppState::Snapshot& o : m_s.snapshots) remove.push_back(o.id);
                ImGui::EndMenu();
            }
            ImGui::EndPopup();
        }
        ui::Tooltip((s.info + "\nTık: karşılaştır.  Sağ tık: ad, kamera, kaydet, sil").c_str());
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (side) tag(dl, ImVec2(at.x + 5.0f, at.y + 5.0f), side, ui::col(pal.accent), ui::col(pal.onAccent));
        else if (s.final) tag(dl, ImVec2(at.x + 5.0f, at.y + 5.0f), ICON_CLAPPERBOARD, IM_COL32(0, 0, 0, 150), IM_COL32(255, 255, 255, 230));
        ImGui::PopID();
    }
    if (!remove.empty()) removeSnapshots(remove);
}

// ── A/B karşılaştırma ────────────────────────────────────────────────────

void Application::toggleCompare() {
    AppState::Compare& c = m_s.compare;
    if (c.on) {
        c.on = false;
        return;
    }
    if (m_s.snapshots.empty()) {
        setStatus("Karşılaştırmak için önce bir görüntü saklayın (K)", true);
        return;
    }
    if (!findSnapshot(c.a)) c.a = m_s.snapshots.front().id;
    if (c.b == c.a || !findSnapshot(c.b)) c.b = 0;
    c.on = true;
}

void Application::setCompareQuad(bool quad) {
    AppState::Compare& c = m_s.compare;
    c.quad = quad;
    if (!quad) return;
    // Boş köşeler: canlı görüntü sağ altta kalır, ötekiler en yeni görüntülerle dolar.
    std::vector<int> next;
    for (const AppState::Snapshot& s : m_s.snapshots)
        if (s.id != c.a && s.id != c.b) next.push_back(s.id);
    size_t i = 0;
    for (int* slot : {&c.b, &c.c})
        if (!findSnapshot(*slot) || *slot == c.a || (slot == &c.c && *slot == c.b)) *slot = i < next.size() ? next[i++] : 0;
    if (!findSnapshot(c.d) || c.d == c.a || c.d == c.b || c.d == c.c) c.d = 0;
}

void Application::drawCompareImages(const ImVec2& origin, const ImVec2& size) {
    AppState::Compare& c = m_s.compare;
    if (!c.on) return;
    AppState::Snapshot* a = findSnapshot(c.a);
    if (!a) { // silinmiş
        c.on = false;
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    const ImVec2 at(origin.x + size.x * c.split, origin.y + size.y * (c.quad ? c.splitY : c.split));
    auto draw = [&](AppState::Snapshot& s, const ImVec2& c0, const ImVec2& c1) {
        const TexturePtr& tex = snapshotTexture(s);
        // Kamera dikey görüş açısını korur: yükseklikler ortak, genişlik görüntünün oranından gelir.
        const float w = size.y * static_cast<float>(tex->w) / static_cast<float>(std::max(1, tex->h));
        const ImVec2 p0(origin.x + (size.x - w) * 0.5f, origin.y), p1(p0.x + w, end.y);
        dl->PushClipRect(c0, c1, true);
        dl->AddRectFilled(c0, c1, ui::col(ui::palette().bg0));
        if (m_checkerTex)
            dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(m_checkerTex)), p0, p1, ImVec2(0, 0), ImVec2(w / 16.0f, size.y / 16.0f));
        dl->AddImage(tex->im(), p0, p1);
        dl->PopClipRect();
    };
    if (c.quad) {
        draw(*a, origin, at);
        if (AppState::Snapshot* s = findSnapshot(c.b)) draw(*s, ImVec2(at.x, origin.y), ImVec2(end.x, at.y));
        if (AppState::Snapshot* s = findSnapshot(c.c)) draw(*s, ImVec2(origin.x, at.y), ImVec2(at.x, end.y));
        if (AppState::Snapshot* s = findSnapshot(c.d)) draw(*s, at, end);
        return;
    }
    draw(*a, origin, c.horizontal ? ImVec2(end.x, at.y) : ImVec2(at.x, end.y));
    if (AppState::Snapshot* b = findSnapshot(c.b))
        draw(*b, c.horizontal ? ImVec2(origin.x, at.y) : ImVec2(at.x, origin.y), end);
}

void Application::drawCompareControls(const ImVec2& origin, const ImVec2& size) {
    AppState::Compare& c = m_s.compare;
    if (!c.on) return;
    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);

    // Bölme çizgileri: tutulan şerit çizgiden geniş. Dörtlü düzende iki çizgi ve kesiştikleri düğme.
    const float grab = 7.0f, knob = 11.0f;
    const ImVec2 at(origin.x + size.x * c.split, origin.y + size.y * (c.quad ? c.splitY : c.split));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float mx = std::clamp((mouse.x - origin.x) / size.x, 0.02f, 0.98f), my = std::clamp((mouse.y - origin.y) / size.y, 0.02f, 0.98f);
    const bool vertical = c.quad || !c.horizontal, horizontal = c.quad || c.horizontal;
    bool hotX = false, hotY = false;
    if (c.quad) {
        ImGui::SetCursorScreenPos(ImVec2(at.x - knob, at.y - knob));
        ImGui::InvisibleButton("##splitxy", ImVec2(knob * 2.0f, knob * 2.0f));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            hotX = hotY = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        if (ImGui::IsItemActive()) c.split = mx, c.splitY = my;
    }
    if (vertical) {
        ImGui::SetCursorScreenPos(ImVec2(at.x - grab, origin.y));
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##split", ImVec2(grab * 2.0f, size.y));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            hotX = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        }
        if (ImGui::IsItemActive()) c.split = mx;
    }
    if (horizontal) {
        ImGui::SetCursorScreenPos(ImVec2(origin.x, at.y - grab));
        ImGui::SetNextItemAllowOverlap();
        ImGui::InvisibleButton("##splith", ImVec2(size.x, grab * 2.0f));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            hotY = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        }
        if (ImGui::IsItemActive()) (c.quad ? c.splitY : c.split) = my;
    }
    const auto drawLine = [&](const ImVec2& l0, const ImVec2& l1, bool hot) {
        dl->AddLine(l0, l1, IM_COL32(0, 0, 0, 110), 4.0f);
        dl->AddLine(l0, l1, hot ? ui::col(pal.accent) : IM_COL32(255, 255, 255, 230), 1.5f);
    };
    if (vertical) drawLine(ImVec2(at.x, origin.y), ImVec2(at.x, end.y), hotX);
    if (horizontal) drawLine(ImVec2(origin.x, at.y), ImVec2(end.x, at.y), hotY);
    const ImVec2 mid = c.quad ? at : c.horizontal ? ImVec2(origin.x + size.x * 0.5f, at.y) : ImVec2(at.x, origin.y + size.y * 0.5f);
    dl->AddCircleFilled(mid, 9.0f, hotX || hotY ? ui::col(pal.accent) : IM_COL32(255, 255, 255, 235), 24);
    const float fh = ImGui::GetFontSize();
    const ImU32 fg = ui::col(pal.onAccent), bg = ui::col(pal.accent);
    if (c.quad) {
        tag(dl, ImVec2(mid.x - fh - 20.0f, mid.y - fh - 16.0f), "A", bg, fg);
        tag(dl, ImVec2(mid.x + 14.0f, mid.y - fh - 16.0f), "B", bg, fg);
        tag(dl, ImVec2(mid.x - fh - 20.0f, mid.y + 13.0f), "C", bg, fg);
        tag(dl, ImVec2(mid.x + 14.0f, mid.y + 13.0f), "D", bg, fg);
    } else {
        tag(dl, c.horizontal ? ImVec2(mid.x - 8.0f, mid.y - fh - 16.0f) : ImVec2(mid.x - fh - 20.0f, mid.y - fh * 0.5f - 1.0f), "A", bg, fg);
        tag(dl, c.horizontal ? ImVec2(mid.x - 8.0f, mid.y + 13.0f) : ImVec2(mid.x + 14.0f, mid.y - fh * 0.5f - 1.0f), "B", bg, fg);
    }

    // Seçim çubuğu: taraflar | yön ya da dörtlü düzen | kapat (araç çubuğunun altında, ortada).
    const float btn = ImGui::GetFrameHeight();
    const float sides = c.quad ? 4.0f : 2.0f, letter = ImGui::CalcTextSize("D").x + 12.0f, buttons = c.quad ? 2.0f : 3.0f;
    const float left = std::max(origin.x + 6.0f, m_toolStripRight + 8.0f), room = end.x - 10.0f - left;
    const float combo = std::clamp((room - 14.0f - buttons * (btn + 6.0f)) / sides - letter, 56.0f, 190.0f);
    const float barW = (combo + letter) * sides + buttons * (btn + 6.0f) + 14.0f;
    const ImVec2 p(std::max(left, std::min(origin.x + (size.x - barW) * 0.5f, end.x - 10.0f - barW)), origin.y + 58.0f);
    dl->AddRectFilled(p, ImVec2(p.x + barW, p.y + btn + 10.0f), ui::col(pal.bg1, 0.94f), 8.0f);
    dl->AddRect(p, ImVec2(p.x + barW, p.y + btn + 10.0f), ui::col(pal.border), 8.0f);
    ImGui::SetCursorScreenPos(ImVec2(p.x + 10.0f, p.y + 5.0f));
    ImGui::BeginGroup();
    auto side = [&](const char* id, int& value, bool live) {
        const AppState::Snapshot* cur = findSnapshot(value);
        ImGui::SetNextItemWidth(combo);
        if (ImGui::BeginCombo(id, cur ? cur->name.c_str() : "Canlı görüntü")) {
            if (live && ImGui::Selectable("Canlı görüntü", !cur)) value = 0;
            for (const AppState::Snapshot& s : m_s.snapshots) {
                ImGui::PushID(s.id);
                if (ImGui::Selectable(s.name.c_str(), s.id == value)) value = s.id;
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", s.info.c_str());
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    };
    const auto slot = [&](const char* name, const char* id, int& value, bool live) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.accent, "%s", name);
        ImGui::SameLine(0, 6);
        side(id, value, live);
        ImGui::SameLine(0, 6);
    };
    slot("A", "##cmpa", c.a, false);
    slot("B", "##cmpb", c.b, true);
    if (c.quad) {
        slot("C", "##cmpc", c.c, true);
        slot("D", "##cmpd", c.d, true);
    } else {
        if (ui::IconButton(ICON_ROTATE_CW, c.horizontal ? "Çizgiyi dikey yap" : "Çizgiyi yatay yap", false, btn)) c.horizontal = !c.horizontal;
        ImGui::SameLine(0, 6);
    }
    if (ui::IconButton(ICON_LAYOUT_GRID, c.quad ? "İki görüntüye dön" : "Dört görüntüyü birden karşılaştır", c.quad, btn)) setCompareQuad(!c.quad);
    m_viewWidgets.emplace_back("quad", ImVec2((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f));
    ImGui::SameLine(0, 6);
    if (ui::IconButton(ICON_X, "Karşılaştırmayı kapat (X ya da Esc)", false, btn)) c.on = false;
    ImGui::EndGroup();
}

} // namespace photon
