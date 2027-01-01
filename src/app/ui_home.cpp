// ui_home.cpp — Başlangıç ekranı (yeni iş, örnek sahneler, son kullanılanlar) ve Hakkında penceresi.
#include "app/application.h"
#include "core/image/image_io.h"
#include "core/platform/path.h"
#include "engine/denoiser.h"
#include "engine/render_device.h"
#include "ui/brand.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace photon {

namespace {

constexpr ImGuiWindowFlags kSheet = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                    ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;

void centered(ImDrawList* dl, ImFont* font, float px, float x0, float x1, float y, ImU32 color, const char* text) {
    const float w = font->CalcTextSizeA(px, FLT_MAX, 0.0f, text).x;
    dl->AddText(font, px, ImVec2((x0 + x1 - w) * 0.5f, y), color, text);
}

} // namespace

void Application::drawHome() {
    static bool wasOpen = false;
    const bool appearing = m_s.showHome && !wasOpen;
    wasOpen = m_s.showHome;
    if (!m_s.showHome) return;
    if (!m_demoArtLoaded) {
        m_demoArtLoaded = true;
        static const char* const kFiles[] = {"demo_cosmetics.jpg", "demo_spheres.jpg", "demo_cornell.jpg"};
        for (size_t i = 0; i < m_demoArt.size(); ++i) {
            std::vector<uint8_t> px;
            int w = 0, h = 0;
            if (loadRGBA8(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "branding" / kFiles[i]), px, w, h)) m_demoArt[i] = makeTexture(px, w, h);
        }
    }
    const ui::Palette& pal = ui::palette();
    const float s = m_s.dpiScale;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    bool close = ui::Scrim("##homescrim", appearing);
    const ImVec2 size(std::min(940.0f * s, vp->Size.x - 32.0f), std::min(560.0f * s, vp->Size.y - 64.0f));
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + (vp->Size.x - size.x) * 0.5f, vp->Pos.y + (vp->Size.y - size.y) * 0.5f));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    std::function<void()> act; // pencere kapandıktan sonra çalışır (dosya penceresi açabilir)
    if (ImGui::Begin("##Home", nullptr, kSheet)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 o = ImGui::GetWindowPos();
        const float em = ui::fonts().baseSize * s;
        const float hero = size.x > 760.0f * s ? 292.0f * s : 0.0f;
        const ImU32 white = IM_COL32(250, 248, 244, 255), dim = IM_COL32(236, 232, 226, 190);
        if (hero > 0.0f) {
            const ImVec2 e(o.x + hero, o.y + size.y);
            drawSplashArt(dl, o, e, 1.0f, 0.70f, 14.0f);
            const ImU32 dark = IM_COL32(8, 9, 12, 215), clear = IM_COL32(8, 9, 12, 0);
            dl->AddRectFilled(o, ImVec2(e.x, o.y + 14.0f), dark, 14.0f, ImDrawFlags_RoundCornersTopLeft); // köşe yuvarlak kalsın
            dl->AddRectFilledMultiColor(ImVec2(o.x, o.y + 14.0f), ImVec2(e.x, o.y + size.y * 0.42f), dark, dark, clear, clear);
            const float x = o.x + 26.0f * s, mark = 44.0f * s;
            ui::DrawMark(dl, ImVec2(x - mark * 0.12f, o.y + 24.0f * s), mark);
            dl->AddText(ui::fonts().semibold, em * 2.0f, ImVec2(x, o.y + 76.0f * s), white, "Photon");
            dl->AddText(ui::fonts().regular, em * 0.95f, ImVec2(x, o.y + 110.0f * s), dim, "Sürüm " PHOTON_VERSION);
        }
        const float pad = 26.0f * s, x0 = o.x + hero + pad, x1 = o.x + size.x - pad, w = x1 - x0, gap = 10.0f * s;
        dl->AddText(ui::fonts().semibold, em * 1.45f, ImVec2(x0, o.y + 24.0f * s), ui::col(pal.text), "Neyi görselleştiriyoruz?");
        ImGui::SetCursorScreenPos(ImVec2(x1 - 24.0f * s, o.y + 22.0f * s));
        if (ui::IconButton(ICON_X, "Kapat (Esc)", false, 24.0f * s)) close = true;

        // Yeni iş: üç büyük düğme.
        float y = o.y + 64.0f * s;
        struct Tile {
            const char *icon, *name, *hint;
            std::function<void()> run;
        };
        const Tile tiles[3] = {{ICON_UPLOAD, "Model içe aktar", "FBX, OBJ, glTF, STEP…", [this] { confirmDiscard([this] { newScene(); openModelDialog(); }); }},
                               {ICON_FOLDER_OPEN, "Proje aç", ".photonpack, .photon", [this] { openProjectDialog(); }},
                               {ICON_FILE_PLUS, "Boş sahne", "Sıfırdan başlayın", [this] { confirmDiscard([this] { newScene(); }); }}};
        const float tw = (w - 2.0f * gap) / 3.0f, th = 76.0f * s;
        for (int i = 0; i < 3; ++i) {
            const ImVec2 a(x0 + (tw + gap) * static_cast<float>(i), y), b(a.x + tw, a.y + th);
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(i);
            if (ImGui::InvisibleButton("tile", ImVec2(tw, th))) act = tiles[i].run;
            const bool hot = ImGui::IsItemHovered(), main = i == 0;
            ImGui::PopID();
            if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            dl->AddRectFilled(a, b, ui::col(main ? (hot ? pal.accentHover : pal.accent) : (hot ? pal.bg3 : pal.bg2)), 10.0f);
            const ImU32 c = ui::col(main ? pal.onAccent : pal.text), c2 = ui::col(main ? pal.onAccent : pal.textDim, main ? 0.8f : 1.0f);
            dl->AddText(ui::fonts().regular, em * 1.45f, ImVec2(a.x + 14.0f * s, a.y + 12.0f * s), c, tiles[i].icon);
            dl->AddText(ui::fonts().semibold, em * 1.05f, ImVec2(a.x + 44.0f * s, a.y + 14.0f * s), c, tiles[i].name);
            dl->AddText(ui::fonts().regular, em * 0.92f, ImVec2(a.x + 44.0f * s, a.y + 38.0f * s), c2, tiles[i].hint);
        }
        y += th + 22.0f * s;

        // Örnek sahneler: motorun kendi render'larıyla.
        dl->AddText(ui::fonts().semibold, em, ImVec2(x0, y), ui::col(pal.text), "Örnek sahneler");
        y += 24.0f * s;
        const float ih = tw * 9.0f / 16.0f;
        static const char* const kNames[3] = {"Kozmetik vitrini", "Malzeme küreleri", "Cornell kutusu"};
        const std::function<void()> demos[3] = {[this] { confirmDiscard([this] { loadShowcaseScene(); }); }, [this] { confirmDiscard([this] { loadSampleScene(); }); },
                                                [this] { confirmDiscard([this] { loadCornellScene(); }); }};
        for (int i = 0; i < 3; ++i) {
            const ImVec2 a(x0 + (tw + gap) * static_cast<float>(i), y), b(a.x + tw, a.y + ih);
            ImGui::SetCursorScreenPos(a);
            ImGui::PushID(100 + i);
            if (ImGui::InvisibleButton("demo", ImVec2(tw, ih + 22.0f * s))) act = demos[i];
            const bool hot = ImGui::IsItemHovered();
            ImGui::PopID();
            if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const TexturePtr& t = m_demoArt[static_cast<size_t>(i)];
            if (t) dl->AddImageRounded(t->im(), a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 8.0f);
            else dl->AddRectFilled(a, b, ui::col(pal.bg2), 8.0f);
            dl->AddRect(a, b, hot ? ui::col(pal.accent) : ui::col(pal.border), 8.0f, 0, hot ? 2.0f : 1.0f);
            centered(dl, ui::fonts().regular, em * 0.95f, a.x, b.x, b.y + 5.0f * s, ui::col(hot ? pal.text : pal.textDim), kNames[i]);
        }
        y += ih + 38.0f * s;

        // Son kullanılanlar.
        const float footer = o.y + size.y - 44.0f * s;
        dl->AddText(ui::fonts().semibold, em, ImVec2(x0, y), ui::col(pal.text), "Son kullanılanlar");
        y += 22.0f * s;
        ImGui::SetCursorScreenPos(ImVec2(x0, y));
        if (ImGui::BeginChild("recent", ImVec2(w, std::max(20.0f, footer - y - 6.0f)), ImGuiChildFlags_None)) {
            if (m_s.recentFiles.empty()) ui::Hint("Açtığınız projeler ve modeller burada listelenir.");
            for (const auto& f : m_s.recentFiles) {
                ImGui::PushID(f.c_str());
                const std::string name = std::string(isProjectPath(f) ? ICON_FOLDER_OPEN "  " : ICON_BOX "  ") + ui::fileName(f);
                if (ImGui::Selectable(name.c_str())) act = [this, f] { openRecent(f); };
                ui::Tooltip(f.c_str());
                const std::string folder = pathToUtf8(pathFromUtf8(f).parent_path());
                const float nameW = ImGui::CalcTextSize(name.c_str()).x + 24.0f, fw = ImGui::CalcTextSize(folder.c_str()).x;
                if (nameW + fw < w - 12.0f) {
                    ImGui::SameLine(w - fw - 12.0f);
                    ImGui::TextColored(pal.textFaint, "%s", folder.c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();

        ImGui::SetCursorScreenPos(ImVec2(x0, footer + 8.0f * s));
        if (ui::Toggle("homestart", &m_s.homeAtStart)) savePrefs();
        ImGui::SameLine(0, 8);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.textDim, "Açılışta göster");
        const char* keys = ICON_KEYBOARD "  Kısayollar";
        const float kw = ImGui::CalcTextSize(keys).x + 20.0f;
        ImGui::SetCursorScreenPos(ImVec2(x1 - kw, footer + 8.0f * s));
        if (ui::GhostButton(keys, ImVec2(kw, 0))) act = [this] { m_s.showShortcuts = true; };
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    if (act || close) {
        m_s.showHome = wasOpen = false;
        if (act) act();
    }
}

void Application::drawAbout(const ImVec2& center) {
    static bool wasOpen = false;
    const bool appearing = m_s.showAbout && !wasOpen;
    wasOpen = m_s.showAbout;
    if (!m_s.showAbout) return;
    const ui::Palette& pal = ui::palette();
    const float s = m_s.dpiScale;
    bool close = ui::Scrim("##aboutscrim", appearing);
    const ImVec2 size(620.0f * s, 330.0f * s);
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    if (ImGui::Begin("##About", nullptr, kSheet)) {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 o = ImGui::GetWindowPos();
        const float em = ui::fonts().baseSize * s, art = 220.0f * s, x = o.x + art + 26.0f * s;
        drawSplashArt(dl, o, ImVec2(o.x + art, o.y + size.y), 1.0f, 0.66f, 14.0f);
        ui::DrawMark(dl, ImVec2(x - 5.0f * s, o.y + 24.0f * s), 44.0f * s);
        dl->AddText(ui::fonts().semibold, em * 1.7f, ImVec2(x + 48.0f * s, o.y + 28.0f * s), ui::col(pal.text), "PhotonEngine");
        dl->AddText(ui::fonts().regular, em * 0.95f, ImVec2(x + 48.0f * s, o.y + 54.0f * s), ui::col(pal.textDim), "Sürüm " PHOTON_VERSION);
        ImGui::SetCursorScreenPos(ImVec2(o.x + size.x - 38.0f * s, o.y + 14.0f * s));
        if (ui::IconButton(ICON_X, "Kapat (Esc)", false, 24.0f * s)) close = true;
        ImGui::SetCursorScreenPos(ImVec2(x, o.y + 92.0f * s));
        ImGui::BeginChild("info", ImVec2(o.x + size.x - x - 22.0f * s, size.y - 150.0f * s), ImGuiChildFlags_None);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(pal.textDim, "Fiziksel tabanlı ürün görselleştirme: ışığın gerçek yolunu izleyen render motoru ve onun çevresinde kurulmuş bir stüdyo.");
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        static const std::vector<DeviceInfo> devices = enumerateDevices();
        if (ui::BeginProps("sys", 0.32f)) {
            for (const DeviceInfo& d : devices)
                if (d.usable && (d.kind == DeviceKind::Cpu || d.kind == DeviceKind::Vulkan)) {
                    ui::Prop(d.kind == DeviceKind::Cpu ? "İşlemci" : "Ekran kartı");
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(d.name.c_str());
                }
            ui::Prop("Gürültü giderme");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(denoiseAvailable() ? "Intel Open Image Denoise" : "Yok");
            ui::EndProps();
        }
        ImGui::EndChild();
        dl->AddText(ui::fonts().regular, em * 0.9f, ImVec2(x, o.y + size.y - 34.0f * s), ui::col(pal.textFaint), "Üçüncü taraf lisansları: programın yanındaki lisanslar klasörü");
        if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    if (close) m_s.showAbout = wasOpen = false;
}

} // namespace photon
