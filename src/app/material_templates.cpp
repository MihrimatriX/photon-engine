// material_templates.cpp — Malzeme şablonları penceresi (KeyShot "Material Templates"): kural düzenleyici,
// canlı eşleşme önizlemesi, sahneye / seçime uygulama ve içe aktarırken otomatik uygulama.
// Eşleştirme ve uygulama scene/material_template.* içinde (testler oradan).
//
// Hazır şablonlar assets/material_templates'ten gelir ve değiştirilmez ("Çoğalt" ile kullanıcıya kopyalanır);
// kullanıcı şablonları <kullanıcı klasörü>/material_templates/<id>.json, düzenledikçe kaydedilir.
#include "app/application.h"
#include "core/platform/path.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <imgui.h>
#include <imgui_stdlib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace photon {

namespace {

std::string userTemplateDir(const std::string& userDir) {
    return pathToUtf8(pathFromUtf8(userDir) / "material_templates");
}

const char* kFields[] = {"Her ad", "Parça adı", "Malzeme adı", "Renk"};
const char* kFieldTips[] = {"Parça adı, üst grupları ve kaynak dosyadaki malzeme adı",
                            "Yalnız parçanın kendi adı",
                            "Yalnız kaynak dosyadaki malzeme adı (CAD'de renk: #RRGGBB)",
                            "Parçanın rengi (CAD'deki renk, yoksa şimdiki malzemenin rengi) yazılan renklere "
                            "yakınsa. Renkler #RRGGBB, virgülle ayrılır; yakınlık Eşleşme sütunundaki toleranstır"};
const char* kMatches[] = {"Kelime", "İçerir", "Tam", "İle başlar"};

} // namespace

bool writeDemoAssemblyObj(const std::string& path) {
    // Adlı parçalardan küçük bir cihaz: gövde (ABS), ön cam, 4 vida, kauçuk ayaklar (malzeme adıyla),
    // krom kulp, LED, alüminyum arka kapak (malzeme adıyla). Şablon denemesi ve belgeler için.
    std::ofstream obj(pathFromUtf8(path));
    std::ofstream mtl(pathFromUtf8(path).replace_extension(".mtl"));
    if (!obj || !mtl) return false;
    mtl << "newmtl ABS_Grey\nKd 0.22 0.24 0.27\n"
           "newmtl Rubber_Black\nKd 0.05 0.05 0.05\n"
           "newmtl Aluminium_6061\nKd 0.7 0.7 0.72\n"
           "newmtl Default\nKd 0.6 0.6 0.6\n";
    obj << "mtllib " << pathToUtf8(pathFromUtf8(path).replace_extension(".mtl").filename()) << "\n";
    int base = 1;
    auto box = [&](const char* name, const char* mat, float cx, float cy, float cz, float sx, float sy, float sz) {
        obj << "o " << name << "\nusemtl " << mat << "\n";
        for (int i = 0; i < 8; ++i)
            obj << "v " << cx + ((i & 1) ? sx : -sx) * 0.5f << " " << cy + ((i & 2) ? sy : -sy) * 0.5f << " "
                << cz + ((i & 4) ? sz : -sz) * 0.5f << "\n";
        const int f[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
        for (const auto& q : f)
            obj << "f " << base + q[0] << " " << base + q[1] << " " << base + q[2] << " " << base + q[3] << "\n";
        base += 8;
    };
    // Eksen boyunca (axis: 1 = y, 2 = z) 16 dilimli silindir.
    auto cylinder = [&](const std::string& name, const char* mat, float cx, float cy, float cz, float r, float h, int axis) {
        obj << "o " << name << "\nusemtl " << mat << "\n";
        const int n = 16;
        for (int e = 0; e < 2; ++e)
            for (int i = 0; i < n; ++i) {
                const float a = 6.2831853f * static_cast<float>(i) / n, u = r * std::cos(a), w = r * std::sin(a);
                const float t = (e ? 0.5f : -0.5f) * h;
                if (axis == 1) obj << "v " << cx + u << " " << cy + t << " " << cz + w << "\n";
                else obj << "v " << cx + u << " " << cy + w << " " << cz + t << "\n";
            }
        for (int i = 0; i < n; ++i) {
            const int j = (i + 1) % n;
            obj << "f " << base + i << " " << base + j << " " << base + n + j << " " << base + n + i << "\n";
        }
        obj << "f";
        for (int i = n - 1; i >= 0; --i) obj << " " << base + i;
        obj << "\nf";
        for (int i = 0; i < n; ++i) obj << " " << base + n + i;
        obj << "\n";
        base += 2 * n;
    };
    box("Gövde", "ABS_Grey", 0.0f, 0.33f, 0.0f, 1.2f, 0.56f, 0.5f);
    box("Ön Cam", "Default", 0.0f, 0.36f, 0.255f, 0.84f, 0.3f, 0.012f);
    box("LED Gösterge", "Default", 0.48f, 0.16f, 0.255f, 0.08f, 0.03f, 0.012f);
    box("Krom Kulp", "Default", 0.0f, 0.66f, 0.0f, 0.7f, 0.05f, 0.08f);
    box("Arka Kapak", "Aluminium_6061", 0.0f, 0.33f, -0.256f, 1.1f, 0.5f, 0.012f);
    const float sx[4] = {-0.54f, 0.54f, -0.54f, 0.54f}, sy[4] = {0.11f, 0.11f, 0.56f, 0.56f};
    for (int i = 0; i < 4; ++i)
        cylinder("Vida M3 " + std::to_string(i + 1), "Default", sx[i], sy[i], 0.256f, 0.022f, 0.014f, 2);
    const float fx[4] = {-0.5f, 0.5f, -0.5f, 0.5f}, fz[4] = {-0.18f, -0.18f, 0.18f, 0.18f};
    for (int i = 0; i < 4; ++i)
        cylinder("Ayak " + std::to_string(i + 1), "Rubber_Black", fx[i], 0.025f, fz[i], 0.06f, 0.05f, 1);
    return static_cast<bool>(obj);
}

void Application::loadMaterialTemplates() {
    m_s.templates = loadTemplatesFromDirectory(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "material_templates"), true);
    for (MaterialTemplate& t : loadTemplatesFromDirectory(userTemplateDir(m_s.userDir), false))
        m_s.templates.push_back(std::move(t));
}

const MaterialTemplate* Application::findTemplate(const std::string& id) const {
    for (const MaterialTemplate& t : m_s.templates)
        if (t.id == id) return &t;
    return nullptr;
}

void Application::openMaterialTemplates(uint64_t targetUid) {
    m_s.templatesUi.open = true;
    m_s.templatesUi.target = targetUid;
    m_s.templatesUi.matchKey.clear();
    if (m_s.templates.empty()) loadMaterialTemplates();
}

void Application::applyTemplateTo(const MaterialTemplate& t, uint64_t targetUid) {
    SceneNode* target = targetUid ? m_s.graph.findByUid(targetUid) : nullptr;
    if (!target) target = m_s.graph.root();
    pushUndo();
    const TemplateApplyResult r = applyMaterialTemplate(t, *target, m_s.materials);
    markDocumentChanged();
    m_s.templatesUi.matchKey.clear();
    std::string msg = t.name + ": " + std::to_string(r.matched) + " / " + std::to_string(r.parts) + " parçaya malzeme verildi";
    if (!r.missing.empty()) {
        msg += "  ·  kütüphanede yok: ";
        for (size_t i = 0; i < r.missing.size(); ++i) msg += (i ? ", " : "") + r.missing[i];
    }
    setStatus(msg, !r.missing.empty());
}

std::string Application::applyImportTemplate(SceneNode& imported) {
    const std::string& id = m_s.importPrefs.materialTemplate;
    if (id.empty()) return {};
    const MaterialTemplate* t = findTemplate(id);
    if (!t) return {};
    const TemplateApplyResult r = applyMaterialTemplate(*t, imported, m_s.materials);
    return "şablon " + t->name + ": " + std::to_string(r.matched) + "/" + std::to_string(r.parts) + " parça";
}

bool Application::templateCombo(const char* id, std::string& templateId, bool allowNone) {
    const MaterialTemplate* cur = findTemplate(templateId);
    const std::string preview = cur ? cur->name : (allowNone ? std::string("Yok") : std::string("Seçin…"));
    bool changed = false;
    if (ImGui::BeginCombo(id, preview.c_str())) {
        if (allowNone && ImGui::Selectable("Yok", templateId.empty())) {
            templateId.clear();
            changed = true;
        }
        for (const MaterialTemplate& t : m_s.templates) {
            const std::string label = t.name + (t.builtin ? "  (hazır)" : "") + "##" + t.id;
            if (ImGui::Selectable(label.c_str(), t.id == templateId)) {
                templateId = t.id;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

bool Application::libraryMaterialCombo(const char* id, std::string& materialId) {
    const MaterialPreset* cur = m_s.materials.findById(materialId);
    const std::string preview =
        cur ? cur->name : (materialId.empty() ? std::string("Malzeme seçin…") : materialId + " (kütüphanede yok)");
    bool changed = false;
    ImGui::PushStyleColor(ImGuiCol_Text, cur ? ui::palette().text : ui::palette().danger);
    const bool open = ImGui::BeginCombo(id, preview.c_str(), ImGuiComboFlags_HeightLarge);
    ImGui::PopStyleColor();
    if (!open) return false;
    // Kategoriler kütüphanedeki ilk görünme sırasıyla; her başlığın altında o kategorinin malzemeleri.
    std::vector<std::string> cats;
    for (const MaterialPreset& p : m_s.materials.presets())
        if (std::find(cats.begin(), cats.end(), p.category) == cats.end()) cats.push_back(p.category);
    const float sz = ImGui::GetTextLineHeight() + 2.0f;
    for (const std::string& c : cats) {
        ImGui::SeparatorText(c.c_str());
        for (const MaterialPreset& p : m_s.materials.presets()) {
            if (p.category != c) continue;
            ImGui::PushID(p.id.c_str());
            const unsigned int tex = m_s.thumbs.texture("mat:" + p.id);
            if (tex) ImGui::Image(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), ImVec2(sz, sz));
            else ImGui::ColorButton("##c", ImVec4(p.baseColor.r, p.baseColor.g, p.baseColor.b, 1.0f),
                                    ImGuiColorEditFlags_NoTooltip, ImVec2(sz, sz));
            ImGui::SameLine();
            if (ImGui::Selectable(p.name.c_str(), p.id == materialId)) {
                materialId = p.id;
                changed = true;
            }
            if (p.id == materialId && ImGui::IsWindowAppearing()) ImGui::SetScrollHereY();
            ImGui::PopID();
        }
    }
    ImGui::EndCombo();
    return changed;
}

void Application::drawMaterialTemplatesWindow() {
    AppState::TemplatesUi& u = m_s.templatesUi;
    if (!u.open) return;
    const ui::Palette& pal = ui::palette();
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(940, 600), ImGuiCond_Appearing);
    if (!ImGui::Begin(ICON_WAND_SPARKLES "  Malzeme şablonları###mattpl", &u.open,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    auto saveSelected = [&] {
        MaterialTemplate& t = m_s.templates[static_cast<size_t>(u.sel)];
        if (!t.builtin && !saveTemplate(t, userTemplateDir(m_s.userDir))) setStatus("Şablon kaydedilemedi: " + t.name, true);
    };
    auto addAndSelect = [&](MaterialTemplate t) {
        t.id.clear();
        t.builtin = false;
        if (!saveTemplate(t, userTemplateDir(m_s.userDir))) {
            setStatus("Şablon kaydedilemedi", true);
            return;
        }
        m_s.templates.push_back(std::move(t));
        u.sel = static_cast<int>(m_s.templates.size()) - 1;
    };

    // ── Şablon seçimi ──
    if (m_s.templates.empty()) {
        ui::Hint("Henüz şablon yok.");
        if (ui::PrimaryButton(ICON_PLUS "  Yeni şablon")) {
            MaterialTemplate t;
            t.name = "Yeni şablon";
            t.rules.push_back({});
            addAndSelect(std::move(t));
        }
        ImGui::End();
        return;
    }
    u.sel = std::clamp(u.sel, 0, static_cast<int>(m_s.templates.size()) - 1);
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Şablon");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(300);
        std::string id = m_s.templates[static_cast<size_t>(u.sel)].id;
        if (templateCombo("##tpl", id, false))
            for (size_t i = 0; i < m_s.templates.size(); ++i)
                if (m_s.templates[i].id == id) u.sel = static_cast<int>(i);
        ImGui::SameLine();
        if (ui::GhostButton(ICON_PLUS "  Yeni")) {
            MaterialTemplate t;
            t.name = "Yeni şablon";
            t.rules.push_back({});
            addAndSelect(std::move(t));
        }
        ImGui::SameLine();
        if (ui::GhostButton(ICON_SCAN_EYE "  Sahneden öğren")) {
            // Seçili grup (yoksa tüm sahne) içindeki kütüphane atamalarından şablon.
            SceneNode* from = u.target ? m_s.graph.findByUid(u.target) : nullptr;
            if (!from) from = m_s.graph.root();
            int skipped = 0;
            MaterialTemplate t = learnTemplate(*from, m_s.materials, from == m_s.graph.root() ? "Sahneden öğrenilen"
                                                                                             : from->name + " şablonu",
                                               &skipped);
            if (t.rules.empty()) {
                setStatus("Öğrenilecek atama yok: parçalara önce kütüphaneden malzeme atayın", true);
            } else {
                const size_t n = t.rules.size();
                addAndSelect(std::move(t));
                setStatus(std::to_string(n) + " kural öğrenildi" +
                          (skipped ? " (" + std::to_string(skipped) + " parça atlandı: kütüphane dışı malzeme ya da ayırt edici ad yok)"
                                   : std::string()));
            }
        }
        ui::Tooltip("Hedefteki (aşağıda: tüm sahne ya da seçim) parçalara elle atadığınız kütüphane malzemelerinden "
                    "kurallar üretir; aynı ürünün sonraki sürümlerine tek tıkla uygulanır");
        ImGui::SameLine();
        if (ui::GhostButton(ICON_COPY "  Çoğalt")) {
            MaterialTemplate t = m_s.templates[static_cast<size_t>(u.sel)];
            t.name += " (kopya)";
            addAndSelect(std::move(t));
        }
        ui::Tooltip("Kopyası düzenlenebilir; hazır şablonlar değiştirilmez");
        const bool builtin = m_s.templates[static_cast<size_t>(u.sel)].builtin;
        if (!builtin) {
            ImGui::SameLine();
            if (ui::GhostButton(ICON_TRASH_2 "  Sil")) ImGui::OpenPopup("deltpl");
            if (ImGui::BeginPopup("deltpl")) {
                ImGui::TextUnformatted("Şablon silinsin mi? Geri alınamaz.");
                if (ui::PrimaryButton("Sil")) {
                    std::error_code ec;
                    std::filesystem::remove(pathFromUtf8(m_s.templates[static_cast<size_t>(u.sel)].file), ec);
                    const std::string gone = m_s.templates[static_cast<size_t>(u.sel)].id;
                    m_s.templates.erase(m_s.templates.begin() + u.sel);
                    if (m_s.importPrefs.materialTemplate == gone) {
                        m_s.importPrefs.materialTemplate.clear();
                        savePrefs();
                    }
                    u.sel = 0;
                    u.dirty = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ui::GhostButton("Vazgeç")) ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
        }
    }
    if (m_s.templates.empty()) {
        ImGui::End();
        return;
    }
    u.sel = std::clamp(u.sel, 0, static_cast<int>(m_s.templates.size()) - 1);
    MaterialTemplate& t = m_s.templates[static_cast<size_t>(u.sel)];
    if (t.builtin) {
        ImGui::TextColored(pal.textDim, "Hazır şablon değiştirilmez. Düzenlemek için Çoğalt'a basın.");
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Ad");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(300);
        if (ImGui::InputText("##tplname", &t.name)) u.dirty = true;
    }

    // ── Önizleme: hedefteki parçaların eşleşmesi (şablon ya da hedef değişince, en geç saniyede bir) ──
    SceneNode* target = u.target ? m_s.graph.findByUid(u.target) : nullptr;
    if (!target) {
        u.target = 0;
        target = m_s.graph.root();
    }
    {
        const std::string key = templateToJson(t).dump() + "|" + std::to_string(u.target);
        const double now = ImGui::GetTime();
        if (key != u.matchKey || now - u.matchTime > 1.0) {
            u.preview.clear();
            for (const TemplateMatch& m : matchTemplateTree(t, *target)) u.preview.push_back({m.node->name, m.rule});
            u.matchKey = key;
            u.matchTime = now;
        }
    }
    std::vector<int> perRule(t.rules.size(), 0);
    int matched = 0;
    for (const auto& row : u.preview)
        if (row.rule >= 0 && row.rule < static_cast<int>(perRule.size())) {
            ++perRule[static_cast<size_t>(row.rule)];
            ++matched;
        }

    // ── Kurallar ──
    ImGui::Spacing();
    ImGui::TextColored(pal.textDim, "Kurallar yukarıdan aşağı denenir, ilk eşleşen kazanır. Adlarda büyük/küçük harf ve "
                                    "Türkçe karakter fark etmez; virgülle birden çok kelime yazılır.");
    const float footer = ImGui::GetFrameHeightWithSpacing() * 2.0f + ImGui::GetTextLineHeightWithSpacing() * 2.0f + 16.0f;
    int moveFrom = -1, moveTo = -1, remove = -1;
    bool changed = false;
    ImGui::BeginDisabled(t.builtin);
    const ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                               ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX;
    if (ImGui::BeginTable("rules", 7, tf, ImVec2(0, -footer))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Ad içinde geçerse", ImGuiTableColumnFlags_WidthStretch, 2.2f);
        ImGui::TableSetupColumn("Nerede", ImGuiTableColumnFlags_WidthFixed, 112.0f);
        ImGui::TableSetupColumn("Eşleşme", ImGuiTableColumnFlags_WidthFixed, 96.0f);
        ImGui::TableSetupColumn("Malzeme", ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn("Rengi koru", ImGuiTableColumnFlags_WidthFixed, 74.0f);
        ImGui::TableSetupColumn("Parça", ImGuiTableColumnFlags_WidthFixed, 44.0f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 3.0f * ImGui::GetFrameHeight() + 8.0f);
        ImGui::TableHeadersRow();
        for (int i = 0; i < static_cast<int>(t.rules.size()); ++i) {
            MaterialRule& r = t.rules[static_cast<size_t>(i)];
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool byColor = r.field == MaterialRule::Field::Color;
            if (byColor) {
                // Renk kuralı: ilk rengin seçicisi + elle yazılabilen liste.
                Color3f first(0.5f);
                parseHexColor(r.pattern.substr(0, r.pattern.find(',')), first);
                float rgb[3] = {first.r, first.g, first.b};
                if (ImGui::ColorEdit3("##col", rgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) {
                    const size_t comma = r.pattern.find(',');
                    r.pattern = hexColor(Color3f(rgb[0], rgb[1], rgb[2])) +
                                (comma == std::string::npos ? std::string() : r.pattern.substr(comma));
                    changed = true;
                }
                ImGui::SameLine(0, 4);
                ImGui::SetNextItemWidth(-FLT_MIN);
            }
            if (ImGui::InputTextWithHint("##pat", byColor ? "#C81E1E, #A01010" : "vida, screw, cıvata", &r.pattern))
                changed = true;
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            int field = static_cast<int>(r.field);
            if (ImGui::Combo("##field", &field, kFields, 4)) {
                r.field = static_cast<MaterialRule::Field>(field);
                changed = true;
            }
            ui::Tooltip(kFieldTips[static_cast<int>(r.field)]);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (byColor) {
                if (ImGui::SliderFloat("##tol", &r.tolerance, 0.0f, 50.0f, "±%.0f")) changed = true;
                ui::Tooltip("Renk toleransı (CIELAB ΔE): 2 zor fark edilir, 10 aynı rengin tonları, 25 aynı renk ailesi");
            } else {
                int match = static_cast<int>(r.match);
                if (ImGui::Combo("##match", &match, kMatches, 4)) {
                    r.match = static_cast<MaterialRule::Match>(match);
                    changed = true;
                }
                ui::Tooltip("Kelime: bütün kelime (\"cam\" Camera'yı değil Cam_Kapak'ı bulur; çoğul ve iyelik ekleri "
                            "sayılır). İçerir: adın herhangi bir yerinde. Tam: adın tamamı. * her parça demektir");
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (libraryMaterialCombo("##mat", r.materialId)) changed = true;
            ImGui::TableNextColumn();
            if (ui::Toggle("keep", &r.keepColor)) changed = true;
            ui::Tooltip("Parçanın şimdiki rengi (ve renk dokusu) kalır, gerisi malzemeden: CAD'de renk doğru ama "
                        "malzeme türü yoksa. Cam malzemelerde kullanılmaz");
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            const int n = perRule[static_cast<size_t>(i)];
            ImGui::TextColored(n > 0 ? pal.accent : pal.textFaint, "%d", n);
            ImGui::TableNextColumn();
            if (ui::IconButton(ICON_CHEVRON_UP, "Yukarı", false) && i > 0) moveFrom = i, moveTo = i - 1;
            ImGui::SameLine(0, 2);
            if (ui::IconButton(ICON_CHEVRON_DOWN, "Aşağı", false) && i + 1 < static_cast<int>(t.rules.size()))
                moveFrom = i, moveTo = i + 1;
            ImGui::SameLine(0, 2);
            if (ui::IconButton(ICON_X, "Kuralı sil")) remove = i;
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (moveFrom >= 0) {
        std::swap(t.rules[static_cast<size_t>(moveFrom)], t.rules[static_cast<size_t>(moveTo)]);
        changed = true;
    }
    if (remove >= 0) {
        t.rules.erase(t.rules.begin() + remove);
        changed = true;
    }
    if (ui::GhostButton(ICON_PLUS "  Kural ekle")) {
        t.rules.push_back({});
        changed = true;
    }
    ImGui::EndDisabled();
    if (changed) u.dirty = true;

    // ── Hedef, özet ve uygula ──
    ImGui::Separator();
    const std::string targetName = u.target ? target->name : std::string("Tüm sahne");
    const SceneNode* sel = selectedNode();
    ImGui::AlignTextToFramePadding();
    ImGui::Text("Hedef: %s", targetName.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Tüm sahne")) u.target = 0;
    ImGui::SameLine();
    ImGui::BeginDisabled(!sel);
    if (ImGui::SmallButton("Seçim") && sel) u.target = sel->uid;
    ImGui::EndDisabled();
    ImGui::SameLine(0, 16);
    const int parts = static_cast<int>(u.preview.size());
    ImGui::TextColored(matched ? pal.accent : pal.textDim, "%d parçadan %d tanesi eşleşiyor", parts, matched);
    if (parts > matched) {
        ImGui::SameLine();
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted("Eşleşmeyen parçalar (malzemeleri değişmez):");
            int shown = 0;
            for (const auto& row : u.preview) {
                if (row.rule >= 0) continue;
                if (++shown > 30) {
                    ImGui::TextDisabled("… ve %d tane daha", parts - matched - 30);
                    break;
                }
                ImGui::BulletText("%s", row.name.c_str());
            }
            ImGui::EndTooltip();
        }
    }
    ImGui::Spacing();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("İçe aktarırken uygula");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(260);
    if (templateCombo("##imptpl", m_s.importPrefs.materialTemplate, true)) savePrefs();
    ui::Tooltip("Yeni içe aktarılan modellere bu şablon kendiliğinden uygulanır (içe aktarma penceresinde de seçilir)");
    const float bw = 150.0f;
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - bw));
    ImGui::BeginDisabled(matched == 0);
    if (ui::PrimaryButton(ICON_WAND_SPARKLES "  Uygula", ImVec2(bw, 0))) applyTemplateTo(t, u.target);
    ImGui::EndDisabled();
    ImGui::End();

    // Kullanıcı şablonu yazarken değil, alan bırakılınca kaydedilir.
    if (u.dirty && !ImGui::IsAnyItemActive()) {
        saveSelected();
        u.dirty = false;
    }
}

} // namespace photon
