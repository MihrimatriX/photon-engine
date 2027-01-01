// ui_layout.cpp — Ana pencere düzeni: menü çubuğu, panel yerleşimi (docking),
// alt durum çubuğu ve kısayollar/hakkında pencereleri.
#include "app/application.h"
#include "ui/theme.h"
#include "ui/icons.h"
#include "ui/brand.h"
#include "core/platform/path.h"
#include "ui/widgets.h"
#include "engine/denoiser.h"
#include "scene/package.h"

#include <imgui_internal.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace photon {

bool isProjectPath(const std::string& p) {
    return (p.size() > 7 && p.compare(p.size() - 7, 7, ".photon") == 0) || isPackageFile(p);
}

void Application::openRecent(const std::string& path) {
    if (isProjectPath(path)) confirmDiscard([this, path] { openProject(path); });
    else requestImport({path});
}

// Varsayılan yerleşim: solda kütüphane, ortada viewport, sağda sahne ağacı (üst)
// ve özellikler (alt). Kullanıcı panelleri sürükleyip değiştirebilir; düzen
// %APPDATA%/PhotonEngine/layout_v4.ini'ye kaydedilir.
void Application::buildDefaultLayout(unsigned int dockId) {
    ImGui::DockBuilderRemoveNode(dockId);
    ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockId, ImGui::GetMainViewport()->WorkSize);
    // Yan paneller içeriğine göre sabit genişlikte: geniş monitörde artan yer görüntünündür. Dar pencerede
    // pay sınırı görüntüyü korur. Genişlik "Tab" ile gizle/göster ve elle boyutlandırmayla değişir.
    const float whole = std::max(1.0f, ImGui::GetMainViewport()->WorkSize.x), dpi = m_s.dpiScale;
    const float leftW = std::min(344.0f * dpi, whole * 0.215f), rightW = std::min(390.0f * dpi, (whole - leftW) * 0.31f);
    ImGuiID center = dockId;
    ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, leftW / whole, nullptr, &center);
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, rightW / (whole - leftW), nullptr, &center);
    ImGuiID rightTop = ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.375f, nullptr, &right);
    ImGui::DockBuilderDockWindow("###Library", left);
    ImGui::DockBuilderDockWindow("###Viewport", center);
    ImGui::DockBuilderDockWindow("###Scene", rightTop);
    ImGui::DockBuilderDockWindow("###Props", right);
    for (ImGuiID id : {left, center, right, rightTop}) {
        if (ImGuiDockNode* n = ImGui::DockBuilderGetNode(id)) n->LocalFlags |= ImGuiDockNodeFlags_NoTabBar;
    }
    ImGui::DockBuilderFinish(dockId);
}

void Application::drawDockspace() {
    // Pencere başlığına basmak ImGui'ye ulaşmaz: açık menü ve listeler elle kapatılır.
    if (m_frame.takeCaptionClick() && !ImGui::GetTopMostPopupModal()) ImGui::ClosePopupsOverWindow(nullptr, false);
    // Kenar çubukları (menü, durum) DockSpace'ten ÖNCE gönderilir ki çalışma alanı küçülsün.
    drawMenuBar();
    drawStatusBar();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImGuiID dockId = ImGui::GetID("PhotonDock_v4");
    if (!m_layoutBuilt) {
        m_layoutBuilt = true;
        if (!ImGui::DockBuilderGetNode(dockId) || !m_opts.screenshotPath.empty() || m_resetLayout) {
            buildDefaultLayout(dockId);
            m_uvDocked = m_shotsDocked = false;
        }
        m_redock = m_redock || m_resetLayout;
        m_resetLayout = false;
    }
    // UV penceresi ve çekim şeridi ilk açılışta viewport'un altına yerleşir (sahneyi örtmesin). Kullanıcı
    // taşırsa ya da ayırırsa yeri düzen dosyasında kalır ve bir daha buraya dokunulmaz.
    auto dockBelow = [&](bool show, bool& docked, const char* window, float ratio, float pixels) {
        if (!show || docked) return;
        docked = true;
        const ImGuiID id = ImHashStr(window);
        const ImGuiWindow* view = ImGui::FindWindowByName("###Viewport");
        if (!view || !view->DockId) {
            docked = false; // düzen henüz kurulmadı: sonraki karede
            return;
        }
        if (!m_redock && (ImGui::FindWindowByID(id) || ImGui::FindWindowSettingsByID(id))) return;
        if (pixels > 0.0f) ratio = std::clamp(pixels / std::max(1.0f, view->Size.y), 0.1f, 0.5f);
        ImGuiID rest = 0;
        const ImGuiID below = ImGui::DockBuilderSplitNode(view->DockId, ImGuiDir_Down, ratio, nullptr, &rest);
        ImGui::DockBuilderDockWindow(window, below);
        ImGui::DockBuilderFinish(dockId);
    };
    dockBelow(m_s.showUvEditor, m_uvDocked, "###uv", 0.42f, 0.0f);
    dockBelow(m_s.showShots, m_shotsDocked, "###shots", 0.0f, ImGui::GetFrameHeight() * 6.6f);
    ImGui::DockSpaceOverViewport(dockId, vp, ImGuiDockNodeFlags_None);
}

void Application::drawMenuBar() {
    const ui::Palette& pal = ui::palette();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 12)); // çubuk aynı zamanda pencere başlığı: ~40 px
    ImGui::PushStyleColor(ImGuiCol_MenuBarBg, pal.bg0);
    if (!ImGui::BeginMainMenuBar()) {
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        return;
    }
    // Logo; yanındaki yazıyla birlikte pencereyi taşır (başlığın boş yeri gibi).
    const float barH = ImGui::GetWindowHeight();
    {
        const float s = std::floor(barH * 0.62f);
        const ImVec2 at(ImGui::GetWindowPos().x + 10.0f, ImGui::GetWindowPos().y + std::floor((barH - s) * 0.5f));
        const bool busyMark = m_s.finalJob.active.load() || !m_jobs.empty();
        ui::DrawMark(ImGui::GetWindowDrawList(), at, s, busyMark ? static_cast<float>(std::fmod(ImGui::GetTime() * 0.7, 1.0)) : 0.0f);
        ImGui::SetCursorPosX(10.0f + s + 7.0f);
    }
    ImGui::PushFont(ui::fonts().semibold, ui::fonts().baseSize * 1.07f);
    ImGui::TextUnformatted("Photon");
    ImGui::PopFont();
    ImGui::SameLine(0, 16);
    const float menusStart = ImGui::GetCursorPosX() - 4.0f;

    const bool busy = m_s.finalJob.active.load();
    if (ImGui::BeginMenu("Dosya")) {
        if (ImGui::MenuItem(ICON_FILE_PLUS "  Yeni sahne", "Ctrl+N")) confirmDiscard([this] { newScene(); });
        if (ImGui::MenuItem(ICON_FOLDER_OPEN "  Proje aç…", "Ctrl+Shift+O")) openProjectDialog();
        if (ImGui::MenuItem(ICON_SAVE "  Kaydet", "Ctrl+S")) saveProject();
        ui::Tooltip("Yeni sahne tek dosyaya (.photonpack) kaydedilir: dokular, HDRI, IES ve modeller içinde");
        if (ImGui::MenuItem("      Farklı kaydet…", "Ctrl+Shift+S")) saveProjectAs();
        if (ImGui::MenuItem(ICON_BOXES "  Paket olarak kaydet…")) savePackageAs();
        ui::Tooltip("Dosyaları yolla gösteren .photon projesini tek dosyaya (.photonpack) çevirir; "
                    "başka bilgisayara yalnız o dosyayı taşımak yeter");
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_BOX "  Model içe aktar…", "Ctrl+O")) openModelDialog();
        if (ImGui::MenuItem(ICON_GLOBE "  HDRI ortam aç…")) openHdrDialog();
        if (ImGui::BeginMenu(ICON_FOLDER_OPEN "  Son kullanılanlar", !m_s.recentFiles.empty())) {
            std::string pick;
            for (const auto& r : m_s.recentFiles) {
                const bool project = isProjectPath(r);
                if (ImGui::MenuItem((std::string(project ? ICON_FOLDER_OPEN "  " : ICON_BOX "  ") + ui::fileName(r)).c_str()))
                    pick = r;
                ui::Tooltip(r.c_str());
            }
            ImGui::Separator();
            if (ImGui::MenuItem("      Listeyi temizle")) {
                m_s.recentFiles.clear();
                savePrefs();
            }
            ImGui::EndMenu();
            if (!pick.empty()) openRecent(pick);
        }
        {
            bool live = m_s.liveLinkEnabled;
            if (ImGui::MenuItem(ICON_REFRESH_CW "  Canlı bağlantı (3ds Max / Maya / Blender)", nullptr, &live)) {
                setLiveLink(live);
                savePrefs();
            }
            if (m_liveLink.running())
                ui::Tooltip(("Açık: DCC eklentileri sahneyi tek tıkla gönderir (yalnız bu bilgisayar, port " +
                             std::to_string(m_liveLink.port()) + "). Kurulum: integrations/README.md").c_str());
            else ui::Tooltip("Kapalı. Açınca 3ds Max, Maya ve Blender eklentileri sahneyi buraya gönderebilir");
        }
        if (ImGui::MenuItem(ICON_SETTINGS "  İçe aktarma ayarları…", nullptr, false, m_s.importPrefs.dontAsk)) {
            // "Bir daha sorma" seçilmişse pencereyi geri getirmenin yolu.
            m_s.importPrefs.dontAsk = false;
            savePrefs();
            setStatus("İçe aktarma penceresi yeniden açık: sonraki içe aktarmada ayarlar sorulacak");
        }
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_IMAGE_DOWN "  Viewport görüntüsünü kaydet…", "Ctrl+E")) exportViewport();
        ImGui::Separator();
        if (ImGui::BeginMenu(ICON_SPARKLES "  Örnek sahneler")) {
            if (ImGui::MenuItem("Kozmetik vitrini")) confirmDiscard([this] { loadShowcaseScene(); });
            if (ImGui::MenuItem("Malzeme küreleri")) confirmDiscard([this] { loadSampleScene(); });
            if (ImGui::MenuItem("Cornell kutusu")) confirmDiscard([this] { loadCornellScene(); });
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("      Çıkış", "Alt+F4")) glfwSetWindowShouldClose(m_window, 1);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Düzen")) {
        if (ImGui::MenuItem(ICON_UNDO_2 "  Geri al", "Ctrl+Z", false, m_s.undo.canUndo())) undo();
        if (ImGui::MenuItem(ICON_REDO_2 "  Yinele", "Ctrl+Y", false, m_s.undo.canRedo())) redo();
        ImGui::Separator();
        const bool hasNode = m_s.selKind == SelectionKind::Node;
        const bool hasSel = hasNode || m_s.selKind == SelectionKind::Light;
        if (ImGui::MenuItem("      Tümünü seç", "Ctrl+A", false, !m_s.graph.empty())) selectAllNodes();
        if (ImGui::MenuItem("      Seçimi kaldır", "Esc", false, hasSel)) clearSelection();
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_COPY "  Çoğalt", "Ctrl+D", false, hasSel)) duplicateSelection();
        if (ImGui::MenuItem(ICON_PENCIL "  Yeniden adlandır", "F2", false, hasSel)) beginRename();
        if (ImGui::MenuItem(ICON_TRASH_2 "  Sil", "Del", false, hasSel)) deleteSelection();
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_ARROW_DOWN_TO_LINE "  Zemine oturt", "G", false, hasNode)) placeSelectionOnGround();
        if (ImGui::BeginMenu(ICON_ALIGN_CENTER "  Hizala ve dağıt", hasNode)) {
            alignMenuItems();
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem(ICON_LAYOUT_GRID "  Dizi (sıra, ızgara, çember)…", nullptr, m_s.showArray, hasNode)) m_s.showArray = !m_s.showArray;
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_GROUP "  Grupla", "Ctrl+G", false, hasNode)) groupSelection();
        if (ImGui::MenuItem(ICON_UNGROUP "  Grubu çöz", "Ctrl+Shift+G", false, hasNode)) ungroupSelection();
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_EYE_OFF "  Gizle / göster", "H", false, hasSel)) toggleSelectionVisibility();
        if (ImGui::MenuItem(ICON_SCAN_EYE "  Yalnız seçimi göster", "I", false, hasNode)) isolateSelection();
        if (ImGui::MenuItem(ICON_EYE "  Hepsini göster", "Alt+H")) showAllNodes();
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_EXPAND "  Patlatılmış görünüm…")) openExplode(hasNode ? m_s.selUid : 0);
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_COMMAND "  Komut paleti…", "Ctrl+K")) m_s.showCommandPalette = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Ekle")) {
        if (ImGui::MenuItem(ICON_BOX "  Model…", "Ctrl+O")) openModelDialog();
        ImGui::Separator();
        static const char* kShapeIcons[kPrimitiveCount] = {ICON_BOX, ICON_CIRCLE, ICON_CYLINDER, ICON_CONE, ICON_SQUARE, ICON_TORUS};
        for (int k = 0; k < kPrimitiveCount; ++k) {
            char label[64];
            std::snprintf(label, sizeof(label), "%s  %s", kShapeIcons[k], primitiveName(static_cast<PrimitiveKind>(k)));
            if (ImGui::MenuItem(label)) addPrimitive(static_cast<PrimitiveKind>(k));
        }
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_LAMP_CEILING "  Alan ışığı (softbox)")) addLight(LightDesc::Type::Area);
        if (ImGui::MenuItem(ICON_SUN "  Güneş (yönlü)")) addLight(LightDesc::Type::Directional);
        if (ImGui::MenuItem(ICON_LIGHTBULB "  Nokta ışık")) addLight(LightDesc::Type::Point);
        if (ImGui::MenuItem(ICON_FLASHLIGHT "  Spot ışık (IES)")) addLight(LightDesc::Type::Spot);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Malzeme")) {
        SceneNode* part = selectedNode();
        const bool has = part && part->material;
        if (ImGui::MenuItem(ICON_PLUS "  Yeni malzeme…")) openMaterialStudio();
        ui::Tooltip("Malzeme atölyesi: kendi haritalarınızdan ya da hazır bir türden malzeme yapın");
        if (ImGui::MenuItem(ICON_WORKFLOW "  Düğümlerle yeni malzeme…")) openNodeStudio();
        ui::Tooltip("Dokuları, desenleri ve renkleri birbirine bağlayarak kurun");
        if (ImGui::MenuItem(ICON_IMAGES "  Haritalardan malzeme (PBR)…")) newMaterialFromMaps();
        ui::Tooltip("Albedo, normal, pürüzlülük… dosyalarını tanır ve bağlar. Dosyaları ya da klasörü pencereye bırakmak da olur");
        if (ImGui::MenuItem(ICON_PALETTE "  Seçili parçanınkini atölyede aç…", nullptr, false, has)) openMaterialStudio(MaterialLibrary::presetFromMaterial(*part->material, part->name), true);
        if (ImGui::MenuItem(ICON_FOLDER_OPEN "  Malzeme dosyası aç…", materialFileImportAvailable() ? ".photonmat, .mtlx" : ".photonmat")) openMaterialFileDialog();
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_PIPETTE "  Damlalık", "P", m_s.materialPick != 0)) toggleMaterialPicker();
        if (ImGui::MenuItem(ICON_COPY "  Malzemeyi kopyala", "Ctrl+C", false, has)) copyMaterial();
        if (ImGui::MenuItem("      Malzemeyi yapıştır", "Ctrl+V", false, part != nullptr)) pasteMaterial();
        if (ImGui::MenuItem(ICON_HAND "  Dokuyu elle kaydır", "D", m_s.textureTool)) m_s.textureTool = !m_s.textureTool;
        if (ImGui::MenuItem(ICON_VECTOR_SQUARE "  UV ve doku penceresi", "U", m_s.showUvEditor)) m_s.showUvEditor = !m_s.showUvEditor;
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_WAND_SPARKLES "  Malzeme şablonları…")) openMaterialTemplates(part ? m_s.selUid : 0);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Görünüm")) {
        if (ImGui::MenuItem("Paneller", "Tab", m_s.showLibrary || m_s.showInspector)) togglePanels();
        ImGui::MenuItem(ICON_PANEL_LEFT "  Kütüphane", nullptr, &m_s.showLibrary);
        ImGui::MenuItem(ICON_PANEL_RIGHT "  Sahne ve özellikler", nullptr, &m_s.showInspector);
        if (ImGui::BeginMenu("      Tema")) {
            if (ImGui::MenuItem(ICON_MOON "  Koyu", nullptr, ui::theme() == ui::Theme::Dark)) switchTheme(ui::Theme::Dark);
            if (ImGui::MenuItem(ICON_SUN "  Açık", nullptr, ui::theme() == ui::Theme::Light)) switchTheme(ui::Theme::Light);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("      Panel düzenini sıfırla")) m_layoutBuilt = false, m_resetLayout = true;
        ImGui::Separator();
        for (const ViewMode m : kViewModeOrder) {
            if (ImGui::MenuItem(viewModeName(m), m == ViewMode::Render ? "Z" : nullptr, m_s.viewMode == m, !isRasterMode(m) || m_rasterOk))
                setViewMode(m);
        }
        ImGui::Separator();
        ImGui::MenuItem("Tel kafes bindir", nullptr, &m_s.wireOverlay, m_rasterOk && !isRasterMode(m_s.viewMode));
        ImGui::Separator();
        ImGui::MenuItem(ICON_VECTOR_SQUARE "  UV ve doku penceresi", "U", &m_s.showUvEditor);
        ImGui::MenuItem(ICON_IMAGES "  Çekimler ve geçmiş", "C", &m_s.showShots);
        ImGui::MenuItem(ICON_FILM "  Zaman çizelgesi (kamera animasyonu)", "Alt+T", &m_s.showTimeline);
        ImGui::Separator();
        ImGui::MenuItem(ICON_RULER "  Seçimin ölçüleri", "M", &m_s.showDimensions);
        ImGui::MenuItem(ICON_ALIGN_CENTER "  Akıllı kılavuzlar", nullptr, &m_s.smartGuides);
        ImGui::Separator();
        if (ImGui::BeginMenu(ICON_GRID_3X3 "  Kompozisyon kılavuzu")) {
            const char* guides[] = {"Yok", "Üçler kuralı", "Altın oran", "Merkez ve köşegenler"};
            for (int i = 0; i < 4; ++i)
                if (ImGui::MenuItem(guides[i], nullptr, m_s.compositionGuide == i)) m_s.compositionGuide = i;
            ImGui::EndMenu();
        }
        ImGui::MenuItem(ICON_FRAME "  Çıktı kadrajı", nullptr, &m_s.showOutputFrame);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Kamera")) {
        if (ImGui::MenuItem(ICON_FOCUS "  Seçime odaklan", "F")) frameSelection();
        if (ImGui::MenuItem(ICON_MAXIMIZE "  Tümünü kadrajla", "Shift+A")) frameAll();
        ImGui::Separator();
        if (ImGui::MenuItem("Ön", "1")) applyCameraPreset("front");
        if (ImGui::MenuItem("Yan", "2")) applyCameraPreset("side");
        if (ImGui::MenuItem("Üst", "3")) applyCameraPreset("top");
        if (ImGui::MenuItem("Dörtte üç", "4")) applyCameraPreset("three_quarter");
        if (ImGui::MenuItem("Alçak açı")) applyCameraPreset("low");
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_PLUS "  Görünümü çekim olarak ekle", "Ctrl+1 … 9")) storeShot(-1);
        for (int i = 0; i < static_cast<int>(std::min<size_t>(9, m_s.savedCameras.size())); ++i) {
            char keys[16];
            std::snprintf(keys, sizeof(keys), "Shift+%d", i + 1);
            ImGui::PushID(i);
            if (ImGui::MenuItem(("      " + m_s.savedCameras[static_cast<size_t>(i)].name).c_str(), keys, i == m_s.activeShot)) recallShot(i);
            ImGui::PopID();
        }
        ImGui::Separator();
        ImGui::MenuItem(ICON_ORBIT "  Turntable önizleme", "T", &m_s.camera.turntable);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Render")) {
        if (ImGui::MenuItem(ICON_CLAPPERBOARD "  Render…", "Ctrl+P")) m_s.showRenderDialog = true;
        if (ImGui::MenuItem(ICON_REFRESH_CW "  Önizlemeyi yeniden başlat", "F5")) m_s.viewport.restart(false);
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_IMAGE_PLUS "  Görüntüyü geçmişe sakla", "K")) takeSnapshot();
        if (ImGui::MenuItem(ICON_COLUMNS_2 "  A/B karşılaştır", "X", m_s.compare.on)) toggleCompare();
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_CROP "  Bölge render", "B", m_s.region.on)) toggleRegion();
        if (ImGui::MenuItem(ICON_AREA_CHART "  Histogram", "J", m_s.showHistogram)) toggleHistogram();
        if (ImGui::MenuItem("      Patlayan ve kararan yerleri işaretle", nullptr, m_s.showClipping)) {
            m_s.showClipping = !m_s.showClipping;
            m_s.showHistogram = m_s.showHistogram || m_s.showClipping;
        }
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_SLIDERS_VERTICAL "  Işık karışımı (LightMix)", nullptr, m_s.lightMix)) {
            setLightMix(!m_s.lightMix);
            m_mixReveal = true;
            m_s.rightTab = 3;
        }
        ImGui::Separator();
        ImGui::MenuItem(ICON_WAND_SPARKLES "  Gürültü giderme (OIDN)", nullptr, &m_s.denoise, denoiseAvailable());
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Yardım")) {
        if (ImGui::MenuItem(ICON_HOUSE "  Başlangıç ekranı")) m_s.showHome = true;
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_KEYBOARD "  Kısayollar", "F1")) m_s.showShortcuts = true;
        if (ImGui::MenuItem(ICON_INFO "  Hakkında")) m_s.showAbout = true;
        ImGui::EndMenu();
    }

    // Sağ köşe: geri al, paneller ve ana eylem (Render); belgenin adı ortada.
    const char* label = busy ? ICON_CLAPPERBOARD "  Render sürüyor…" : ICON_CLAPPERBOARD "  Render";
    const float btn = ImGui::GetFrameHeight() - 12.0f;
    const float bw = ImGui::CalcTextSize(label).x + 32.0f;
    const float menusEnd = ImGui::GetCursorPosX();
    const float windowButtons = m_frame.active() ? 3.0f * 46.0f * m_s.dpiScale + 6.0f : 0.0f;
    const float right = ImGui::GetWindowWidth() - bw - 10.0f - windowButtons;
    const float tools = right - 4.0f * (btn + 2.0f) - 26.0f;
    std::string doc = m_s.projectPath.empty() ? "Adsız proje" : ui::fileName(m_s.projectPath);
    if (m_s.documentDirty) doc += "  •";
    const float dw = ImGui::CalcTextSize(doc.c_str()).x;
    const float docX = std::max(menusEnd + 20.0f, (ImGui::GetWindowWidth() - dw) * 0.5f);
    if (docX + dw < tools - 12.0f) {
        ImGui::SetCursorPosX(docX);
        ImGui::TextColored(pal.textDim, "%s", doc.c_str());
        ui::Tooltip(m_s.documentDirty ? "Kaydedilmemiş değişiklikler var (Ctrl+S)"
                                      : m_s.projectPath.empty() ? "Henüz kaydedilmedi (Ctrl+S)" : m_s.projectPath.c_str());
    }
    const float y = std::floor((barH - btn) * 0.5f);
    auto place = [&](float x) { ImGui::SetCursorPos(ImVec2(x, y)); };
    if (tools > menusEnd) {
        place(tools);
        ImGui::BeginDisabled(!m_s.undo.canUndo());
        if (ui::IconButton(ICON_UNDO_2, "Geri al (Ctrl+Z)", false, btn)) undo();
        ImGui::EndDisabled();
        place(tools + btn + 2.0f);
        ImGui::BeginDisabled(!m_s.undo.canRedo());
        if (ui::IconButton(ICON_REDO_2, "Yinele (Ctrl+Y)", false, btn)) redo();
        ImGui::EndDisabled();
        place(tools + 2.0f * (btn + 2.0f) + 12.0f);
        if (ui::IconButton(ICON_PANEL_LEFT, "Kütüphaneyi göster / gizle (Tab: bütün paneller)", m_s.showLibrary, btn)) m_s.showLibrary = !m_s.showLibrary;
        place(tools + 3.0f * (btn + 2.0f) + 12.0f);
        if (ui::IconButton(ICON_PANEL_RIGHT, "Sahne ve özellikleri göster / gizle (Tab: bütün paneller)", m_s.showInspector, btn))
            m_s.showInspector = !m_s.showInspector;
    }
    place(right);
    ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset = 0.0f; // menü satırının yazı kayması düğmeye geçmesin
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, 4));
    if (ui::PrimaryButton(label, ImVec2(bw, btn))) m_s.showRenderDialog = true;
    ImGui::PopStyleVar();
    ui::Tooltip("Son render'ı dosyaya al (Ctrl+P)");
    if (m_frame.active()) {
        drawWindowButtons(barH);
        // Tıklanan yerler: menüler, sağdaki araçlar ve çubuğun üstüne gelen yüzen pencereler. Gerisi pencereyi taşır.
        std::vector<ImVec4> controls{{menusStart, 0, menusEnd + 4.0f, barH},
                                     {(tools > menusEnd ? tools : right) - 4.0f, 0, right + bw + 4.0f, barH}};
        for (const ImGuiWindow* w : ImGui::GetCurrentContext()->Windows)
            if (w->WasActive && !w->ParentWindow && w != ImGui::GetCurrentWindow() && w->Pos.y < barH && !(w->Flags & ImGuiWindowFlags_NoMouseInputs) &&
                !(w->Flags & ImGuiWindowFlags_DockNodeHost))
                controls.push_back({w->Pos.x, w->Pos.y, w->Pos.x + w->Size.x, w->Pos.y + w->Size.y});
        ImVec4 buttons[WindowFrame::ButtonCount];
        for (int i = 0; i < WindowFrame::ButtonCount; ++i) {
            const float x1 = ImGui::GetWindowWidth() - 46.0f * m_s.dpiScale * static_cast<float>(WindowFrame::ButtonCount - 1 - i);
            buttons[i] = ImVec4(x1 - 46.0f * m_s.dpiScale, 0, x1, barH);
        }
        m_frame.setCaption(barH, buttons, std::move(controls));
    }

    ImGui::EndMainMenuBar();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

// Küçült, büyüt, kapat: çizim burada, fare olayları pencere çerçevesinde (Snap düzenleri ve açık bir iletişim
// kutusu varken de çalışsınlar diye).
void Application::drawWindowButtons(float barHeight) {
    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = 46.0f * m_s.dpiScale, g = std::floor(5.0f * m_s.dpiScale);
    const ImVec2 o = ImGui::GetWindowPos();
    const bool zoomed = m_frame.maximized();
    dl->PushClipRectFullScreen();
    for (int i = 0; i < WindowFrame::ButtonCount; ++i) {
        const auto b = static_cast<WindowFrame::Button>(i);
        const ImVec2 a(o.x + ImGui::GetWindowWidth() - w * static_cast<float>(WindowFrame::ButtonCount - i), o.y), e(a.x + w, o.y + barHeight);
        const bool hot = m_frame.hovered(b), close = b == WindowFrame::Close;
        if (hot) dl->AddRectFilled(a, e, close ? IM_COL32(196, 43, 28, m_frame.pressed(b) ? 200 : 255) : ui::col(pal.bg3, m_frame.pressed(b) ? 0.7f : 1.0f));
        const ImU32 c = hot && close ? IM_COL32_WHITE : ui::col(hot ? pal.text : pal.textDim);
        const ImVec2 m(std::floor((a.x + e.x) * 0.5f) + 0.5f, std::floor((a.y + e.y) * 0.5f) + 0.5f);
        if (b == WindowFrame::Minimize) {
            dl->AddLine(ImVec2(m.x - g, m.y), ImVec2(m.x + g, m.y), c, 1.0f);
        } else if (close) {
            dl->AddLine(ImVec2(m.x - g, m.y - g), ImVec2(m.x + g, m.y + g), c, 1.1f);
            dl->AddLine(ImVec2(m.x - g, m.y + g), ImVec2(m.x + g, m.y - g), c, 1.1f);
        } else if (zoomed) {
            dl->AddRect(ImVec2(m.x - g, m.y - g + 2.0f), ImVec2(m.x + g - 2.0f, m.y + g), c, 1.5f);
            dl->AddLine(ImVec2(m.x - g + 2.0f, m.y - g), ImVec2(m.x + g, m.y - g), c, 1.0f);
            dl->AddLine(ImVec2(m.x + g, m.y - g), ImVec2(m.x + g, m.y + g - 2.0f), c, 1.0f);
        } else {
            dl->AddRect(ImVec2(m.x - g, m.y - g), ImVec2(m.x + g, m.y + g), c, 1.5f);
        }
    }
    dl->PopClipRect();
}

std::string Application::toolHint() const {
    if (m_s.graph.empty()) return "Model bırakın ya da Ctrl+O ile açın";
    if (m_s.materialPick == 1) return "Damlalık: malzemesini almak istediğiniz parçaya tıklayın   ·   Esc: vazgeç";
    if (m_s.materialPick == 2) return "Damlalık: sürmek için parçalara tıklayın   ·   Alt+tık: bağımsız kopya   ·   Esc: bitir";
    if (m_s.textureTool) return "Doku: parçanın üstünde sürükleyin   ·   Ctrl + tekerlek: boyut   ·   Shift + tekerlek: döndür   ·   D: kapat";
    if (m_s.surfaceSnap) return "Yüzeye oturtma: seçili nesneyi sürükleyin   ·   Alt: yüzeyin eğimine döner   ·   S: kapat";
    if (m_s.selKind == SelectionKind::Node && m_s.gizmoOp == 0) return "W: taşı   ·   E: döndür   ·   R: ölçekle   ·   Ok tuşları: kaydır   ·   G: zemine oturt   ·   F: odaklan";
    if (m_s.gizmoOp > 0 && m_s.selKind != SelectionKind::None) return "Ctrl: adımlı   ·   Alt: kılavuzlara yapışma   ·   Ok tuşları: kaydır   ·   Q: seçime dön";
    return "Sol fare: döndür   ·   Orta/sağ: kaydır   ·   Tekerlek: yakınlaş   ·   Tık: seç   ·   Tab: panelleri gizle";
}

std::string Application::environmentName() const {
    const EnvironmentDesc& e = m_s.environment;
    const bool sky = e.kind == EnvironmentDesc::Kind::Sky;
    for (const EnvAsset& a : m_s.environments) {
        if (a.sky != sky) continue;
        if (sky ? a.skyParams.turbidity == e.sky.turbidity && a.skyParams.sunElevationDeg == e.sky.sunElevationDeg
                : a.path == e.hdrPath && (!a.path.empty() || (a.zenith.r == e.zenith.r && a.horizon.r == e.horizon.r)))
            return a.name;
    }
    if (sky) return "Fiziksel gök";
    return e.hdrPath.empty() ? "Prosedürel gökyüzü" : ui::fileName(e.hdrPath);
}

// Solda olan biten (mesaj, arka plan işi, render) ya da etkin aracın ipucu; sağda yalnız seçim sayısı,
// çözünürlük ve kare hızı. Render'ın ayrıntısı görüntünün sağ üstündeki rozette.
void Application::drawStatusBar() {
    const ui::Palette& pal = ui::palette();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float h = ImGui::GetFrameHeight() + 2.0f;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal.bg0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10, 2));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8, 4));
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_MenuBar;
    if (ImGui::BeginViewportSideBar("##statusbar", vp, ImGuiDir_Down, h, flags)) {
        if (ImGui::BeginMenuBar()) {
            if (!m_s.statusText.empty()) {
                ImGui::TextColored(m_s.statusError ? pal.danger : pal.success,
                                   m_s.statusError ? ICON_TRIANGLE_ALERT : ICON_CHECK);
                ImGui::TextUnformatted(m_s.statusText.c_str());
            } else if (!m_jobs.empty()) {
                ui::Spinner();
                ImGui::TextUnformatted(m_jobs.front().label.c_str());
            } else if (m_s.finalJob.active) {
                ui::Spinner();
                if (m_s.finalJob.frames > 0)
                    ImGui::Text("Turntable: kare %d / %d", m_s.finalJob.frame.load(), m_s.finalJob.frames.load());
                else
                    ImGui::Text("Son render: %d / %d örnek", m_s.finalJob.spp.load(), m_s.finalJob.targetSpp.load());
            } else {
                ImGui::TextColored(pal.textFaint, "%s", toolHint().c_str());
            }
            const float leftEnd = ImGui::GetCursorPosX();

            const ViewportStats st = m_s.viewport.stats();
            char buf[160], sel[32] = "";
            if (m_s.selKind == SelectionKind::Node && m_s.selNodes.size() > 1)
                std::snprintf(sel, sizeof(sel), "%zu seçili   ·   ", m_s.selNodes.size());
            const bool raster = isRasterMode(m_s.viewMode);
            std::snprintf(buf, sizeof(buf), "%s%d × %d   ·   %.0f fps", sel, raster ? m_s.viewportPxW : st.width, raster ? m_s.viewportPxH : st.height, m_s.fps);
            const float x = ImGui::GetWindowWidth() - ImGui::CalcTextSize(buf).x - 14.0f;
            if (x > leftEnd + 10.0f) {
                ImGui::SetCursorPosX(x);
                ImGui::TextColored(pal.textFaint, "%s", buf);
            }
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void Application::drawDocumentDialogs() {
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    const ImGuiWindowFlags flags = ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings;

    constexpr const char* kRecovery = "Önceki oturum kurtarılsın mı?";
    if (m_recoveryPending && !ImGui::IsPopupOpen(kRecovery)) ImGui::OpenPopup(kRecovery);
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(kRecovery, nullptr, flags)) {
        ImGui::TextUnformatted("Uygulama beklenmedik şekilde kapanmış. Kaydedilmemiş\nçalışmanın otomatik kaydı bulundu.");
        ImGui::Spacing();
        if (ui::PrimaryButton("Kurtar")) {
            m_recoveryPending = false;
            ImGui::CloseCurrentPopup();
            openProject(pathToUtf8(recoveryFile()), true);
        }
        ImGui::SameLine();
        if (ui::GhostButton("Sil")) {
            m_recoveryPending = false;
            discardRecovery();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    constexpr const char* kDiscard = "Kaydedilmemiş değişiklikler";
    if (m_pendingDiscard && !ImGui::IsPopupOpen(kDiscard)) ImGui::OpenPopup(kDiscard);
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    std::function<void()> proceed;
    if (ImGui::BeginPopupModal(kDiscard, nullptr, flags)) {
        ImGui::TextUnformatted("Bu sahnede kaydedilmemiş değişiklikler var.");
        ImGui::Spacing();
        bool close = false;
        if (ui::PrimaryButton("Kaydet")) {
            saveProject(); // "farklı kaydet" iptal edilirse sahne kirli kalır, hiçbir şey kaybolmaz
            close = true;
            if (!m_s.documentDirty) proceed = m_pendingDiscard;
        }
        ImGui::SameLine();
        if (ui::GhostButton("Kaydetme")) {
            close = true;
            proceed = m_pendingDiscard;
        }
        ImGui::SameLine();
        if (ui::GhostButton("Vazgeç") || ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
        if (close) {
            m_pendingDiscard = nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (proceed) proceed(); // popup bittikten sonra: eylem dosya penceresi açabilir
}

void Application::drawAboutWindows() {
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    if (m_s.showShortcuts) {
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Appearing);
        if (ImGui::Begin(ICON_KEYBOARD "  Kısayollar###shortcuts", &m_s.showShortcuts,
                         ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize)) {
            struct Row { const char* key; const char* what; };
            struct Group { const char* title; std::vector<Row> rows; };
            // Üç sütun: bakış ve seçim · yerleştirme ve malzeme · çekim ve dosya.
            static const std::vector<Group> columns[3] = {
                {{"Kamera", {{"Sol fare", "Döndür"}, {"Orta / sağ fare", "Kaydır"}, {"Tekerlek", "Yakınlaş, uzaklaş"}, {"Ctrl + tekerlek", "Odak uzaklığı"},
                             {"Çift tık", "Döndürme merkezi"}, {"F", "Seçime odaklan"}, {"Shift+A", "Tümünü kadrajla"}, {"1  2  3  4", "Ön, yan, üst, dörtte üç"},
                             {"T", "Döner tabla"}}},
                 {"Seçim", {{"Tık", "Parça seç"}, {"Ctrl+tık", "Seçime ekle, çıkar"}, {"Shift+tık", "Ağaçta aralık seç"}, {"Ctrl+A", "Tümünü seç"},
                            {"H  /  Alt+H", "Gizle, hepsini göster"}, {"I", "Yalnız seçimi göster"}, {"F2", "Yeniden adlandır"}}}},
                {{"Yerleştirme", {{"Q  W  E  R", "Seç, taşı, döndür, ölçekle"}, {"Ctrl (sürüklerken)", "Adımlı hareket"}, {"Ok tuşları", "Bir adım kaydır"},
                                  {"Shift + ok", "İnce adım"}, {"PgUp  PgDn", "Yukarı, aşağı"}, {"G", "Zemine oturt"}, {"S", "Yüzeye oturarak taşı"},
                                  {"M", "Ölçüleri göster"}, {"Ctrl+D", "Çoğalt"}, {"Del", "Sil"}, {"Ctrl+G", "Grupla"}, {"Ctrl+Shift+G", "Grubu çöz"}}},
                 {"Malzeme ve doku", {{"P", "Damlalık"}, {"Ctrl+C  Ctrl+V", "Malzemeyi kopyala, yapıştır"}, {"U", "UV ve doku penceresi"}, {"D", "Dokuyu elle kaydır"}}}},
                {{"Görüntü", {{"Z  /  Shift+Z", "Görüntü modu"}, {"Tab", "Panelleri gizle, göster"}, {"C", "Çekimler ve geçmiş"}, {"Ctrl+1 … 9", "Görünümü çekime sakla"},
                              {"Shift+1 … 9", "Çekime geç"}, {"K", "Görüntüyü geçmişe sakla"}, {"X", "A/B karşılaştır"},
                              {"B", "Bölge render"}, {"J", "Histogram"}, {"F5", "Önizlemeyi baştan başlat"}}},
                 {"Dosya ve render", {{"Ctrl+K", "Her şeyi ara"}, {"Ctrl+O", "Model içe aktar"}, {"Ctrl+Shift+O", "Proje aç"}, {"Ctrl+S", "Kaydet"},
                                      {"Ctrl+Z  Ctrl+Y", "Geri al, yinele"}, {"Ctrl+P", "Render"}, {"Ctrl+E", "Görüntüyü dosyaya kaydet"}, {"F1", "Bu pencere"}}}}};
            const ui::Palette& pal = ui::palette();
            const float keyW = ImGui::CalcTextSize("Ctrl (sürüklerken)").x + 14.0f, rowH = ImGui::GetTextLineHeight() + 9.0f;
            float textW = 0.0f;
            for (const auto& column : columns)
                for (const Group& g : column)
                    for (const Row& r : g.rows) textW = std::max(textW, ImGui::CalcTextSize(r.what).x);
            const float colW = keyW + textW + 34.0f;
            const ImVec2 start = ImGui::GetCursorScreenPos();
            float bottom = start.y;
            ImDrawList* dl = ImGui::GetWindowDrawList();
            for (int c = 0; c < 3; ++c) {
                ImVec2 p(start.x + colW * static_cast<float>(c), start.y);
                for (const Group& g : columns[c]) {
                    ImGui::PushFont(ui::fonts().semibold, 0.0f);
                    dl->AddText(p, ui::col(pal.text), g.title);
                    ImGui::PopFont();
                    p.y += rowH + 2.0f;
                    for (const Row& r : g.rows) {
                        const ImVec2 ts = ImGui::CalcTextSize(r.key);
                        dl->AddRectFilled(p, ImVec2(p.x + ts.x + 12.0f, p.y + ts.y + 5.0f), ui::col(pal.bg2), 4.0f);
                        dl->AddRect(p, ImVec2(p.x + ts.x + 12.0f, p.y + ts.y + 5.0f), ui::col(pal.border), 4.0f);
                        dl->AddText(ImVec2(p.x + 6.0f, p.y + 2.0f), ui::col(pal.text), r.key);
                        dl->AddText(ImVec2(p.x + keyW + 8.0f, p.y + 2.0f), ui::col(pal.textDim), r.what);
                        p.y += rowH;
                    }
                    p.y += rowH * 0.6f;
                }
                bottom = std::max(bottom, p.y);
            }
            ImGui::Dummy(ImVec2(colW * 3.0f - 20.0f, bottom - start.y - rowH * 0.6f));
        }
        ImGui::End();
    }
    drawAbout(center);
}

} // namespace photon
