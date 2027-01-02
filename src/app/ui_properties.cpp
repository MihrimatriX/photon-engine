// ui_properties.cpp — Sağ alt panel: seçime ve sahneye ait tüm ayarlar.
//
// Sekmeler: Nesne (dönüşüm), Malzeme, Ortam (HDRI, arka plan, zemin), Işıklar,
// Kamera (lens, alan derinliği) ve Görüntü (ton eşleme, pozlama, önizleme).
//
// Düzenleme kuralları:
//   * Malzeme parametreleri render thread'inin okuduğu nesnede YERİNDE değişir:
//     editLive() mevcut pass'i iptal edip sahne kilidini alır (bkz. RenderController).
//   * Işık/ortam/dönüşüm değişiklikleri belgeyi değiştirir; sahne yeniden derlenir.
//   * Geri al: sürekli düzenlemeler (kaydırıcı sürükleme) tek adımda birleşir.
#include "scene/placement.h"
#include "app/application.h"
#include "app/ui_common.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include "ui/drag_drop.h"
#include "ui/file_dialog.h"
#include "materials/disney.h"
#include "materials/dielectric.h"
#include "camera/orthographic_camera.h"
#include "engine/denoiser.h"
#include "core/image/imager.h"
#include "core/math/constants.h"
#include "core/platform/path.h"
#include "volumes/grid_volume.h"

#include <imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>

namespace photon {

namespace {

// Aynı kontrol üzerindeki ardışık değişiklikler tek geri al adımıdır: anahtar
// değişince ya da 0.8 sn boyunca değişiklik olmayınca yeni anlık görüntü alınır.
// Anlık görüntü DEĞİŞİKLİK UYGULANMADAN önce alınmalıdır.
void undoPoint(Application& app, ImGuiID key) {
    static ImGuiID lastKey = 0;
    static double lastTime = -10.0;
    const double now = ImGui::GetTime();
    if (key != lastKey || now - lastTime > 0.8) app.pushUndo();
    lastKey = key;
    lastTime = now;
}

const ui::RailItem kTabs[] = {{ICON_BOX, "Nesne", "Yer, dönüş, boyut"},
                              {ICON_PALETTE, "Malzeme", "Seçili parçanın malzemesi, dokular, UV"},
                              {ICON_GLOBE, "Ortam", "HDRI, gökyüzü, arka plan, zemin"},
                              {ICON_LAMP_CEILING, "Işık", "Işıklar ve ışık karışımı"},
                              {ICON_CAMERA, "Kamera", "Lens, alan derinliği, çekimler"},
                              {ICON_SLIDERS_HORIZONTAL, "Görüntü", "Stiller, ton, pozlama, renk, efektler"},
                              {ICON_SWATCH_BOOK, "Varyant", "Renk ve model seçenekleri"}};
const char* kTabTitles[] = {"Nesne", "Malzeme", "Ortam", "Işıklar", "Kamera", "Görüntü", "Varyasyonlar"};

} // namespace

void Application::coalescedUndo(unsigned int key) { undoPoint(*this, key); }

void Application::drawProperties() {
    if (!m_s.showInspector) return;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const bool open = ImGui::Begin("Özellikler###Props");
    ImGui::PopStyleVar();
    if (!open) {
        ImGui::End();
        return;
    }
    const ui::Palette& pal = ui::palette();
    ImGui::BeginChild("propsbody", ImVec2(ImGui::GetContentRegionAvail().x - ui::NavRailWidth(), 0), ImGuiChildFlags_AlwaysUseWindowPadding);
    // Başlık: sekmenin adı ve neyin düzenlendiği.
    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(ui::fonts().semibold, ui::fonts().baseSize * 1.15f);
    ImGui::TextUnformatted(kTabTitles[m_s.rightTab]);
    ImGui::PopFont();
    if (m_s.rightTab <= 1) {
        const SceneNode* n = selectedNode();
        const std::string what = m_s.selNodes.size() > 1 ? std::to_string(m_s.selNodes.size()) + " nesne" : n ? n->name : std::string();
        if (!what.empty()) {
            ImGui::SameLine(0, 8);
            ImGui::TextColored(pal.textDim, "·  %s", what.c_str());
        }
    }
    ImGui::BeginChild("propscontent", ImVec2(0, 0), ImGuiChildFlags_None);
    switch (m_s.rightTab) {
        case 0: {
            // ── Nesne: ad, görünürlük, konum / dönüş / ölçek ──
            SceneNode* node = selectedNode();
            if (!node) {
                ui::Hint("Bir parça seçin: viewport'ta tıklayın ya da Sahne panelinden seçin. "
                         "Ctrl+tık seçime ekler, Shift+tık panelde aralık seçer.");
                break;
            }
            if (const std::vector<SceneNode*> sel = selectedNodes(); sel.size() > 1) {
                // Çoklu seçim: dönüşüm tutamaçla (W/E/R) hepsine birlikte uygulanır;
                // burada yalnız toplu işlemler var.
                ImGui::PushFont(ui::fonts().semibold, 0.0f);
                ImGui::Text("%zu nesne seçili", sel.size());
                ImGui::PopFont();
                for (size_t i = 0; i < sel.size() && i < 8; ++i)
                    ImGui::TextColored(pal.textDim, "  %s", sel[i]->name.c_str());
                if (sel.size() > 8) ImGui::TextColored(pal.textFaint, "  … ve %zu tane daha", sel.size() - 8);
                ImGui::Spacing();
                const float hb = (ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f;
                if (ui::GhostButton(ICON_GROUP "  Grupla", ImVec2(hb, 0))) groupSelection();
                ImGui::SameLine(0, 4);
                if (ui::GhostButton(ICON_FOCUS "  Odaklan", ImVec2(hb, 0))) frameSelection();
                if (ui::GhostButton("Zemine oturt", ImVec2(hb, 0))) placeSelectionOnGround();
                ImGui::SameLine(0, 4);
                if (ui::GhostButton(ICON_EYE_OFF "  Gizle / göster", ImVec2(hb, 0))) toggleSelectionVisibility();
                if (ui::GhostButton(ICON_COPY "  Çoğalt", ImVec2(hb, 0))) duplicateSelection();
                ImGui::SameLine(0, 4);
                if (ui::GhostButton(ICON_TRASH_2 "  Sil", ImVec2(hb, 0))) deleteSelection();
                ImGui::Spacing();
                ui::Hint("Birlikte taşımak, döndürmek ya da ölçeklemek için viewport'ta W / E / R tutamaçlarını kullanın.");
                break;
            }
            if (ui::BeginProps("obj")) {
                ui::Prop("Ad");
                std::string name = node->name;
                if (ImGui::InputText("##name", &name, ImGuiInputTextFlags_EnterReturnsTrue) && !name.empty()) {
                    pushUndo();
                    node->name = name;
                }
                ui::Prop("Görünür");
                bool vis = node->visible;
                if (ui::Toggle("vis", &vis)) {
                    pushUndo();
                    node->visible = vis;
                    markDocumentChanged();
                }
                ui::EndProps();
            }
            if (ui::Section(ICON_MOVE, "Dönüşüm")) {
                ui::TRS trs = ui::decompose(node->localTransform);
                bool changed = false;
                const float speed = std::max(0.001f, m_s.camera.radius * 0.002f);
                if (ui::BeginProps("xf", 0.28f)) {
                    ui::Prop("Konum");
                    float t[3] = {trs.t.x, trs.t.y, trs.t.z};
                    if (ImGui::DragFloat3("##t", t, speed, 0, 0, "%.3f")) {
                        undoPoint(*this, ImGui::GetID("t"));
                        trs.t = Vec3f(t[0], t[1], t[2]);
                        changed = true;
                    }
                    ui::Prop("Dönüş (°)");
                    float r[3] = {trs.rDeg.x, trs.rDeg.y, trs.rDeg.z};
                    if (ImGui::DragFloat3("##r", r, 0.5f, -360, 360, "%.1f")) {
                        undoPoint(*this, ImGui::GetID("r"));
                        trs.rDeg = Vec3f(r[0], r[1], r[2]);
                        changed = true;
                    }
                    ui::Prop("Ölçek");
                    static bool uniform = true;
                    if (uniform) {
                        float s = trs.s.y;
                        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - 6);
                        if (ImGui::DragFloat("##su", &s, 0.005f, 0.001f, 1000.0f, "%.3f")) {
                            undoPoint(*this, ImGui::GetID("su"));
                            s = (!std::isfinite(s) || std::abs(s) < 1e-6f) ? 1e-6f : s;
                            const float k = s / std::max(1e-6f, std::abs(trs.s.y));
                            trs.s = Vec3f(trs.s.x * k, s, trs.s.z * k);
                            changed = true;
                        }
                    } else {
                        float s[3] = {trs.s.x, trs.s.y, trs.s.z};
                        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - 6);
                        if (ImGui::DragFloat3("##s", s, 0.005f, 0.001f, 1000.0f, "%.3f")) {
                            undoPoint(*this, ImGui::GetID("s"));
                            auto clampS = [](float v) {
                                if (!std::isfinite(v)) return 1.0f;
                                if (std::abs(v) < 1e-6f) return v < 0.0f ? -1e-6f : 1e-6f;
                                return v;
                            };
                            trs.s = Vec3f(clampS(s[0]), clampS(s[1]), clampS(s[2]));
                            changed = true;
                        }
                    }
                    ImGui::SameLine(0, 6);
                    if (ui::IconButton(uniform ? ICON_SQUARE : ICON_GRID_3X3, uniform ? "Orantılı ölçek (tıkla: eksen başına)" : "Eksen başına ölçek", uniform))
                        uniform = !uniform;
                    ui::EndProps();
                }
                if (changed) {
                    auto safeScale = [](float v) {
                        if (!std::isfinite(v)) return 1.0f;
                        if (std::abs(v) < 1e-6f) return v < 0.0f ? -1e-6f : 1e-6f;
                        return v;
                    };
                    trs.s = Vec3f(safeScale(trs.s.x), safeScale(trs.s.y), safeScale(trs.s.z));
                    node->localTransform = ui::compose(trs);
                    markDocumentChanged(true);
                }
                ImGui::Spacing();
                const float hb = (ImGui::GetContentRegionAvail().x - 8.0f) / 3.0f;
                if (ui::GhostButton("Zemine oturt", ImVec2(hb, 0))) placeSelectionOnGround();
                ImGui::SameLine(0, 4);
                if (ui::GhostButton("Odaklan", ImVec2(hb, 0))) frameSelection();
                ImGui::SameLine(0, 4);
                if (ui::GhostButton("Sıfırla", ImVec2(hb, 0))) {
                    pushUndo();
                    node->localTransform = Transform{};
                    markDocumentChanged();
                }
                // Pivot: tutamacın döndürme ve ölçekleme merkezi (scene/placement.h).
                if (ui::BeginProps("pivot", 0.28f)) {
                    ui::Prop("Pivot", "Tutamacın döndürme ve ölçekleme merkezi. Merkez: modelin ortası. Taban: tabanın "
                                      "ortası (zemindeki nesne zeminde kalır). Orijin: dosyadaki pivot. Modelde bir nokta "
                                      "seçerseniz (menteşe, tekerlek ekseni) o nokta kullanılır ve nesneyle birlikte taşınır");
                    if (node->hasPivot) {
                        ImGui::TextColored(pal.accent, ICON_CROSSHAIR "  Özel nokta");
                    } else {
                        const char* modes[] = {"Merkez", "Taban", "Orijin"};
                        ui::Segmented("pivotmode", &m_s.pivotMode, modes, 3);
                    }
                    ui::EndProps();
                }
                {
                    const float pb = (ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f;
                    if (ui::GhostButton(ICON_CROSSHAIR "  Modelde seç", ImVec2(pb, 0))) {
                        m_s.pickPivot = true;
                        m_s.pickFocus = m_s.pickHighlight = false;
                        m_s.placingLabel = -1;
                    }
                    ui::Tooltip("Viewport'ta modelin üzerinde bir noktaya tıklayın: pivot oraya konur");
                    ImGui::SameLine(0, 4);
                    ImGui::BeginDisabled(!node->hasPivot);
                    if (ui::GhostButton("Özel pivotu kaldır", ImVec2(pb, 0))) {
                        pushUndo();
                        node->hasPivot = false;
                        node->pivot = Vec3f(0.0f);
                        markDocumentChanged();
                    }
                    ImGui::EndDisabled();
                }
                if (node->type == SceneNodeType::Group && !node->children.empty()) {
                    if (ui::GhostButton(ICON_UNGROUP "  Grubu çöz", ImVec2(-FLT_MIN, 0))) ungroupSelection();
                    ui::Tooltip("Parçalar grubun yerine geçer, dünyadaki yerleri değişmez (Ctrl+Shift+G)");
                }
            }
            if (node->type != SceneNodeType::Volume) drawSizeSection(*node);
            if (node->type == SceneNodeType::Volume) drawVolumeProps(*node);
            if (node->type != SceneNodeType::Volume &&
                ui::Section(ICON_SCAN_EYE, "Işın görünürlüğü", node->visibilityMask != VisAll)) {
                auto visToggle = [&](const char* label, const char* id, uint8_t bit, const char* tip) {
                    ui::Prop(label, tip);
                    bool on = (node->visibilityMask & bit) != 0;
                    if (ui::Toggle(id, &on)) {
                        pushUndo();
                        if (on) node->visibilityMask |= bit;
                        else node->visibilityMask &= static_cast<uint8_t>(~bit);
                        markDocumentChanged(true);
                    }
                };
                if (ui::BeginProps("rayvis")) {
                    visToggle("Kamera", "rvc", VisCamera, "Doğrudan kamera ışınlarında görünürlük");
                    visToggle("Difüz", "rvd", VisDiffuse, "Mat yüzeylerin dolaylı aydınlatmasında (GI) görünürlük");
                    visToggle("Parlak (Glossy)", "rvg", VisGlossy, "Ayna ve parlak yansımalarda görünürlük");
                    visToggle("Geçirgen (Cam)", "rvt", VisTransmission, "Cam ve kırılma ışınlarında görünürlük");
                    visToggle("Gölge", "rvs", VisShadow, "Diğer yüzeylere gölge düşürme");
                    ui::EndProps();
                }
                if (node->visibilityMask != VisAll) {
                    if (ui::GhostButton("Tüm ışınlara aç", ImVec2(-FLT_MIN, 0))) {
                        pushUndo();
                        node->visibilityMask = VisAll;
                        markDocumentChanged(true);
                    }
                }
            }
            drawExplodeSection(*node);
            if (node->type != SceneNodeType::Volume && ui::Section(ICON_INFO, "Bilgi", false)) {
                size_t tris = 0, parts = 0;
                std::function<void(const SceneNode&)> walk = [&](const SceneNode& s) {
                    if (s.mesh) {
                        tris += s.mesh->numTriangles();
                        ++parts;
                    }
                    for (const auto& c : s.children) walk(*c);
                };
                walk(*node);
                ImGui::TextColored(pal.textDim, "%zu parça, %zu üçgen", parts, tris);
                const AABB b = SceneGraph::nodeWorldBounds(*node);
                if (b.pMin.x <= b.pMax.x) {
                    const Vec3f d = b.pMax - b.pMin;
                    ImGui::TextColored(pal.textDim, "Boyut: %.3f × %.3f × %.3f", d.x, d.y, d.z);
                }
                if (!node->sourcePath.empty()) ImGui::TextColored(pal.textFaint, "%s", node->sourcePath.c_str());
            }
            // Kaynak dosya: modeli diskteki güncel hâliyle yenile ya da başka bir dosyayla değiştir.
            // Yer, boyut ve (parça adına göre) atanmış malzemeler korunur.
            if (node->type != SceneNodeType::Volume && ui::Section(ICON_FOLDER_INPUT, "Kaynak dosya", true)) {
                SceneNode* src = sourceRootOf(node);
                if (src) ImGui::TextColored(pal.textDim, "%s", ui::fileName(src->sourcePath).c_str());
                else ui::Hint("Bu nesne bir dosyadan gelmiyor; başka bir modelle değiştirebilirsiniz.");
                const float sb = (ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f;
                const uint64_t targetUid = src ? src->uid : node->uid;
                ImGui::BeginDisabled(!src);
                if (ui::GhostButton(ICON_REFRESH_CW "  Yenile", ImVec2(sb, 0))) reimportSource(targetUid);
                ImGui::EndDisabled();
                ui::Tooltip("Dosyayı diskten yeniden okur (modelleme programında değiştirdiyseniz). Yer, boyut ve "
                            "parçalara atadığınız malzemeler korunur");
                ImGui::SameLine(0, 4);
                if (ui::GhostButton(ICON_FOLDER_INPUT "  Değiştir…", ImVec2(sb, 0))) {
                    std::string path;
                    const std::string all = supportedModelPatterns();
                    const FileDialogFilter f[] = {{"3B modeller", all.c_str()}};
                    if (showFileDialog(path, FileDialogMode::Open, "Modeli şununla değiştir", f, 1)) reimportSource(targetUid, path);
                }
                ui::Tooltip("Modeli başka bir dosyayla değiştirir: yeni model eskisinin durduğu yere oturur, aynı "
                            "adlı parçalar malzemelerini korur");
            }
            break;
        }
        case 1: drawMaterialProps(); break;
        case 2: drawEnvironmentProps(); break;
        case 3: drawLightProps(); break;
        case 4: drawCameraProps(); break;
        case 6: drawLooksPanel(); break;
        default: drawImageProps(); break;
    }
    ImGui::EndChild();
    ImGui::EndChild();
    ImGui::SameLine(0, 0);
    ui::NavRail("propsrail", kTabs, static_cast<int>(std::size(kTabs)), &m_s.rightTab, true, &m_propsTabs);
    ImGui::End();
}

// ── Hacim (OpenVDB): ızgara seçimi, Principled Volume parametreleri, hazır ayarlar ──
// Parametreler düğümdedir; her değişiklik sahneyi yeniden derler (majorant ızgarası dosya başına
// önbellekte, yalnız ızgara/emisyon seçimi ya da sıcaklık eşlemesi değişince yeniden kurulur: o
// kaydırıcılar bırakılınca uygulanır).
// Nesne → Boyut: modelin gerçek ölçüleri (dünya kutusu) seçilen birimde gösterilir ve yazılarak
// değiştirilir (düzgün ölçek, taban yerinde); içe aktarmadan sonra en sık gereken düzeltmeler
// burada: birim hatası (mm ↔ m, inç), yatık gelen modeli 90° döndürme. İşlevler scene/placement.h.
void Application::drawSizeSection(SceneNode& node) {
    const AABB box = SceneGraph::nodeWorldBounds(node);
    if (box.pMin.x > box.pMax.x) return;
    const bool hinted = m_s.unitHint.uid == node.uid && m_s.unitHint.factor != 1.0f;
    if (!ui::Section(ICON_MAXIMIZE, "Boyut", hinted)) return;
    const auto& pal = ui::palette();

    if (hinted) {
        ImGui::TextColored(pal.accent, ICON_TRIANGLE_ALERT "  Birim farklı olabilir");
        if (ui::PrimaryButton(("Düzelt: " + m_s.unitHint.description).c_str(), ImVec2(-FLT_MIN, 0))) {
            pushUndo();
            scaleNodeAboutBase(node, m_s.unitHint.factor);
            m_s.unitHint = AppState::UnitHint{};
            markDocumentChanged();
            frameSelection();
            return;
        }
        ImGui::Spacing();
    }

    static int unit = 0; // 0 mm, 1 cm, 2 m
    static constexpr float kPerMeter[] = {1000.0f, 100.0f, 1.0f};
    static constexpr const char* kFmt[] = {"%.1f mm", "%.2f cm", "%.4f m"};
    const Vec3f d = box.diagonal();
    if (ui::BeginProps("size", 0.34f)) {
        ui::Prop("Birim");
        const char* units[] = {"mm", "cm", "m"};
        ui::Segmented("sizeunit", &unit, units, 3);
        static constexpr const char* kAxis[] = {"Genişlik (X)", "Yükseklik (Y)", "Derinlik (Z)"};
        for (int a = 0; a < 3; ++a) {
            ui::Prop(kAxis[a], "Değeri yazıp Enter'a basın: model oranları korunarak bu ölçüye gelir, tabanı yerinde kalır");
            float v = d[a] * kPerMeter[unit];
            ImGui::PushID(a);
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::BeginDisabled(!(d[a] > 1e-9f));
            if (ImGui::InputFloat("##dim", &v, 0.0f, 0.0f, kFmt[unit], ImGuiInputTextFlags_EnterReturnsTrue) && v > 0.0f) {
                pushUndo();
                if (setNodeDimension(node, a, v / kPerMeter[unit])) {
                    if (m_s.unitHint.uid == node.uid) m_s.unitHint = AppState::UnitHint{};
                    markDocumentChanged();
                }
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ui::Prop("Birim düzelt", "Model yanlış birimle geldiyse (ör. milimetre çizilmiş ama metre sanılmış) tek adımda ölçekler");
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##unitfix", "Seç…")) {
            struct Fix { float k; const char* label; };
            static constexpr Fix kFixes[] = {{0.001f, "milimetre → metre (×0.001)"}, {0.01f, "santimetre → metre (×0.01)"},
                                             {0.0254f, "inç → metre (×0.0254)"},      {0.1f, "×0.1"},
                                             {10.0f, "×10"},                          {100.0f, "metre → santimetre (×100)"},
                                             {1000.0f, "metre → milimetre (×1000)"}};
            for (const Fix& f : kFixes)
                if (ImGui::Selectable(f.label)) {
                    pushUndo();
                    scaleNodeAboutBase(node, f.k);
                    if (m_s.unitHint.uid == node.uid) m_s.unitHint = AppState::UnitHint{};
                    markDocumentChanged();
                    frameSelection();
                }
            ImGui::EndCombo();
        }
        ui::Prop("90° döndür", "Yatık ya da ters gelen modeli düzeltir (ör. Z-yukarı çizilmiş CAD). Model yerinde döner, tabanı aynı yükseklikte kalır");
        const float bw = (ImGui::GetContentRegionAvail().x - 8.0f) / 3.0f;
        static constexpr const char* kRot[] = {"X", "Y", "Z"};
        for (int a = 0; a < 3; ++a) {
            if (a) ImGui::SameLine(0, 4);
            ImGui::PushID(100 + a);
            if (ui::GhostButton(kRot[a], ImVec2(bw, 0))) {
                pushUndo();
                rotateNodeAboutCenter(node, a, ImGui::GetIO().KeyShift ? -90.0f : 90.0f);
                markDocumentChanged();
            }
            ui::Tooltip("Shift ile ters yöne");
            ImGui::PopID();
        }
        ui::EndProps();
    }
}

// Fotoğrafik pozlama (core/image/exposure.h): diyafram, enstantane, ISO. Diyafram kameranın
// f-durağıyla aynı sayıdır: alan derinliği açıkken ikisi birlikte değişir (gerçek mercek gibi).
void Application::drawPhotoExposureProps() {
    PhotoExposure& ph = m_s.settings.photo;
    OrbitCamera& c = m_s.camera;
    ui::Prop("Fotoğrafik pozlama", "Pozlamayı gerçek kamera gibi diyafram, enstantane ve ISO ile ayarla. "
                                   "f/8, 1/125 sn, ISO 100 görüntüyü değiştirmez; her durak iki kat parlaklıktır. "
                                   "Diyafram alan derinliğini, enstantane animasyondaki hareket bulanıklığını da belirler");
    if (ui::Toggle("photo", &ph.enabled) && ph.enabled && c.aperture > 0.0f) ph.fNumber = c.fStop;
    if (!ph.enabled) return;
    if (c.aperture > 0.0f) ph.fNumber = c.fStop; // alan derinliği açık: kameranın f-durağı esas

    ui::Prop("Diyafram", "Küçük sayı = büyük açıklık = daha parlak; alan derinliği açıksa daha çok bulanıklık");
    if (ui::SliderF("##phn", &ph.fNumber, 0.7f, 32.0f, "f/%.1f", ImGuiSliderFlags_Logarithmic)) {
        c.fStop = ph.fNumber;
        if (c.aperture > 0.0f) c.aperture = apertureFromFStop(c.focalLengthMm, c.fStop);
    }
    ui::Prop("Enstantane", "Perdenin açık kaldığı süre. Uzun süre = daha parlak; animasyonda daha uzun hareket bulanıklığı");
    static constexpr float kSpeeds[] = {1.0f / 8000, 1.0f / 4000, 1.0f / 2000, 1.0f / 1000, 1.0f / 500, 1.0f / 250,
                                        1.0f / 125,  1.0f / 60,   1.0f / 30,   1.0f / 15,   1.0f / 8,   1.0f / 4,
                                        0.5f,        1.0f,        2.0f,        4.0f};
    if (ImGui::BeginCombo("##pht", (formatShutterSeconds(ph.shutterSeconds) + (ph.shutterSeconds < 0.9f ? " sn" : "")).c_str())) {
        for (float t : kSpeeds) {
            const std::string label = formatShutterSeconds(t) + (t < 0.9f ? " sn" : "");
            if (ImGui::Selectable(label.c_str(), std::abs(t - ph.shutterSeconds) < 1e-6f)) ph.shutterSeconds = t;
        }
        ImGui::EndCombo();
    }
    ui::Prop("ISO", "Sensör duyarlılığı: iki katı bir durak parlaklık. Gerçek kameranın aksine gürültü eklemez");
    static constexpr float kIsos[] = {50, 100, 200, 400, 800, 1600, 3200, 6400, 12800};
    char isoLabel[32];
    std::snprintf(isoLabel, sizeof(isoLabel), "ISO %.0f", static_cast<double>(ph.iso));
    if (ImGui::BeginCombo("##phi", isoLabel)) {
        for (float s : kIsos) {
            char l[32];
            std::snprintf(l, sizeof(l), "ISO %.0f", static_cast<double>(s));
            if (ImGui::Selectable(l, s == ph.iso)) ph.iso = s;
        }
        ImGui::EndCombo();
    }
    ui::Prop("Sonuç", "EV100: ışık ölçerin gösterdiği pozlama değeri. Toplam: kaydırıcıdaki telafiyle birlikte görüntüye uygulanan");
    ImGui::TextDisabled("EV100 %.1f  ·  toplam %+.2f EV", static_cast<double>(ph.ev100()),
                        static_cast<double>(m_s.settings.displayEV()));
}

void Application::drawVolumeProps(SceneNode& node) {
    const ui::Palette& pal = ui::palette();
    VolumeParams& p = node.volumeParams;
    const VolumeAsset* asset = node.volume.get();
    if (!asset) {
        ui::Hint("VDB dosyası yüklenemedi. Dosyayı bulup yeniden içe aktarın.");
        if (!node.volumePath.empty()) ImGui::TextColored(pal.textFaint, "%s", node.volumePath.c_str());
        return;
    }
    // Değişiklik öncesi geri al noktası: kaydırıcı yerel kopyada döner, değer ancak sonra yazılır.
    auto sliderF = [&](const char* label, const char* id, float& v, float lo, float hi, const char* fmt,
                       const char* tip, ImGuiSliderFlags flags = 0, bool onRelease = false) {
        ui::Prop(label, tip);
        float x = v;
        if (ui::SliderF(id, &x, lo, hi, fmt, flags)) {
            undoPoint(*this, ImGui::GetID(id));
            v = x;
            if (!onRelease) markDocumentChanged(true);
        }
        if (onRelease && ImGui::IsItemDeactivatedAfterEdit()) markDocumentChanged();
    };
    auto colorProp = [&](const char* label, const char* id, Color3f& c, const char* tip) {
        ui::Prop(label, tip);
        Color3f x = c;
        if (ui::ColorEdit(id, x)) {
            undoPoint(*this, ImGui::GetID(id));
            c = x;
            markDocumentChanged(true);
        }
    };
    auto gridCombo = [&](const char* label, const char* id, std::string& grid, const char* none, const char* tip) {
        ui::Prop(label, tip);
        ImGui::SetNextItemWidth(-FLT_MIN);
        const char* shown = grid.empty() ? none : grid.c_str();
        if (!ImGui::BeginCombo(id, shown)) return;
        if (none && ImGui::Selectable(none, grid.empty())) {
            pushUndo();
            grid.clear();
            markDocumentChanged();
        }
        for (const auto& g : asset->grids) {
            if (ImGui::Selectable(g->name().c_str(), g->name() == grid)) {
                pushUndo();
                grid = g->name();
                markDocumentChanged();
            }
        }
        ImGui::EndCombo();
    };

    if (ui::Section(ICON_CLOUD, "Hacim")) {
        // Hazır ayarlar: ızgara seçimine dokunmaz, görünümü ayarlar.
        const float hb = (ImGui::GetContentRegionAvail().x - 8.0f) / 3.0f;
        auto preset = [&](const char* label, const char* tip, auto&& apply) {
            if (ui::GhostButton(label, ImVec2(hb, 0))) {
                pushUndo();
                apply();
                markDocumentChanged();
            }
            ui::Tooltip(tip);
        };
        preset(ICON_CLOUD " Duman", "Gri, yarı soğuran duman: albedo 0,6, yönsüz saçılma, ışık yaymaz", [&] {
            p.albedo = Color3f(0.6f);
            p.anisotropy = 0.0f;
            p.emissionStrength = 0.0f;
            p.blackbodyIntensity = 0.0f;
        });
        ImGui::SameLine(0, 4);
        preset(ICON_CLOUD " Bulut", "Neredeyse hiç soğurmayan, ileri saçan su damlacıkları: albedo 0,99, g 0,8. "
                                    "Çok saçılma ister; Render → yol derinliğini yükseltin", [&] {
            p.albedo = Color3f(0.99f);
            p.anisotropy = 0.8f;
            p.emissionStrength = 0.0f;
            p.blackbodyIntensity = 0.0f;
        });
        ImGui::SameLine(0, 4);
        preset(ICON_FLAME " Ateş", "Sıcaklık ızgarası varsa kara cisim ışıması (fiziksel şiddet); yoksa alev ya da "
                                   "yoğunluk ızgarasından turuncu emisyon", [&] {
            p.albedo = Color3f(0.5f);
            p.anisotropy = 0.0f;
            if (!p.temperatureGrid.empty()) {
                p.blackbodyIntensity = 1.0f;
                p.emissionStrength = 0.0f;
            } else {
                p.blackbodyIntensity = 0.0f;
                p.emissionStrength = 1.0f;
                p.emissionColor = Color3f(1.0f, 0.45f, 0.12f);
            }
        });
        ImGui::Spacing();
        if (ui::BeginProps("volp")) {
            gridCombo("Yoğunluk ızgarası", "##vdg", p.densityGrid, "(yok: yalnız ışıma)",
                      "Işığı söndüren ve saçan alan. Yoksa hacim görünmez bir ışık kaynağıdır");
            sliderF("Yoğunluk", "##vd", p.density, 0.0f, 1000.0f, "%.3f",
                    "Izgara değerinin çarpanı (1 / metre): 1 → ızgara değeri 1 olan yerde ışık ortalama 1 m ilerler",
                    ImGuiSliderFlags_Logarithmic);
            colorProp("Renk", "##valb", p.albedo,
                      "Saçılma rengi (albedo): beyaz bulut gibi hiç soğurmaz, koyu duman gibi soğurur");
            sliderF("Yön (anizotropi)", "##vg", p.anisotropy, -0.95f, 0.95f, "%.2f",
                    "Henyey–Greenstein g: 0 her yöne, > 0 ileri (bulut, sis: ışığa karşı parlar), < 0 geri saçılma");
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_FLAME, "Işıma (emisyon ve ateş)", p.emissionStrength > 0.0f || p.blackbodyIntensity > 0.0f)) {
        if (ui::BeginProps("vole")) {
            sliderF("Emisyon gücü", "##ves", p.emissionStrength, 0.0f, 1000.0f, "%.3f",
                    "Hacmin kendi ışığı (W/m³·sr ölçeğinde): emisyon ızgarası × renk × güç", ImGuiSliderFlags_Logarithmic,
                    true);
            if (p.emissionStrength > 0.0f) {
                colorProp("Emisyon rengi", "##vec", p.emissionColor, nullptr);
                gridCombo("Emisyon ızgarası", "##veg", p.emissionGrid, "(yoğunluk)",
                          "Işımanın dağılımı (alev, flame). Boşsa yoğunluk ızgarası kullanılır");
            }
            gridCombo("Sıcaklık ızgarası", "##vtg", p.temperatureGrid, "(yok)",
                      "Kara cisim ışıması için sıcaklık alanı (temperature, heat)");
            if (!p.temperatureGrid.empty()) {
                sliderF("Kara cisim", "##vbb", p.blackbodyIntensity, 0.0f, 10.0f, "%.3f",
                        "1 = fiziksel şiddet (Stefan–Boltzmann, T⁴); renk sıcaklıktan gelir (kızıl → sarı → beyaz)",
                        ImGuiSliderFlags_Logarithmic, true);
                if (p.blackbodyIntensity > 0.0f) {
                    colorProp("Ton", "##vbt", p.blackbodyTint, "Kara cisim renginin çarpanı (1 = fiziksel renk)");
                    sliderF("Sıcaklık ölçeği", "##vts", p.temperatureScale, 0.0f, 5000.0f, "%.0f K",
                            "T = kayma + ölçek × ızgara değeri (Kelvin). Blender ve Houdini: 1000", 0, true);
                    sliderF("Sıcaklık kayması", "##vto", p.temperatureOffset, -2000.0f, 2000.0f, "%.0f K",
                            "Izgara değerine eklenen sabit sıcaklık", 0, true);
                    const float tMax = p.temperatureOffset +
                                       p.temperatureScale * (asset->find(p.temperatureGrid) ? asset->find(p.temperatureGrid)->maxValue() : 0.0f);
                    if (tMax > 0.0f) {
                        const Color3f c = blackbodyColor(tMax);
                        const float m = std::max({c.r, c.g, c.b, 1e-6f});
                        ui::Prop("En sıcak", "Izgaranın en büyük değerinin sıcaklığı ve rengi");
                        ImGui::ColorButton("##vtc", ImVec4(c.r / m, c.g / m, c.b / m, 1.0f), ImGuiColorEditFlags_NoTooltip,
                                           ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
                        ImGui::SameLine(0, 6);
                        ImGui::Text("%.0f K", static_cast<double>(tMax));
                    }
                }
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_INFO, "Bilgi", false)) {
        for (const auto& g : asset->grids) {
            const IndexBox& b = g->activeBox();
            const int dx = b.empty() ? 0 : b.hi[0] - b.lo[0] + 1;
            const int dy = b.empty() ? 0 : b.hi[1] - b.lo[1] + 1;
            const int dz = b.empty() ? 0 : b.hi[2] - b.lo[2] + 1;
            ImGui::TextColored(pal.textDim, "%s: %d × %d × %d voksel, %.3g … %.3g", g->name().c_str(), dx, dy, dz,
                               static_cast<double>(g->minValue()), static_cast<double>(g->maxValue()));
        }
        ImGui::TextColored(pal.textDim, "Bellek: %s", ui::formatBytes(asset->memoryBytes()).c_str());
        const AABB b = SceneGraph::nodeWorldBounds(node);
        if (b.pMin.x <= b.pMax.x) {
            const Vec3f d = b.pMax - b.pMin;
            ImGui::TextColored(pal.textDim, "Boyut: %.3f × %.3f × %.3f", d.x, d.y, d.z);
        }
        if (!node.volumePath.empty()) ImGui::TextColored(pal.textFaint, "%s", node.volumePath.c_str());
    }
}

void Application::drawEnvironmentProps() {
    const ui::Palette& pal = ui::palette();
    EnvironmentDesc& e = m_s.environment;
    bool changed = false;
    bool interactive = false;

    // Etkin HDRI'ın önizlemesi.
    {
        std::string key, name = e.kind == EnvironmentDesc::Kind::Sky ? "Fiziksel gök" : "Prosedürel gökyüzü";
        for (const auto& a : m_s.environments) {
            if (a.sky != (e.kind == EnvironmentDesc::Kind::Sky)) continue;
            if ((a.sky && a.skyParams.turbidity == e.sky.turbidity &&
                 a.skyParams.sunElevationDeg == e.sky.sunElevationDeg) ||
                (!a.sky && !e.hdrPath.empty() && a.path == e.hdrPath) ||
                (!a.sky && e.hdrPath.empty() && a.path.empty() && a.zenith.r == e.zenith.r && a.horizon.r == e.horizon.r)) {
                key = "env:" + a.id;
                name = a.name;
            }
        }
        if (key.empty() && !e.hdrPath.empty() && e.kind == EnvironmentDesc::Kind::Image) name = ui::fileName(e.hdrPath);
        const float wImg = ImGui::GetContentRegionAvail().x;
        ui::ThumbCard("envprev", key.empty() ? 0 : m_s.thumbs.texture(key), name.c_str(), ImVec2(wImg, wImg * 0.42f),
                      false, ImVec4(e.horizon.r, e.horizon.g, e.horizon.b, 1));
        if (ImGui::IsItemClicked()) m_s.leftTab = 1;
        ui::Tooltip("Ortamı değiştirmek için Kütüphane → Ortam");
    }
    ImGui::Spacing();
    {
        int kind = e.kind == EnvironmentDesc::Kind::Sky ? 1 : 0;
        const char* kinds[] = {"HDRI / stüdyo", "Fiziksel gök"};
        if (ui::Segmented("envkind", &kind, kinds, 2)) {
            pushUndo();
            e.kind = kind == 1 ? EnvironmentDesc::Kind::Sky : EnvironmentDesc::Kind::Image;
            changed = true;
        }
    }
    if (e.kind == EnvironmentDesc::Kind::Sky && ui::Section(ICON_SUN, "Güneş ve gök")) {
        if (ui::BeginProps("sky")) {
            ui::Prop("Konum ve saat", "Güneşin yerini tarih, saat ve coğrafi konumdan hesapla");
            bool loc = e.skyFromLocation;
            if (ui::Toggle("skyloc", &loc)) {
                pushUndo();
                e.skyFromLocation = loc;
                changed = true;
            }
            auto skySlider = [&](const char* label, const char* id, float& v, float lo, float hi, const char* fmt,
                                 const char* tip = nullptr, ImGuiSliderFlags flags = 0) {
                ui::Prop(label, tip);
                if (ui::SliderF(id, &v, lo, hi, fmt, flags)) {
                    undoPoint(*this, ImGui::GetID(id));
                    changed = interactive = true;
                }
            };
            if (e.skyFromLocation) {
                skySlider("Enlem", "##lat", e.latitude, -89.0f, 89.0f, "%.2f°", "Kuzey +, güney − (İstanbul 41.0)");
                skySlider("Boylam", "##lon", e.longitude, -180.0f, 180.0f, "%.2f°", "Doğu +, batı − (İstanbul 29.0)");
                ui::Prop("Gün", "Yılın günü (1 = 1 Ocak, 172 = 21 Haziran)");
                static const char* kMonths[] = {"Oca", "Şub", "Mar", "Nis", "May", "Haz", "Tem", "Ağu", "Eyl", "Eki", "Kas", "Ara"};
                static const int kStart[] = {1, 32, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335, 366};
                int m = 0;
                while (m < 11 && e.dayOfYear >= kStart[m + 1]) ++m;
                char dayLabel[32];
                std::snprintf(dayLabel, sizeof(dayLabel), "%d %s", e.dayOfYear - kStart[m] + 1, kMonths[m]);
                int day = e.dayOfYear;
                if (ImGui::SliderInt("##doy", &day, 1, 365, dayLabel)) {
                    undoPoint(*this, ImGui::GetID("doy"));
                    e.dayOfYear = day;
                    changed = interactive = true;
                }
                ui::Prop("Saat");
                char hourLabel[16];
                const int hh = static_cast<int>(e.hour), mm = static_cast<int>((e.hour - static_cast<float>(hh)) * 60.0f);
                std::snprintf(hourLabel, sizeof(hourLabel), "%02d:%02d", hh, mm);
                if (ui::SliderF("##hour", &e.hour, 0.0f, 23.99f, hourLabel)) {
                    undoPoint(*this, ImGui::GetID("hour"));
                    changed = interactive = true;
                }
                skySlider("UTC farkı", "##utc", e.utcOffset, -12.0f, 14.0f, "%+.1f sa");
                skySlider("Kuzey yönü", "##north", e.northOffsetDeg, -180.0f, 180.0f, "%.0f°",
                          "Sahnenin kuzeyini döndürür (varsayılan: kuzey −Z)");
                EnvironmentDesc tmp = e;
                resolveSunPosition(tmp);
                ui::Prop("Güneş");
                ImGui::TextColored(pal.textDim, "yükseklik %.1f°  yön %.0f°", tmp.sky.sunElevationDeg, tmp.sky.sunAzimuthDeg);
            } else {
                skySlider("Yükseklik", "##sel", e.sky.sunElevationDeg, -5.0f, 90.0f, "%.1f°",
                          "Güneşin ufuktan açısı: küçük değerler uzun gölge ve kızıl ışık verir");
                skySlider("Yön", "##saz", e.sky.sunAzimuthDeg, -180.0f, 180.0f, "%.0f°");
            }
            skySlider("Pus", "##turb", e.sky.turbidity, 1.0f, 10.0f, "%.1f",
                      "Atmosferdeki toz/nem: 2 berrak, 5+ puslu (güneş çevresinde geniş hale)");
            skySlider("Güneş boyutu", "##ssz", e.sky.sunSizeDeg, 0.1f, 10.0f, "%.2f°",
                      "Gerçek güneş 0.53°. Büyütmek gölgeleri yumuşatır", ImGuiSliderFlags_Logarithmic);
            skySlider("Güneş gücü", "##sstr", e.sky.sunStrength, 0.0f, 30.0f, "%.2f", nullptr, ImGuiSliderFlags_Logarithmic);
            skySlider("Ozon", "##oz", e.sky.ozone, 0.0f, 3.0f, "%.2f", "Alacakaranlıkta gökyüzünün maviliği");
            skySlider("Yer yansıtması", "##galb", e.sky.groundAlbedo, 0.0f, 1.0f, "%.2f");
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_GLOBE, "Aydınlatma")) {
        if (ui::BeginProps("env")) {
            ui::Prop("Parlaklık", "Ortamın (HDRI ya da gök + güneş) ışık katkısı (çarpan)");
            float inten = e.intensity;
            if (ui::SliderF("##ei", &inten, 0.0f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic)) {
                undoPoint(*this, ImGui::GetID("ei"));
                e.intensity = inten;
                changed = interactive = true;
            }
            if (e.kind == EnvironmentDesc::Kind::Image) {
                ui::Prop("Döndürme", "Işığın geldiği yönü değiştirir (yansımaları da kaydırır)");
                float rot = e.rotationDeg;
                if (ui::SliderF("##er", &rot, -180.0f, 180.0f, "%.0f°")) {
                    undoPoint(*this, ImGui::GetID("er"));
                    e.rotationDeg = rot;
                    changed = interactive = true;
                }
                if (!e.hdrPath.empty()) {
                    ui::Prop("Yatay çevir", "HDRI'nin aynadaki hâli. Kapalıyken yazılar ve tabelalar düz okunur; eski "
                                            "sürümlerde kaydedilen projeler görünümleri değişmesin diye açık gelir.");
                    bool flip = e.mirrored;
                    if (ui::Toggle("envflip", &flip)) {
                        undoPoint(*this, ImGui::GetID("envflip"));
                        e.mirrored = flip;
                        changed = true;
                    }
                }
            }
            if (e.kind == EnvironmentDesc::Kind::Image && e.hdrPath.empty()) {
                ui::Prop("Gökyüzü");
                if (ui::ColorEdit("##zen", e.zenith)) { undoPoint(*this, ImGui::GetID("zen")); changed = interactive = true; }
                ui::Prop("Ufuk");
                if (ui::ColorEdit("##hor", e.horizon)) { undoPoint(*this, ImGui::GetID("hor")); changed = interactive = true; }
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_IMAGE, "Arka plan")) {
        int mode = static_cast<int>(e.background.mode);
        const char* modes[] = {"Ortam", "Düz renk", "Şeffaf"};
        if (ui::Segmented("bgmode", &mode, modes, 3)) {
            pushUndo();
            e.background.mode = static_cast<Background::Mode>(mode);
            changed = true;
        }
        if (e.background.mode == Background::Mode::Color) {
            if (ui::BeginProps("bg")) {
                ui::Prop("Renk");
                if (ui::ColorEdit("##bgc", e.background.color)) { undoPoint(*this, ImGui::GetID("bgc")); changed = interactive = true; }
                ui::EndProps();
            }
        }
        ui::Hint(e.background.mode == Background::Mode::Transparent
                     ? "PNG çıktısı alfa kanallı olur; yansımalar yine ortamı görür."
                     : "Yalnız kameradan görünen arka planı değiştirir; aydınlatma ortamdan gelir.");
    }
    if (ui::Section(ICON_SQUARE_DASHED, "Zemin")) {
        if (m_s.selKind == SelectionKind::Ground) {
            ImGui::TextColored(pal.accent, ICON_MOUSE_POINTER_2 "  Zemin seçili");
        }
        bool groundChanged = false;
        if (ui::BeginProps("ground")) {
            ui::Prop("Zemin");
            bool g = e.groundEnabled;
            if (ui::Toggle("ge", &g)) {
                pushUndo();
                e.groundEnabled = g;
                groundChanged = true;
            }
            if (e.groundEnabled) {
                ui::Prop("Renk");
                if (ui::ColorEdit("##gc", e.groundColor)) { undoPoint(*this, ImGui::GetID("gc")); groundChanged = interactive = true; }
                ui::Prop("Pürüzlülük", "Düşük değer zemine yansıma verir (parlak stüdyo zemini)");
                float r = e.groundRoughness;
                if (ui::SliderF("##gr", &r, 0.02f, 1.0f, "%.2f")) {
                    undoPoint(*this, ImGui::GetID("gr"));
                    e.groundRoughness = r;
                    groundChanged = interactive = true;
                }
                ui::Prop("Gölge yakalayıcı", "Kamera zemini değil arka planı görür; yalnız gölgeler arka planın "
                                             "üstüne biner. Şeffaf arka planla gölgeli PNG (kompozisyon için)");
                bool sc = e.groundShadowOnly;
                if (ui::Toggle("gsc", &sc)) {
                    pushUndo();
                    e.groundShadowOnly = sc;
                    groundChanged = true;
                }
            }
            ui::EndProps();
        }
        ui::Hint(e.groundShadowOnly ? "Gölge yakalayıcı açık: yansımalar ve sekme ışığı için zemin hâlâ vardır."
                                    : "Zemin, sahnedeki modellerin altına otomatik yerleşir ve gölgeleri taşır.");
        if (groundChanged) {
            markDocumentChanged(interactive);
            return;
        }
    }
    if (changed) updateEnvironmentFast(interactive);
}

void Application::drawLightProps() {
    const ui::Palette& pal = ui::palette();
    const float bw = (ImGui::GetContentRegionAvail().x - 12.0f) / 4.0f;
    if (ui::GhostButton(ICON_LAMP_CEILING " Alan", ImVec2(bw, 0))) addLight(LightDesc::Type::Area);
    ui::Tooltip("Softbox: yumuşak gölgeli dikdörtgen ışık");
    ImGui::SameLine(0, 4);
    if (ui::GhostButton(ICON_SUN " Güneş", ImVec2(bw, 0))) addLight(LightDesc::Type::Directional);
    ui::Tooltip("Sonsuz uzaktaki yönlü ışık: keskin gölgeler");
    ImGui::SameLine(0, 4);
    if (ui::GhostButton(ICON_LIGHTBULB " Nokta", ImVec2(bw, 0))) addLight(LightDesc::Type::Point);
    ImGui::SameLine(0, 4);
    if (ui::GhostButton(ICON_FLASHLIGHT " Spot", ImVec2(bw, 0))) addLight(LightDesc::Type::Spot);
    ui::Tooltip("Koni içinde ışıyan spot; IES dosyasıyla gerçek armatür dağılımı");
    ImGui::Spacing();

    if (m_s.lights.empty()) {
        if (m_s.lightMix || lightMixActive(m_s.lights, m_s.environment)) drawLightMix();
        ui::Hint("Sahnede ışık yok; aydınlatma yalnız ortamdan (HDRI) geliyor. Stüdyo preset'leri hazır ışık "
                 "düzenleri getirir (Kütüphane → Stüdyo).");
        return;
    }
    auto lightIcon = [](LightDesc::Type t) {
        return t == LightDesc::Type::Area ? ICON_LAMP_CEILING : t == LightDesc::Type::Directional ? ICON_SUN
             : t == LightDesc::Type::Spot ? ICON_FLASHLIGHT : ICON_LIGHTBULB;
    };
    // Karışım üstte durur: satırına tıklayınca ışık seçilir ama karışım yerinden oynamaz.
    drawLightMix();
    // Hangi ışığın düzenlendiği (liste sağ üstteki sahne ağacında; burada tek satır).
    {
        const bool have = m_s.selKind == SelectionKind::Light && m_s.selLight >= 0 && m_s.selLight < static_cast<int>(m_s.lights.size());
        const LightDesc* cur = have ? &m_s.lights[static_cast<size_t>(m_s.selLight)] : nullptr;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##lightpick", cur ? (std::string(lightIcon(cur->type)) + "  " + cur->name).c_str() : "Düzenlenecek ışığı seçin…")) {
            for (int i = 0; i < static_cast<int>(m_s.lights.size()); ++i) {
                const LightDesc& l = m_s.lights[static_cast<size_t>(i)];
                ImGui::PushID(i);
                if (ImGui::Selectable((std::string(lightIcon(l.type)) + "  " + l.name).c_str(), have && m_s.selLight == i)) selectLight(i);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    if (m_s.selKind != SelectionKind::Light || m_s.selLight < 0 || m_s.selLight >= static_cast<int>(m_s.lights.size())) return;
    LightDesc& l = m_s.lights[static_cast<size_t>(m_s.selLight)];
    bool changed = false;
    ImGui::Spacing();
    if (ui::BeginProps("light")) {
        ui::Prop("Ad");
        std::string name = l.name;
        if (ImGui::InputText("##ln", &name, ImGuiInputTextFlags_EnterReturnsTrue) && !name.empty()) {
            pushUndo();
            l.name = name;
        }
        ui::Prop("Açık");
        bool en = l.enabled;
        if (ui::Toggle("len", &en)) {
            pushUndo();
            l.enabled = en;
            changed = true;
        }
        ui::Prop("Renk", "RGB: serbest renk. Kelvin: gerçek lambaların renk sıcaklığı "
                         "(2700 K ev ampulü, 3200 K stüdyo halojeni, 5600 K gün ışığı/flaş, 6500 K bulutlu gök)");
        int colorMode = l.temperatureK > 0.0f ? 1 : 0;
        const char* colorModes[] = {"RGB", "Kelvin"};
        if (ui::Segmented("lcm", &colorMode, colorModes, 2)) {
            pushUndo();
            l.temperatureK = colorMode == 1 ? 5600.0f : 0.0f;
            changed = true;
        }
        if (l.temperatureK > 0.0f) {
            ui::Prop("Sıcaklık");
            // Sonuç rengini gösteren küçük kutu + kaydırıcı.
            const Color3f tc = temperatureColor(l.temperatureK);
            const float m = std::max({tc.r, tc.g, tc.b, 1e-6f});
            ImGui::ColorButton("##ktc", ImVec4(tc.r / m, tc.g / m, tc.b / m, 1.0f), ImGuiColorEditFlags_NoTooltip,
                               ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
            ImGui::SameLine(0, 4);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ui::SliderF("##lk", &l.temperatureK, 1500.0f, 12000.0f, "%.0f K")) { undoPoint(*this, ImGui::GetID("lk")); changed = true; }
            ui::Prop("Hazır");
            static const struct { const char* name; float k; } kPresets[] = {
                {"Mum alevi", 1900},   {"Ev ampulü", 2700},    {"Stüdyo halojeni", 3200}, {"Floresan", 4000},
                {"Flaş / gün ışığı", 5600}, {"Bulutlu gök", 6500}, {"Gölge, mavi saat", 9000}};
            const char* current = "Özel";
            for (const auto& p : kPresets)
                if (std::abs(l.temperatureK - p.k) < 1.0f) current = p.name;
            if (ImGui::BeginCombo("##kpre", current)) {
                for (const auto& p : kPresets) {
                    char item[64];
                    std::snprintf(item, sizeof(item), "%s  (%.0f K)", p.name, p.k);
                    if (ImGui::Selectable(item, std::abs(l.temperatureK - p.k) < 1.0f)) {
                        pushUndo();
                        l.temperatureK = p.k;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            ui::Prop(" ");
            if (ui::ColorEdit("##lc", l.color)) { undoPoint(*this, ImGui::GetID("lc")); changed = true; }
        }
        ui::Prop("Güç");
        float inten = l.intensity;
        const float maxI = (l.type == LightDesc::Type::Point || l.type == LightDesc::Type::Spot) ? 1e5f : 200.0f;
        if (ui::SliderF("##li", &inten, 0.0f, maxI, "%.2f", ImGuiSliderFlags_Logarithmic)) {
            undoPoint(*this, ImGui::GetID("li"));
            l.intensity = inten;
            changed = true;
        }
        ui::EndProps();
    }
    const bool directional = l.type == LightDesc::Type::Directional;
    // Konum: hedef etrafında küresel koordinatlar (yatay açı, dikey açı, mesafe).
    if (ui::Section(ICON_MOVE, directional ? "Yön" : "Konum") && ui::BeginProps("lightpos")) {
        if (directional) {
            ui::Prop("Yatay açı");
            if (ui::SliderF("##az", &l.azimuthDeg, -180.0f, 180.0f, "%.0f°")) { undoPoint(*this, ImGui::GetID("az")); changed = true; }
            ui::Prop("Dikey açı");
            if (ui::SliderF("##el", &l.elevationDeg, 1.0f, 90.0f, "%.0f°")) { undoPoint(*this, ImGui::GetID("el")); changed = true; }
        } else {
            Vec3f rel = l.position - l.target;
            float dist = std::max(1e-4f, rel.length());
            float az = std::atan2(rel.z, rel.x) * RAD_TO_DEG;
            float el = std::asin(std::clamp(rel.y / dist, -1.0f, 1.0f)) * RAD_TO_DEG;
            bool moved = false;
            ui::Prop("Yatay açı", "Konunun etrafında döndür");
            if (ui::SliderF("##az", &az, -180.0f, 180.0f, "%.0f°")) { undoPoint(*this, ImGui::GetID("az")); moved = true; }
            ui::Prop("Dikey açı");
            if (ui::SliderF("##el", &el, -89.0f, 89.0f, "%.0f°")) { undoPoint(*this, ImGui::GetID("el")); moved = true; }
            ui::Prop("Mesafe");
            if (ImGui::DragFloat("##dist", &dist, dist * 0.01f, 1e-3f, 1e6f, "%.3f")) { undoPoint(*this, ImGui::GetID("dist")); moved = true; }
            if (moved) {
                const float a = az * DEG_TO_RAD, e2 = el * DEG_TO_RAD;
                l.position = l.target + Vec3f(std::cos(e2) * std::cos(a), std::sin(e2), std::cos(e2) * std::sin(a)) * dist;
                changed = true;
            }
        }
        ui::EndProps();
    }
    if (!directional) {
        if (ui::Section(l.type == LightDesc::Type::Spot ? ICON_FLASHLIGHT : ICON_FRAME, l.type == LightDesc::Type::Spot ? "Huzme" : "Şekil ve boyut") &&
            ui::BeginProps("lightshape")) {
            if (l.type == LightDesc::Type::Spot) {
                ui::Prop("Koni açısı", "Huzmenin tam açısı. 180° = koni yok, yalnız IES dağılımı");
                if (ui::SliderF("##cone", &l.coneAngleDeg, 1.0f, 180.0f, "%.0f°")) { undoPoint(*this, ImGui::GetID("cone")); changed = true; }
                ui::Prop("Kenar yumuşaklığı");
                if (ui::SliderF("##blend", &l.coneBlend, 0.0f, 1.0f, "%.2f")) { undoPoint(*this, ImGui::GetID("blend")); changed = true; }
                ui::Prop("IES profili", "Üreticinin yayımladığı .ies dosyası: armatürün gerçek ışık dağılımı");
                ImGui::PushID("ies");
                const float clearW = l.iesPath.empty() ? 0.0f : ImGui::GetFrameHeight() + 4.0f;
                const std::string text = l.iesPath.empty() ? std::string(ICON_PLUS "  IES seç…")
                                                           : std::string(ICON_FLASHLIGHT "  ") + ui::fileName(l.iesPath);
                if (ImGui::Button(text.c_str(), ImVec2(ImGui::GetContentRegionAvail().x - clearW, 0))) {
                    std::string path = l.iesPath;
                    FileDialogFilter f[] = {{"IES profilleri", "*.ies;*.IES"}};
                    if (showFileDialog(path, FileDialogMode::Open, "IES profili", f, 1)) {
                        pushUndo();
                        l.iesPath = path;
                        changed = true;
                    }
                }
                if (!l.iesPath.empty()) {
                    ui::Tooltip(l.iesPath.c_str());
                    ImGui::SameLine(0, 4);
                    if (ui::IconButton(ICON_X, "Profili kaldır")) {
                        pushUndo();
                        l.iesPath.clear();
                        changed = true;
                    }
                }
                ImGui::PopID();
            }
            auto cameraToggle = [&] {
                ui::Prop("Kameraya görünür", "Kapalıyken ışığın yüzeyi doğrudan bakışta görünmez; yansımalarda "
                                             "ve aydınlatmada yine vardır (ürün çekimi için önerilir)");
                bool vis = l.visibleToCamera;
                if (ui::Toggle("lvis", &vis)) {
                    pushUndo();
                    l.visibleToCamera = vis;
                    changed = true;
                }
            };
            if (l.type == LightDesc::Type::Area) {
                ui::Prop("Şekil", "Dikdörtgen ve disk hedefe bakar. Tüp (floresan, LED çubuk) konumdan hedefe "
                                  "doğru uzanır ve yanlarından her yöne ışır; uçları ışımaz");
                int shape = static_cast<int>(l.areaShape);
                const char* shapes[] = {"Dikdörtgen", "Disk", "Tüp"};
                if (ui::Segmented("lshape", &shape, shapes, 3)) {
                    pushUndo();
                    l.areaShape = static_cast<LightDesc::AreaShape>(shape);
                    changed = true;
                }
                const bool tube = l.areaShape == LightDesc::AreaShape::Tube;
                if (!tube) {
                    ui::Prop("Çift yüzlü", "Kapalıyken yalnız hedefe bakan yüz ışır (gerçek softbox ve paneller "
                                           "gibi). Açıkken arka yüz de aynı güçle ışır");
                    bool ts = l.twoSided;
                    if (ui::Toggle("l2s", &ts)) {
                        pushUndo();
                        l.twoSided = ts;
                        changed = true;
                    }
                }
                cameraToggle();
                ui::Prop(tube ? "Boy" : "Genişlik");
                if (ImGui::DragFloat("##w", &l.width, std::max(1e-3f, l.width * 0.01f), 1e-3f, 1e5f, "%.3f")) { undoPoint(*this, ImGui::GetID("w")); changed = true; }
                ui::Prop(tube ? "Çap" : "Yükseklik");
                if (ImGui::DragFloat("##h", &l.height, std::max(1e-3f, l.height * 0.01f), 1e-3f, 1e5f, "%.3f")) { undoPoint(*this, ImGui::GetID("h")); changed = true; }
            }
            if (l.type == LightDesc::Type::Point) {
                ui::Prop("Yarıçap", "0: noktasal ışık, keskin gölge. Büyüdükçe gölgeler yumuşar ve ışık yansımalarda "
                                    "küre olarak görünür; güç aynı kalır");
                if (ImGui::DragFloat("##rad", &l.radius, std::max(1e-3f, l.radius * 0.01f), 0.0f, 1e4f, "%.3f")) {
                    undoPoint(*this, ImGui::GetID("rad"));
                    l.radius = std::max(0.0f, l.radius);
                    changed = true;
                }
                if (l.radius > 0.0f) cameraToggle();
            }
            ui::EndProps();
        }
        if (ui::Section(ICON_LAYERS, "Işık grubu (EXR)", !l.lightGroup.empty()) && ui::BeginProps("lightgroup")) {
            ui::Prop("Grup adı", "Aynı adlı ışıklar çok katmanlı EXR'de LG_<ad> katmanında, Işık karışımı'nda tek satırda toplanır");
            std::string lg = l.lightGroup;
            if (ImGui::InputTextWithHint("##lgrp", "ör. Key, Fill, Rim", &lg)) {
                undoPoint(*this, ImGui::GetID("lgrp"));
                l.lightGroup = lg;
                changed = true;
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_LAYERS, "Işık ve gölge bağlama", !l.lightLink.isDefault())) {
        std::vector<const SceneNode*> geoNodes;
        std::function<void(const SceneNode&)> collectGeo = [&](const SceneNode& n) {
            if (n.type == SceneNodeType::Mesh || n.type == SceneNodeType::Sphere) geoNodes.push_back(&n);
            for (const auto& c : n.children) collectGeo(*c);
        };
        if (const SceneNode* root = m_s.graph.root()) collectGeo(*root);

        auto drawLinkSet = [&](const char* idPrefix, const char* title, LightLinkSet::Mode& mode,
                               std::vector<uint64_t>& uids) {
            ImGui::PushID(idPrefix);
            ImGui::TextColored(pal.textDim, "%s", title);
            int m = static_cast<int>(mode);
            const char* modes[] = {"Tümü", "Yalnız seçili", "Hariç tut"};
            if (ui::Segmented("m", &m, modes, 3)) {
                pushUndo();
                mode = static_cast<LightLinkSet::Mode>(m);
                changed = true;
            }
            if (mode != LightLinkSet::Mode::All) {
                if (geoNodes.empty()) {
                    ui::Hint("Sahnede bağlanabilecek nesne yok.");
                } else {
                    const float listH = std::min(120.0f, static_cast<float>(geoNodes.size()) * 24.0f + 8.0f);
                    ImGui::BeginChild("nodes", ImVec2(0, listH), ImGuiChildFlags_Borders);
                    for (const SceneNode* n : geoNodes) {
                        auto it = std::find(uids.begin(), uids.end(), n->uid);
                        bool inList = (it != uids.end());
                        ImGui::PushID(static_cast<int>(n->uid & 0x7FFFFFFFull));
                        if (ImGui::Checkbox(n->name.c_str(), &inList)) {
                            pushUndo();
                            if (inList) {
                                if (it == uids.end()) uids.push_back(n->uid);
                            } else if (it != uids.end()) {
                                uids.erase(it);
                            }
                            changed = true;
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndChild();
                }
            }
            ImGui::PopID();
        };

        drawLinkSet("ll", "Aydınlatma bağlama", l.lightLink.mode, l.lightLink.nodeUids);
        ImGui::Spacing();
        drawLinkSet("sl", "Gölge bağlama", l.lightLink.shadowMode, l.lightLink.shadowNodeUids);
    }
    ImGui::Spacing();
    if (ui::GhostButton(ICON_SPARKLES "  Parlamayı yerleştir (tıkla)", ImVec2(-FLT_MIN, 0))) {
        m_s.pickHighlight = true;
        m_s.placingLabel = -1;
        m_s.pickFocus = false;
    }
    ui::Tooltip("Modelde parlamanın görünmesini istediğiniz noktaya tıklayın: ışık, yansıması tam oraya "
                "düşecek yere taşınır ve oraya yönelir. Shift basılıyken art arda deneyebilirsiniz.");
    if (l.type == LightDesc::Type::Area || l.type == LightDesc::Type::Spot) {
        if (ui::GhostButton(ICON_CROSSHAIR "  Seçili parçaya yönelt")) {
            if (SceneNode* n = selectedNode()) {
                pushUndo();
                l.target = SceneGraph::nodeWorldBounds(*n).centroid();
                changed = true;
            } else {
                // Işık seçiliyken parça seçili olamaz: sahnenin merkezine yönelt.
                pushUndo();
                l.target = m_s.graph.worldBounds().centroid();
                changed = true;
            }
        }
        ImGui::SameLine();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, pal.danger);
    if (ui::GhostButton(ICON_TRASH_2 "  Sil")) {
        deleteSelection();
        ImGui::PopStyleColor();
        return;
    }
    ImGui::PopStyleColor();
    if (changed) markDocumentChanged(true);
}

void Application::drawCameraProps() {
    OrbitCamera& c = m_s.camera;
    if (ui::Section(ICON_CAMERA, "Lens")) {
        int proj = c.orthographic ? 1 : 0;
        const char* projs[] = {"Perspektif", "Ortografik"};
        if (ui::Segmented("proj", &proj, projs, 2)) c.orthographic = proj == 1;
        ImGui::Spacing();
        if (ui::BeginProps("lens")) {
            ui::Prop("Odak uzaklığı", "Tam kare (36×24 mm) eşdeğeri. Küçük = geniş açı, büyük = tele");
            if (ui::SliderF("##fl", &c.focalLengthMm, 10.0f, 300.0f, "%.0f mm", ImGuiSliderFlags_Logarithmic))
                c.fov = fovDegreesFromFocalMm(c.focalLengthMm);
            ui::Prop("Görüş açısı");
            if (ui::SliderF("##fov", &c.fov, 5.0f, 120.0f, "%.1f°")) c.focalLengthMm = focalMmFromFovDegrees(c.fov);
            ui::EndProps();
        }
        const float lens[] = {24, 35, 50, 85, 135};
        for (int i = 0; i < 5; ++i) {
            if (i) ImGui::SameLine(0, 4);
            char b[16];
            std::snprintf(b, sizeof(b), "%.0f", lens[i]);
            const bool on = std::abs(c.focalLengthMm - lens[i]) < 0.5f;
            ImGui::PushStyleColor(ImGuiCol_Text, on ? ui::palette().accent : ui::palette().textDim);
            if (ui::GhostButton(b, ImVec2((ImGui::GetContentRegionAvail().x - 16.0f) / static_cast<float>(5 - i), 0))) {
                c.focalLengthMm = lens[i];
                c.fov = fovDegreesFromFocalMm(c.focalLengthMm);
            }
            ImGui::PopStyleColor();
        }
        if (!c.orthographic) {
            ImGui::Spacing();
            if (ui::BeginProps("shift")) {
                ui::Prop("Kaydırma X", "Lens kaydırma (shift): kamera dönmeden görüntü kayar. Kare yüksekliği cinsinden");
                ui::SliderF("##shx", &c.shiftX, -1.0f, 1.0f, "%.3f");
                ui::Prop("Kaydırma Y", "Yüksek binayı alttan çekerken dikeyleri eğmeden tepeyi kadraja almak için");
                ui::SliderF("##shy", &c.shiftY, -1.0f, 1.0f, "%.3f");
                ui::EndProps();
            }
            const float hw = (ImGui::GetContentRegionAvail().x - 4.0f) * 0.5f;
            if (ui::GhostButton(ICON_FRAME "  2 nokta perspektif", ImVec2(hw, 0))) applyTwoPointPerspective();
            ui::Tooltip("Mimari çekim: kamera yatay bakışa getirilir, dikey çizgiler paralel kalır; konu lens "
                        "kaydırmayla kadrajda tutulur");
            ImGui::SameLine(0, 4);
            if (ui::GhostButton("Kaydırmayı sıfırla", ImVec2(hw, 0))) c.shiftX = c.shiftY = 0.0f;
        }
    }
    if (ui::Section(ICON_GRID_3X3, "Kompozisyon", false)) {
        const char* guides[] = {"Yok", "Üçler", "Altın", "Merkez"};
        ui::Segmented("guide", &m_s.compositionGuide, guides, 4);
        ui::Tooltip("Viewport'a kompozisyon kılavuzu çizer (render'a girmez)");
        if (ui::BeginProps("compo")) {
            ui::Prop("Çıktı kadrajı", "Render çıktısının en-boy oranındaki alanı gösterir; dışı karartılır");
            ui::Toggle("outframe", &m_s.showOutputFrame);
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_APERTURE, "Alan derinliği", c.aperture > 0.0f)) {
        bool dof = c.aperture > 0.0f;
        if (ui::BeginProps("dof")) {
            ui::Prop("Etkin", "Odak dışındaki bölgeler bulanıklaşır (fotoğraf makinesi gibi)");
            if (ui::Toggle("dofen", &dof)) c.aperture = dof ? apertureFromFStop(c.focalLengthMm, c.fStop) : 0.0f;
            if (dof) {
                ui::Prop("f-durağı", "Küçük sayı = büyük açıklık = daha çok bulanıklık");
                if (ui::SliderF("##fs", &c.fStop, 0.7f, 32.0f, "f/%.1f", ImGuiSliderFlags_Logarithmic))
                    c.aperture = apertureFromFStop(c.focalLengthMm, c.fStop);
                ui::Prop("Diyafram kanatları", "0 = yuvarlak bokeh; 5–9 kanat çokgen bokeh verir");
                ui::SliderI("##blades", &c.apertureBlades, 0, 12);
                if (c.apertureBlades >= 3) {
                    ui::Prop("Kanat açısı");
                    ui::SliderF("##brot", &c.bladeRotationDeg, 0.0f, 360.0f / static_cast<float>(c.apertureBlades), "%.0f°");
                }
                ui::Prop("Odak mesafesi");
                float fd = effectiveFocusDistance(c);
                if (ImGui::DragFloat("##fd", &fd, std::max(1e-3f, fd * 0.005f), 1e-3f, 1e6f, "%.3f")) {
                    c.focusDistance = fd;
                    c.focusExplicit = true;
                }
            }
            ui::EndProps();
        }
        if (dof) {
            if (ui::GhostButton(ICON_CROSSHAIR "  Viewport'ta odak noktası seç")) {
                m_s.pickFocus = true;
                m_s.placingLabel = -1;
            }
            ui::Hint("Ölçek: sahne birimi metre kabul edilir.");
        }
    }
    if (ui::Section(ICON_FILM, "Çekimler (kayıtlı kameralar)")) {
        int removeIdx = -1;
        for (int i = 0; i < static_cast<int>(m_s.savedCameras.size()); ++i) {
            ImGui::PushID(i);
            const auto& sc = m_s.savedCameras[static_cast<size_t>(i)];
            if (ImGui::Selectable((std::string(ICON_CAMERA "  ") + sc.name).c_str(), i == m_s.activeShot, ImGuiSelectableFlags_AllowOverlap,
                                  ImVec2(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - 6, 0)))
                recallShot(i);
            ui::Tooltip("Bu görünüme geç");
            ImGui::SameLine();
            if (ui::IconButton(ICON_X, "Sil")) removeIdx = i;
            ImGui::PopID();
        }
        if (removeIdx >= 0) deleteShot(removeIdx);
        const float half = (ImGui::GetContentRegionAvail().x - 6.0f) * 0.5f;
        if (ui::GhostButton(ICON_PLUS "  Görünümü ekle", ImVec2(half, 0))) storeShot(-1);
        ImGui::SameLine(0, 6);
        if (ui::GhostButton(m_s.showShots ? "Şeridi gizle" : ICON_IMAGES "  Şeridi göster", ImVec2(half, 0))) m_s.showShots = !m_s.showShots;
        ui::Tooltip("Çekimleri küçük resimleriyle viewport'un altında gösterir (C)");
        if (m_s.savedCameras.empty()) ui::Hint("Beğendiğiniz bakış açılarını kaydedip tek tıkla geri dönebilirsiniz.");
    }
    if (ui::Section(ICON_FILM, "Hareket bulanıklığı", m_s.settings.motionBlur)) {
        if (ui::BeginProps("mblur")) {
            ui::Prop("Motion Blur", "Kamera ve hareketli nesnelerde gerçek enstantane bulanıklığı");
            ui::Toggle("mben", &m_s.settings.motionBlur);
            if (m_s.settings.motionBlur) {
                ui::Prop("Enstantane açısı", "180° = sinema standardı (kare süresinin yarısı)");
                ui::SliderF("##shutter", &m_s.settings.shutterAngle, 0.0f, 360.0f, "%.0f°");
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_VIDEO, "Açılar ve hareket")) {
        const float bw = (ImGui::GetContentRegionAvail().x - 12.0f) / 4.0f;
        if (ui::GhostButton("Ön", ImVec2(bw, 0))) applyCameraPreset("front");
        ImGui::SameLine(0, 4);
        if (ui::GhostButton("Yan", ImVec2(bw, 0))) applyCameraPreset("side");
        ImGui::SameLine(0, 4);
        if (ui::GhostButton("Üst", ImVec2(bw, 0))) applyCameraPreset("top");
        ImGui::SameLine(0, 4);
        if (ui::GhostButton("3/4", ImVec2(bw, 0))) applyCameraPreset("three_quarter");
        ImGui::Spacing();
        if (ui::BeginProps("motion")) {
            ui::Prop("Turntable");
            ui::Toggle("tt", &c.turntable);
            ui::Prop("Dönüş hızı");
            ui::SliderF("##tts", &c.turntableSpeed, 0.05f, 2.0f, "%.2f rad/sn");
            ui::EndProps();
        }
        if (ui::PrimaryButton(ICON_MAXIMIZE "  Tümünü kadrajla", ImVec2(-FLT_MIN, 0))) frameAll();
    }
}

// OCIO görünümü: yapılandırma (yerleşik ACES 2.1, $OCIO ya da .ocio dosyası) → ekran → görünüm → look.
void Application::drawOcioViewProps() {
    OcioView& v = m_s.settings.ocio;
    if (!m_ocioInfoValid || m_ocioInfoFor != v.config) {
        m_ocioInfo = inspectOcioConfig(v.config);
        m_ocioInfoFor = v.config;
        m_ocioInfoValid = true;
    }
    const OcioConfigInfo& info = m_ocioInfo;
    ui::Prop("Yapılandırma", info.source.c_str());
    std::string label;
    if (!v.config.empty()) label = pathToUtf8(pathFromUtf8(v.config).filename());
    else label = info.source == builtinOcioConfig() ? "Yerleşik ACES 2.1" : "Ortam ($OCIO)";
    const float resetW = v.config.empty() ? 0.0f : ImGui::GetFrameHeight();
    if (ui::GhostButton((label + "##ocfg").c_str(), ImVec2(-(resetW > 0 ? resetW + 4.0f : 0.0f), 0))) {
        std::string path;
        FileDialogFilter f[] = {{"OCIO yapılandırması", "*.ocio;*.ocioz"}, {"Tüm dosyalar", "*.*"}};
        if (showFileDialog(path, FileDialogMode::Open, "OCIO yapılandırması seç", f, 2)) v = OcioView{path, "", "", ""};
    }
    if (resetW > 0.0f) {
        ImGui::SameLine(0, 4);
        if (ui::GhostButton("x##ocrst", ImVec2(resetW, 0))) v = OcioView{};
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Yerleşik ACES 2.1 yapılandırmasına dön");
    }
    if (!info.error.empty()) {
        ImGui::TextColored(ui::palette().danger, "%s", info.error.c_str());
        return;
    }
    const std::string display = v.display.empty() ? info.defaultDisplay : v.display;
    ui::Prop("Ekran", "Görüntünün gösterileceği ekranın renk uzayı (sRGB, Display P3, Rec.1886, HDR...)");
    if (ImGui::BeginCombo("##ocdisp", display.c_str())) {
        for (const std::string& d : info.displays)
            if (ImGui::Selectable(d.c_str(), d == display)) {
                v.display = d;
                v.view.clear();
            }
        ImGui::EndCombo();
    }
    const std::vector<std::string>* views = nullptr;
    for (size_t i = 0; i < info.displays.size(); ++i)
        if (info.displays[i] == display) views = &info.views[i];
    const std::string view = !v.view.empty() ? v.view : (views && !views->empty() ? views->front() : std::string());
    ui::Prop("Görünüm", "Sahne ışığının ekrana nasıl çevrileceği (ton eşleme)");
    if (ImGui::BeginCombo("##ocview", view.c_str())) {
        if (views)
            for (const std::string& w : *views)
                if (ImGui::Selectable(w.c_str(), w == view)) v.view = w;
        ImGui::EndCombo();
    }
    if (!info.looks.empty()) {
        ui::Prop("Look", "Yapılandırmanın renk düzeltme görünümleri (isteğe bağlı)");
        if (ImGui::BeginCombo("##oclook", v.look.empty() ? "Yok" : v.look.c_str())) {
            if (ImGui::Selectable("Yok", v.look.empty())) v.look.clear();
            for (const std::string& l : info.looks)
                if (ImGui::Selectable(l.c_str(), l == v.look)) v.look = l;
            ImGui::EndCombo();
        }
    }
    if (const std::string err = ocioViewError(); !err.empty()) ImGui::TextColored(ui::palette().warning, "%s", err.c_str());
}

void Application::drawImageProps() {
    // Bu sekmedeki ayarlar projeye yazılır: değişen bir şey varsa belge kaydedilmemiş sayılır.
    const ImagerSettings imagerBefore = m_s.imager;
    const ToneMapOperator tmoBefore = m_s.settings.tmo;
    const float evBefore = m_s.settings.displayEV();
    drawImageStyles();
    drawImageSettings();
    if (std::memcmp(&imagerBefore, &m_s.imager, sizeof(ImagerSettings)) != 0 || tmoBefore != m_s.settings.tmo ||
        evBefore != m_s.settings.displayEV())
        m_s.documentDirty = true;
}

void Application::drawImageSettings() {
    if (ui::Section(ICON_CONTRAST, "Ton ve pozlama")) {
        if (ui::BeginProps("tone")) {
            ui::Prop("Ton eşleme", "HDR ışığı ekrana sığdıran eğri. Ürün görselleri için PBR Nötr, film ve VFX için "
                                   "ACES 2.0 önerilir. OCIO görünümü stüdyo yapılandırmalarını (.ocio) kullanır.");
            const ToneMapOperator ops[] = {ToneMapOperator::PBRNeutral, ToneMapOperator::AgX,     ToneMapOperator::ACES2,
                                           ToneMapOperator::ACES,       ToneMapOperator::Filmic,  ToneMapOperator::Reinhard,
                                           ToneMapOperator::Linear,     ToneMapOperator::Ocio};
            if (ImGui::BeginCombo("##tmo", toneMapName(m_s.settings.tmo))) {
                for (ToneMapOperator op : ops) {
                    if (isOcioToneMap(op) && !colorManagementAvailable()) continue;
                    if (ImGui::Selectable(toneMapName(op), op == m_s.settings.tmo)) m_s.settings.tmo = op;
                    if (ImGui::IsItemHovered() && op == ToneMapOperator::ACES2)
                        ImGui::SetTooltip("Akademinin en yeni görünüm dönüşümü (OpenColorIO). Doygun ışıklar doğal biçimde "
                                          "beyaza gider, renk tonu kaymaz.");
                }
                ImGui::EndCombo();
            }
            if (m_s.settings.tmo == ToneMapOperator::Ocio) drawOcioViewProps();
            ui::Prop("Pozlama (EV)", "+1 EV = iki kat parlak. Birikimi sıfırlamaz.");
            ui::SliderF("##ev", &m_s.settings.exposure, -5.0f, 5.0f, "%+.2f EV");
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_s.settings.exposure = 0.0f;
            drawPhotoExposureProps();
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_MONITOR, "Önizleme")) {
        int scale = m_s.resolutionScale >= 0.99f ? 2 : m_s.resolutionScale >= 0.74f ? 1 : 0;
        const char* scales[] = {"%50", "%75", "%100"};
        ImGui::TextColored(ui::palette().textDim, "Çözünürlük");
        if (ui::Segmented("scale", &scale, scales, 3)) m_s.resolutionScale = scale == 0 ? 0.5f : scale == 1 ? 0.75f : 1.0f;
        ImGui::Spacing();
        if (ui::BeginProps("prev")) {
            ui::Prop("Örnek sınırı", "Viewport bu sayıya ulaşınca durur (0 = sınırsız)");
            const int limits[] = {0, 64, 256, 1024, 4096};
            const char* names[] = {"Sınırsız", "64", "256", "1024", "4096"};
            int idx = 0;
            for (int i = 0; i < 5; ++i)
                if (limits[i] == m_s.previewSpp) idx = i;
            if (ImGui::Combo("##lim", &idx, names, 5)) m_s.previewSpp = limits[idx];
            ui::Prop("Gürültü giderme", denoiseAvailable() ? ("Intel Open Image Denoise (yapay zekâ), cihaz: " + denoiseDeviceName()).c_str() : "OIDN bu derlemede yok");
            ImGui::BeginDisabled(!denoiseAvailable());
            ui::Toggle("dn", &m_s.denoise);
            ImGui::EndDisabled();
            ui::EndProps();
        }
    }
    ImagerSettings& im = m_s.imager;
    if (ui::Section(ICON_SPARKLES, "Parlama (bloom ve yıldız)", im.bloomIntensity > 0.0f || im.glareIntensity > 0.0f)) {
        if (ui::BeginProps("bloom")) {
            ui::Prop("Bloom", "Parlak noktaların mercekte saçılan halesi (ışık kaynakları, güneş yansıması)");
            ui::SliderF("##bl", &im.bloomIntensity, 0.0f, 1.0f, "%.2f");
            if (im.bloomIntensity > 0.0f) {
                ui::Prop("Yarıçap");
                ui::SliderF("##blr", &im.bloomRadius, 0.005f, 0.2f, "%.3f", ImGuiSliderFlags_Logarithmic);
                ui::Prop("Eşik", "Bu parlaklığın üstü parlar (1 = beyaz)");
                ui::SliderF("##blt", &im.bloomThreshold, 0.0f, 10.0f, "%.2f");
            }
            ui::Prop("Yıldız", "Diyafram kanatlarının ışın demetleri (glare)");
            ui::SliderF("##gl", &im.glareIntensity, 0.0f, 1.0f, "%.2f");
            if (im.glareIntensity > 0.0f) {
                ui::Prop("Işın sayısı");
                ui::SliderI("##glb", &im.glareBlades, 2, 16);
                ui::Prop("Açı");
                ui::SliderF("##gla", &im.glareAngleDeg, 0.0f, 180.0f, "%.0f°");
                ui::Prop("Uzunluk");
                ui::SliderF("##gll", &im.glareLength, 0.01f, 0.5f, "%.2f");
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_PALETTE, "Renk", im.whiteBalanceK != 6500.0f || im.saturation != 1.0f || im.contrast != 1.0f)) {
        if (ui::BeginProps("color")) {
            ui::Prop("Beyaz dengesi", "Sahne ışığının renk sıcaklığı: düşük değer sıcak ışığı nötrler (görüntü soğur)");
            ui::SliderF("##wb", &im.whiteBalanceK, 2000.0f, 12000.0f, "%.0f K");
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) im.whiteBalanceK = 6500.0f;
            ui::Prop("Ton", "Yeşil (−) ↔ macenta (+)");
            ui::SliderF("##tint", &im.tint, -1.0f, 1.0f, "%+.2f");
            ui::Prop("Doygunluk");
            ui::SliderF("##sat", &im.saturation, 0.0f, 2.0f, "%.2f");
            ui::Prop("Kontrast", "Orta gri etrafında: gölgeleri koyulaştırır, ışıkları açar");
            ui::SliderF("##con", &im.contrast, 0.5f, 2.0f, "%.2f");
            ui::EndProps();
        }
        if (ui::GhostButton("Sıfırla")) {
            im.whiteBalanceK = 6500.0f;
            im.tint = 0.0f;
            im.saturation = im.contrast = 1.0f;
        }
    }
    if (ui::Section(ICON_APERTURE, "Lens efektleri", im.vignette > 0.0f || im.chromaticAberration > 0.0f)) {
        if (ui::BeginProps("lensfx")) {
            ui::Prop("Vinyet", "Köşelerin kararması");
            ui::SliderF("##vig", &im.vignette, 0.0f, 1.0f, "%.2f");
            ui::Prop("Renk sapması", "Köşelerde kırmızı/mavi kanal kayması (ucuz objektif hissi)");
            ui::SliderF("##ca", &im.chromaticAberration, 0.0f, 5.0f, "%.2f");
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_GAUGE, "Işık taşıma ve kalite", false)) {
        if (ui::BeginProps("lt")) {
            ui::Prop("Sekme sayısı", "Işının en çok kaç kez yansıyacağı. Cam ve iç mekân için yüksek tutun.");
            ui::SliderI("##mb", &m_s.settings.maxBounces, 1, 32);
            ui::Prop("Uyarlamalı örnekleme", "Temizlenen pikseller örneklemeyi bırakır; bütçe gürültülü yerlere gider");
            ui::Toggle("ad", &m_s.settings.adaptiveSampling);
            if (m_s.settings.adaptiveSampling) {
                ui::Prop("Gürültü eşiği", "Göreli standart hata hedefi: 0.01 çok temiz, 0.05 hızlı");
                ui::SliderF("##nt", &m_s.settings.noiseThreshold, 0.002f, 0.2f, "%.3f", ImGuiSliderFlags_Logarithmic);
            }
            ui::Prop("Parlama sınırı", "Dolaylı ışıktaki tekil parlak noktaları (firefly) keser. 0 = kapalı "
                                       "(fiziksel olarak doğru); 5–20 arası kostik gürültüsünü bastırır");
            ui::SliderF("##clamp", &m_s.settings.clampIndirect, 0.0f, 100.0f, m_s.settings.clampIndirect > 0.0f ? "%.1f" : "kapalı",
                        ImGuiSliderFlags_Logarithmic);
            ui::Prop("Kostikler", "Camın, suyun ve metalin çevresine düşürdüğü ışık desenleri, foton haritasıyla");
            ui::Toggle("ca", &m_s.settings.caustics);
            ui::Prop("Path Guiding", "SD-Tree (Müller 2017) yol kılavuzluğu: zor dolaylı ışık ve kostiklerde gürültüyü azaltır");
            ui::Toggle("pg", &m_s.settings.pathGuiding);
            ui::Prop("GPU yürütme modu", "Vulkan yürütme stratejisi: Otomatik donanıma göre en hızlı yolu seçer");
            {
                struct ModeEntry { GpuMode mode; const char* label; };
                static constexpr ModeEntry kGpuModes[] = {
                    {GpuMode::Auto, "Otomatik"},
                    {GpuMode::RayQuery, "Donanım RT"},
                    {GpuMode::Wavefront, "Wavefront"},
                    {GpuMode::Megakernel, "Compute"},
                };
                const char* curLabel = "Otomatik";
                for (const auto& e : kGpuModes)
                    if (e.mode == m_s.settings.gpuMode) curLabel = e.label;
                if (ImGui::BeginCombo("##gpum", curLabel)) {
                    for (const auto& e : kGpuModes)
                        if (ImGui::Selectable(e.label, e.mode == m_s.settings.gpuMode)) m_s.settings.gpuMode = e.mode;
                    ImGui::EndCombo();
                }
            }
            ui::EndProps();
        }
    }
}

} // namespace photon
