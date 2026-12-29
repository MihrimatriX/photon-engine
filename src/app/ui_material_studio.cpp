// ui_material_studio.cpp — Kullanıcının kendi malzemeleri: "Malzeme atölyesi" (başlangıç ekranı, önizleme nesnesi),
// birden çok doku setinden malzeme kuran pencere ve kütüphanedeki "Benim malzemelerim"in kaydetme, silme, taşıma işlemleri.
#include "app/application.h"
#include "app/ui_common.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "io/mtlx_exporter.h"
#include "materials/disney.h"
#include "scene/material_package.h"
#include "scene/model_import.h"
#include "ui/file_dialog.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <imgui_stdlib.h>
#include <algorithm>
#include <utility>
#include <cctype>
#include <cmath>

namespace photon {

namespace {

/// Yalnız harf ve rakam, küçük harf: "Leather_Red.003" ↔ "leather red".
std::string plain(const std::string& s) {
    std::string out;
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) out += static_cast<char>(std::tolower(u));
        else if (u >= 0x80) out += c;
    }
    return out;
}

ImTextureID texId(unsigned int t) { return static_cast<ImTextureID>(static_cast<intptr_t>(t)); }

constexpr const char* kDefaultCategory = "Benim";

} // namespace

std::string Application::userMaterialDir() const { return pathToUtf8(pathFromUtf8(m_s.userDir) / "materials"); }

void Application::refreshMaterialThumb(const MaterialPreset& p) { m_s.thumbs.requestMaterial("mat:" + p.id, libraryThumbnailPreset(p), true); }

// ── Atölye ───────────────────────────────────────────────────────────────

bool Application::keepDraft(std::function<void()> next) {
    MaterialStudio& st = m_studio;
    if (!st.open || st.starting || !st.mat || !st.dirty) return false;
    st.next = std::move(next);
    st.askClose = true;
    ImGui::SetWindowFocus("###matstudio");
    return true;
}

void Application::openMaterialStudio() {
    MaterialStudio& st = m_studio;
    if (keepDraft([this] { openMaterialStudio(); })) return;
    if (st.starters.empty()) {
        st.starters = materialStarters(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "textures"));
        for (const MaterialStarter& s : st.starters) m_s.thumbs.requestMaterial("mat:" + s.preset.id, s.preset);
        for (const MaterialStarter& s : materialGraphTemplates()) m_s.thumbs.requestMaterial("mat:" + s.preset.id, s.preset);
    }
    st.open = st.starting = true;
    ++st.session;
    ImGui::SetWindowFocus("###matstudio");
}

void Application::openNodeStudio() {
    if (keepDraft([this] { openNodeStudio(); })) return;
    MaterialPreset p;
    p.name = "Yeni malzeme";
    p.baseColor = Color3f(0.5f);
    p.roughness = 0.5f;
    openMaterialStudio(p, true);
    setGraphView(true);
    m_studio.dirty = false;
}

void Application::openMaterialStudio(const MaterialPreset& preset, bool asCopy) {
    MaterialStudio& st = m_studio;
    if (keepDraft([this, preset, asCopy] { openMaterialStudio(preset, asCopy); })) return;
    st.open = true;
    st.starting = false;
    st.info = preset;
    if (asCopy) {
        st.info.user = false;
        st.info.id.clear();
        st.info.file.clear();
        st.info.tags.clear();
        st.info.category = kDefaultCategory;
    }
    st.mat = MaterialLibrary::createMaterial(preset);
    st.undo.clear();
    st.redo.clear();
    st.undoKey = 0;
    st.dirty = asCopy;
    ++st.rev;
    ++st.session;
    m_graph.view = preset.graph != nullptr;
    m_graph.widen = m_graph.fit = m_graph.view;
    m_graph.sel.clear();
    m_graph.drag = GraphEditor::Drag::None;
    ImGui::SetWindowFocus("###matstudio");
}

void Application::studioUndo(bool redo) {
    MaterialStudio& st = m_studio;
    auto& from = redo ? st.redo : st.undo;
    auto& to = redo ? st.undo : st.redo;
    if (from.empty() || !st.mat) return;
    to.push_back(MaterialLibrary::presetFromMaterial(*st.mat, st.info.name));
    st.mat = MaterialLibrary::createMaterial(from.back());
    from.pop_back();
    st.undoKey = 0;
    st.dirty = true;
    ++st.rev;
}

void Application::withStudioFiles(const std::string& label, std::function<void(const std::shared_ptr<Material>&)> then) {
    if (!m_studio.mat) return;
    const std::shared_ptr<Material> copy = cloneMaterial(*m_studio.mat);
    const auto d = std::dynamic_pointer_cast<DisneyMaterial>(copy);
    if (d && d->graph() && d->graph()->nodes.size() <= 1) d->setGraph(nullptr); // boş grafik taşınmaz
    if (!d || !d->graph() || graphDrivenSlots(*d->graph()).empty()) {
        then(copy);
        return;
    }
    runAsync(label, [this, d, then]() -> std::function<void()> {
        std::string error;
        try {
            const GraphMaps maps = GraphBaker().files(*d->graph(), &error);
            if (maps.empty() && error.empty()) error = "grafik hesaplanamadı";
            if (error.empty()) applyGraphMaps(*d, maps);
        } catch (const std::exception& e) {
            error = e.what();
        }
        return [this, d, then, error] {
            if (!error.empty()) setStatus("Dokular hazırlanamadı: " + error, true);
            then(error.empty() ? d : nullptr);
        };
    });
}

void Application::saveStudioMaterial(bool closeAfter) {
    MaterialStudio& st = m_studio;
    if (!st.mat || st.saving == st.session) return; // önceki kayıt sürüyor
    MaterialPreset meta = st.info;
    if (meta.name.empty()) meta.name = "Yeni malzeme";
    if (meta.category.empty()) meta.category = kDefaultCategory;
    const uint64_t session = st.session;
    st.saving = session;
    st.dirty = false; // kayıt sürerken yapılan değişiklik yeniden işaretler
    withStudioFiles("Dokular kaydediliyor: " + meta.name, [this, meta, session, closeAfter](const std::shared_ptr<Material>& mat) {
        MaterialStudio& studio = m_studio;
        const bool same = studio.session == session;
        if (studio.saving == session) studio.saving = 0;
        std::string error;
        MaterialPreset p;
        bool ok = mat != nullptr;
        if (ok) {
            p = MaterialLibrary::presetFromMaterial(*mat, meta.name);
            p.id = meta.id;
            p.file = meta.file;
            p.user = meta.user;
            p.tags = meta.tags;
            p.category = meta.category;
            ok = m_s.materials.saveUserPreset(p, userMaterialDir(), &error);
            if (!ok) setStatus("Malzeme kaydedilemedi: " + error, true);
        }
        if (!ok) {
            if (same) studio.dirty = true;
            studio.next = nullptr;
            return;
        }
        refreshMaterialThumb(p);
        if (same) {
            const std::string name = studio.info.name, category = studio.info.category;
            studio.info = p;
            if (!name.empty()) studio.info.name = name;
            if (!category.empty()) studio.info.category = category;
            if (closeAfter && !studio.dirty) studio.open = false;
        }
        m_s.showLibrary = true;
        m_s.leftTab = 0;
        m_s.librarySearch.clear();
        m_s.materialCategory = p.category;
        setStatus("Kütüphaneye kaydedildi: " + p.name);
    });
}

void Application::drawStudioInfo() {
    MaterialStudio& st = m_studio;
    if (!ui::BeginProps("studioinfo", 0.28f)) return;
    ui::Prop("Ad");
    if (ImGui::InputTextWithHint("##name", "Yeni malzeme", &st.info.name)) st.dirty = true;
    ui::Prop("Kategori", "Kütüphanede hangi başlık altında dursun. Yeni bir ad da yazabilirsiniz");
    const float arrow = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - arrow - 4.0f);
    if (ImGui::InputTextWithHint("##cat", kDefaultCategory, &st.info.category)) st.dirty = true;
    ImGui::SameLine(0, 4);
    if (ui::IconButton(ICON_CHEVRON_DOWN, "Var olan kategoriler")) ImGui::OpenPopup("cats");
    if (ImGui::BeginPopup("cats")) {
        for (const std::string& c : m_s.materials.categories())
            if (ImGui::Selectable(c.c_str(), c == st.info.category)) st.info.category = c, st.dirty = true;
        ImGui::EndPopup();
    }
    ui::EndProps();
}

void Application::setPreviewShape(PreviewShape shape) {
    MaterialStudio& st = m_studio;
    if (shape == PreviewShape::Model && !st.look.model) {
        if (!st.modelPath.empty()) loadPreviewModel(st.modelPath);
        return;
    }
    if (st.look.shape == shape) return;
    st.look.shape = shape;
    st.look.zoom = 1.0f;
    ++st.rev;
    savePrefs();
}

void Application::loadPreviewModel(const std::string& path, bool show) {
    if (m_studio.modelLoading) return;
    m_studio.modelLoading = true;
    runAsync("Önizleme modeli yükleniyor: " + ui::fileName(path), [this, path, show]() -> std::function<void()> {
        std::string error;
        auto model = std::make_shared<PreviewModel>();
        try {
            if (const std::unique_ptr<SceneNode> root = importModelFile(path, &error)) *model = makePreviewModel(*root, ui::fileName(path));
        } catch (const std::exception& e) {
            error = e.what();
        }
        model->path = path;
        return [this, path, show, model, error] {
            MaterialStudio& st = m_studio;
            st.modelLoading = false;
            if (!model->mesh) {
                setStatus("Önizleme modeli açılamadı: " + (error.empty() ? "içinde yüzey yok" : error), true);
                if (st.modelPath == path) st.modelPath.clear();
                if (st.look.shape == PreviewShape::Model && !st.look.model) st.look.shape = PreviewShape::Tester, ++st.rev;
                return;
            }
            st.look.model = model;
            st.modelPath = path;
            if (show) {
                st.look.shape = PreviewShape::Model;
                st.look.zoom = 1.0f;
            }
            ++st.rev;
            savePrefs();
        };
    });
}

void Application::usePartAsPreview(const SceneNode& part) {
    auto model = std::make_shared<PreviewModel>(makePreviewModel(part, part.name));
    if (!model->mesh) {
        setStatus("Bu parçada önizlenecek yüzey yok", true);
        return;
    }
    m_studio.look.model = model;
    m_studio.look.shape = PreviewShape::Model;
    m_studio.look.zoom = 1.0f;
    ++m_studio.rev;
}

void Application::drawPreviewObjectPicker(float width) {
    MaterialStudio& st = m_studio;
    static constexpr PreviewShape kOrder[] = {PreviewShape::Tester, PreviewShape::Ball, PreviewShape::Cube, PreviewShape::Sheet, PreviewShape::Ring, PreviewShape::Model};
    static const char* const kNames[] = {"Test objesi", "Küre", "Küp", "Levha", "Halka", "Modelim"};
    int at = static_cast<int>(std::find(std::begin(kOrder), std::end(kOrder), st.look.shape) - std::begin(kOrder));
    const float h = ImGui::GetFrameHeight(), room = width - h - 4.0f;
    bool menu = false;
    auto pick = [&](int i) {
        if (kOrder[i] == PreviewShape::Model && !st.look.model && st.modelPath.empty()) menu = true; // önce hangi model?
        else setPreviewShape(kOrder[i]);
    };
    if (room > 380.0f * m_s.dpiScale) {
        if (int i = at; ui::Segmented("shape", &i, kNames, 6, room)) pick(i);
    } else {
        ImGui::SetNextItemWidth(room);
        if (ImGui::BeginCombo("##shape", kNames[at])) {
            for (int i = 0; i < 6; ++i)
                if (ImGui::Selectable(kNames[i], i == at)) pick(i);
            ImGui::EndCombo();
        }
    }
    m_matWidgets.emplace_back("shape", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
    ImGui::SameLine(0, 4.0f);
    menu = ui::IconButton(ICON_FOLDER_OPEN, "Kendi modelinizi ya da sahnedeki parçayı önizleme nesnesi yapın") || menu;
    m_matWidgets.emplace_back("shapemenu", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
    if (menu) ImGui::OpenPopup("previewmodel");
    if (ImGui::BeginPopup("previewmodel")) {
        if (st.look.model) {
            ImGui::TextDisabled("%s", ui::Elide(st.look.model->name, 260.0f * m_s.dpiScale).c_str());
            ImGui::Separator();
        }
        if (ImGui::MenuItem(ICON_FOLDER_OPEN "  Model dosyası seç…")) {
            std::string path = st.modelPath;
            const std::string all = supportedModelPatterns();
            const FileDialogFilter f[] = {{"3B modeller", all.c_str()}, {"Tüm dosyalar", "*.*"}};
            if (showFileDialog(path, FileDialogMode::Open, "Önizleme modeli", f, 2)) loadPreviewModel(path);
        }
        const SceneNode* sel = selectedNode();
        if (ImGui::MenuItem((ICON_BOX "  Sahnedeki seçili parça" + (sel ? ": " + ui::Elide(sel->name, 160.0f * m_s.dpiScale) : std::string())).c_str(), nullptr, false, sel != nullptr)) usePartAsPreview(*sel);
        m_matWidgets.emplace_back("usepart", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
        ImGui::EndPopup();
    }
}

void Application::drawStudioPreview(float side) {
    MaterialStudio& st = m_studio;
    const ui::Palette& pal = ui::palette();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + side, a.y + side);
    if (st.look.shape == PreviewShape::Model && !st.look.model && !st.modelPath.empty()) loadPreviewModel(st.modelPath); // önceki oturumdan
    ImGui::InvisibleButton("preview", ImVec2(side, side), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hot = ImGui::IsItemHovered();
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    bool view = false;
    if (ImGui::IsItemActivated()) st.lighting = ImGui::IsMouseDown(ImGuiMouseButton_Right) || io.KeyShift;
    if (ImGui::IsItemActive() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        if (st.lighting) {
            st.look.light += io.MouseDelta.x * 0.5f;
        } else {
            st.look.yaw += io.MouseDelta.x * 0.5f;
            st.look.pitch = std::clamp(st.look.pitch + io.MouseDelta.y * 0.35f, -12.0f, 65.0f);
        }
        view = true;
    }
    if (hot) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY); // tekerlek pencereyi kaydırmasın
        if (io.MouseWheel != 0.0f) {
            const float z = std::clamp(st.look.zoom * std::pow(1.15f, io.MouseWheel), 0.6f, 6.0f);
            view = view || z != st.look.zoom;
            st.look.zoom = z;
        }
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            st.look.yaw = st.look.pitch = st.look.light = 0.0f;
            st.look.zoom = 1.0f;
            view = true;
        }
    }
    ui::Tooltip("Sürükle: döndür  ·  Tekerlek: yakınlaş\nSağ tuşla (ya da Shift ile) sürükle: ışığı çevir\nÇift tık: başa dön");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, ui::col(pal.bg2), 10.0f);
    // Önizleme: her değişiklikte yeniden; ekran çözünürlüğünde.
    const int px = std::clamp(static_cast<int>(side), 256, 640);
    // Grafiğin yeni dokuları yoldaysa beklenir: yoksa eski dokularla boşuna render edilirdi.
    const bool coming = st.rev != st.shown && m_graph.shown != m_graph.rev && !m_graph.fresh;
    if ((st.rev != st.shown || view || px != st.previewSize) && !coming) {
        if (st.rev != st.shown && !m_graph.fresh) st.applied = false;
        std::string hdr;
        for (const auto& env : m_s.environments)
            if (env.id == "studio_small_09") hdr = env.path;
        st.preview.start(hdr, &m_s.envCache);
        st.preview.request(cloneMaterial(*st.mat), st.look, px, 96);
        st.shown = st.rev;
        st.previewSize = px;
    }
    st.preview.upload();
    if (st.preview.texture()) dl->AddImageRounded(texId(st.preview.texture()), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 10.0f);
    if (const float prog = st.preview.progress(); prog < 1.0f) dl->AddRectFilled(ImVec2(a.x + 10.0f, b.y - 5.0f), ImVec2(a.x + 10.0f + (side - 20.0f) * prog, b.y - 3.0f), IM_COL32(255, 255, 255, 130), 1.0f);
    if (m_fileHover.active && m_fileHover.models && overStudio(m_fileHover.at)) {
        dl->AddRectFilled(a, b, ui::col(pal.bg0, 0.62f), 10.0f);
        dl->AddRect(a, b, ui::col(pal.accent), 10.0f, 0, 2.5f);
        const char* const text = ICON_BOX "  Bırakın: önizleme bu modelle";
        const ImVec2 ts = ImGui::CalcTextSize(text);
        dl->AddText(ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), ui::col(pal.text), text);
    }
    drawMapDropOverlay(a, b, "Bırakın: adlarından yerleşir");
    m_matWidgets.clear();
    m_matWidgets.emplace_back("preview", ImVec4(a.x, a.y, b.x, b.y));
}

void Application::drawMaterialStudio() {
    MaterialStudio& st = m_studio;
    st.focused = false;
    if (!st.open && st.next) std::exchange(st.next, nullptr)(); // eski taslak kaydedildi ya da bırakıldı
    if (!st.open) return;
    const ui::Palette& pal = ui::palette();
    const float s = m_s.dpiScale;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (m_graph.widen) {
        // Düğümlere geçince pencere büyür (küçülmez), ortası yerinde kalır.
        m_graph.widen = false;
        const bool shown = st.rect.z > st.rect.x;
        const float w = std::max(shown ? st.rect.z - st.rect.x : 0.0f, std::min(1380.0f * s, vp->Size.x - 48.0f)), h = std::max(shown ? st.rect.w - st.rect.y : 0.0f, std::min(840.0f * s, vp->Size.y - 72.0f));
        const float cx = shown ? (st.rect.x + st.rect.z) * 0.5f : vp->GetCenter().x, cy = shown ? (st.rect.y + st.rect.w) * 0.5f : vp->GetCenter().y;
        ImGui::SetNextWindowPos(ImVec2(std::clamp(cx - w * 0.5f, vp->Pos.x, std::max(vp->Pos.x, vp->Pos.x + vp->Size.x - w)), std::clamp(cy - h * 0.5f, vp->Pos.y, std::max(vp->Pos.y, vp->Pos.y + vp->Size.y - h))));
        ImGui::SetNextWindowSize(ImVec2(w, h));
    } else {
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(std::min(1040.0f * s, vp->Size.x - 48.0f), std::min(740.0f * s, vp->Size.y - 72.0f)), ImGuiCond_Appearing);
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(720.0f * s, 480.0f * s), ImVec2(FLT_MAX, FLT_MAX));
    bool open = true;
    const std::string title = std::string(ICON_PALETTE "  Malzeme atölyesi") + (st.starting || !st.mat ? "" : "  ·  " + (st.info.name.empty() ? std::string("Yeni malzeme") : st.info.name) + (st.dirty ? " *" : "")) + "###matstudio";
    const bool visible = ImGui::Begin(title.c_str(), &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking);
    if (!open) {
        st.next = nullptr;
        if (st.dirty && st.mat && !st.starting) st.askClose = true;
        else st.open = false;
    }
    if (!visible) {
        ImGui::End();
        return;
    }
    st.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    st.rect = ImVec4(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y, ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetWindowPos().y + ImGui::GetWindowHeight());

    if (st.starting) {
        // ── Nereden başlayalım? ──
        ImGui::PushFont(ui::fonts().semibold, ui::fonts().baseSize * 1.35f);
        ImGui::TextUnformatted("Nereden başlayalım?");
        ImGui::PopFont();
        ImGui::Spacing();
        const SceneNode* from = selectedNode();
        const float gap = 12.0f * s, footer = from && from->material ? ImGui::GetFrameHeight() + 14.0f * s : 0.0f;
        ImGui::BeginChild("starters", ImVec2(0, ImGui::GetContentRegionAvail().y - footer));
        const float avail = ImGui::GetContentRegionAvail().x;
        const int cols = std::max(2, static_cast<int>((avail + gap) / (128.0f * s + gap)));
        const float cell = std::floor((avail - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols)), hText = 40.0f * s;
        const MaterialStarter* chosen = nullptr;
        m_matWidgets.clear();
        drawMapsCard();
        auto heading = [&](const char* title, const char* hint) {
            ImGui::Dummy(ImVec2(0, 10.0f * s));
            ImGui::PushFont(ui::fonts().semibold, 0.0f);
            ImGui::TextUnformatted(title);
            ImGui::PopFont();
            ui::Hint(hint);
            ImGui::Spacing();
        };
        auto grid = [&](const std::vector<MaterialStarter>& list) {
        for (size_t i = 0; i < list.size(); ++i) {
            const MaterialStarter& m = list[i];
            if (i % static_cast<size_t>(cols) != 0) ImGui::SameLine(0, gap);
            ImGui::PushID(m.preset.id.c_str());
            const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + cell, a.y + cell + hText);
            if (ImGui::InvisibleButton("start", ImVec2(cell, cell + hText))) chosen = &m;
            const bool hot = ImGui::IsItemHovered();
            ImGui::PopID();
            if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(a, b, ui::col(hot ? pal.bg3 : pal.bg2), 10.0f);
            const ImVec2 i1(b.x, a.y + cell);
            if (const unsigned int tex = m_s.thumbs.texture("mat:" + m.preset.id)) dl->AddImageRounded(texId(tex), a, i1, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 10.0f, ImDrawFlags_RoundCornersTop);
            if (hot) dl->AddRect(a, b, ui::col(pal.accent), 10.0f, 0, 2.0f);
            dl->AddText(ui::fonts().semibold, ImGui::GetFontSize(), ImVec2(a.x + 10.0f * s, i1.y + 5.0f * s), ui::col(pal.text), ui::Elide(m.preset.name, cell - 20.0f * s).c_str());
            dl->AddText(ui::fonts().regular, ImGui::GetFontSize() * 0.88f, ImVec2(a.x + 10.0f * s, i1.y + 21.0f * s), ui::col(pal.textDim), ui::Elide(m.hint, (cell - 20.0f * s) / 0.88f).c_str());
            m_matWidgets.emplace_back("start:" + m.preset.id, ImVec4(a.x, a.y, b.x, b.y));
            if ((i + 1) % static_cast<size_t>(cols) == 0) ImGui::Dummy(ImVec2(0, gap - ImGui::GetStyle().ItemSpacing.y));
        }
        };
        heading("Hazır bir türden", "Rengini, haritalarını ve her ayarını sonra değiştirirsiniz.");
        grid(st.starters);
        heading("Düğüm grafiğiyle", "Dokusu dosyadan değil hesaptan gelir: her ölçüsü ve rengi değişir, dikiş görünmez.");
        grid(materialGraphTemplates());
        ImGui::EndChild();
        SceneNode* sel = selectedNode();
        if (sel && sel->material) {
            if (ui::GhostButton((ICON_PIPETTE "  Seçili parçadan: " + ui::Elide(sel->name, 180.0f * s)).c_str())) {
                MaterialPreset p = MaterialLibrary::presetFromMaterial(*sel->material, sel->name);
                openMaterialStudio(p, true);
            }
        }
        if (chosen) {
            MaterialPreset p = chosen->preset;
            openMaterialStudio(p, true);
            st.dirty = false; // henüz bir şey yapılmadı: kapatırken sorulmasın
        }
        drawMapDropOverlay(ImVec2(st.rect.x + 6.0f, st.rect.y + ImGui::GetFrameHeight() + 6.0f), ImVec2(st.rect.z - 6.0f, st.rect.w - 6.0f), "Bırakın: haritalardan yeni malzeme kurulur");
        ImGui::End();
        return;
    }
    if (!st.mat) {
        ImGui::End();
        return;
    }

    MaterialEdit e{st.mat, 0};
    const auto d = std::dynamic_pointer_cast<DisneyMaterial>(st.mat);
    pollGraph();
    m_graph.widgets.clear();
    const bool nodes = m_graph.view && d && d->graph();
    const float footer = ImGui::GetFrameHeight() + 16.0f * s, bodyH = ImGui::GetContentRegionAvail().y - footer;
    // Sol: önizleme kare kalsın, altında şekil ve ad (düğümlerde seçili düğümün ayarları).
    const float side = nodes ? std::floor(std::clamp(bodyH * 0.42f, 220.0f * s, 310.0f * s))
                             : std::floor(std::clamp(std::min(ImGui::GetContentRegionAvail().x * 0.46f, bodyH - 150.0f * s), 220.0f * s, 640.0f * s));
    ImGui::BeginChild("studioleft", ImVec2(side, bodyH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    {
        drawStudioPreview(side);
        drawPreviewObjectPicker(side);
        ImGui::Spacing();
        if (nodes) {
            ImGui::BeginChild("nodeprops", ImVec2(0, 0));
            drawGraphPanel(e, d);
            ImGui::EndChild();
        } else {
            drawStudioInfo();
        }
    }
    ImGui::EndChild();
    ImGui::SameLine(0, 14.0f * s);
    ImGui::BeginChild("studioright", ImVec2(0, bodyH), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    {
        int view = nodes ? 1 : 0;
        const char* const kViews[] = {ICON_SLIDERS_HORIZONTAL "  Ayarlar", ICON_WORKFLOW "  Düğümler"};
        ImGui::BeginDisabled(!d);
        if (ui::Segmented("view", &view, kViews, 2, 220.0f * s)) setGraphView(view == 1);
        ImGui::EndDisabled();
        m_matWidgets.emplace_back("view", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
        ui::Tooltip(d ? "Düğümler: dokuları ve desenleri birbirine bağlayarak malzeme kurun" : "Düğümler genel yüzey malzemesinde çalışır; cam için Ayarlar'ı kullanın");
        if (nodes) {
            ImGui::SameLine(0, 14.0f * s);
            drawGraphToolbar(e, d);
            if (const auto now = std::dynamic_pointer_cast<DisneyMaterial>(e.mat); now && now->graph()) drawGraphCanvas(e, now); // hazır grafik seçilmiş olabilir
        } else {
            ImGui::Spacing();
            ImGui::BeginChild("studioedit", ImVec2(0, 0));
            drawMaterialEditor(e);
            ImGui::EndChild();
        }
    }
    ImGui::EndChild();

    // ── Alt çubuk ──
    ImGui::Separator();
    if (ui::IconButton(ICON_UNDO_2, "Geri al (Ctrl+Z)")) studioUndo(false);
    ImGui::SameLine(0, 4);
    if (ui::IconButton(ICON_REDO_2, "Yinele (Ctrl+Y)")) studioUndo(true);
    ImGui::SameLine(0, 4);
    if (ui::GhostButton(ICON_FILE_PLUS "  Yeni")) openMaterialStudio();
    ui::Tooltip("Başlangıç türlerine dön");
    const char* const applyText = ICON_ARROW_RIGHT "  Seçili parçaya uygula";
    const char* const saveText = st.info.user ? ICON_SAVE "  Kaydet" : ICON_SAVE "  Kütüphaneye kaydet";
    const float padX = ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
    ImGui::PushFont(ui::fonts().semibold, 0.0f);
    const float saveW = ImGui::CalcTextSize(saveText).x + padX;
    ImGui::PopFont();
    const float applyW = ImGui::CalcTextSize(applyText).x + padX;
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - saveW - applyW - 8.0f);
    SceneNode* sel = selectedNode();
    ImGui::BeginDisabled(!sel);
    if (ui::GhostButton(applyText, ImVec2(applyW, 0)) && sel) {
        const std::string name = st.info.name.empty() ? "Yeni malzeme" : st.info.name;
        withStudioFiles("Dokular hazırlanıyor: " + name, [this, uid = sel->uid, name, session = st.session](const std::shared_ptr<Material>& mat) {
            if (!mat) return;
            applyMaterialPreset(uid, MaterialLibrary::presetFromMaterial(*mat, name));
            if (m_studio.session == session) m_studio.applied = true;
        });
    }
    m_matWidgets.emplace_back("apply", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
    ImGui::EndDisabled();
    ui::Tooltip(sel ? ("Sahnedeki \"" + sel->name + "\" parçasına").c_str() : "Önce sahnede bir parça seçin");
    ImGui::SameLine(0, 8);
    if (ui::PrimaryButton(saveText, ImVec2(saveW, 0))) saveStudioMaterial();
    m_matWidgets.emplace_back("save", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));

    if (st.askClose) {
        st.askClose = false;
        ImGui::OpenPopup("Malzeme kaydedilsin mi?###studioclose");
    }
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth() * 0.5f, ImGui::GetWindowPos().y + ImGui::GetWindowHeight() * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Malzeme kaydedilsin mi?###studioclose", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Bu malzemede kütüphaneye kaydedilmemiş değişiklikler var.");
        ImGui::Spacing();
        if (ui::PrimaryButton("Kaydet")) {
            saveStudioMaterial(true); // kayıt bitince kapanır; hata olursa açık kalır
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ui::GhostButton("Kaydetme")) {
            st.open = false;
            ImGui::CloseCurrentPopup();
        }
        m_matWidgets.emplace_back("close:discard", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
        ImGui::SameLine();
        if (ui::GhostButton("Vazgeç") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            st.next = nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}

// ── Dosya: dışa / içe aktarma ve silme ───────────────────────────────────

void Application::exportMaterialDialog(const MaterialPreset& preset, bool materialX) {
    std::string path = preset.name + (materialX ? ".mtlx" : ".photonmat");
    FileDialogFilter f[] = {{materialX ? "MaterialX" : "Photon malzemesi (dokular içinde)", materialX ? "*.mtlx" : "*.photonmat"}};
    if (!showFileDialog(path, FileDialogMode::Save, "Malzemeyi dışa aktar", f, 1)) return;
    if (materialX) {
        exportMaterialX(preset, path);
        return;
    }
    if (!isMaterialPackage(path)) path += ".photonmat";
    std::string error;
    const bool ok = exportMaterialPackage(preset, path, &error);
    setStatus(ok ? "Malzeme dışa aktarıldı: " + path : "Dışa aktarılamadı: " + error, !ok);
}

void Application::exportMaterialX(const MaterialPreset& preset, const std::string& path) {
    std::string error;
    std::vector<std::string> notes;
    const auto material = MaterialLibrary::createMaterial(preset);
    if (!material || !exportMaterialToMtlx(path, *material, preset.name, MtlxSurfaceModel::OpenPBR, &error, &notes)) {
        setStatus("Dışa aktarılamadı: " + error, true);
        return;
    }
    std::string left;
    for (const std::string& n : notes) left += (left.empty() ? "" : ", ") + n;
    setStatus("MaterialX yazıldı: " + ui::fileName(path) + (left.empty() ? "" : "  ·  aktarılmayan: " + left), false);
}

void Application::importMaterialPackageFile(const std::string& path) {
    std::string error;
    const std::string id = importMaterialPackage(path, m_s.materials, userMaterialDir(), &error);
    const MaterialPreset* p = id.empty() ? nullptr : m_s.materials.findById(id);
    if (!p) {
        setStatus("Malzeme açılamadı (" + ui::fileName(path) + "): " + error, true);
        return;
    }
    refreshMaterialThumb(*p);
    m_s.leftTab = 0;
    m_s.materialCategory = p->category;
    setStatus("Kütüphaneye eklendi: " + p->name);
}

void Application::openMaterialFileDialog() {
    std::string path;
    const bool mtlx = materialFileImportAvailable();
    FileDialogFilter f[] = {{mtlx ? "Malzemeler (.photonmat, .mtlx)" : "Photon malzemesi", mtlx ? "*.photonmat;*.mtlx" : "*.photonmat"}};
    if (!showFileDialog(path, FileDialogMode::Open, "Malzeme dosyası aç", f, 1)) return;
    if (isMaterialPackage(path)) importMaterialPackageFile(path);
    else importMaterialXFile(path);
}

void Application::drawDeleteMaterialPrompt() {
    if (m_deleteMaterial.empty()) return;
    const MaterialPreset* p = m_s.materials.findById(m_deleteMaterial);
    if (!p) {
        m_deleteMaterial.clear();
        return;
    }
    const char* const kId = "Malzeme silinsin mi?###matdelete";
    if (!ImGui::IsPopupOpen(kId)) ImGui::OpenPopup(kId);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(kId, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("\"%s\" kütüphaneden kalıcı olarak silinecek.", p->name.c_str());
        ui::Hint("Bu malzemeyi kullanan sahneler değişmez.");
        ImGui::Spacing();
        bool close = false;
        if (ui::PrimaryButton(ICON_TRASH_2 "  Sil")) {
            const std::string name = p->name, id = p->id;
            if (m_s.materials.removeUserPreset(id)) {
                std::erase(m_s.favoriteMaterials, id);
                savePrefs();
                if (m_studio.info.id == id) { // atölyede açıksa kaydedilmemiş yeni malzemeye döner
                    m_studio.info.id.clear();
                    m_studio.info.file.clear();
                    m_studio.info.user = false;
                    m_studio.dirty = true;
                }
                const auto cats = m_s.materials.categories();
                if (std::find(cats.begin(), cats.end(), m_s.materialCategory) == cats.end()) m_s.materialCategory.clear();
                setStatus("Malzeme silindi: " + name);
            } else {
                setStatus("Malzeme silinemedi: " + name, true);
            }
            close = true;
        }
        ImGui::SameLine();
        close = ui::GhostButton("Vazgeç") || ImGui::IsKeyPressed(ImGuiKey_Escape) || close;
        if (close) {
            m_deleteMaterial.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// ── Doku setinden malzeme ────────────────────────────────────────────────

void Application::openTextureSets(const std::vector<std::string>& images) {
    TextureSetsUi& u = m_texSets;
    u.sets = recognizeTextureSets(images);
    if (u.sets.empty()) {
        setStatus("Klasörde resim yok", true);
        return;
    }
    u.pick.assign(u.sets.size(), 1);
    u.signature.assign(u.sets.size(), {});
    u.sel = 0;
    u.open = true;
    // Yönü adında yazmayan normal haritalarına resmin kendisinden bakılır.
    for (const TextureSet& set : u.sets) {
        const TextureSetFile* n = set.find(TextureRole::Normal);
        if (!n || set.normalFromName) continue;
        const std::string path = n->path;
        runAsync("Normal haritası inceleniyor", [this, path]() -> std::function<void()> {
            const std::vector<std::string> files = textureFiles(path);
            const auto img = files.empty() ? std::nullopt : loadImageLDR(files.front(), TextureEncoding::Linear);
            const bool dx = img && detectDirectXNormal(*img);
            return [this, path, dx] {
                for (TextureSet& s : m_texSets.sets)
                    if (const TextureSetFile* f = s.find(TextureRole::Normal); f && f->path == path) s.normalDirectX = dx;
            };
        });
    }
}

std::vector<uint64_t> Application::partsMatchingName(const std::string& name) const {
    std::vector<uint64_t> out;
    const std::string key = plain(name);
    if (key.size() < 3 || !m_s.graph.root()) return out;
    std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
        if (n.material) {
            const std::string part = plain(n.name);
            if (part.size() >= 3 && (part.find(key) != std::string::npos || key.find(part) != std::string::npos)) out.push_back(n.uid);
        }
        for (const auto& c : n.children) walk(*c);
    };
    walk(*m_s.graph.root());
    return out;
}

void Application::drawTextureSetsWindow() {
    TextureSetsUi& u = m_texSets;
    u.focused = false;
    if (!u.open || u.sets.empty()) return;
    const ui::Palette& pal = ui::palette();
    const float s = m_s.dpiScale;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(900.0f * s, 580.0f * s), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(ImVec2(660.0f * s, 400.0f * s), ImVec2(FLT_MAX, FLT_MAX));
    if (!ImGui::Begin(ICON_LAYERS "  Doku setinden malzeme###texsets", &u.open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    u.focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    u.sel = std::clamp(u.sel, 0, static_cast<int>(u.sets.size()) - 1);
    const float footer = ImGui::GetFrameHeight() + 16.0f * s, bodyH = ImGui::GetContentRegionAvail().y - footer;

    // Önizleme küreleri: set değiştikçe yeniden.
    for (size_t i = 0; i < u.sets.size() && i < 60; ++i) {
        const MaterialPreset p = presetFromTextureSet(u.sets[i]);
        const std::string sig = presetSignature(p);
        if (sig != u.signature[i]) {
            u.signature[i] = sig;
            m_s.thumbs.requestMaterial("texset:" + std::to_string(i), p, true);
        }
    }

    ImGui::BeginChild("sets", ImVec2(250.0f * s, bodyH), ImGuiChildFlags_None);
    ui::Hint(u.sets.size() == 1 ? "1 malzeme bulundu" : (std::to_string(u.sets.size()) + " malzeme bulundu").c_str());
    for (size_t i = 0; i < u.sets.size(); ++i) {
        const TextureSet& set = u.sets[i];
        ImGui::PushID(static_cast<int>(i));
        const float h = 52.0f * s, w = ImGui::GetContentRegionAvail().x;
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
        ImGui::SetNextItemAllowOverlap();
        if (ImGui::InvisibleButton("set", ImVec2(w, h))) u.sel = static_cast<int>(i);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool on = u.sel == static_cast<int>(i);
        if (on || ImGui::IsItemHovered()) dl->AddRectFilled(a, b, ui::col(on ? pal.bg3 : pal.bg2), 7.0f);
        const ImVec2 t0(a.x + 5.0f, a.y + 5.0f), t1(t0.x + h - 10.0f, b.y - 5.0f);
        if (const unsigned int tex = m_s.thumbs.texture("texset:" + std::to_string(i))) dl->AddImageRounded(texId(tex), t0, t1, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 6.0f);
        else dl->AddRectFilled(t0, t1, ui::col(pal.track), 6.0f);
        const float tx = t1.x + 9.0f, check = ImGui::GetFrameHeight();
        const int maps = static_cast<int>(std::count_if(set.files.begin(), set.files.end(), [](const TextureSetFile& f) { return f.role != TextureRole::Unknown; }));
        dl->AddText(ImVec2(tx, a.y + 8.0f * s), ui::col(pal.text), ui::Elide(set.name.empty() ? "Adsız" : set.name, b.x - tx - check - 10.0f).c_str());
        dl->AddText(ImVec2(tx, a.y + 27.0f * s), ui::col(pal.textDim), (std::to_string(maps) + " doku").c_str());
        ImGui::SetCursorScreenPos(ImVec2(b.x - check - 6.0f, a.y + (h - check) * 0.5f));
        bool pick = u.pick[i] != 0;
        if (ImGui::Checkbox("##pick", &pick)) u.pick[i] = pick ? 1 : 0;
        ImGui::SetCursorScreenPos(ImVec2(a.x, b.y + 4.0f));
        ImGui::Dummy(ImVec2(0, 0));
        ImGui::PopID();
    }
    ImGui::EndChild();
    ImGui::SameLine(0, 14.0f * s);

    ImGui::BeginChild("setdetail", ImVec2(0, bodyH));
    {
        TextureSet& set = u.sets[static_cast<size_t>(u.sel)];
        const float ball = 132.0f * s;
        ui::ThumbCard("setball", m_s.thumbs.texture("texset:" + std::to_string(u.sel)), nullptr, ImVec2(ball, ball), false, pal.track);
        ImGui::SameLine(0, 14.0f * s);
        ImGui::BeginGroup();
        if (ui::BeginProps("setprops", 0.32f)) {
            ui::Prop("Malzeme adı");
            ImGui::InputText("##setname", &set.name);
            ui::Prop("İş akışı", "Dokulardan anlaşılır: yansıma rengi var ve metalik yoksa Specular/Parlaklık");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(set.specGloss() ? "Specular / Parlaklık" : "Metal / Pürüzlülük");
            if (set.find(TextureRole::Normal)) {
                ui::Prop("Normal yönü", "Dosya adından, yazmıyorsa haritanın kendisinden bulunur. Kabartmalar çukur görünüyorsa değiştirin");
                int dx = set.normalDirectX ? 1 : 0;
                const char* const kinds[] = {"OpenGL", "DirectX"};
                if (ui::Segmented("setdx", &dx, kinds, 2)) set.normalDirectX = dx == 1;
            }
            ui::EndProps();
        }
        ImGui::EndGroup();
        ImGui::Spacing();
        ImGui::SeparatorText("Dokular ve görevleri");
        for (size_t i = 0; i < set.files.size(); ++i) {
            TextureSetFile& f = set.files[i];
            ImGui::PushID(static_cast<int>(i));
            const float t = 40.0f * s;
            m_s.thumbs.requestImage("tex:" + f.path, f.path);
            const ImVec2 a = ImGui::GetCursorScreenPos();
            const bool off = f.role == TextureRole::Unknown;
            if (const unsigned int tex = m_s.thumbs.texture("tex:" + f.path))
                ImGui::GetWindowDrawList()->AddImageRounded(texId(tex), a, ImVec2(a.x + t, a.y + t), ImVec2(0, 0), ImVec2(1, 1), off ? IM_COL32(255, 255, 255, 90) : IM_COL32_WHITE, 6.0f);
            else ImGui::GetWindowDrawList()->AddRectFilled(a, ImVec2(a.x + t, a.y + t), ui::col(pal.track), 6.0f);
            ImGui::Dummy(ImVec2(t, t));
            ui::Tooltip(f.path.c_str());
            ImGui::SameLine(0, 10);
            const float comboW = 210.0f * s, rowY = ImGui::GetCursorPosY() + (t - ImGui::GetFrameHeight()) * 0.5f;
            const float nameW = ImGui::GetContentRegionAvail().x - comboW - 10.0f, x = ImGui::GetCursorPosX();
            ImGui::SetCursorPosY(rowY);
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(off ? pal.textFaint : pal.text, "%s", ui::Elide(ui::textureLabel(f.path), nameW).c_str());
            ImGui::SameLine();
            ImGui::SetCursorPosX(x + nameW + 10.0f);
            ImGui::SetNextItemWidth(comboW);
            if (ImGui::BeginCombo("##role", textureRoleName(f.role), ImGuiComboFlags_HeightLargest)) {
                for (int r = 0; r < static_cast<int>(TextureRole::Count); ++r) {
                    const auto role = static_cast<TextureRole>(r);
                    if (!ImGui::Selectable(textureRoleName(role), role == f.role)) continue;
                    if (role != TextureRole::Unknown) // bir görev bir dosyada
                        for (TextureSetFile& o : set.files)
                            if (&o != &f && o.role == role) o.role = TextureRole::Unknown;
                    f.role = role;
                }
                ImGui::EndCombo();
            }
            ImGui::SetCursorPosY(rowY + (t + ImGui::GetFrameHeight()) * 0.5f + 5.0f);
            ImGui::Dummy(ImVec2(0, 0));
            ImGui::PopID();
        }
    }
    ImGui::EndChild();

    // ── Alt çubuk ──
    ImGui::Separator();
    size_t matching = 0;
    for (size_t i = 0; i < u.sets.size(); ++i)
        if (u.pick[i]) matching += partsMatchingName(u.sets[i].name).size();
    if (matching > 0) {
        ui::Toggle("assign", &u.assign);
        ImGui::SameLine(0, 8);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Adı eşleşen parçalara da ata (%zu)", matching);
        ImGui::SameLine();
    }
    const auto picked = static_cast<int>(std::count(u.pick.begin(), u.pick.end(), static_cast<uint8_t>(1)));
    SceneNode* sel = selectedNode();
    const std::string make = picked == 1 ? std::string(ICON_CHECK "  Malzemeyi oluştur") : ICON_CHECK "  " + std::to_string(picked) + " malzeme oluştur";
    ImGui::PushFont(ui::fonts().semibold, 0.0f);
    const float makeW = ImGui::CalcTextSize(make.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f;
    ImGui::PopFont();
    const bool canApply = picked == 1 && sel;
    const char* const applyText = "Oluştur ve seçili parçaya uygula";
    const float applyW = canApply ? ImGui::CalcTextSize(applyText).x + ImGui::GetStyle().FramePadding.x * 2.0f + 8.0f : 0.0f;
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - makeW - (canApply ? applyW + 8.0f : 0.0f));
    bool create = false, apply = false;
    if (canApply) {
        apply = create = ui::GhostButton(applyText, ImVec2(applyW, 0));
        ImGui::SameLine(0, 8);
    }
    ImGui::BeginDisabled(picked == 0);
    create = ui::PrimaryButton(make.c_str(), ImVec2(makeW, 0)) || create;
    u.create = ImVec2((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
    ImGui::EndDisabled();
    if (create) {
        int made = 0, assigned = 0;
        std::string last, error;
        bool undone = false;
        for (size_t i = 0; i < u.sets.size(); ++i) {
            if (!u.pick[i]) continue;
            MaterialPreset p = presetFromTextureSet(u.sets[i]);
            p.user = false;
            p.id.clear();
            const std::vector<uint64_t> parts = u.assign ? partsMatchingName(u.sets[i].name) : std::vector<uint64_t>();
            if (!m_s.materials.saveUserPreset(p, userMaterialDir(), &error)) continue;
            refreshMaterialThumb(p);
            ++made;
            last = p.id;
            if (apply && sel) {
                applyMaterialPreset(sel->uid, p);
            } else if (!parts.empty()) {
                if (!undone) pushUndo();
                undone = true;
                const std::shared_ptr<Material> mat = MaterialLibrary::createMaterial(p);
                for (const uint64_t uid : parts)
                    if (SceneNode* n = m_s.graph.findByUid(uid)) {
                        if (n->material) mat->labels() = n->material->labels();
                        n->material = mat;
                        ++assigned;
                    }
                ensureUvsFor(mat.get());
            }
        }
        if (undone) markDocumentChanged();
        if (made > 0) {
            m_s.leftTab = 0;
            m_s.showLibrary = true;
            m_s.librarySearch.clear();
            m_s.materialCategory = kDefaultCategory;
            const MaterialPreset* p = m_s.materials.findById(last);
            setStatus((made == 1 && p ? "Malzeme kütüphanede: " + p->name : std::to_string(made) + " malzeme kütüphanede") +
                      (assigned > 0 ? "  ·  " + std::to_string(assigned) + " parçaya atandı" : std::string()));
            u.open = false;
        } else {
            setStatus("Malzeme oluşturulamadı: " + error, true);
        }
    }
    ImGui::End();
}

} // namespace photon
