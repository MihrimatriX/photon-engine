// ui_library.cpp — Sol panel: malzeme, ortam (HDRI), stüdyo, model ve doku kütüphaneleri.
//
// Her öğe sürüklenebilir (ImGui drag & drop yükü olarak kimliğini taşır) ve
// viewport'a ya da sahne ağacına bırakılabilir. Malzemeler çift tıkla seçili
// parçaya uygulanır.
#include "app/application.h"
#include "app/ui_common.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include "core/image/image_io.h"
#include "ui/drag_drop.h"
#include "ui/file_dialog.h"

#include <imgui_stdlib.h>
#include <algorithm>
#include <cctype>
#include <cmath>

namespace photon {

namespace {

// Türkçe büyük/küçük harf duyarsız arama (ASCII + İ/ı kabaca).
std::string foldCase(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool matches(const std::string& text, const std::string& query) {
    if (query.empty()) return true;
    return foldCase(text).find(foldCase(query)) != std::string::npos;
}

// Kart ızgarası: genişliğe sığan sütun sayısı, kartlar eşit genişlikte.
struct Grid {
    int columns = 1;
    float cell = 80.0f;
    int index = 0;
    void begin(float minCell, float spacing) {
        const float avail = ImGui::GetContentRegionAvail().x;
        columns = std::max(1, static_cast<int>((avail + spacing) / (minCell + spacing)));
        cell = std::floor((avail - spacing * static_cast<float>(columns - 1)) / static_cast<float>(columns));
        index = 0;
    }
    void next(float spacing) {
        ++index;
        if (index % columns != 0) ImGui::SameLine(0.0f, spacing);
    }
};

} // namespace

void Application::drawLibrary() {
    if (!m_s.showLibrary) return;
    ImGui::SetNextWindowSizeConstraints(ImVec2(260, 200), ImVec2(FLT_MAX, FLT_MAX));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool open = ImGui::Begin("Kütüphane###Library");
    ImGui::PopStyleVar();
    if (!open) {
        ImGui::End();
        return;
    }
    static const ui::RailItem tabs[] = {{ICON_PALETTE, "Malzeme", "Malzemeler: parçanın üstüne sürükleyin"},
                                        {ICON_GLOBE, "Ortam", "HDRI ve gökyüzü"},
                                        {ICON_LAMP_CEILING, "Stüdyo", "Hazır ortam ve ışık düzenleri"},
                                        {ICON_BOX, "Model", "Model aktar, şekil ekle"},
                                        {ICON_IMAGE, "Doku", "Resim dokuları"}};
    static const char* titles[] = {"Malzemeler", "Ortamlar", "Stüdyolar", "Modeller", "Dokular"};
    ui::NavRail("librail", tabs, 5, &m_s.leftTab, false, &m_libraryTabs);
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("libbody", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);

    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(ui::fonts().semibold, ui::fonts().baseSize * 1.15f);
    ImGui::TextUnformatted(titles[m_s.leftTab]);
    ImGui::PopFont();
    if (m_s.leftTab != 2 && m_s.leftTab != 3) { // kart boyu: yalnız resimli sekmelerde
        const float btn = ImGui::GetFrameHeight();
        ImGui::SameLine(ImGui::GetContentRegionMax().x - btn);
        if (ui::IconButton(m_s.cardSize == 0 ? ICON_GRID_3X3 : m_s.cardSize == 1 ? ICON_LAYOUT_GRID : ICON_SQUARE,
                           m_s.cardSize == 0 ? "Kart boyu: küçük" : m_s.cardSize == 1 ? "Kart boyu: orta" : "Kart boyu: büyük", false, btn)) {
            m_s.cardSize = (m_s.cardSize + 1) % 3;
            savePrefs();
        }
    }
    ImGui::SetNextItemWidth(m_s.librarySearch.empty() ? -FLT_MIN : -ImGui::GetFrameHeight() - 4.0f);
    ImGui::InputTextWithHint("##search", ICON_SEARCH "  Ara…", &m_s.librarySearch);
    if (!m_s.librarySearch.empty()) {
        ImGui::SameLine(0, 4);
        if (ui::IconButton(ICON_X, "Aramayı temizle")) m_s.librarySearch.clear();
    }

    m_libraryCard = ImVec2(0, 0);
    switch (m_s.leftTab) {
        case 0: drawLibraryMaterials(); break;
        case 1: drawLibraryEnvironments(); break;
        case 2: drawLibraryStudios(); break;
        case 3: drawLibraryModels(); break;
        default: drawLibraryTextures(); break;
    }
    ImGui::EndChild();
    ImGui::End();
}

float Application::cardWidth() const {
    static const float widths[] = {54.0f, 74.0f, 112.0f};
    return widths[m_s.cardSize] * m_s.dpiScale;
}

void Application::drawLibraryMaterials() {
    const ui::Palette& pal = ui::palette();
    std::string& category = m_s.materialCategory;             // boş = tümü, kFavorites = yıldızlananlar
    static const std::string kFavorites = "\x01" "favorites", kMine = "\x01" "mine"; // hiçbir kategori adıyla çakışmaz
    // Kendi malzemesini yapmak kütüphanenin ilk düğmesi.
    if (ui::GhostButton(ICON_PLUS "  Yeni malzeme", ImVec2(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - 4.0f, 0))) openMaterialStudio();
    ui::Tooltip("Malzeme atölyesi: kendi haritalarınızdan ya da hazır bir türden malzeme yapın");
    m_libraryNew = ImVec2((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f, (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f);
    ImGui::SameLine(0, 4);
    if (ui::IconButton(ICON_CHEVRON_DOWN, "Haritalardan, seçili parçadan ya da dosyadan")) ImGui::OpenPopup("newmat");
    if (ImGui::BeginPopup("newmat")) {
        if (ImGui::MenuItem(ICON_IMAGES "  Haritalardan (PBR)…")) newMaterialFromMaps();
        if (ImGui::MenuItem(ICON_PALETTE "  Sıfırdan…")) openMaterialStudio();
        if (ImGui::MenuItem(ICON_WORKFLOW "  Düğümlerle…")) openNodeStudio();
        SceneNode* from = selectedNode();
        if (ImGui::MenuItem(ICON_PIPETTE "  Seçili parçadan…", nullptr, false, from && from->material)) openMaterialStudio(MaterialLibrary::presetFromMaterial(*from->material, from->name), true);
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_FOLDER_OPEN "  Malzeme dosyası aç…", materialFileImportAvailable() ? ".photonmat, .mtlx" : ".photonmat")) openMaterialFileDialog();
        ImGui::EndPopup();
    }
    auto isFavorite = [&](const std::string& id) {
        return std::find(m_s.favoriteMaterials.begin(), m_s.favoriteMaterials.end(), id) != m_s.favoriteMaterials.end();
    };
    auto toggleFavorite = [&](const std::string& id) {
        auto it = std::find(m_s.favoriteMaterials.begin(), m_s.favoriteMaterials.end(), id);
        if (it == m_s.favoriteMaterials.end()) m_s.favoriteMaterials.push_back(id);
        else m_s.favoriteMaterials.erase(it);
        savePrefs();
    };
    auto inCategory = [&](const MaterialPreset& p, const std::string& c) {
        return c == kFavorites ? isFavorite(p.id) : c == kMine ? p.user : c.empty() || p.category == c;
    };
    // Kategori: tek satırlık liste (sayılarıyla) ve yanında favori süzgeci.
    if (category == kFavorites && m_s.favoriteMaterials.empty()) category.clear();
    auto labelOf = [&](const std::string& c) {
        const auto n = std::count_if(m_s.materials.presets().begin(), m_s.materials.presets().end(), [&](const MaterialPreset& p) { return inCategory(p, c); });
        return (c.empty() ? std::string("Tüm malzemeler") : c == kFavorites ? std::string("Favoriler") : c == kMine ? std::string("Benim malzemelerim") : c) + "  (" + std::to_string(n) + ")";
    };
    const float star = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(-star - 4.0f);
    if (ImGui::BeginCombo("##category", labelOf(category).c_str(), ImGuiComboFlags_HeightLargest)) {
        if (ImGui::Selectable(labelOf({}).c_str(), category.empty())) category.clear();
        if (ImGui::Selectable(labelOf(kMine).c_str(), category == kMine)) category = kMine;
        ImGui::Separator();
        for (const std::string& c : m_s.materials.categories())
            if (ImGui::Selectable(labelOf(c).c_str(), category == c)) category = c;
        ImGui::EndCombo();
    }
    ImGui::SameLine(0, 4);
    if (ui::IconButton(ICON_STAR, m_s.favoriteMaterials.empty() ? "Favori yok: karta sağ tıklayıp ekleyin" : "Yalnız favoriler", category == kFavorites, star))
        category = category == kFavorites || m_s.favoriteMaterials.empty() ? std::string() : kFavorites;
    ImGui::BeginChild("libcontent", ImVec2(0, 0), ImGuiChildFlags_None);

    const float spacing = 6.0f;
    Grid grid;
    grid.begin(cardWidth(), spacing);
    SceneNode* sel = selectedNode();
    int shown = 0;
    const MaterialPreset *toEdit = nullptr, *toCopy = nullptr, *toExport = nullptr, *toMaterialX = nullptr; // döngü bitince: liste değişebilir
    for (const auto& p : m_s.materials.presets()) {
        const bool fav = isFavorite(p.id);
        if (!inCategory(p, category) || !presetMatchesSearch(p, m_s.librarySearch)) continue;
        const unsigned int tex = m_s.thumbs.texture("mat:" + p.id);
        const ImVec2 cardPos = ImGui::GetCursorScreenPos();
        if (shown == 0) m_libraryCard = ImVec2(cardPos.x + grid.cell * 0.5f, cardPos.y + grid.cell * 0.5f);
        if (ui::ThumbCard(p.id.c_str(), tex, p.name.c_str(), ImVec2(grid.cell, grid.cell), false, ImVec4(p.baseColor.r, p.baseColor.g, p.baseColor.b, 1), 2)) {
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && sel) applyMaterialPreset(sel->uid, p);
        }
        if (fav) {
            // Küçük resmin sağ üst köşesinde yıldız.
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 at(cardPos.x + grid.cell - ImGui::GetFontSize() - 3.0f, cardPos.y + 3.0f);
            dl->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), IM_COL32(0, 0, 0, 160), ICON_STAR);
            dl->AddText(at, ui::col(pal.accent), ICON_STAR);
        }
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload(kPayloadMaterial, p.id.c_str(), p.id.size() + 1);
            if (tex) ImGui::Image(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), ImVec2(72, 72));
            ImGui::TextUnformatted(p.name.c_str());
            ImGui::EndDragDropSource();
        } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::BeginTooltip();
            if (tex) ImGui::Image(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), ImVec2(160, 160));
            ImGui::PushFont(ui::fonts().semibold, 0.0f);
            ImGui::TextUnformatted(p.name.c_str());
            ImGui::PopFont();
            ImGui::TextColored(pal.textDim, "%s  •  %s", p.category.c_str(),
                               p.kind == MaterialKind::Glass ? "Cam (kırılma)" : "Principled");
            ImGui::TextColored(pal.textFaint, "Parçaya sürükleyin ya da çift tıklayın · sağ tık: düzenle, favori, dışa aktar");
            ImGui::EndTooltip();
        }
        if (ImGui::BeginPopupContextItem("matctx")) {
            if (ImGui::MenuItem("Seçili parçaya uygula", nullptr, false, sel != nullptr)) applyMaterialPreset(sel->uid, p);
            if (p.user) {
                if (ImGui::MenuItem(ICON_PENCIL "  Düzenle…")) toEdit = &p;
            }
            if (ImGui::MenuItem(p.user ? ICON_COPY "  Kopyasını düzenle…" : ICON_PENCIL "  Kopyasını düzenle…")) toCopy = &p;
            if (ImGui::MenuItem(fav ? ICON_STAR "  Favorilerden çıkar" : ICON_STAR "  Favorilere ekle")) toggleFavorite(p.id);
            if (ImGui::MenuItem(ICON_UPLOAD "  Dışa aktar…", ".photonmat")) toExport = &p;
            if (ImGui::MenuItem(ICON_UPLOAD "  MaterialX olarak aktar…", ".mtlx")) toMaterialX = &p;
            ui::Tooltip("Maya, Houdini, Blender, Substance ve Unreal'ın okuduğu ortak biçim. Dokular yanındaki klasöre kopyalanır");
            if (p.user) {
                ImGui::Separator();
                if (ImGui::MenuItem(ICON_TRASH_2 "  Sil…")) m_deleteMaterial = p.id;
            }
            ImGui::EndPopup();
        }
        grid.next(spacing);
        ++shown;
    }
    if (toEdit) openMaterialStudio(MaterialPreset(*toEdit), false);
    if (toCopy) {
        MaterialPreset copy = *toCopy;
        copy.name += " (kopya)";
        openMaterialStudio(copy, true);
    }
    if (toExport) exportMaterialDialog(*toExport);
    if (toMaterialX) exportMaterialDialog(*toMaterialX, true);
    if (shown == 0) {
        const bool noneMine = category == kMine && m_s.librarySearch.empty();
        ui::Hint(noneMine ? "Henüz kendi malzemeniz yok. \"Yeni malzeme\" ile ilkini yapın ya da indirdiğiniz doku dosyalarını birlikte pencereye bırakın." : "Eşleşen malzeme yok.");
        if (!noneMine && !category.empty() && ui::GhostButton("Tüm malzemelerde ara")) category.clear();
    }
    ImGui::NewLine();
    ImGui::EndChild();
}

void Application::drawLibraryEnvironments() {
    const float spacing = 6.0f;
    if (ui::GhostButton(ICON_FOLDER_OPEN "  HDRI dosyası aç…", ImVec2(-FLT_MIN, 0))) openHdrDialog();
    ImGui::BeginChild("libcontent", ImVec2(0, 0), ImGuiChildFlags_None);
    Grid grid;
    grid.begin(cardWidth() * 1.5f, spacing);
    for (const auto& e : m_s.environments) {
        if (!matches(e.name, m_s.librarySearch)) continue;
        const bool isSky = m_s.environment.kind == EnvironmentDesc::Kind::Sky;
        const bool active = e.sky ? (isSky && m_s.environment.sky.sunElevationDeg == e.skyParams.sunElevationDeg &&
                                     m_s.environment.sky.turbidity == e.skyParams.turbidity)
                                  : (!isSky && m_s.environment.hdrPath == e.path &&
                                     (!e.path.empty() || (m_s.environment.zenith.r == e.zenith.r &&
                                                          m_s.environment.horizon.r == e.horizon.r)));
        if (ui::ThumbCard(e.id.c_str(), m_s.thumbs.texture("env:" + e.id), e.name.c_str(),
                          ImVec2(grid.cell, grid.cell * 0.5f), active, ImVec4(e.horizon.r, e.horizon.g, e.horizon.b, 1), 2))
            applyEnvironment(e);
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload(kPayloadHdr, e.id.c_str(), e.id.size() + 1);
            ImGui::TextUnformatted(e.name.c_str());
            ImGui::EndDragDropSource();
        }
        grid.next(spacing);
    }
    ImGui::NewLine();
    ui::Hint("HDRI'lar: Poly Haven (CC0). Kendi .hdr/.exr dosyanızı pencereye sürükleyebilirsiniz. Fiziksel gök: "
             "güneşi ve saati sağdaki Ortam sekmesinden ayarlayın.");
    ImGui::EndChild();
}

void Application::drawLibraryStudios() {
    const ui::Palette& pal = ui::palette();
    ui::Hint("Tek tıkla ortam ve ışıklar. Işıklar sahnenizin boyutuna göre yerleşir.");
    ImGui::BeginChild("libcontent", ImVec2(0, 0), ImGuiChildFlags_None);
    for (const auto& s : m_s.studios) {
        if (!matches(s.name, m_s.librarySearch)) continue;
        ImGui::PushID(s.id.c_str());
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        const float pad = 6.0f, lineH = ImGui::GetTextLineHeight();
        const float iw = std::floor(w * 0.34f);
        const float h = lineH * 3.0f + pad * 2.0f + 6.0f;
        const bool clicked = ImGui::InvisibleButton("studio", ImVec2(w, h));
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ui::col(hovered ? pal.bg3 : pal.bg2), 8.0f);
        // Ortamın küçük resmi solda.
        std::string envKey;
        for (const auto& e : m_s.environments)
            if (e.id == s.environment || ui::fileName(e.path) == s.environment) envKey = "env:" + e.id;
        const unsigned int tex = envKey.empty() ? 0 : m_s.thumbs.texture(envKey);
        const ImVec2 i0(p.x + pad, p.y + pad), i1(i0.x + iw, p.y + h - pad);
        if (tex)
            dl->AddImageRounded(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), i0, i1, ImVec2(0.2f, 0.05f), ImVec2(0.8f, 0.95f),
                                IM_COL32_WHITE, 5.0f);
        else
            dl->AddRectFilled(i0, i1, ui::col(pal.bg3), 5.0f);
        char info[96];
        std::snprintf(info, sizeof(info), "%d ışık", static_cast<int>(s.lights.size()));
        const float tx = i1.x + 10.0f, tw = p.x + w - pad - tx;
        dl->PushClipRect(ImVec2(tx, p.y), ImVec2(p.x + w - pad, p.y + h), true);
        ImGui::PushFont(ui::fonts().semibold, 0.0f);
        dl->AddText(ImVec2(tx, i0.y), ui::col(pal.text), s.name.c_str());
        ImGui::PopFont();
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.93f, ImVec2(tx, i0.y + lineH + 4.0f), ui::col(pal.textDim),
                    s.description.empty() ? info : s.description.c_str(), nullptr, tw);
        dl->PopClipRect();
        if (clicked) applyStudio(s);
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload(kPayloadStudio, s.id.c_str(), s.id.size() + 1);
            ImGui::TextUnformatted(s.name.c_str());
            ImGui::EndDragDropSource();
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void Application::drawLibraryModels() {
    const ui::Palette& pal = ui::palette();
    if (ui::PrimaryButton(ICON_UPLOAD "  Model içe aktar…", ImVec2(-FLT_MIN, 0))) openModelDialog();
    ui::Tooltip("FBX, OBJ, glTF/GLB, Alembic (.abc). Dosyayı pencereye sürükleyip bırakmak da yeterli: "
                "viewport'a bırakılan model imlecin altındaki yüzeye konur.");
    ImGui::BeginChild("libcontent", ImVec2(0, 0), ImGuiChildFlags_None);

    // Temel şekiller: tıkla → sahnenin yanına; viewport'a sürükle → imlecin altındaki yüzeye.
    ImGui::SeparatorText("Temel şekiller");
    static const char* kShapeIcons[kPrimitiveCount] = {ICON_BOX, ICON_CIRCLE, ICON_CYLINDER, ICON_CONE, ICON_SQUARE, ICON_TORUS};
    const float spacing = 6.0f;
    Grid grid;
    grid.begin(68.0f * m_s.dpiScale, spacing);
    for (int k = 0; k < kPrimitiveCount; ++k) {
        const auto kind = static_cast<PrimitiveKind>(k);
        if (!matches(primitiveName(kind), m_s.librarySearch)) continue;
        ImGui::PushID(k);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 sz(grid.cell, grid.cell * 0.82f);
        const bool clicked = ImGui::InvisibleButton("shape", sz);
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + sz.x, p.y + sz.y), ui::col(hovered ? pal.bg3 : pal.bg2), 6.0f);
        ImGui::PushFont(ui::fonts().regular, ui::fonts().baseSize * 1.7f);
        const ImVec2 is = ImGui::CalcTextSize(kShapeIcons[k]);
        dl->AddText(ImVec2(p.x + (sz.x - is.x) * 0.5f, p.y + sz.y * 0.16f), ui::col(hovered ? pal.accent : pal.text), kShapeIcons[k]);
        ImGui::PopFont();
        const ImVec2 ts = ImGui::CalcTextSize(primitiveName(kind));
        dl->AddText(ImVec2(p.x + (sz.x - ts.x) * 0.5f, p.y + sz.y - ts.y - 5.0f), ui::col(pal.textDim), primitiveName(kind));
        if (clicked) addPrimitive(kind);
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload(kPayloadPrimitive, &k, sizeof(k));
            ImGui::Text("%s  %s", kShapeIcons[k], primitiveName(kind));
            ImGui::EndDragDropSource();
        } else {
            ui::Tooltip("Tıkla: sahneye ekle  •  Sürükle: istediğin yere bırak");
        }
        ImGui::PopID();
        grid.next(spacing);
    }
    ImGui::NewLine();
    ImGui::SeparatorText("Örnek modeller");
    for (const auto& m : m_s.models) {
        const std::string name = ui::fileName(m);
        const size_t dot = name.rfind('.');
        const std::string title = friendlyAssetName(name.substr(0, dot)), ext = dot == std::string::npos ? std::string() : name.substr(dot + 1);
        if (!matches(name, m_s.librarySearch) && !matches(title, m_s.librarySearch)) continue;
        ImGui::PushID(m.c_str());
        if (ImGui::Selectable((ICON_BOX "  " + title).c_str(), false, ImGuiSelectableFlags_AllowDoubleClick) &&
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
            importModel(m);
        {
            const ImVec2 r1 = ImGui::GetItemRectMax(), ts = ImGui::CalcTextSize(ext.c_str());
            ImGui::GetWindowDrawList()->AddText(ImVec2(r1.x - ts.x - 6.0f, ImGui::GetItemRectMin().y + (ImGui::GetItemRectSize().y - ts.y) * 0.5f),
                                                ui::col(pal.textFaint), ext.c_str());
        }
        ui::Tooltip("Çift tıklayın ya da görüntüye sürükleyin");
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload(kPayloadModel, m.c_str(), m.size() + 1);
            ImGui::TextUnformatted(name.c_str());
            ImGui::EndDragDropSource();
        }
        ImGui::PopID();
    }
    ImGui::SeparatorText("Örnek sahneler");
    if (ImGui::Selectable(ICON_SPARKLES "  Kozmetik vitrini")) confirmDiscard([this] { loadShowcaseScene(); });
    if (ImGui::Selectable(ICON_CIRCLE "  Malzeme küreleri")) confirmDiscard([this] { loadSampleScene(); });
    if (ImGui::Selectable(ICON_BOXES "  Cornell kutusu")) confirmDiscard([this] { loadCornellScene(); });
    ImGui::EndChild();
}

void Application::drawLibraryTextures() {
    const ui::Palette& pal = ui::palette();
    if (ui::GhostButton(ICON_IMAGE_PLUS "  Doku ekle…", ImVec2(-FLT_MIN, 0))) {
        std::string path;
        FileDialogFilter f[] = {{"Resimler", kImageFilePatterns}};
        if (showFileDialog(path, FileDialogMode::Open, "Doku seç", f, 1)) addTexture(path);
    }
    ImGui::BeginChild("libcontent", ImVec2(0, 0), ImGuiChildFlags_None);
    if (m_s.textures.empty()) ui::Hint("Henüz doku yok. Yukarıdan ekleyin ya da resmi pencereye sürükleyin.");
    const float spacing = 6.0f;
    Grid grid;
    grid.begin(cardWidth(), spacing);
    for (const auto& t : m_s.textures) {
        const std::string name = ui::textureLabel(t);
        if (!matches(name, m_s.librarySearch)) continue;
        const std::string key = "tex:" + t;
        m_s.thumbs.requestImage(key, t);
        std::string title = name.substr(0, name.rfind('.'));
        std::replace(title.begin(), title.end(), '_', ' ');
        const unsigned int tex = m_s.thumbs.texture(key);
        ui::ThumbCard(t.c_str(), tex, title.c_str(), ImVec2(grid.cell, grid.cell), false, pal.track, 2);
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
            ImGui::SetDragDropPayload(kPayloadTexture, t.c_str(), t.size() + 1);
            if (tex) ImGui::Image(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), ImVec2(72, 72));
            ImGui::TextUnformatted(name.c_str());
            ImGui::EndDragDropSource();
        } else {
            ui::Tooltip((name + "\nParçanın üstüne ya da sağdaki Malzeme sekmesinde bir doku yuvasına sürükleyin").c_str());
        }
        grid.next(spacing);
    }
    ImGui::NewLine();
    ui::Hint("Dokuyu parçanın üstüne ya da sağdaki Malzeme sekmesinde bir yuvaya sürükleyin.");
    ImGui::EndChild();
}

} // namespace photon
