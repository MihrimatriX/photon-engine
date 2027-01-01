// ui_material_maps.cpp — Kullanıcının kendi haritaları: büyük küçük resimli yuva satırları, Gezgin'den bırakılan
// dosyaların doğru yuvaya gitmesi, haritalardan yeni malzeme ve adından tanınmayan haritayı sorma.
#include "app/application.h"
#include "app/ui_common.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "materials/disney.h"
#include "scene/model_import.h"
#include "ui/drag_drop.h"
#include "ui/file_dialog.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <filesystem>

namespace photon {

namespace {

constexpr const char* kNewName = "Yeni malzeme";

bool inside(const ImVec4& r, const ImVec2& p) { return p.x >= r.x && p.y >= r.y && p.x < r.z && p.y < r.w; }

/// Tek dosyada birden çok görev taşıyan harita (ORM, MaskMap…).
bool isPacked(TextureRole r) {
    using R = TextureRole;
    return r == R::ORM || r == R::RMA || r == R::MRA || r == R::MetallicSmoothness || r == R::MaskMap || r == R::SpecularSmoothness;
}

/// Seçilen tek dosyanın setindeki bütün haritalar (aynı klasörden); set yoksa kendisi.
std::vector<std::string> wholeSet(const std::string& file) {
    if (textureRoleFromName(file) == TextureRole::Unknown) return {file};
    const std::string udim = udimPatternOf(file), own = udim.empty() ? file : udim;
    for (const TextureSet& set : recognizeTextureSets(imagesInFolder(pathToUtf8(pathFromUtf8(file).parent_path())))) {
        if (std::none_of(set.files.begin(), set.files.end(), [&](const TextureSetFile& f) { return ui::fileName(f.path) == ui::fileName(own); })) continue;
        std::vector<std::string> out;
        for (const TextureSetFile& f : set.files)
            if (f.role != TextureRole::Unknown) out.push_back(f.path);
        return out;
    }
    return {file};
}

void dashedRect(ImDrawList* dl, const ImVec2& a, const ImVec2& b, ImU32 color, float dash, float thickness) {
    auto line = [&](ImVec2 p, const ImVec2& q) {
        const float len = std::max(std::abs(q.x - p.x), std::abs(q.y - p.y));
        const ImVec2 d((q.x - p.x) / len, (q.y - p.y) / len);
        for (float t = 0.0f; t < len; t += dash * 2.0f) {
            const float e = std::min(t + dash, len);
            dl->AddLine(ImVec2(p.x + d.x * t, p.y + d.y * t), ImVec2(p.x + d.x * e, p.y + d.y * e), color, thickness);
        }
    };
    line(a, ImVec2(b.x, a.y));
    line(ImVec2(b.x, a.y), b);
    line(b, ImVec2(a.x, b.y));
    line(ImVec2(a.x, b.y), a);
}

} // namespace

// ── Bırakılan dosyalar ───────────────────────────────────────────────────

void Application::onFileHover(const std::vector<std::string>& paths, float x, float y) {
    if (!m_fileHover.active) {
        m_fileHover.images = std::any_of(paths.begin(), paths.end(), [](const std::string& p) { return isImageFile(p) || std::filesystem::is_directory(pathFromUtf8(p)); });
        m_fileHover.models = paths.size() == 1 && isSupportedModelFile(paths.front());
        m_fileHover.count = static_cast<int>(paths.size());
    }
    m_fileHover.active = true;
    m_fileHover.at = ImVec2(x, y);
}

bool Application::overStudio(const ImVec2& at) const { return m_studio.open && inside(m_studio.rect, at); }

bool Application::takesMaps(const ImVec2& at) const { return overStudio(at) || mapTargetAt(at) || (m_matPanel.edit.mat && inside(m_matPanel.rect, at)); }

const Application::MapTarget* Application::mapTargetAt(const ImVec2& at) const {
    const bool studio = overStudio(at); // atölye öteki panellerin üstünde durur
    for (const MapTarget& t : m_mapTargets)
        if (t.edit.draft() == studio && inside(t.rect, at)) return &t;
    return nullptr;
}

void Application::beginMapFrame() {
    m_fileHover.slot = TextureSlot::Count;
    if (m_fileHover.active && m_fileHover.images)
        if (const MapTarget* t = mapTargetAt(m_fileHover.at)) m_fileHover.slot = t->slot, m_fileHover.draft = t->edit.draft();
    m_mapTargets.clear();
    m_matPanel = {};
}

void Application::addMapTarget(const MaterialEdit& e, TextureSlot slot, ImVec4 r) {
    const ImVec2 lo = ImGui::GetWindowPos(), hi(lo.x + ImGui::GetWindowWidth(), lo.y + ImGui::GetWindowHeight());
    r = ImVec4(std::max(r.x, lo.x), std::max(r.y, lo.y), std::min(r.z, hi.x), std::min(r.w, hi.y)); // kaydırılıp görünmeyen satır hedef değildir
    if (r.x >= r.z || r.y >= r.w) return;
    m_mapTargets.push_back({slot, r, e});
    if (!m_fileHover.active || m_fileHover.slot != slot || m_fileHover.draft != e.draft()) return;
    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(ImVec2(r.x - 4.0f, r.y - 4.0f), ImVec2(r.z + 4.0f, r.w + 4.0f), false);
    dl->AddRectFilled(ImVec2(r.x - 2.0f, r.y - 2.0f), ImVec2(r.z + 2.0f, r.w + 2.0f), ui::col(pal.accent, 0.16f), 8.0f);
    dl->AddRect(ImVec2(r.x - 2.0f, r.y - 2.0f), ImVec2(r.z + 2.0f, r.w + 2.0f), ui::col(pal.accent), 8.0f, 0, 2.0f);
    dl->PopClipRect();
}

bool Application::dropImages(const std::vector<std::string>& images, const ImVec2& at) {
    const std::vector<std::string> files = collapseUdim(images); // UDIM karoları tek haritadır
    if (files.size() > 1 && assignMaps(files).materials > 1) return false; // birden çok malzeme: doku setleri penceresi
    auto put = [&](const MaterialEdit& e, const MapTarget* t) {
        if (!std::dynamic_pointer_cast<DisneyMaterial>(e.mat)) {
            setStatus("Bu malzemenin harita yuvası yok (cam). Türünü Genel yüzey yapıp yeniden bırakın.", true);
        } else if (t && files.size() == 1) {
            addTexture(files.front());
            setMaterialMap(e, t->slot, files.front());
        } else {
            placeMaps(e, files);
        }
        return true;
    };
    const MapTarget* t = mapTargetAt(at);
    if (overStudio(at)) {
        if (m_studio.starting || !m_studio.mat) {
            openMapMaterial(files);
            return true;
        }
        const MaterialEdit draft{m_studio.mat, 0};
        const auto d = std::dynamic_pointer_cast<DisneyMaterial>(m_studio.mat);
        if (!d || !d->graph() || !m_graph.view) return put(draft, t);
        // Düğümlerde: her dosya yeni bir "Doku" düğümü.
        const ImVec4 c = m_graph.canvas;
        const float z = m_graph.zoom * m_s.dpiScale;
        const ImVec2 mid((c.x + c.z) * 0.5f, (c.y + c.w) * 0.5f), from = inside(c, at) ? at : mid;
        m_graph.pending = false;
        float dy = 0.0f;
        for (const std::string& f : files) {
            addTexture(f);
            addGraphNode(draft, d, "image", Vec2f((from.x - mid.x - m_graph.pan.x) / z, (from.y - mid.y - m_graph.pan.y) / z + dy), f);
            dy += 150.0f;
        }
        return true;
    }
    if (t) return put(t->edit, t);
    if (m_matPanel.edit.mat && inside(m_matPanel.rect, at)) return put(m_matPanel.edit, nullptr);
    if (files.size() < 2) return false;
    // Başka yere bırakılan set: haritalardan yeni malzeme. Bir parçanın üstüneyse parça da seçilir, "uygula" hazır olur.
    if (m_vpSize.x > 0.0f && inside(ImVec4(m_vpOrigin.x, m_vpOrigin.y, m_vpOrigin.x + m_vpSize.x, m_vpOrigin.y + m_vpSize.y), at))
        if (const uint64_t uid = pickAt((at.x - m_vpOrigin.x) / m_vpSize.x, (at.y - m_vpOrigin.y) / m_vpSize.y)) selectNode(uid);
    openMapMaterial(files);
    return true;
}

// ── Haritaları yerleştirme ───────────────────────────────────────────────

Application::MaterialEdit Application::liveTarget(const MaterialEdit& e, uint64_t session) {
    if (e.draft()) return m_studio.open && m_studio.session == session ? MaterialEdit{m_studio.mat, 0} : MaterialEdit{};
    if (materialAlive(e)) return e;
    const SceneNode* n = m_s.graph.findByUid(e.uid); // yükleme sürerken malzemenin yerine yenisi konmuş olabilir
    return n && n->material ? MaterialEdit{n->material, e.uid} : MaterialEdit{};
}

void Application::placeMaps(const MaterialEdit& e, const std::vector<std::string>& files) {
    if (files.empty() || !e.mat) return;
    for (const std::string& f : files) addTexture(f);
    const MaterialPreset current = MaterialLibrary::presetFromMaterial(*e.mat, "x");
    runAsync(files.size() == 1 ? "Harita yükleniyor: " + ui::textureLabel(files.front()) : std::to_string(files.size()) + " harita yükleniyor", [this, e, files, current, session = m_studio.session]() -> std::function<void()> {
        MapAssignment a = assignMaps(files);
        std::vector<UnplacedMaps::Item> ask;
        for (const std::string& path : a.unplaced) {
            // Adı bir şey söylemiyor: görüntüsü açıkça normal ya da renk haritasıysa ve yeri boşsa oraya; yoksa sorulur.
            std::vector<uint8_t> px;
            int w = 0, h = 0;
            TextureRole role = textureRoleFromName(path);
            const bool named = role != TextureRole::Unknown;
            if (!named && loadMapPixels(path, px, w, h)) role = guessTextureRole(px.data(), w, h);
            const bool free = !named && !a.set.find(role) && ((role == TextureRole::Normal && current.normalMap.empty()) || (role == TextureRole::BaseColor && current.albedoMap.empty()));
            if (free) a.set.files.push_back({path, role});
            else ask.push_back({path, slotForRole(role)});
        }
        if (const TextureSetFile* n = a.set.find(TextureRole::Normal); n && !a.set.normalFromName)
            if (const auto tiles = textureFiles(n->path); !tiles.empty())
                if (const auto img = loadImageLDR(tiles.front(), TextureEncoding::Linear)) a.set.normalDirectX = detectDirectXNormal(*img);
        // Görüntüler burada okunur; önbellekte kaldıkları için asıl malzemeyi kurmak anlıktır.
        const std::shared_ptr<Material> warm = MaterialLibrary::createMaterial(mergeTextureSet(current, a.set));
        return [this, e, a, ask, warm, session] {
            MaterialEdit target = liveTarget(e, session);
            if (!target.mat) return;
            const size_t n = a.set.files.size();
            if (n == 1 && !isPacked(a.set.files.front().role)) {
                setMaterialMap(target, slotForRole(a.set.files.front().role), a.set.files.front().path); // öteki ayarlara dokunmaz
            } else if (n > 0) {
                materialUndo(target);
                materialReplace(target, MaterialLibrary::createMaterial(mergeTextureSet(MaterialLibrary::presetFromMaterial(*target.mat, "x"), a.set)));
                if (!target.draft()) ensureUvsFor(target.mat.get());
                std::string where;
                for (const TextureSetFile& f : a.set.files) where += (where.empty() ? "" : ", ") + std::string(textureRoleName(f.role));
                setStatus(std::to_string(n) + " harita yerleşti: " + where);
            }
            if (target.draft() && (m_studio.info.name.empty() || m_studio.info.name == kNewName) && !a.set.name.empty()) {
                m_studio.info.name = a.set.name;
                m_studio.info.name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(m_studio.info.name[0])));
            }
            if (!ask.empty()) m_unplaced = {ask, target.draft() ? MaterialEdit{} : target, session, true};
        };
    });
}

void Application::openMapMaterial(const std::vector<std::string>& files) {
    if (keepDraft([this, files] { openMapMaterial(files); })) return;
    MaterialPreset p;
    p.name = kNewName;
    p.baseColor = Color3f(0.8f);
    p.roughness = 0.5f;
    openMaterialStudio(p, true);
    m_studio.dirty = false; // henüz bir şey yapılmadı
    if (!files.empty()) placeMaps({m_studio.mat, 0}, files.size() == 1 ? wholeSet(files.front()) : files);
}

std::vector<std::string> Application::chooseMaps(const char* title) {
    const FileDialogFilter f[] = {{"Haritalar", kImageFilePatterns}, {"Tüm dosyalar", "*.*"}};
    return showOpenFilesDialog(title, f, 2);
}

void Application::newMaterialFromMaps() {
    const std::vector<std::string> files = chooseMaps("Haritaları seçin (birden çok dosya seçebilirsiniz)");
    if (files.empty()) return;
    if (assignMaps(files).materials > 1) {
        openTextureSets(files);
        if (m_texSets.open) m_studio.open = m_studio.open && !m_studio.starting;
    } else {
        openMapMaterial(files);
    }
}

// ── Yuva satırı ──────────────────────────────────────────────────────────

void Application::drawMapSlot(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot, float size) {
    const ui::Palette& pal = ui::palette();
    const std::string path = textureSlotPath(*d, slot);
    const bool used = textureSlotUsed(*d, slot);
    ImGui::PushID(static_cast<int>(slot));
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size, a.y + size);
    std::string chosen;
    bool remove = false;
    if (ImGui::InvisibleButton("slot", ImVec2(size, size))) {
        if (used) {
            ImGui::OpenPopup("pick");
        } else if (std::vector<std::string> files = chooseMaps((std::string(textureSlotName(slot)) + " haritası").c_str()); files.size() == 1) {
            chosen = files.front();
        } else if (!files.empty()) {
            placeMaps(e, files);
        }
    }
    const bool hot = ImGui::IsItemHovered();
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    unsigned int tex = 0;
    if (!path.empty()) {
        m_s.thumbs.requestImage("tex:" + path, path);
        tex = m_s.thumbs.texture("tex:" + path);
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, ui::col(hot ? pal.bg3 : pal.bg2), 6.0f);
    if (tex) {
        dl->AddImageRounded(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 6.0f);
        dl->AddRect(a, b, ui::col(hot ? pal.text : pal.border), 6.0f);
    } else {
        const char* icon = used ? ICON_IMAGE : ICON_PLUS;
        const float px = ImGui::GetFontSize() * 1.25f;
        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(px, FLT_MAX, 0.0f, icon);
        dl->AddText(ImGui::GetFont(), px, ImVec2(a.x + (size - ts.x) * 0.5f, a.y + (size - ts.y) * 0.5f), ui::col(hot || used ? pal.text : pal.textFaint), icon);
        if (!used) dashedRect(dl, ImVec2(a.x + 0.5f, a.y + 0.5f), ImVec2(b.x - 0.5f, b.y - 0.5f), ui::col(hot ? pal.textDim : pal.border), 4.0f * m_s.dpiScale, 1.0f);
    }
    if (!path.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) { // yanlış yuvaya düşen harita ötekine sürüklenir
        ImGui::SetDragDropPayload(kPayloadTexture, path.c_str(), path.size() + 1);
        if (tex) ImGui::Image(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), ImVec2(72, 72));
        ImGui::TextUnformatted(ui::textureLabel(path).c_str());
        ImGui::EndDragDropSource();
    } else {
        ui::Tooltip(used ? (path.empty() ? "Modelin içinden gelen doku. Tıklayın: değiştirin" : (path + "\nTıklayın: değiştirin · Sürükleyin: başka yuvaya da koyun").c_str())
                         : "Tıklayın: dosya seçin. Gezgin'den buraya da bırakabilirsiniz");
    }
    m_matWidgets.emplace_back(std::string("map:") + textureSlotName(slot), ImVec4(a.x, a.y, b.x, b.y));
    if (m_openPicker.slot == slot && m_openPicker.draft == e.draft()) {
        m_openPicker.slot = TextureSlot::Count;
        ImGui::OpenPopup("pick");
    }
    std::string picked;
    if (texturePicker(textureSlotName(slot), path, used, [slot](TextureRole r) { return textureSlotSuits(slot, r); }, picked, remove)) chosen = picked;
    if (!chosen.empty() || remove) {
        if (!chosen.empty()) addTexture(chosen);
        setMaterialMap(e, slot, chosen);
    }
    ImGui::PopID();
}

void Application::drawMapRow(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot, const char* label, const char* tip, const std::function<void()>& control) {
    const ui::Palette& pal = ui::palette();
    const float h = ImGui::GetFrameHeight(), gap = 4.0f * m_s.dpiScale, size = h * 2.0f + gap, padY = ImGui::GetStyle().FramePadding.y;
    const bool used = textureSlotUsed(*d, slot);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    drawMapSlot(e, d, slot, size);
    const float x = a.x + size + 9.0f * m_s.dpiScale;
    ImGui::SetCursorScreenPos(ImVec2(x, a.y + padY));
    ImGui::TextColored(used ? pal.text : pal.textDim, "%s", ui::Elide(label, ImGui::GetContentRegionAvail().x).c_str());
    if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", tip);
    ImGui::SetCursorScreenPos(ImVec2(x, a.y + h + gap + padY));
    ImGui::PushID(static_cast<int>(slot) + 100);
    if (used) drawMapFileLabel(e, d, slot);
    else ImGui::TextColored(pal.textFaint, "harita yok");

    ImGui::TableSetColumnIndex(1);
    const ImVec2 c = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(w);
    control();
    ImGui::SetCursorScreenPos(ImVec2(c.x, a.y + h + gap));
    if (used) {
        drawMapControls(e, d, slot);
    } else {
        // Metin düğmesi: dokuz boş yuva çerçeveli dokuz düğmeyle kalabalık dururdu.
        const float lib = h + gap;
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.bg3);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.bg3);
        ImGui::PushStyleColor(ImGuiCol_Text, pal.textDim);
        if (ImGui::Button(ICON_FOLDER_OPEN "  Dosya seç…", ImVec2(w - lib, h)))
            if (const std::vector<std::string> files = chooseMaps((std::string(textureSlotName(slot)) + " haritası").c_str()); files.size() == 1) {
                addTexture(files.front());
                setMaterialMap(e, slot, files.front());
            } else if (!files.empty()) {
                placeMaps(e, files);
            }
        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar();
        ImGui::SameLine(0, gap);
        if (ui::IconButton(ICON_IMAGES, "Uygulamadaki dokulardan seç")) m_openPicker = {slot, e.draft()};
        m_matWidgets.emplace_back(std::string("maplib:") + textureSlotName(slot), ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
    }
    const ImVec4 row(a.x, a.y, c.x + w, a.y + size);
    if (ImGui::GetDragDropPayload() && ImGui::BeginDragDropTargetCustom(ImRect(row.x, row.y, row.z, row.w), ImGui::GetID("row"))) { // kütüphaneden ya da öteki yuvadan
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadTexture)) setMaterialMap(e, slot, static_cast<const char*>(p->Data));
        ImGui::EndDragDropTarget();
    }
    ImGui::PopID();
    addMapTarget(e, slot, row);
}

void Application::drawMapsBar(const MaterialEdit& e) {
    if (ui::GhostButton(ICON_IMAGE_PLUS "  Haritaları seç…", ImVec2(-FLT_MIN, 0)))
        if (const std::vector<std::string> files = chooseMaps("Haritaları seçin (birden çok dosya seçebilirsiniz)"); !files.empty()) {
            if (assignMaps(files).materials > 1) openTextureSets(files);
            else placeMaps(e, files);
        }
    ui::Tooltip("Albedo, normal, pürüzlülük, metalik, AO… hepsini birden seçin: her biri adından tanınıp yuvasına yerleşir");
    ui::Hint("Ya da dosyaları, klasörü buraya sürükleyin. Bir yuvanın üstüne bırakılan harita o yuvaya girer.");
    ImGui::Dummy(ImVec2(0, 2.0f));
}

void Application::drawMapsCard() {
    const ui::Palette& pal = ui::palette();
    const float s = m_s.dpiScale, w = ImGui::GetContentRegionAvail().x, h = 112.0f * s, pad = 18.0f * s, btn = 190.0f * s;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, ui::col(pal.bg2), 10.0f);
    dashedRect(dl, ImVec2(a.x + 1.0f, a.y + 1.0f), ImVec2(b.x - 1.0f, b.y - 1.0f), ui::col(pal.textFaint), 6.0f * s, 1.5f);
    const float icon = 34.0f * s;
    dl->AddText(ImGui::GetFont(), icon, ImVec2(a.x + pad, a.y + (h - icon) * 0.5f), ui::col(pal.textDim), ICON_IMAGES);
    const float x = a.x + pad * 2.0f + icon, textW = std::max(b.x - pad * 2.0f - btn - x, 80.0f * s);
    const char* const text = "Albedo, normal, pürüzlülük, metalik, AO… dosyalarını ya da klasörünü buraya bırakın. Her biri adından tanınıp yuvasına yerleşir.";
    const float titlePx = ui::fonts().baseSize * 1.12f, textH = titlePx + ImGui::GetStyle().ItemSpacing.y + ImGui::CalcTextSize(text, nullptr, false, textW).y;
    ImGui::SetCursorScreenPos(ImVec2(x, a.y + (h - textH) * 0.5f));
    ImGui::BeginGroup();
    ImGui::PushFont(ui::fonts().semibold, titlePx);
    ImGui::TextUnformatted(ui::Elide("Kendi haritalarınızdan (PBR)", textW).c_str());
    ImGui::PopFont();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textW);
    ImGui::TextColored(pal.textDim, "%s", text);
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    const float bh = ImGui::GetFrameHeight(), by = a.y + (h - bh * 2.0f - 8.0f * s) * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(b.x - pad - btn, by));
    if (ui::PrimaryButton(ICON_IMAGE_PLUS "  Haritaları seç…", ImVec2(btn, 0))) newMaterialFromMaps();
    ImGui::SetCursorScreenPos(ImVec2(b.x - pad - btn, by + bh + 8.0f * s));
    if (ui::GhostButton("Boş PBR malzeme", ImVec2(btn, 0))) openMapMaterial({});
    ui::Tooltip("Yuvaları boş bir malzemeyle başlayın; haritaları teker teker yerleştirin");
    m_matWidgets.emplace_back("start:empty", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
    ImGui::SetCursorScreenPos(ImVec2(a.x, b.y));
    ImGui::Dummy(ImVec2(w, 0.0f));
}

void Application::drawMapDropOverlay(const ImVec2& a, const ImVec2& b, const char* text) {
    if (!m_fileHover.active || !m_fileHover.images || m_fileHover.slot != TextureSlot::Count || !overStudio(m_fileHover.at)) return;
    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, ui::col(pal.bg0, 0.62f), 10.0f);
    dl->AddRect(a, b, ui::col(pal.accent), 10.0f, 0, 2.5f);
    ImFont* f = ui::fonts().semibold;
    const float px = ImGui::GetFontSize() * 1.15f;
    const std::string line = std::string(ICON_IMAGE_PLUS "  ") + text;
    const ImVec2 ts = f->CalcTextSizeA(px, FLT_MAX, 0.0f, line.c_str());
    dl->AddText(f, px, ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), ui::col(pal.text), line.c_str());
}

// ── Adından tanınmayan haritalar ─────────────────────────────────────────

void Application::drawUnplacedMaps() {
    UnplacedMaps& u = m_unplaced;
    if (u.items.empty()) return;
    const ui::Palette& pal = ui::palette();
    const float s = m_s.dpiScale;
    if (u.open) {
        ImGui::OpenPopup("Hangi harita?###unplaced");
        u.open = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Hangi harita?###unplaced", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        u.items.clear();
        return;
    }
    ImGui::TextUnformatted(u.items.size() == 1 ? "Bu haritanın görevi adından anlaşılmıyor. Hangi yuvaya girsin?" : "Bu haritaların görevi adından anlaşılmıyor. Hangi yuvalara girsinler?");
    ImGui::Spacing();
    const float t = 52.0f * s, comboW = 190.0f * s, nameW = 230.0f * s;
    m_unplacedWidgets.clear();
    for (size_t i = 0; i < u.items.size(); ++i) {
        UnplacedMaps::Item& it = u.items[i];
        ImGui::PushID(static_cast<int>(i));
        m_s.thumbs.requestImage("tex:" + it.path, it.path);
        const ImVec2 a = ImGui::GetCursorScreenPos();
        if (const unsigned int tex = m_s.thumbs.texture("tex:" + it.path))
            ImGui::GetWindowDrawList()->AddImageRounded(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), a, ImVec2(a.x + t, a.y + t), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 6.0f);
        else ImGui::GetWindowDrawList()->AddRectFilled(a, ImVec2(a.x + t, a.y + t), ui::col(pal.track), 6.0f);
        ImGui::Dummy(ImVec2(t, t));
        const float y = a.y + (t - ImGui::GetFrameHeight()) * 0.5f;
        ImGui::SetCursorScreenPos(ImVec2(a.x + t + 10.0f * s, y + ImGui::GetStyle().FramePadding.y));
        ImGui::TextUnformatted(ui::Elide(ui::textureLabel(it.path), nameW).c_str());
        ui::Tooltip(it.path.c_str());
        ImGui::SetCursorScreenPos(ImVec2(a.x + t + nameW + 20.0f * s, y));
        ImGui::SetNextItemWidth(comboW);
        if (ImGui::BeginCombo("##slot", it.slot == TextureSlot::Count ? "Seçin…" : textureSlotName(it.slot), ImGuiComboFlags_HeightLargest)) {
            // En çok sorulanlar üstte.
            static constexpr TextureSlot kOrder[] = {TextureSlot::Albedo, TextureSlot::Roughness, TextureSlot::Metalness, TextureSlot::Normal, TextureSlot::Ao, TextureSlot::Displacement, TextureSlot::Bump,
                                                     TextureSlot::Opacity, TextureSlot::Emission, TextureSlot::SpecularColor, TextureSlot::Transmission, TextureSlot::Coat, TextureSlot::CoatRoughness,
                                                     TextureSlot::Anisotropy, TextureSlot::SheenColor, TextureSlot::Subsurface, TextureSlot::DirtMask};
            if (ImGui::Selectable("Kullanma", it.slot == TextureSlot::Count)) it.slot = TextureSlot::Count;
            for (const TextureSlot k : kOrder) {
                if (ImGui::Selectable(textureSlotName(k), it.slot == k)) it.slot = k;
                m_unplacedWidgets.emplace_back(std::string("slot:") + textureSlotName(k), ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
            }
            ImGui::EndCombo();
        }
        m_unplacedWidgets.emplace_back("combo:" + std::to_string(i), ImVec4(a.x + t + nameW + 20.0f * s, y, a.x + t + nameW + 20.0f * s + comboW, y + ImGui::GetFrameHeight()));
        ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + t + 6.0f * s));
        ImGui::Dummy(ImVec2(0, 0));
        ImGui::PopID();
    }
    ImGui::Spacing();
    const bool any = std::any_of(u.items.begin(), u.items.end(), [](const auto& it) { return it.slot != TextureSlot::Count; });
    bool close = false;
    ImGui::BeginDisabled(!any);
    if (ui::PrimaryButton("Yerleştir")) {
        const MaterialEdit target = liveTarget(u.target, u.session);
        for (const UnplacedMaps::Item& it : u.items)
            if (target.mat && it.slot != TextureSlot::Count) setMaterialMap(target, it.slot, it.path);
        close = true;
    }
    m_unplacedWidgets.emplace_back("ok", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ui::GhostButton("Vazgeç") || ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
    if (close) {
        u.items.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace photon
