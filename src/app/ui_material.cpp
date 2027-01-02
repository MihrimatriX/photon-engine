// ui_material.cpp — Malzeme düzenleyici: Özellikler → Malzeme sekmesi ve malzeme atölyesi aynı düzenleyiciyi
// kullanır. Her ayarın yanında doku düğmesi durur; doku bağlanınca altında kanal, tersi ve aralık açılır.
// İki PBR iş akışı da vardır: Metal/Pürüzlülük ve Specular/Parlaklık.
#include "app/application.h"
#include "app/ui_common.h"
#include "core/platform/path.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "ui/drag_drop.h"
#include "ui/file_dialog.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <functional>

namespace photon {

namespace {

// Renk olmayan üçlü (kanal başına yarıçap): değerler olduğu gibi yazılır.
bool tripleEdit(const char* id, Color3f& c) {
    float v[3] = {c.r, c.g, c.b};
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (!ImGui::DragFloat3(id, v, 0.005f, 0.0f, 100.0f, "%.2f")) return false;
    c = Color3f(v[0], v[1], v[2]);
    return true;
}

void collectMaterialNodes(SceneNode& n, std::vector<SceneNode*>& out) {
    if (n.material) out.push_back(&n);
    for (auto& c : n.children) collectMaterialNodes(*c, out);
}

int countUsers(const SceneNode& root, const Material* m) {
    int count = 0;
    std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
        if (n.material.get() == m) ++count;
        for (const auto& c : n.children) walk(*c);
    };
    walk(root);
    return count;
}

/// Malzeme yeni bir nesneyle değiştirilir (cam düzenleme, tür değişimi); etiketler yeni nesneye geçer.
void replaceMaterial(SceneNode& root, const Material* oldMat, const std::shared_ptr<Material>& newMat) {
    if (oldMat && newMat && newMat.get() != oldMat) newMat->labels() = oldMat->labels();
    std::function<void(SceneNode&)> walk = [&](SceneNode& n) {
        if (n.material.get() == oldMat) n.material = newMat;
        for (auto& c : n.children) walk(*c);
    };
    walk(root);
}

const char* const kChannelNames[kMapChannelCount] = {"Otomatik", "Kırmızı", "Yeşil", "Mavi", "Alfa", "Gri"};
constexpr float kMapGap = 4.0f;

/// Elle değişen yuvanın düğüm grafiğinden gelen bağı kalkar; grafik ve öteki yuvalar kalır.
void dropGraphLink(DisneyMaterial& d, TextureSlot slot) {
    if (!graphDrives(d, slot)) return;
    auto g = std::make_shared<MaterialGraph>(*d.graph());
    for (const GraphSlotPin& pin : graphSlotPins())
        if (pin.slot == slot) g->disconnect(g->output(), pin.key);
    closeGraphSlot(d, slot);
    d.setGraph(g);
}

} // namespace

bool Application::textureSlot(const char* label, std::string& path) {
    const ui::Palette& pal = ui::palette();
    bool changed = false;
    ui::Prop(label);
    ImGui::PushID(label);
    const float clearW = path.empty() ? 0.0f : ImGui::GetFrameHeight() + 4.0f;
    std::string text = path.empty() ? std::string(ICON_PLUS "  Doku seç…") : std::string(ICON_IMAGE "  ") + ui::fileName(path);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_Text, path.empty() ? pal.textFaint : pal.text);
    if (ImGui::Button(text.c_str(), ImVec2(ImGui::GetContentRegionAvail().x - clearW, 0))) {
        std::string p = path;
        FileDialogFilter f[] = {{"Resimler", kImageFilePatterns}};
        if (showFileDialog(p, FileDialogMode::Open, label, f, 1)) {
            path = p;
            changed = true;
        }
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (!path.empty()) ui::Tooltip(path.c_str());
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadTexture)) {
            path = static_cast<const char*>(p->Data);
            changed = true;
        }
        ImGui::EndDragDropTarget();
    }
    if (!path.empty()) {
        ImGui::SameLine(0, 4);
        if (ui::IconButton(ICON_X, "Dokuyu kaldır")) {
            path.clear();
            changed = true;
        }
    }
    ImGui::PopID();
    return changed;
}

// ── Hedef: sahne ya da atölye ────────────────────────────────────────────

void Application::materialUndo(const MaterialEdit& e, unsigned int key) {
    if (!e.draft()) {
        if (key) coalescedUndo(key);
        else pushUndo();
        return;
    }
    MaterialStudio& st = m_studio;
    const double now = ImGui::GetTime();
    if (key == 0 || key != st.undoKey || now - st.undoTime > 0.8) {
        st.undo.push_back(MaterialLibrary::presetFromMaterial(*e.mat, st.info.name));
        if (st.undo.size() > 100) st.undo.erase(st.undo.begin());
        st.redo.clear();
    }
    st.undoKey = key;
    st.undoTime = now;
}

void Application::materialLive(const MaterialEdit& e, const std::function<void()>& change) {
    if (!e.draft()) {
        editLive(change);
        return;
    }
    change(); // önizleme kendi kopyasını kullanır, kilit gerekmez
    ++m_studio.rev;
    m_studio.dirty = true;
}

void Application::materialRebuild(const MaterialEdit& e) {
    if (!e.draft()) markDocumentChanged(true);
}

void Application::materialReplace(MaterialEdit& e, const std::shared_ptr<Material>& fresh) {
    if (!fresh) return;
    if (e.draft()) {
        m_studio.mat = fresh;
        m_studio.dirty = true;
        ++m_studio.rev;
    } else {
        replaceMaterial(*m_s.graph.root(), e.mat.get(), fresh);
        markDocumentChanged(true);
    }
    e.mat = fresh;
}

bool Application::materialAlive(const MaterialEdit& e) const {
    if (e.draft()) return m_studio.open && m_studio.mat == e.mat;
    return m_s.graph.root() && countUsers(*m_s.graph.root(), e.mat.get()) > 0;
}

// ── Doku yuvaları ────────────────────────────────────────────────────────

void Application::applyTextureSlotAsync(uint64_t nodeUid, TextureSlot slot, const std::string& path) {
    SceneNode* node = m_s.graph.findByUid(nodeUid);
    if (!node) return;
    std::vector<SceneNode*> holders;
    collectMaterialNodes(*node, holders);
    if (holders.empty() || !std::dynamic_pointer_cast<DisneyMaterial>(holders.front()->material)) {
        setStatus("Bu malzeme türü doku yuvalarını desteklemiyor", true);
        return;
    }
    setMaterialMap({holders.front()->material, nodeUid}, slot, path);
}

void Application::addTexture(const std::string& file) {
    const std::string set = udimPatternOf(file);
    const std::string& path = set.empty() ? file : set;
    if (std::find(m_s.textures.begin(), m_s.textures.end(), path) == m_s.textures.end()) m_s.textures.push_back(path);
}

void Application::setMaterialMap(const MaterialEdit& e, TextureSlot slot, const std::string& file, bool findUdim) {
    const auto d = std::dynamic_pointer_cast<DisneyMaterial>(e.mat);
    if (!d) return;
    const std::string name = textureSlotName(slot);
    // Bir setin karosu seçilince setin tamamı gelir.
    const std::string set = findUdim ? udimPatternOf(file) : std::string();
    const std::string path = set.empty() ? file : set;
    if (path.empty()) {
        materialUndo(e);
        materialLive(e, [&] {
            dropGraphLink(*d, slot);
            setTextureSlot(*d, slot, {});
        });
        materialRebuild(e);
        setStatus(name + " dokusu kaldırıldı");
        return;
    }
    // Dosya bir kopyada okunur; görüntüler önbellekte kaldığı için asıl malzemeye koymak anlıktır. Yükleme
    // sürerken yapılan öteki değişiklikler kaybolmaz.
    auto warm = std::make_shared<DisneyMaterial>(*d);
    runAsync("Doku yükleniyor: " + ui::textureLabel(path), [this, edit = e, warm, slot, path, name, session = m_studio.session]() -> std::function<void()> {
        const bool ok = setTextureSlot(*warm, slot, path);
        return [this, edit, warm, slot, path, name, session, ok] {
            if (!ok) {
                setStatus("Doku okunamadı: " + ui::textureLabel(path), true);
                return;
            }
            const MaterialEdit e = liveTarget(edit, session);
            const auto d = std::dynamic_pointer_cast<DisneyMaterial>(e.mat);
            if (!d) return;
            materialUndo(e);
            materialLive(e, [&] {
                dropGraphLink(*d, slot);
                setTextureSlot(*d, slot, path);
            });
            materialRebuild(e);
            std::string msg = name + ": " + ui::textureLabel(path);
            if (const auto img = textureSlotImage(*d, slot); img && img->udim())
                msg += "  ·  UDIM, " + std::to_string(std::count_if(img->udim()->tiles.begin(), img->udim()->tiles.end(), [](const auto& t) { return t != nullptr; })) + " karo";
            if (slot == TextureSlot::Normal) msg += d->pbrMaps().normalDirectX ? "  ·  DirectX yönü" : "  ·  OpenGL yönü";
            // UV'siz parçada doku tek renge çökerdi: kutu UV kendiliğinden gelir (aynı geri al adımında).
            if (!e.draft())
                if (const size_t n = ensureUvsFor(d.get()); n > 0)
                    msg += "  ·  " + (n == 1 ? std::string("parçanın UV'si yoktu") : std::to_string(n) + " parçanın UV'si yoktu") + ", kutu UV üretildi (Doku yerleşimi)";
            setStatus(msg);
        };
    });
}

void Application::connectTextureSet(const MaterialEdit& e, const std::string& path) {
    const std::string folder = pathToUtf8(pathFromUtf8(path).parent_path());
    MaterialPreset current = MaterialLibrary::presetFromMaterial(*e.mat, "x");
    runAsync("Doku seti yükleniyor", [this, e, path, folder, current]() -> std::function<void()> {
        std::shared_ptr<Material> fresh;
        size_t count = 0;
        for (const TextureSet& set : recognizeTextureSets(imagesInFolder(folder))) {
            const std::string udim = udimPatternOf(path);
            const std::string own = ui::fileName(udim.empty() ? path : udim);
            const bool mine = std::any_of(set.files.begin(), set.files.end(), [&](const TextureSetFile& f) { return ui::fileName(f.path) == own; });
            if (!mine) continue;
            MaterialPreset merged = mergeTextureSet(current, set);
            if (!set.normalFromName && !merged.normalMap.empty())
                if (const auto files = textureFiles(merged.normalMap); !files.empty())
                    if (const auto img = loadImageLDR(files.front(), TextureEncoding::Linear)) merged.pbr.normalDirectX = detectDirectXNormal(*img);
            fresh = MaterialLibrary::createMaterial(merged);
            count = set.files.size();
        }
        return [this, e, fresh, count] {
            if (!fresh || !materialAlive(e)) return;
            MaterialEdit target = e;
            materialUndo(target);
            materialReplace(target, fresh);
            if (!target.draft()) ensureUvsFor(fresh.get());
            setStatus("Doku seti bağlandı: " + std::to_string(count) + " harita");
        };
    });
}

void Application::acceptMapDrop(const MaterialEdit& e, TextureSlot slot) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadTexture)) setMaterialMap(e, slot, static_cast<const char*>(p->Data));
    ImGui::EndDragDropTarget();
}

void Application::drawMapButton(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot) {
    const ui::Palette& pal = ui::palette();
    const std::string path = textureSlotPath(*d, slot);
    const bool used = textureSlotUsed(*d, slot);
    const float h = ImGui::GetFrameHeight();
    ImGui::PushID(static_cast<int>(slot));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + h, a.y + h);
    if (ImGui::InvisibleButton("map", ImVec2(h, h))) ImGui::OpenPopup("pick");
    const bool hot = ImGui::IsItemHovered();
    unsigned int tex = 0;
    if (!path.empty()) {
        m_s.thumbs.requestImage("tex:" + path, path);
        tex = m_s.thumbs.texture("tex:" + path);
    }
    dl->AddRectFilled(a, b, ui::col(hot ? pal.bg3 : pal.bg2), 5.0f);
    if (tex) dl->AddImageRounded(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 5.0f);
    else {
        const char* icon = used ? ICON_IMAGE : ICON_IMAGE_PLUS;
        const ImVec2 ts = ImGui::CalcTextSize(icon);
        dl->AddText(ImVec2(a.x + (h - ts.x) * 0.5f, a.y + (h - ts.y) * 0.5f), ui::col(hot || used ? pal.text : pal.textFaint), icon);
    }
    if (hot || tex) dl->AddRect(a, b, ui::col(hot ? pal.textDim : pal.border), 5.0f);
    ui::Tooltip(path.empty() ? (std::string(textureSlotName(slot)) + " dokusu seç (ya da resmi buraya sürükleyin)").c_str() : path.c_str());
    const ImVec4 rect(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y);
    m_matWidgets.emplace_back(std::string("map:") + textureSlotName(slot), rect);
    acceptMapDrop(e, slot);
    addMapTarget(e, slot, ImVec4(ImGui::GetWindowPos().x + ImGui::GetCursorStartPos().x, rect.y, rect.z, rect.w)); // satırın tamamı

    std::string chosen;
    bool remove = false;
    if (texturePicker(textureSlotName(slot), path, used, [slot](TextureRole r) { return textureSlotSuits(slot, r); }, chosen, remove)) {
        if (!chosen.empty()) addTexture(chosen);
        setMaterialMap(e, slot, chosen);
    }
    ImGui::PopID();
}

bool Application::texturePicker(const char* title, const std::string& current, bool removable, const std::function<bool(TextureRole)>& suits, std::string& chosen, bool& remove) {
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, ImGui::GetMainViewport()->Size.y * 0.6f));
    if (!ImGui::BeginPopup("pick")) return false;
    static std::vector<std::string> order;
    static std::string search;
    const float cell = 58.0f * m_s.dpiScale, gap = 6.0f, width = cell * 5.0f + gap * 4.0f;
    if (ImGui::IsWindowAppearing()) {
        search.clear();
        order = m_s.textures;
        std::stable_partition(order.begin(), order.end(), [&](const std::string& t) { return suits(textureRoleFromName(t)); }); // önce bu göreve uyanlar
    }
    ImGui::PushFont(ui::fonts().semibold, 0.0f);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    if (ui::GhostButton(ICON_FOLDER_OPEN "  Dosya seç…", ImVec2(removable ? (width - gap) * 0.5f : width, 0))) {
        std::string p = current;
        FileDialogFilter f[] = {{"Resimler", kImageFilePatterns}};
        if (showFileDialog(p, FileDialogMode::Open, title, f, 1)) chosen = p;
    }
    if (removable) {
        ImGui::SameLine(0, gap);
        remove = ui::GhostButton(ICON_X "  Dokuyu kaldır", ImVec2((width - gap) * 0.5f, 0));
    }
    if (order.size() > 10) {
        ImGui::SetNextItemWidth(width);
        ImGui::InputTextWithHint("##texsearch", ICON_SEARCH "  Dokularda ara…", &search);
    }
    ImGui::BeginChild("texgrid", ImVec2(width + ImGui::GetStyle().ScrollbarSize, std::min(300.0f * m_s.dpiScale, std::ceil(static_cast<float>(order.size()) / 5.0f) * (cell + gap) + 4.0f)));
    int col = 0;
    const ImVec2 first = ImGui::GetCursorScreenPos();
    m_matWidgets.emplace_back("pick:0", ImVec4(first.x, first.y, first.x + cell, first.y + cell));
    for (const std::string& t : order) {
        const std::string name = ui::fileName(t);
        if (!search.empty() && name.find(search) == std::string::npos) continue;
        if (col++ % 5 != 0) ImGui::SameLine(0, gap);
        const std::string key = "tex:" + t;
        m_s.thumbs.requestImage(key, t);
        ImGui::PushID(t.c_str());
        if (ui::ThumbCard("t", m_s.thumbs.texture(key), nullptr, ImVec2(cell, cell), t == current, ui::palette().track)) chosen = t;
        ImGui::PopID();
        ui::Tooltip(ui::textureLabel(t).c_str());
    }
    ImGui::EndChild();
    const bool done = !chosen.empty() || remove;
    if (done) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return done;
}

void Application::drawMapDetails(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot) {
    if (!textureSlotUsed(*d, slot)) return;
    ImGui::PushID(static_cast<int>(slot) + 100);
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::Indent(10.0f);
    ImGui::AlignTextToFramePadding();
    drawMapFileLabel(e, d, slot);
    ImGui::Unindent(10.0f);
    ImGui::TableSetColumnIndex(1);
    drawMapControls(e, d, slot);
    ImGui::PopID();
}

void Application::drawMapFileLabel(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot) {
    const std::string path = textureSlotPath(*d, slot);
    const ui::Palette& pal = ui::palette();
    if (graphDrives(*d, slot)) {
        // Sonucu grafik belirler: kanal, ters ve set seçenekleri düğümlerdedir.
        ImGui::TextColored(pal.textFaint, "%s", ui::Elide("düğümlerden", ImGui::GetContentRegionAvail().x).c_str());
        ui::Tooltip("Bu doku düğümlerde hesaplanıyor. Buradan başka doku seçerseniz ya da kaldırırsanız yalnız bu bağ kopar.");
        return;
    }
    ImGui::TextColored(pal.textFaint, "%s", ui::Elide(path.empty() ? "modele gömülü doku" : ui::textureLabel(path), ImGui::GetContentRegionAvail().x).c_str());
    ui::Tooltip(path.empty() ? "Doku model dosyasının içinden geldi" : (path + "\nSağ tık: UDIM seti ya da tek dosya").c_str());
    if (!path.empty() && ImGui::BeginPopupContextItem("mapfile")) {
        const auto files = textureFiles(path);
        const std::string set = udimPatternOf(path);
        const bool udim = isUdimPattern(path);
        if (ImGui::MenuItem("UDIM seti olarak kullan", nullptr, udim, udim || !set.empty()) && !udim) setMaterialMap(e, slot, set);
        if (ImGui::MenuItem("Tek dosya olarak kullan", nullptr, !udim) && udim && !files.empty()) setMaterialMap(e, slot, files.front(), false);
        ImGui::EndPopup();
    }
}

void Application::drawMapControls(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot) {
    const std::string path = textureSlotPath(*d, slot);
    const ui::Palette& pal = ui::palette();
    if (graphDrives(*d, slot)) {
        const float btn = ImGui::GetFrameHeight(), left = ImGui::GetCursorPosX(), room = ImGui::GetContentRegionAvail().x - btn - kMapGap;
        if (e.draft() && ui::GhostButton(ICON_WORKFLOW "  Düğümleri aç", ImVec2(room, 0))) setGraphView(true);
        if (e.draft()) ImGui::SameLine(0, 0);
        ImGui::SetCursorPosX(left + room + kMapGap);
        if (ui::IconButton(ICON_X, "Bağı kaldır")) setMaterialMap(e, slot, {});
        return;
    }
    const float h = ImGui::GetFrameHeight(), avail = ImGui::GetContentRegionAvail().x - h - kMapGap;
    const float x = ImGui::GetCursorPosX();
    const auto udimNote = [&] {
        const auto img = textureSlotImage(*d, slot);
        if (!img || !img->udim()) return;
        const auto& t = img->udim()->tiles;
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.textDim, "UDIM, %d karo", static_cast<int>(std::count_if(t.begin(), t.end(), [](const auto& i) { return i != nullptr; })));
    };
    if (slot == TextureSlot::Normal) {
        int dx = d->pbrMaps().normalDirectX ? 1 : 0;
        const char* const kinds[] = {"OpenGL", "DirectX"};
        if (ui::Segmented("dx", &dx, kinds, 2, avail)) {
            materialUndo(e);
            materialLive(e, [&] {
                PbrMaps m = d->pbrMaps();
                m.normalDirectX = dx == 1;
                d->setPbrMaps(m);
            });
        }
        ui::Tooltip("Yeşil kanalın yönü. Kabartmalar çukur görünüyorsa ötekini seçin. Yön, dosya adından ya da haritanın kendisinden bulunur.");
    } else if (textureSlotIsScalar(slot)) {
        const bool canInvert = slot != TextureSlot::Opacity;
        int ch = static_cast<int>(textureSlotChannel(*d, slot));
        ImGui::SetNextItemWidth(avail - (canInvert ? h + kMapGap : 0.0f));
        if (ImGui::BeginCombo("##channel", kChannelNames[ch])) {
            for (int i = 0; i < kMapChannelCount; ++i)
                if (ImGui::Selectable(kChannelNames[i], i == ch) && i != ch) {
                    materialUndo(e);
                    materialLive(e, [&] { setTextureSlotChannel(*d, slot, static_cast<MapChannel>(i)); });
                    materialRebuild(e);
                }
            ImGui::EndCombo();
        }
        ui::Tooltip("Okunan kanal. Paketli dokularda (ORM, MaskMap…) her görev ayrı kanaldadır; Otomatik, yuvanın alışılmış kanalını okur.");
        if (canInvert) {
            ImGui::SameLine(0, kMapGap);
            const bool inv = textureSlotInverted(*d, slot);
            if (ui::IconButton(ICON_CONTRAST, inv ? "Ters çevrilmiş (açık = koyu)" : "Ters çevir: açık ve koyu yer değişir", inv)) {
                materialUndo(e);
                materialLive(e, [&] { setTextureSlotInverted(*d, slot, !inv); });
                materialRebuild(e);
            }
        }
    } else if (slot == TextureSlot::Albedo) {
        // Aynı klasörde setin öteki haritaları varsa tek tıkla bağlanır.
        static std::string key;
        static size_t missing = 0;
        std::string k = path;
        for (int i = 0; i < static_cast<int>(TextureSlot::Count); ++i) k += "|" + textureSlotPath(*d, static_cast<TextureSlot>(i));
        if (k != key) {
            key = k;
            missing = unusedSiblingTextures(*d, path).size();
        }
        if (missing > 0) {
            if (ui::GhostButton((ICON_LAYERS "  Setin kalan " + std::to_string(missing) + " haritasını bağla").c_str(), ImVec2(avail, 0))) connectTextureSet(e, path);
            ui::Tooltip("Aynı klasördeki normal, pürüzlülük, AO… haritaları doğru yuvalara yerleşir");
        } else {
            udimNote();
        }
    } else {
        udimNote();
    }
    ImGui::SameLine(0, 0);
    ImGui::SetCursorPosX(x + avail + kMapGap);
    if (ui::IconButton(ICON_X, "Dokuyu kaldır")) setMaterialMap(e, slot, {});
}

// ── Cam ──────────────────────────────────────────────────────────────────

void Application::drawGlassEditor(MaterialEdit& e) {
    const ui::Palette& pal = ui::palette();
    const auto g = std::dynamic_pointer_cast<Dielectric>(e.mat);
    // Dielectric değişmez alanlı; düzenleme = preset üzerinden yeni nesne + değiştir.
    // (Preset tüm gelişmiş alanları taşır: soğurma, bulanıklık, dispersiyon kaybolmaz.)
    MaterialPreset p = MaterialLibrary::presetFromMaterial(*g, "cam");
    bool changed = false;
    auto glassSlider = [&](const char* label, const char* id, float& v, float lo, float hi, const char* fmt,
                           const char* tip = nullptr, ImGuiSliderFlags flags = 0) {
        ui::Prop(label, tip);
        if (ui::SliderF(id, &v, lo, hi, fmt, flags)) {
            materialUndo(e, ImGui::GetID(id));
            changed = true;
        }
    };
    if (ui::BeginProps("glass")) {
        ui::Prop("Yüzey rengi", "Her yüzey geçişinde uygulanan renk. Kalınlığa bağlı gerçek renk için "
                                "Hacim → Renk kullanın");
        if (ui::ColorEdit("##tint", p.baseColor)) { materialUndo(e, ImGui::GetID("tint")); changed = true; }
        glassSlider("Kırılma indisi", "##ior", p.ior, 1.0f, 2.6f, "%.3f", "Işığın camda ne kadar büküleceği. Su 1.33, cam 1.5, elmas 2.42");
        glassSlider("Pürüzlülük", "##gr", p.roughness, 0.0f, 1.0f, "%.3f", "0 = berrak cam, yükseldikçe buzlu cam");
        ui::EndProps();
    }
    ImGui::Spacing();
    ImGui::TextColored(pal.textFaint, "Hazır:");
    struct IorPreset { const char* n; float v; float abbe; };
    const IorPreset presets[] = {{"Su", 1.333f, 0.0f}, {"Cam", 1.5f, 0.0f}, {"Kristal", 1.62f, 34.0f},
                                 {"Safir", 1.77f, 72.0f}, {"Elmas", 2.42f, 55.0f}};
    for (const auto& pr : presets) {
        ImGui::SameLine();
        if (ui::GhostButton(pr.n)) {
            materialUndo(e);
            p.ior = pr.v;
            p.abbe = pr.abbe;
            changed = true;
        }
    }
    const bool hasVolume = p.absorbColor != Color3f(1.0f) || p.scatterDensity > 0.0f;
    if (ui::Section(ICON_DROPLET, "Hacim (renk ve bulanıklık)", hasVolume)) {
        if (ui::BeginProps("vol")) {
            ui::Prop("Renk", "Işık camın içinde 'Mesafe' kadar ilerleyince bu renge döner (Beer–Lambert). "
                             "Kalın yerler koyu, ince yerler açık görünür: şarap, bal, renkli şişe");
            if (ui::ColorEdit("##abs", p.absorbColor)) { materialUndo(e, ImGui::GetID("abs")); changed = true; }
            glassSlider("Mesafe", "##absd", p.absorbDistance, 1e-4f, 10.0f, "%.4f", "Sahne birimi (metre)",
                        ImGuiSliderFlags_Logarithmic);
            glassSlider("Bulanıklık", "##sd", p.scatterDensity, 0.0f, 500.0f, "%.2f",
                        "İçeride saçılma yoğunluğu (1/birim): süt, sabunlu su, opal", ImGuiSliderFlags_Logarithmic);
            if (p.scatterDensity > 0.0f) {
                ui::Prop("Saçılma rengi");
                if (ui::ColorEdit("##sc", p.scatterColor)) { materialUndo(e, ImGui::GetID("sc")); changed = true; }
                glassSlider("Anizotropi", "##sg", p.scatterAnisotropy, -0.9f, 0.9f, "%.2f", "> 0 ileri saçılma (sis, süt)");
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_SQUARE_DASHED, "İnce duvar", p.thinWalled)) {
        if (ui::BeginProps("thin")) {
            ui::Prop("İnce duvar", "Kalınlığı olmayan zar: pencere camı, sabun köpüğü, ampul. Işık kırılmadan "
                                   "geçer, gölgeler renkli ve hızlı (kostik gürültüsü yok)");
            if (ui::Toggle("thinw", &p.thinWalled)) {
                materialUndo(e);
                changed = true;
            }
            if (p.thinWalled) {
                glassSlider("Film kalınlığı", "##tfg", p.thinFilmThickness, 0.0f, 1500.0f,
                            p.thinFilmThickness > 0.0f ? "%.0f nm" : "kapalı",
                            "Duvarın kendisi bir girişim filmi: sabun köpüğü ~300–700 nm (indis = kırılma indisi)");
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_GEM, "Dispersiyon", p.abbe > 0.0f)) {
        if (ui::BeginProps("disp")) {
            glassSlider("Abbe sayısı", "##abbe", p.abbe, 0.0f, 90.0f, p.abbe > 0.0f ? "%.1f" : "kapalı",
                        "Beyaz ışığın renklere ayrılması (elmas ateşi, prizma). Küçük sayı = güçlü "
                        "dispersiyon: flint ~30, crown ~60, elmas 55. 0 = kapalı");
            ui::EndProps();
        }
        ui::Hint("Dispersiyonlu yollar tek dalga boyunda izlenir: renkli kostikler daha çok örnek ister.");
    }
    if (ui::Section(ICON_CIRCLE, "Yuvarlatılmış kenarlar", p.roundEdges > 0.0f)) {
        if (ui::BeginProps("rnd")) {
            glassSlider("Yarıçap", "##rndg", p.roundEdges, 0.0f, 0.05f, p.roundEdges > 0.0f ? "%.4f" : "kapalı",
                        "Keskin kenarlar gölgelendirmede bu yarıçapla yuvarlanır (sahne birimi)",
                        ImGuiSliderFlags_Logarithmic);
            ui::EndProps();
        }
    }
    if (changed) {
        if (p.roughness <= 0.005f) p.roughness = 0.0f;
        materialReplace(e, MaterialLibrary::createMaterial(p));
    }
}

// ── Genel yüzey ──────────────────────────────────────────────────────────

void Application::drawMaterialEditor(MaterialEdit& e) {
    // Tür değişimi: yeni bir malzeme nesnesi oluşturulur ve bu malzemeyi kullanan tüm parçalara atanır.
    {
        int kind = dynamic_cast<Dielectric*>(e.mat.get()) ? 1 : 0;
        const char* kinds[] = {"Genel yüzey", "Cam"};
        if (ui::Segmented("kind", &kind, kinds, 2)) {
            materialUndo(e);
            MaterialPreset p = MaterialLibrary::presetFromMaterial(*e.mat, "x");
            p.kind = kind == 1 ? MaterialKind::Glass : MaterialKind::Generic;
            if (kind == 1) {
                p.baseColor = Color3f(1.0f);
                p.roughness = 0.0f;
            } else {
                p.roughness = 0.4f;
            }
            materialReplace(e, MaterialLibrary::createMaterial(p));
            return;
        }
    }
    ImGui::Spacing();
    if (std::dynamic_pointer_cast<Dielectric>(e.mat)) {
        drawGlassEditor(e);
        return;
    }
    const auto d = std::dynamic_pointer_cast<DisneyMaterial>(e.mat);
    if (!d) {
        ui::Hint("Bu malzeme türü düzenlenemiyor (Lambert/ayna). Türü değiştirerek Genel yüzey yapabilirsiniz.");
        return;
    }
    static constexpr TextureSlot kNone = TextureSlot::Count;
    const bool sg = d->pbrMaps().specGloss;
    auto has = [&](TextureSlot s) { return textureSlotUsed(*d, s); };

    // Değişiklik önce geri al noktası, sonra kilit altında uygulanır.
    auto edit = [&](const char* key, const std::function<void()>& fn, bool rebuild = false) {
        materialUndo(e, key ? ImGui::GetID(key) : 0);
        materialLive(e, fn);
        if (rebuild) materialRebuild(e);
    };
    auto pbr = [&](const char* key, const std::function<void(PbrMaps&)>& fn) {
        edit(key, [&] {
            PbrMaps m = d->pbrMaps();
            fn(m);
            d->setPbrMaps(m);
        });
    };
    // Satır: etiket, kontrol ve (yuvası varsa) sağda doku düğmesi; doku bağlıysa altında ayrıntı satırı.
    auto begin = [&](const char* label, const char* tip, TextureSlot s) {
        ui::Prop(label, tip);
        if (s != kNone) ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - kMapGap);
    };
    auto end = [&](TextureSlot s) {
        if (s == kNone) return;
        acceptMapDrop(e, s);
        ImGui::SameLine(0, kMapGap);
        drawMapButton(e, d, s);
        drawMapDetails(e, d, s);
    };
    auto mark = [&](const char* label) { // son öğenin ekran yeri (duman testleri)
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        m_matWidgets.emplace_back(label, ImVec4(a.x, a.y, b.x, b.y));
    };
    auto slider = [&](const char* label, const char* id, float value, float lo, float hi, const std::function<void(float)>& set, const char* tip = nullptr,
                      TextureSlot s = kNone, bool rebuild = false, const char* fmt = "%.2f") {
        begin(label, tip, s);
        if (ui::SliderF(id, &value, lo, hi, fmt)) edit(id, [&] { set(value); }, rebuild);
        mark(label);
        end(s);
    };
    auto color = [&](const char* label, const char* id, Color3f value, const std::function<void(const Color3f&)>& set, const char* tip = nullptr, TextureSlot s = kNone) {
        begin(label, tip, s);
        if (ui::ColorEdit(id, value)) edit(id, [&] { set(value); });
        end(s);
    };
    // ── Haritalar: her PBR haritasının büyük yuvası, yanında değeri ya da gücü ──
    if (ui::Section(ICON_LAYERS, "PBR haritaları")) {
        drawMapsBar(e);
        if (ui::BeginProps("maps", 0.46f)) {
            ui::Prop("İş akışı", "Metal/Pürüzlülük: glTF, Unreal, Substance ve çoğu doku kütüphanesi. Specular/Parlaklık: difüz + yansıma rengi + gloss haritalı setler");
            int wf = sg ? 1 : 0;
            const char* const kFlows[] = {"Metal", "Specular"};
            if (ui::Segmented("flow", &wf, kFlows, 2)) edit(nullptr, [&] { setSpecGlossWorkflow(*d, wf == 1); }, true);
            const PbrMaps m = d->pbrMaps();
            auto mapColor = [&](TextureSlot s, const char* label, const char* tip, const char* id, Color3f value, const std::function<void(const Color3f&)>& set) {
                drawMapRow(e, d, s, label, tip, [&] {
                    if (ui::ColorEdit(id, value)) edit(id, [&] { set(value); });
                });
            };
            // Tek değerli harita: haritasızken değer, haritalıyken karanlık–aydınlık uçların karşılığı.
            auto mapValue = [&](TextureSlot s, const char* label, const char* tip, const char* id, float value, const std::function<void(float)>& set, float lo, float hi, const char* rangeTip,
                                const std::function<void(PbrMaps&, float, float)>& setRange) {
                drawMapRow(e, d, s, label, has(s) ? rangeTip : tip, [&] {
                    if (has(s)) {
                        if (ui::RangeF(id, &lo, &hi)) pbr(id, [&](PbrMaps& n) { setRange(n, lo, hi); });
                    } else if (ui::SliderF(id, &value, 0.0f, 1.0f, "%.2f")) {
                        edit(id, [&] { set(value); });
                    }
                    mark(label);
                });
            };
            // Yalnız haritayla anlamlı olan güç: harita yokken sönük.
            auto mapStrength = [&](TextureSlot s, const char* label, const char* tip, const char* id, float v, float hi, const std::function<void(PbrMaps&, float)>& set) {
                drawMapRow(e, d, s, label, tip, [&] {
                    ImGui::BeginDisabled(!has(s));
                    if (ui::SliderF(id, &v, 0.0f, hi, has(s) ? "%.2f" : "—")) pbr(id, [&](PbrMaps& n) { set(n, v); });
                    ImGui::EndDisabled();
                    mark(label);
                });
            };
            const bool tinted = has(TextureSlot::Albedo);
            mapColor(TextureSlot::Albedo, sg ? "Difüz renk" : "Taban rengi", tinted ? "Albedo haritası bu renkle çarpılır; beyaz = haritanın kendi rengi" : "Yüzeyin rengi (albedo, base color)", "##bc", tinted ? m.tint : d->baseColor(),
                     [&](const Color3f& c) {
                         if (!tinted) {
                             d->setBaseColor(c);
                             return;
                         }
                         PbrMaps n = d->pbrMaps();
                         n.tint = c;
                         d->setPbrMaps(n);
                     });
            if (sg) {
                mapColor(TextureSlot::SpecularColor, "Yansıma rengi", "Dik açıdaki yansıma (F0). Yalıtkanlar koyu gri (≈ #383838), metaller kendi renginde. Harita varsa onunla çarpılır", "##specf", m.specularFactor, [&](const Color3f& c) {
                    PbrMaps n = d->pbrMaps();
                    n.specularFactor = c;
                    d->setPbrMaps(n);
                });
                mapValue(TextureSlot::Roughness, "Parlaklık", "1 = ayna gibi parlak, 0 = tamamen mat", "##gloss", 1.0f - d->roughness(), [&](float v) { d->setRoughness(1.0f - v); }, 1.0f - m.roughnessMin, 1.0f - m.roughnessMax,
                         "Haritanın siyahı ve beyazı hangi parlaklığa karşılık gelsin", [](PbrMaps& n, float a, float b) { n.roughnessMin = 1.0f - a, n.roughnessMax = 1.0f - b; });
            } else {
                mapValue(TextureSlot::Metalness, "Metalik", "0 = yalıtkan (plastik, boya), 1 = metal", "##met", d->metallic(), [&](float v) { d->setMetallic(v); }, m.metalnessMin, m.metalnessMax,
                         "Haritanın siyahı ve beyazı hangi değere karşılık gelsin", [](PbrMaps& n, float a, float b) { n.metalnessMin = a, n.metalnessMax = b; });
                mapValue(TextureSlot::Roughness, "Pürüzlülük", "0 = ayna gibi parlak, 1 = tamamen mat", "##rough", d->roughness(), [&](float v) { d->setRoughness(v); }, m.roughnessMin, m.roughnessMax,
                         "Haritanın siyahı ve beyazı hangi pürüzlülüğe karşılık gelsin. Uçları yaklaştırmak yüzeyi tekdüzeleştirir", [](PbrMaps& n, float a, float b) { n.roughnessMin = a, n.roughnessMax = b; });
            }
            mapStrength(TextureSlot::Normal, "Normal", "Mavimsi normal haritası: küçük kabartıların yönü. Kaydırıcı gücü ayarlar", "##ns", m.normalStrength, 3.0f, [](PbrMaps& n, float v) { n.normalStrength = v; });
            mapStrength(TextureSlot::Ao, "AO", "Ortam gölgesi haritası: çatlak ve köşeleri koyulaştırır", "##aos", m.aoStrength, 1.0f, [](PbrMaps& n, float v) { n.aoStrength = v; });
            mapStrength(TextureSlot::Bump, "Kabartma", "Gri yükseklik haritası (bump): açık yerler yüksek. Geometri değişmez, ışık değişir", "##bs", m.bumpStrength, 5.0f, [](PbrMaps& n, float v) { n.bumpStrength = v; });
            const bool displaced = has(TextureSlot::Displacement) || d->displacementImage();
            drawMapRow(e, d, TextureSlot::Displacement, "Yer değiştirme", "Yükseklik haritası yüzeyi gerçekten iter: tuğla, taş, kalın dokuma. Kenar çizgisi de değişir. Değer, nesnenin kendi biriminde yükseklik (0 = kapalı)", [&] {
                float v = d->displacementScale();
                ImGui::BeginDisabled(!displaced);
                if (ui::SliderF("##ds", &v, -1.0f, 1.0f, displaced ? "%.3f" : "—")) edit("##ds", [&] { d->setDisplacementScale(v); }, true);
                ImGui::EndDisabled();
                mark("Yer değiştirme");
            });
            if (displaced) {
                slider("  Orta düzey", "##dm", d->displacementMidlevel(), 0, 1, [&](float v) { d->setDisplacementMidlevel(v); }, "Yüzeyin yerinde kaldığı piksel değeri (genelde 0.5)", kNone, true);
                int dl = d->displacementSubdivLevel();
                ui::Prop("  Ayrıntı", "Yer değiştirmeden önce üçgenler kaç kez bölünsün. Her adım üçgenleri dörde katlar");
                if (ui::SliderI("##dl", &dl, 0, 5)) edit("##dl", [&] { d->setDisplacementSubdivLevel(dl); }, true);
                bool dv = d->displacementVector();
                ui::Prop("  Vektör haritası", "Renkli (RGB) vektör yer değiştirme haritası");
                if (ui::Toggle("dvec", &dv)) edit(nullptr, [&] { d->setDisplacementVector(dv); }, true);
            }
            drawMapRow(e, d, TextureSlot::Opacity, "Opaklık", "1 = tam yüzey, 0 = yüzey yok. Yaprak, file ve etiket gibi kesik yüzeyler için; cam değildir, ışık kırılmadan geçer", [&] {
                float v = d->baseOpacity();
                if (ui::SliderF("##opacity", &v, 0.0f, 1.0f, "%.2f")) edit("##opacity", [&] { d->setOpacity(v); }, true);
                mark("Opaklık");
            });
            {
                // Işık yayan mesh'ler derleme sırasında ışık kaynağı olarak kaydedilir: her değişiklik yeniden derler.
                const Color3f em = d->emission();
                float power = std::max(em.r, std::max(em.g, em.b));
                Color3f ec = power > 0.0f ? em / power : Color3f(1.0f);
                drawMapRow(e, d, TextureSlot::Emission, "Işıma", "Işık yayma gücü: ekran, LED panel, ışıklı tabela. 0 = kapalı. Sahnede ışık kaynağı olarak da örneklenir", [&] {
                    if (ui::SliderF("##es", &power, 0.0f, 50.0f, power > 0.0f ? "%.2f" : "kapalı", ImGuiSliderFlags_Logarithmic)) edit("##es", [&] { d->setEmission(ec * power); }, true);
                    mark("Işıma");
                });
                if (power > 0.0f) {
                    ui::Prop("  Işıma rengi", "Harita varsa bu renkle çarpılır");
                    if (ui::ColorEdit("##ec", ec)) edit("##ec", [&] { d->setEmission(ec * power); }, true);
                }
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_VECTOR_SQUARE, "Doku yerleşimi", d->hasTextures())) {
        if (!e.draft()) {
            std::vector<SceneNode*> all, parts;
            if (SceneNode* n = m_s.graph.findByUid(e.uid)) collectMaterialNodes(*n, all);
            for (SceneNode* h : all)
                if (h->material == e.mat && h->mesh) parts.push_back(h);
            drawTexturePlacement(parts, d);
        } else if (ui::BeginProps("place")) {
            int box = d->textureMapping() == DisneyMaterial::TextureMapping::Box ? 1 : 0;
            const char* const kMap[] = {"Modelin UV'si", "Kutu"};
            ui::Prop("Eşleme", "Kutu: UV'si olmayan modellerde de çalışır, altı yönden izdüşüm");
            if (ui::Segmented("box", &box, kMap, 2))
                edit(nullptr, [&] { d->setTextureMapping(box ? DisneyMaterial::TextureMapping::Box : DisneyMaterial::TextureMapping::UV); });
            float rep = d->textureScale();
            ui::Prop("Tekrar", box ? "Sahnede 1 birimde kaç tekrar" : "Doku kaç kez tekrarlansın");
            if (ui::SliderF("##rep", &rep, 0.05f, 50.0f, "%.2f", ImGuiSliderFlags_Logarithmic)) edit("##rep", [&] { d->setTextureScale(rep); });
            TexturePlacement pl = d->texturePlacement();
            ui::Prop("Döndür");
            if (ui::SliderF("##rot", &pl.rotation, -180.0f, 180.0f, "%.0f°")) edit("##rot", [&] { d->setTexturePlacement(pl); });
            ui::Prop("En / boy", "Dikey tekrarın yataya oranı");
            if (ui::SliderF("##str", &pl.stretch, 0.1f, 10.0f, "%.2f", ImGuiSliderFlags_Logarithmic)) edit("##str", [&] { d->setTexturePlacement(pl); });
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_PALETTE, "Yüzey", !sg || d->specularTransmission() > 0.0f)) {
        if (ui::BeginProps("base")) {
            if (!sg) {
                slider("Yansıma", "##spec", d->specular(), 0, 1, [&](float v) { d->setSpecular(v); }, "Yalıtkanlarda dik açıdaki yansıma gücü (0.5 ≈ %4)", TextureSlot::Specular);
                slider("Kırılma indisi", "##ior", d->ior(), 1.0001f, 3.0f, [&](float v) { d->setIor(v); }, "Taban yalıtkanın kırılma indisi (su 1.33, cam 1.50, elmas 2.42)");
            }
            const bool wasTrans = d->specularTransmission() > 0.0f;
            begin("Geçirgenlik", "Cam gibi kırarak geçirir: 0 = opak, 1 = tam cam", TextureSlot::Transmission);
            float tr = d->specularTransmission();
            if (ui::SliderF("##spectr", &tr, 0.0f, 1.0f, "%.2f")) edit("##spectr", [&] { d->setSpecularTransmission(tr); }, (tr > 0.0f) != wasTrans);
            end(TextureSlot::Transmission);
            if (!sg && (d->metallic() > 0.0f || has(TextureSlot::Metalness)))
                color("Kenar tonu", "##et", d->edgeTint(), [&](const Color3f& c) { d->setEdgeTint(c); },
                      "Metalin sıyırma açısındaki rengi (F82). Beyaz = standart; altın ve bakırda ölçülmüş metaller kenarda hafif renk değiştirir");
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_SPARKLES, "Kaplama (vernik)", d->clearCoat() > 0.0f)) {
        if (ui::BeginProps("coat")) {
            slider("Kaplama", "##cc", d->clearCoat(), 0, 1, [&](float v) { d->setClearCoat(v); }, "Araç boyası, lake: taban üzerinde ince şeffaf parlak katman", TextureSlot::Coat);
            slider("Pürüzlülüğü", "##ccr", d->clearCoatRoughness(), 0, 1, [&](float v) { d->setClearCoatRoughness(v); }, "Verniğin kendi parlaklığı: 0 = ayna gibi, 1 = mat", TextureSlot::CoatRoughness);
            if (d->clearCoat() > 0.0f) {
                slider("Kırılma indisi", "##ccior", d->coatIor(), 1.0001f, 2.5f, [&](float v) { d->setCoatIor(v); }, "Vernik katmanının kırılma indisi (genelde 1.50)");
                color("Tonu", "##cctint", d->coatTint(), [&](const Color3f& c) { d->setCoatTint(c); }, "Vernik altından geçen ışığın rengi (beyaz = nötr)");
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_BLEND, "Kumaş ve yönlü parlama", d->anisotropy() > 0 || d->sheen() > 0 || d->diffuseTransmission() > 0 || d->diffuseRoughness() > 0)) {
        if (ui::BeginProps("adv")) {
            slider("Anizotropi", "##aniso", d->anisotropy(), 0, 1, [&](float v) { d->setAnisotropy(v); }, "Fırçalanmış metal gibi yönlü parlama", TextureSlot::Anisotropy);
            slider("Kumaş parlaklığı", "##sheen", d->sheen(), 0, 1, [&](float v) { d->setSheen(v); }, "Kadife ve kumaş kenarlarındaki yumuşak parlama (sheen)");
            if (d->sheen() > 0.0f || has(TextureSlot::SheenColor)) {
                slider("Lif dağınıklığı", "##sheenr", d->sheenRoughness(), 0.02f, 1, [&](float v) { d->setSheenRoughness(v); },
                       "Küçük: ince, keskin kenar parlaması (saten). Büyük: geniş, yumuşak hale (kadife, yün)");
                color("Kumaş rengi", "##sheenc", d->sheenColor(), [&](const Color3f& c) { d->setSheenColor(c); }, "Kenar parlamasının rengi", TextureSlot::SheenColor);
            }
            slider("Difüz pürüzlülüğü", "##diffr", d->diffuseRoughness(), 0, 1, [&](float v) { d->setDiffuseRoughness(v); },
                   "Büyüdükçe yüzey 'düzleşir': kil, beton, kumaş, toz");
            slider("Işık geçirgenliği", "##dt", d->diffuseTransmission(), 0, 1, [&](float v) { d->setDiffuseTransmission(v); }, "İnce yüzeylerde arkadan gelen ışık (silikon, kâğıt, abajur)");
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_DROPLET, "Yüzey altı saçılımı (SSS)", d->subsurface() > 0.0f)) {
        if (ui::BeginProps("sss")) {
            slider("Ağırlık", "##ssw", d->subsurface(), 0, 1, [&](float v) { d->setSubsurface(v); },
                   "Işığın yüzeyin altına girip başka yerden çıkması: mum, yeşim, ten, sabun, süt, mermer. Renk taban rengidir", TextureSlot::Subsurface);
            if (d->subsurface() > 0.0f) {
                ui::Prop("Yarıçap (R, G, B)", "Kanal başına ışığın içeride gittiği göreli mesafe. Tende kırmızı en uzağa gider: (1, 0.2, 0.1)");
                Color3f rad = d->subsurfaceRadius();
                if (tripleEdit("##ssr", rad)) edit("##ssr", [&] { d->setSubsurfaceRadius(rad); });
                ui::Prop("Ölçek", "Yarıçap çarpanı (sahne birimi, metre). Nesne boyutuna göre ayarlayın");
                float sc = d->subsurfaceScale();
                if (ui::SliderF("##sss", &sc, 1e-4f, 2.0f, "%.4f", ImGuiSliderFlags_Logarithmic)) edit("##sss", [&] { d->setSubsurfaceScale(sc); });
                slider("Anizotropi", "##ssg", d->subsurfaceAnisotropy(), -0.9f, 0.9f, [&](float v) { d->setSubsurfaceAnisotropy(v); }, "> 0 ileri saçılma (ten, yaprak)");
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_SPARKLES, "İnce film (iridesans)", d->thinFilmThickness() > 0.0f)) {
        if (ui::BeginProps("tf")) {
            slider("Kalınlık", "##tft", d->thinFilmThickness(), 0.0f, 1500.0f, [&](float v) { d->setThinFilm(v, d->thinFilmIor()); },
                   "Nanometre. 200–800 nm arası gökkuşağı renkleri: sabun köpüğü, yağ tabakası, ısıl renk almış titanyum, mercek kaplaması", kNone, false,
                   d->thinFilmThickness() > 0.0f ? "%.0f nm" : "kapalı");
            slider("Film indisi", "##tfn", d->thinFilmIor(), 1.0f, 3.0f, [&](float v) { d->setThinFilm(d->thinFilmThickness(), v); }, "Sabun 1.33, yağ 1.47, titanyum oksit 2.4");
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_SPARKLES, "Metalik pullar", d->flakeDensity() > 0.0f)) {
        if (ui::BeginProps("flk")) {
            float den = d->flakeDensity(), size = d->flakeSize(), rough = d->flakeRoughness();
            Color3f col = d->flakeColor();
            const auto apply = [&] { d->setFlakes(den, size, rough, col); };
            ui::Prop("Yoğunluk", "Araç boyasındaki metal pulların oranı. 0 = kapalı. Kaplama (vernik) ile birlikte kullanın");
            if (ui::SliderF("##fd", &den, 0.0f, 1.0f, "%.2f")) edit("##fd", apply);
            if (den > 0.0f) {
                ui::Prop("Pul boyu", "Sahne birimi (metre). Gerçek boyada ~0.02–0.1 mm; uzak çekimde büyütün");
                if (ui::SliderF("##fs", &size, 1e-5f, 0.05f, "%.5f", ImGuiSliderFlags_Logarithmic)) edit("##fs", apply);
                ui::Prop("Dağınıklık", "Pulların eğimi: 0 hepsi yüzeye paralel, 1 her yöne ışıltı");
                if (ui::SliderF("##fr", &rough, 0.0f, 1.0f, "%.2f")) edit("##fr", apply);
                ui::Prop("Pul rengi");
                if (ui::ColorEdit("##fc", col)) edit("##fc", apply);
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_DROPLET, "Kir ve kenar aşınması", d->pbrMaps().dirt.any())) {
        if (ui::BeginProps("dirt")) {
            PbrMaps m = d->pbrMaps();
            const auto apply = [&] { d->setPbrMaps(m); };
            slider("Kir", "##dirt", m.dirt.amount, 0, 1, [&](float v) { m.dirt.amount = v; apply(); },
                   "Köşelerde, oluklarda ve temas yerlerinde biriken kir. Doku bağlanırsa kirin nerede olacağını o belirler: parmak izi, leke, toz",
                   TextureSlot::DirtMask);
            if (m.dirt.amount > 0.0f) {
                ui::Prop("Kir rengi");
                if (ui::ColorEdit("##dirtc", m.dirt.color)) edit("##dirtc", apply);
                ui::Prop("Kir yarıçapı", "Köşeden ne kadar uzağa yayıldığı (sahne birimi, metre). 0: köşeye bakılmaz, kir yalnız maskeye göre");
                if (ui::SliderF("##dirtr", &m.dirt.radius, 0.0f, 0.5f, m.dirt.radius > 0.0f ? "%.4f" : "yalnız maske", ImGuiSliderFlags_Logarithmic)) edit("##dirtr", apply);
                slider("Kir pürüzlülüğü", "##dirtg", m.dirt.roughness, 0, 1, [&](float v) { m.dirt.roughness = v; apply(); }, "Toz ve çamur mat (1), yağ parlak (0,3)");
                slider("Üste çökme", "##dirts", m.dirt.settle, 0, 1, [&](float v) { m.dirt.settle = v; apply(); }, "1: yalnız yukarı bakan yüzeyler kirlenir (raftaki toz)");
            }
            slider("Kenar aşınması", "##wear", m.dirt.wearAmount, 0, 1, [&](float v) { m.dirt.wearAmount = v; apply(); },
                   "Dışbükey kenarlarda boyanın kalkıp alttaki yüzeyin görünmesi. Kapalı, kalınlığı olan modellerde çalışır");
            if (m.dirt.wearAmount > 0.0f) {
                ui::Prop("Alttaki renk");
                if (ui::ColorEdit("##wearc", m.dirt.wearColor)) edit("##wearc", apply);
                ui::Prop("Aşınma genişliği", "Kenardan içeri doğru (sahne birimi, metre)");
                if (ui::SliderF("##wearr", &m.dirt.wearRadius, 1e-4f, 0.1f, "%.4f", ImGuiSliderFlags_Logarithmic)) edit("##wearr", apply);
                slider("Alttaki metallik", "##wearm", m.dirt.wearMetallic, 0, 1, [&](float v) { m.dirt.wearMetallic = v; apply(); }, "1: boyanın altı çıplak metal, 0: ahşap, plastik, sıva");
                slider("Alttaki pürüzlülük", "##wearg", m.dirt.wearRoughness, 0, 1, [&](float v) { m.dirt.wearRoughness = v; apply(); }, nullptr);
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_CIRCLE, "Yuvarlatılmış kenarlar", d->roundEdgeRadius() > 0.0f)) {
        if (ui::BeginProps("rnd")) {
            ui::Prop("Yarıçap", "CAD modellerindeki jilet keskinliğindeki kenarlar gölgelendirmede bu yarıçapla yuvarlanır (geometri değişmez). Sahne birimi; 1–5 mm tipik");
            float r = d->roundEdgeRadius();
            if (ui::SliderF("##rnd", &r, 0.0f, 0.05f, r > 0.0f ? "%.4f" : "kapalı", ImGuiSliderFlags_Logarithmic)) edit("##rnd", [&] { d->setRoundEdgeRadius(r); });
            ui::EndProps();
        }
    }
}

// ── Özellikler → Malzeme ─────────────────────────────────────────────────

void Application::drawMaterialProps() {
    const ui::Palette& pal = ui::palette();
    if (m_s.selKind == SelectionKind::Ground) {
        ui::Hint("Zemin malzemesi Ortam sekmesinden ayarlanır.");
        if (ui::GhostButton("Ortam sekmesine git")) m_s.rightTab = 2;
        return;
    }
    SceneNode* node = selectedNode();
    if (!node) {
        ui::Hint("Malzemesini düzenlemek için bir parça seçin. Kütüphaneden bir malzemeyi parçanın üzerine "
                 "sürükleyerek de atayabilirsiniz.");
        return;
    }
    std::vector<SceneNode*> holders;
    collectMaterialNodes(*node, holders);
    if (holders.empty()) {
        if (node->type == SceneNodeType::Volume) {
            ui::Hint("Hacmin görünümü (yoğunluk, renk, ışıma) Nesne sekmesindedir.");
            if (ui::GhostButton("Nesne sekmesine git")) m_s.rightTab = 0;
            return;
        }
        ui::Hint("Bu düğümde malzemeli parça yok.");
        return;
    }
    std::shared_ptr<Material> mat = holders.front()->material;
    const int users = countUsers(*m_s.graph.root(), mat.get());

    // Önizleme küresi: malzeme değişince arka planda yeniden render edilir.
    {
        const std::string key = "sel:" + std::to_string(reinterpret_cast<uintptr_t>(mat.get()));
        MaterialPreset preview = MaterialLibrary::presetFromMaterial(*mat, "önizleme");
        static std::string lastSig;
        static std::string lastKey;
        const std::string sig = presetSignature(preview);
        if (key != lastKey || sig != lastSig) {
            m_s.thumbs.requestMaterial(key, preview, true);
            lastKey = key;
            lastSig = sig;
        }
        const float sz = 92.0f;
        const unsigned int tex = m_s.thumbs.texture(key);
        ui::ThumbCard("prev", tex, nullptr, ImVec2(sz, sz), false,
                      ImVec4(preview.baseColor.r, preview.baseColor.g, preview.baseColor.b, 1));
        ImGui::SameLine(0, 12);
        ImGui::BeginGroup();
        ImGui::PushFont(ui::fonts().semibold, 0.0f);
        ImGui::TextUnformatted(node->name.c_str());
        ImGui::PopFont();
        const bool glass = dynamic_cast<Dielectric*>(mat.get()) != nullptr;
        ImGui::TextColored(pal.textDim, "%s", glass ? "Cam (kırılma)" : "Genel yüzey (Principled)");
        if (users > 1) {
            ImGui::TextColored(pal.textFaint, "%d parçada ortak", users);
            ImGui::SameLine();
            // Paylaşımı kopar: bu düğümün parçaları malzemenin kendi kopyasını alır.
            if (ImGui::SmallButton("Bağımsız yap")) {
                pushUndo();
                auto own = cloneMaterial(*mat);
                for (SceneNode* h : holders)
                    if (h->material == mat) h->material = own;
                markDocumentChanged();
                setStatus("Malzeme bu nesneye özel yapıldı");
            }
            ui::Tooltip("Kopyalar ve aynı malzemeyi paylaşan parçalar birlikte değişir; bu nesneyi ayırır.");
        }
        if (ui::GhostButton(ICON_PALETTE "  Atölyede aç")) {
            MaterialPreset p = MaterialLibrary::presetFromMaterial(*mat, node->name);
            p.id.clear();
            openMaterialStudio(p, true);
        }
        ui::Tooltip("Malzemenin kopyasını büyük önizlemeyle ayrı pencerede düzenler. Sahnedeki, siz uygulayana dek değişmez.");
        ImGui::SameLine(0, 4);
        if (ui::IconButton(ICON_SAVE, "Kütüphaneye kaydet")) ImGui::OpenPopup("savemat");
        if (ImGui::BeginPopup("savemat")) {
            static std::string name;
            if (ImGui::IsWindowAppearing()) name = node->name;
            ImGui::TextUnformatted("Malzeme adı");
            ImGui::SetNextItemWidth(220);
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            const bool enter = ImGui::InputText("##mname", &name, ImGuiInputTextFlags_EnterReturnsTrue);
            if ((ui::PrimaryButton("Kaydet") || enter) && !name.empty()) {
                saveMaterialToLibrary(name);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::EndGroup();
    }
    ImGui::Spacing();

    // Alt sekmeler: malzemenin kendisi ve üstüne yapıştırılan etiketler (KeyShot'taki gibi ayrı).
    {
        const size_t nl = mat->labels().size();
        const std::string lt = nl ? "Etiketler (" + std::to_string(nl) + ")" : std::string("Etiketler");
        const char* tabs[] = {"Malzeme", lt.c_str()};
        ui::Segmented("mattab", &m_s.materialTab, tabs, 2);
        ImGui::Spacing();
        if (m_s.materialTab == 1) {
            drawLabelsSection(*holders.front(), mat);
            return;
        }
    }
    ImGui::Spacing();
    MaterialEdit e{mat, holders.front()->uid};
    m_matWidgets.clear();
    const ImVec2 at = ImGui::GetWindowPos();
    m_matPanel = {ImVec4(at.x, at.y, at.x + ImGui::GetWindowWidth(), at.y + ImGui::GetWindowHeight()), e}; // üstüne bırakılan haritalar bu malzemeye
    drawMaterialEditor(e);
}

} // namespace photon
