// ui_render.cpp — "Render" penceresi: çıktı çözünürlüğü, kalite, biçim, dosya yolu,
// canlı ilerleme önizlemesi, turntable kare dizisi; paketi başka bilgisayarda render etme yardımı.
#include "app/application.h"
#include "app/ui_common.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include "ui/file_dialog.h"
#include "engine/denoiser.h"
#include "engine/quality_preset.h"
#include "engine/render_device.h"
#include "core/color/transfer.h"
#include "core/platform/path.h"
#include "scene/render_job.h"

#include <GLFW/glfw3.h>
#include <imgui_stdlib.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace photon {

namespace {

struct ResPreset { const char* name; const char* use; int w; int h; };
const ResPreset kPresets[] = {
    {"HD", "Hızlı deneme, e-posta", 1280, 720},     {"Full HD", "Sunum, web", 1920, 1080},
    {"2K", "Web, ekran", 2560, 1440},               {"4K", "Büyük ekran, baskı", 3840, 2160},
    {"Kare", "Ürün kataloğu, sosyal medya", 2048, 2048}, {"Dikey 4:5", "Sosyal medya", 1080, 1350},
    {"Hikâye 9:16", "Telefon ekranı", 1080, 1920},  {"A4 yatay", "300 dpi baskı", 3508, 2480},
};

// Önizleme dokusu (UI thread'inde yaşar).
unsigned int gPreviewTex = 0;
int gPreviewW = 0, gPreviewH = 0;

void uploadPreview(const Image& img, ToneMapOperator tmo, float ev) {
    // Büyük çıktıyı önizleme için en fazla 1024 piksele küçült (en yakın komşu).
    const int maxSide = 1024;
    const float s = std::min(1.0f, static_cast<float>(maxSide) / static_cast<float>(std::max(img.width(), img.height())));
    const int w = std::max(1, static_cast<int>(static_cast<float>(img.width()) * s));
    const int h = std::max(1, static_cast<int>(static_cast<float>(img.height()) * s));
    std::vector<uint8_t> rgba(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int sx = std::min(img.width() - 1, static_cast<int>(static_cast<float>(x) / s));
            const int sy = std::min(img.height() - 1, static_cast<int>(static_cast<float>(y) / s));
            const Color3f d = toneMap(img.getPixel(sx, sy), tmo, ev);
            const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4;
            rgba[i] = quantizeUnorm8(d.r);
            rgba[i + 1] = quantizeUnorm8(d.g);
            rgba[i + 2] = quantizeUnorm8(d.b);
            rgba[i + 3] = 255;
        }
    if (!gPreviewTex) {
        glGenTextures(1, &gPreviewTex);
        glBindTexture(GL_TEXTURE_2D, gPreviewTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glBindTexture(GL_TEXTURE_2D, gPreviewTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    gPreviewW = w;
    gPreviewH = h;
}

/// Komut satırı için ad: boşluk ya da kabuğun özel sayabileceği bir karakter varsa tırnakta.
std::string quoted(const std::string& name) {
    const bool plain = std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return c >= 0x80 || std::isalnum(c) || c == '.' || c == '_' || c == '-';
    });
    return plain ? name : "\"" + name + "\"";
}

} // namespace

/// Paket kaydedildikten sonra açılır: öteki bilgisayarda ne yapılacağı ve kopyalanabilir komut.
void Application::drawRemoteRenderPopup() {
    constexpr const char* kTitle = "Başka bilgisayarda render et";
    static std::string copied; // son kopyalanan komut: düğmesi onay işareti gösterir
    if (m_remoteRenderOpen) {
        ImGui::OpenPopup(kTitle);
        copied.clear();
    }
    m_remoteRenderOpen = false;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) return;

    const ui::Palette& pal = ui::palette();
    const std::string package = m_s.projectPath.empty() ? "urun.photonpack" : ui::fileName(m_s.projectPath);
    const auto command = [&](const char* id, const std::string& text) {
        ImGui::PushID(id);
        std::string shown = text;
        ImGui::SetNextItemWidth(std::max(440.0f * m_s.dpiScale, ImGui::CalcTextSize(text.c_str()).x + 24.0f));
        ImGui::InputText("##cmd", &shown, ImGuiInputTextFlags_ReadOnly | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::SameLine(0, 6);
        if (ui::IconButton(copied == text ? ICON_CHECK : ICON_COPY, "Komutu kopyala")) {
            ImGui::SetClipboardText(text.c_str());
            copied = text;
        }
        ImGui::PopID();
    };
    ImGui::TextUnformatted((ICON_BOXES "  " + package).c_str());
    ImGui::TextColored(pal.textDim, "Modeller, dokular, ışık ve bu penceredeki ayarlar paketin içinde.");
    ImGui::Spacing();
    ImGui::TextUnformatted("1.  PhotonEngine klasörünü ve bu paketi öteki bilgisayara kopyalayın.");
    ImGui::TextUnformatted("2.  Paketi photon_render.exe dosyasının üzerine sürükleyip bırakın.");
    ImGui::TextUnformatted("     Ya da paketi o klasöre koyup klasörde bir terminal açın ve şunu çalıştırın:");
    const std::string out = defaultOutputName(package, static_cast<OutputFormat>(m_s.output.format));
    const std::string render = ".\\photon_render.exe " + quoted(package) + " --out " + quoted(out);
    command("still", render);
    if (std::any_of(m_s.cameraTracks.begin(), m_s.cameraTracks.end(), [](const CameraTrack& t) { return t.keys.size() >= 2; })) {
        ImGui::TextUnformatted("Kamera animasyonunun bütün kareleri için:");
        command("frames", render + " --frames all");
    }
    if (!m_saveWarnings.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(pal.warning, "Pakete girmeyenler:");
        for (const auto& w : m_saveWarnings) ImGui::BulletText("%s", w.c_str());
    }
    ImGui::Spacing();
    if (ui::PrimaryButton("Tamam") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    if (!m_s.projectPath.empty()) {
        ImGui::SameLine();
        if (ui::GhostButton(ICON_EXTERNAL_LINK "  Klasörde göster")) openInFileBrowser(m_s.projectPath);
    }
    ImGui::EndPopup();
}

void Application::drawRenderDialog() {
    FinalRenderJob& job = m_s.finalJob;
    // Biten işin son karesini her durumda yükle (pencere kapalı olsa bile).
    {
        std::shared_ptr<const Image> prev;
        {
            std::lock_guard<std::mutex> lk(job.mutex);
            if (job.previewNew) {
                prev = job.preview;
                job.previewNew = false;
            }
        }
        if (prev) uploadPreview(*prev, m_s.settings.tmo, m_s.settings.displayEV());
    }
    if (!m_s.showRenderDialog) return;

    const ui::Palette& pal = ui::palette();
    const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    const ImVec2 work = ImGui::GetMainViewport()->WorkSize;
    ImGui::SetNextWindowSize(ImVec2(std::min(1120.0f * m_s.dpiScale, work.x - 40.0f), std::min(720.0f * m_s.dpiScale, work.y - 40.0f)), ImGuiCond_Appearing);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18, 16));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal.bg1);
    const bool open = ImGui::Begin(ICON_CLAPPERBOARD "  Render###renderdlg", &m_s.showRenderDialog,
                                   ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    if (!open) {
        ImGui::End();
        return;
    }
    const bool busy = job.active.load() || batchActive();
    OutputSettings& out = m_s.output;
    m_s.lookRenderPick.resize(m_s.looks.size(), 1);
    m_s.shotRenderPick.resize(m_s.savedCameras.size(), 1);
    std::vector<int> pickedLooks, pickedShots;
    for (int i = 0; i < static_cast<int>(m_s.looks.size()); ++i)
        if (m_s.renderLooks && m_s.lookRenderPick[static_cast<size_t>(i)]) pickedLooks.push_back(i);
    for (int i = 0; i < static_cast<int>(m_s.savedCameras.size()); ++i)
        if (m_s.renderShots && m_s.shotRenderPick[static_cast<size_t>(i)]) pickedShots.push_back(i);
    const size_t batch = pickedLooks.empty() && pickedShots.empty()
                             ? 0
                             : std::max<size_t>(1, pickedLooks.size()) * std::max<size_t>(1, pickedShots.size());

    // Altta bütün pencere boyunca ilerleme ve ana düğme; üstte solda ayarlar, sağda görüntü.
    const float footer = ImGui::GetFrameHeight() * 2.0f + 18.0f;

    // ── Sol sütun: ayarlar ──
    ImGui::BeginChild("settings", ImVec2(400.0f * m_s.dpiScale, -footer), ImGuiChildFlags_None);
    ImGui::BeginDisabled(busy);
    if (ui::Section(ICON_RATIO, "Boyut")) {
        const int n = static_cast<int>(std::size(kPresets)), cols = 4;
        const float cw = (ImGui::GetContentRegionAvail().x - 4.0f * static_cast<float>(cols - 1)) / static_cast<float>(cols);
        for (int i = 0; i < n; ++i) {
            if (i % cols) ImGui::SameLine(0, 4);
            const ResPreset& r = kPresets[i];
            const bool on = r.w == out.width && r.h == out.height;
            if (on) ImGui::PushStyleColor(ImGuiCol_Button, pal.accentSoft), ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
            if (ImGui::Button(r.name, ImVec2(cw, 0))) {
                out.width = r.w;
                out.height = r.h;
            }
            if (on) ImGui::PopStyleColor(2);
            char tip[128];
            std::snprintf(tip, sizeof(tip), "%d × %d\n%s", r.w, r.h, r.use);
            ui::Tooltip(tip);
        }
        // Genişlik × yükseklik tek satırda; yanında çevir ve görüntünün oranını al.
        const float btn = ImGui::GetFrameHeight();
        const float field = (ImGui::GetContentRegionAvail().x - 2.0f * (btn + 4.0f) - 26.0f) * 0.5f;
        ImGui::SetNextItemWidth(field);
        ImGui::InputInt("##w", &out.width, 0);
        ImGui::SameLine(0, 8);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.textDim, "×");
        ImGui::SameLine(0, 8);
        ImGui::SetNextItemWidth(field);
        ImGui::InputInt("##h", &out.height, 0);
        ImGui::SameLine(0, 4);
        if (ui::IconButton(ICON_ROTATE_CW, "Yatay / dikey çevir")) std::swap(out.width, out.height);
        ImGui::SameLine(0, 4);
        if (ui::IconButton(ICON_MAXIMIZE, "Ekrandaki görüntünün oranını al") && m_s.viewportPxH > 0)
            out.height = static_cast<int>(std::lround(out.width * static_cast<double>(m_s.viewportPxH) / m_s.viewportPxW));
        out.width = std::clamp(out.width, 16, 16384);
        out.height = std::clamp(out.height, 16, 16384);
        if (m_s.region.on && ui::BeginProps("rg")) {
            ui::Prop("Yalnız bölge", "Viewport'ta çizdiğiniz bölgeyi (B) tam kareyle aynı ölçekte render eder: büyük bir "
                                     "görüntünün tek köşesini yeniden almak için");
            ui::Toggle("ro", &out.regionOnly);
            if (out.regionOnly) {
                ui::Prop("Dosya", "Kırpılmış: dosya bölge kadar. Tam kare: dosya bütün kare boyunda, bölgenin dışı şeffaf; "
                                  "eski render'ın üstüne katman olarak oturur (PNG, EXR)");
                int full = out.regionFullFrame ? 1 : 0;
                const char* kinds[] = {"Kırpılmış", "Tam kare"};
                if (ui::Segmented("rf", &full, kinds, 2)) out.regionFullFrame = full == 1;
            }
            ui::EndProps();
        }
    }
    const PixelRect region = out.regionOnly ? regionPixels(m_s.region, out.width, out.height) : PixelRect{};
    const double outPixels = region.empty() ? static_cast<double>(out.width) * out.height : static_cast<double>(region.w) * region.h;
    // Tahmin: viewport'un ölçülen pass süresinden piksel oranıyla. 0 = henüz ölçüm yok.
    const ViewportStats st = m_s.viewport.stats();
    const auto estimate = [&](int spp) {
        if (st.passMs <= 0 || st.width <= 0 || st.interactive) return 0.0;
        const double perPassMs = st.passMs * outPixels / (static_cast<double>(st.width) * st.height);
        const double secs = perPassMs * spp / 1000.0;
        return out.maxSeconds > 0 ? std::min(secs, static_cast<double>(out.maxSeconds)) : secs;
    };
    if (ui::Section(ICON_GAUGE, "Kalite")) {
        // Dört basamak: tek tıkla örnek sayısı, sekme ve uyarlamalı örnekleme. Elle değişince "Özel".
        const int quality = findQualityPreset(m_s.settings, out.spp);
        const float qw = (ImGui::GetContentRegionAvail().x - 12.0f) / static_cast<float>(kQualityPresets.size());
        const float qh = ImGui::GetTextLineHeight() * 2.0f + 16.0f;
        ImDrawList* qdl = ImGui::GetWindowDrawList();
        for (int i = 0; i < static_cast<int>(kQualityPresets.size()); ++i) {
            const QualityPreset& q = kQualityPresets[static_cast<size_t>(i)];
            if (i) ImGui::SameLine(0, 4);
            // Kart: ad ve altında bu sahnede süreceği tahmini süre.
            const ImVec2 at = ImGui::GetCursorScreenPos(), to(at.x + qw, at.y + qh);
            if (ImGui::InvisibleButton(q.name, ImVec2(qw, qh))) applyQualityPreset(i, m_s.settings, out.spp);
            const bool on = i == quality, hot = ImGui::IsItemHovered();
            qdl->AddRectFilled(at, to, ui::col(on ? pal.accentSoft : hot ? pal.bg3 : pal.bg2), 7.0f);
            if (on) qdl->AddRect(at, to, ui::col(pal.accent), 7.0f, 0, 1.5f);
            const double secs = estimate(q.spp);
            const std::string time = secs > 0.0 ? "~" + ui::formatDuration(secs) : std::to_string(q.spp) + " örnek";
            ImFont* bold = ui::fonts().semibold;
            const float fs = ImGui::GetFontSize();
            const ImVec2 ns = bold->CalcTextSizeA(fs, FLT_MAX, 0.0f, q.name), ts = ImGui::GetFont()->CalcTextSizeA(fs * 0.9f, FLT_MAX, 0.0f, time.c_str());
            qdl->AddText(bold, fs, ImVec2(at.x + (qw - ns.x) * 0.5f, at.y + 7.0f), ui::col(on ? pal.accent : pal.text), q.name);
            qdl->AddText(ImGui::GetFont(), fs * 0.9f, ImVec2(at.x + (qw - ts.x) * 0.5f, at.y + 9.0f + ns.y), ui::col(pal.textDim), time.c_str());
            char tip[256];
            std::snprintf(tip, sizeof(tip), "%s\n%d örnek, %d sekme%s", q.hint, q.spp, q.maxBounces,
                          q.adaptive ? ", temizlenen pikseller erken durur (CPU)" : "");
            ui::Tooltip(tip);
        }
        if (quality < 0) ImGui::TextColored(pal.textFaint, "Özel ayar: %d örnek, %d sekme", out.spp, m_s.settings.maxBounces);
        ImGui::Spacing();
        if (ui::BeginProps("q")) {
            ui::Prop("Cihaz", "Viewport ve son render'ın çalıştığı motor: CPU (Embree), Vulkan GPU "
                              "(Donanım RT / Wavefront / Compute) veya Hibrit GPU+CPU");
            {
                const auto& devices = enumerateDevices();
                auto labelOf = [&](const std::string& id) {
                    if (id == "auto") return std::string("Otomatik (") + autoDeviceInfo().name + ")";
                    for (const DeviceInfo& d : devices)
                        if (d.id == id) return std::string(deviceKindName(d.kind)) + " · " + d.name;
                    return id;
                };
                const std::string before = out.device;
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##dev", labelOf(out.device).c_str())) {
                    if (ImGui::Selectable(labelOf("auto").c_str(), out.device == "auto")) out.device = "auto";
                    for (const DeviceInfo& d : devices) {
                        ImGui::BeginDisabled(!d.usable);
                        if (ImGui::Selectable(labelOf(d.id).c_str(), out.device == d.id)) out.device = d.id;
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", d.note.c_str());
                    }
                    ImGui::EndCombo();
                }
                if (out.device != before) savePrefs();
            }
            ui::Prop("Örnek sayısı", "Piksel başına ışın sayısı. Daha çok = daha az gürültü, daha uzun süre");
            ui::SliderI("##spp", &out.spp, 8, 8192, "%d", ImGuiSliderFlags_Logarithmic);
            ui::Prop("Süre sınırı", "0 = yok. Dolunca o ana dek olan örneklerle bitirir");
            ui::SliderF("##tl", &out.maxSeconds, 0.0f, 3600.0f, out.maxSeconds > 0 ? "%.0f sn" : "yok",
                               ImGuiSliderFlags_Logarithmic);
            ui::Prop("Gürültü giderme");
            ImGui::BeginDisabled(!denoiseAvailable());
            ui::Toggle("odn", &out.denoise);
            ImGui::EndDisabled();
            ui::EndProps();
        }
        const double mp = outPixels / 1e6;
        if (const double secs = estimate(out.spp); secs > 0.0)
            ImGui::TextColored(pal.textDim, ICON_TIMER "  Tahmini süre: ~%s  (%.1f MP)", ui::formatDuration(secs).c_str(), mp);
    }
    if (ui::Section(ICON_SLIDERS_HORIZONTAL, "Gelişmiş kalite", false)) {
        if (ui::BeginProps("qadv")) {
            ui::Prop("Sekme sayısı");
            ui::SliderI("##mb", &m_s.settings.maxBounces, 1, 32);
            ui::Prop("Kostikler", "Camın, suyun ve metalin çevresine düşürdüğü ışık desenleri, foton haritasıyla");
            ui::Toggle("ca", &m_s.settings.caustics);
            ui::Prop("Path Guiding", "SD-Tree (Müller 2017) yol kılavuzluğu: zor dolaylı ışıkta gürültüyü azaltır");
            ui::Toggle("pg", &m_s.settings.pathGuiding);
            ui::Prop("Mavi gürültü", "Örnekleri pikseller arasında Morton sırasıyla paylaştırır (Ahmed-Wonka 2020): "
                                     "gürültü ince taneli olur, aynı örnek sayısında görüntü daha temiz görünür ve "
                                     "gürültü giderici daha az ayrıntı kaybeder. Kapalı: piksel başına Owen-Sobol");
            {
                bool blue = m_s.settings.samplingPattern == SamplingPattern::BlueNoise;
                if (ui::Toggle("bn", &blue))
                    m_s.settings.samplingPattern = blue ? SamplingPattern::BlueNoise : SamplingPattern::Sobol;
            }
            ui::Prop("Hareket bulanıklığı", "Kamera ve animasyonlu nesnelerde enstantane hareket bulanıklığı");
            ui::Toggle("mblur", &m_s.settings.motionBlur);
            ui::Prop("Piksel filtresi", "Kenar yumuşatma çekirdeği. Blackman-Harris: temiz kenar, az bulanıklık "
                                        "(önerilen). Kutu: en keskin ama merdivenli kenar ve titreşen ince ayrıntı");
            {
                const char* names[] = {"Kutu", "Üçgen", "Gauss", "Blackman-Harris"};
                int ft = static_cast<int>(m_s.settings.filter.type);
                if (ImGui::Combo("##pf", &ft, names, 4)) {
                    m_s.settings.filter.type = static_cast<PixelFilterType>(ft);
                    m_s.settings.filter.width = ft == 0 ? 1.0f : (ft == 1 ? 2.0f : 1.5f);
                }
                ui::Prop("Filtre genişliği", "Piksel. Büyüdükçe daha yumuşak, daha az titreşim");
                ui::SliderF("##pfw", &m_s.settings.filter.width, 0.5f, 4.0f, "%.2f px");
            }
            ui::Prop("Uyarlamalı örnekleme", "Temizlenen pikseller erken durur, bütçe gürültülü yerlere gider. Yalnız CPU'da");
            ui::Toggle("adapt", &m_s.settings.adaptiveSampling);
            if (m_s.settings.adaptiveSampling) {
                ui::Prop("Gürültü eşiği", "0.01 çok temiz, 0.05 hızlı");
                ui::SliderF("##nth", &m_s.settings.noiseThreshold, 0.002f, 0.2f, "%.3f", ImGuiSliderFlags_Logarithmic);
            }
            ui::Prop("GPU modu", "Vulkan yürütme stratejisi: Otomatik donanıma göre en hızlı yolu seçer");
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
                if (ImGui::BeginCombo("##gpumode", curLabel)) {
                    for (const auto& e : kGpuModes)
                        if (ImGui::Selectable(e.label, e.mode == m_s.settings.gpuMode)) m_s.settings.gpuMode = e.mode;
                    ImGui::EndCombo();
                }
            }
            ui::EndProps();
        }
    }
    if (ui::Section(ICON_SAVE, "Dosya")) {
        int fmt = out.format;
        const char* fmts[] = {"PNG", "JPEG", "EXR"};
        if (ui::Segmented("fmt", &fmt, fmts, 3)) {
            out.format = fmt;
            if (!out.path.empty()) {
                std::filesystem::path p = pathFromUtf8(out.path);
                p.replace_extension(fmt == 1 ? ".jpg" : fmt == 2 ? ".exr" : ".png");
                out.path = pathToUtf8(p);
            }
        }
        ImGui::Spacing();
        bool transparent = m_s.environment.background.mode == Background::Mode::Transparent;
        if (ui::BeginProps("o")) {
            ui::Prop("Şeffaf arka plan", "Yalnız PNG: arka plan alfa = 0");
            ImGui::BeginDisabled(out.format != 0);
            if (ui::Toggle("tr", &transparent)) {
                pushUndo();
                m_s.environment.background.mode = transparent ? Background::Mode::Transparent : Background::Mode::Environment;
                markDocumentChanged();
            }
            ImGui::EndDisabled();
            ui::Prop("Render geçişleri", "Yalnız EXR: tek dosyada katmanlar. Işık: DiffDir/Ind, GlossDir/Ind, "
                                         "TransDir/Ind, Emit, Env, LG_* (ışık grupları). Veri: Depth, Position, "
                                         "Normal, DiffCol, ObjectID, MaterialID ve Psyop Cryptomatte 1.2.0 "
                                         "(CryptoObject/CryptoMaterial). Nuke, Fusion, AE ve Blender'da açılır");
            ImGui::BeginDisabled(out.format != 2);
            ui::Toggle("passes", &out.passes);
            ImGui::EndDisabled();
            ui::EndProps();
        }
        if (out.format == 2 && out.passes) {
            const double mb = static_cast<double>(out.width) * out.height * 20.0 * 14.0 / (1024.0 * 1024.0);
            ImGui::TextColored(pal.textDim, ICON_LAYERS "  Geçişler render sırasında ~%.0f MB bellek kullanır", mb);
        }
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - 6);
        ImGui::InputTextWithHint("##path", "Resimler/PhotonEngine/render_….png", &out.path);
        ImGui::SameLine(0, 6);
        if (ui::IconButton(ICON_FOLDER_OPEN, "Gözat…")) {
            std::string p = out.path.empty() ? "render.png" : out.path;
            FileDialogFilter f[] = {{"PNG", "*.png"}, {"JPEG", "*.jpg"}, {"OpenEXR", "*.exr"}};
            FileDialogFilter ordered[3] = {f[out.format], f[(out.format + 1) % 3], f[(out.format + 2) % 3]};
            if (showFileDialog(p, FileDialogMode::Save, "Render çıktısı", ordered, 3)) out.path = p;
        }
        ui::Hint("Boş bırakılırsa tarih-saatli bir adla Resimler/PhotonEngine klasörüne kaydedilir.");
    }
    if (!m_s.looks.empty() && ui::Section(ICON_SWATCH_BOOK, "Varyasyonlar", true)) {
        if (ui::BeginProps("lk")) {
            ui::Prop("Toplu render", "Seçili varyasyonları sırayla render eder; her biri ayrı dosyaya "
                                     "(<ad>_<varyasyon>.png). Render ayarları hepsinde aynıdır");
            ui::Toggle("rl", &m_s.renderLooks);
            ui::EndProps();
        }
        ImGui::BeginDisabled(!m_s.renderLooks);
        for (int i = 0; i < static_cast<int>(m_s.looks.size()); ++i) {
            bool on = m_s.lookRenderPick[static_cast<size_t>(i)] != 0;
            ImGui::PushID(i);
            if (ImGui::Checkbox(m_s.looks[static_cast<size_t>(i)].name.c_str(), &on))
                m_s.lookRenderPick[static_cast<size_t>(i)] = on ? 1 : 0;
            ImGui::PopID();
        }
        ImGui::EndDisabled();
        if (m_s.renderLooks) {
            const std::vector<std::string> names = {m_s.looks.front().name};
            const std::string example =
                lookOutputPaths(out.path.empty() ? "render_<tarih>.png" : ui::fileName(out.path), names).front();
            ui::Hint(("Dosyalar: " + example + ", …").c_str());
        }
    }
    if (!m_s.savedCameras.empty() && ui::Section(ICON_IMAGES, "Çekimler", true)) {
        if (ui::BeginProps("shots")) {
            ui::Prop("Toplu render", "Seçili çekimleri sırayla, her birini ayrı dosyaya render eder (<ad>_<çekim>.png). "
                                     "Varyasyonlar da açıksa her varyasyon her çekimde render edilir");
            ui::Toggle("rs", &m_s.renderShots);
            ui::EndProps();
        }
        ImGui::BeginDisabled(!m_s.renderShots);
        for (int i = 0; i < static_cast<int>(m_s.savedCameras.size()); ++i) {
            bool on = m_s.shotRenderPick[static_cast<size_t>(i)] != 0;
            ImGui::PushID(1000 + i);
            if (ImGui::Checkbox(m_s.savedCameras[static_cast<size_t>(i)].name.c_str(), &on)) m_s.shotRenderPick[static_cast<size_t>(i)] = on ? 1 : 0;
            ImGui::PopID();
        }
        ImGui::EndDisabled();
    }
    if (ui::Section(ICON_ORBIT, "Turntable", false)) {
        if (ui::BeginProps("tt")) {
            ui::Prop("Kare sayısı");
            ui::SliderI("##ttf", &out.turntableFrames, 8, 360);
            ui::Prop("Örnek / kare");
            ui::SliderI("##tts", &out.turntableSpp, 4, 512, "%d", ImGuiSliderFlags_Logarithmic);
            ui::EndProps();
        }
        if (ui::GhostButton(ICON_FILM "  Turntable kareleri üret", ImVec2(-FLT_MIN, 0))) startTurntable();
        ui::Hint("Kareler PNG olarak bir klasöre yazılır. Video: ffmpeg -framerate 30 -i frame_%04d.png out.mp4");
    }
    ImGui::EndDisabled();
    ImGui::EndChild();

    ImGui::SameLine(0, 18);

    // ── Sağ sütun: render başlamadan çıktının kadrajı, başlayınca sonuç ──
    {
        const ImVec2 box(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - footer);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p, ImVec2(p.x + box.x, p.y + box.y), ui::col(pal.bg0), 10.0f);
        const float caption = ImGui::GetTextLineHeight() + 14.0f;
        const float aspect = static_cast<float>(out.width) / static_cast<float>(out.height);
        float iw = box.x - 24.0f, ih = iw / aspect;
        if (ih > box.y - 16.0f - caption) {
            ih = box.y - 16.0f - caption;
            iw = ih * aspect;
        }
        const ImVec2 i0(p.x + (box.x - iw) * 0.5f, p.y + (box.y - caption - ih) * 0.5f + 4.0f), i1(i0.x + iw, i0.y + ih);
        const bool result = gPreviewTex && (busy || job.succeeded || job.spp > 0);
        const bool raster = isRasterMode(m_s.viewMode);
        const unsigned int view = raster ? m_rasterTex : m_useGpuViewTex && m_gpuViewTex ? m_gpuViewTex : m_viewTex;
        std::string note;
        if (result) {
            // Bölge render'ının oranı çıktınınkinden farklı olabilir: kendi oranıyla sığdırılır.
            const float maxW = box.x - 24.0f, maxH = box.y - 16.0f - caption;
            const float k = std::min(maxW / static_cast<float>(std::max(1, gPreviewW)), maxH / static_cast<float>(std::max(1, gPreviewH)));
            const ImVec2 half(static_cast<float>(gPreviewW) * k * 0.5f, static_cast<float>(gPreviewH) * k * 0.5f);
            const ImVec2 c((i0.x + i1.x) * 0.5f, (i0.y + i1.y) * 0.5f);
            dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(gPreviewTex)), ImVec2(c.x - half.x, c.y - half.y), ImVec2(c.x + half.x, c.y + half.y));
            note = busy ? "Render sürüyor" : "Son render";
        } else if (view && m_s.viewportPxH > 0) {
            // Dikey görüş açısı ortak: ekrandaki görüntü yanlardan kırpılır ya da yanları boş kalır.
            const float vpAspect = static_cast<float>(m_s.viewportPxW) / static_cast<float>(m_s.viewportPxH);
            const float shown = std::min(1.0f, aspect / vpAspect), fill = std::min(1.0f, vpAspect / aspect);
            const ImVec2 a(i0.x + iw * (1.0f - fill) * 0.5f, i0.y), b(i1.x - iw * (1.0f - fill) * 0.5f, i1.y);
            dl->AddRectFilled(i0, i1, ui::col(pal.bg2));
            dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(view)), a, b, ImVec2(0.5f - shown * 0.5f, raster ? 1.0f : 0.0f),
                         ImVec2(0.5f + shown * 0.5f, raster ? 0.0f : 1.0f));
            note = fill < 0.99f ? "Çıktının kadrajı: boş yanlar da render'a girer" : "Çıktının kadrajı";
            if (!region.empty()) {
                const float k = ih / static_cast<float>(out.height);
                const ImVec2 r0(i0.x + static_cast<float>(region.x) * k, i0.y + static_cast<float>(region.y) * k);
                const ImVec2 r1(r0.x + static_cast<float>(region.w) * k, r0.y + static_cast<float>(region.h) * k);
                const ImU32 dim = IM_COL32(0, 0, 0, 130);
                dl->AddRectFilled(i0, ImVec2(i1.x, r0.y), dim);
                dl->AddRectFilled(ImVec2(i0.x, r1.y), i1, dim);
                dl->AddRectFilled(ImVec2(i0.x, r0.y), ImVec2(r0.x, r1.y), dim);
                dl->AddRectFilled(ImVec2(r1.x, r0.y), ImVec2(i1.x, r1.y), dim);
                dl->AddRect(r0, r1, IM_COL32(255, 255, 255, 235), 0.0f, 0, 1.5f);
                note = "Render edilecek bölge: " + std::to_string(region.w) + " × " + std::to_string(region.h);
            }
        }
        dl->AddRect(i0, i1, ui::col(pal.border));
        char dims[96];
        std::snprintf(dims, sizeof(dims), "%s%s%d × %d", note.c_str(), note.empty() ? "" : "   ·   ", out.width, out.height);
        const ImVec2 ds = ImGui::CalcTextSize(dims);
        dl->AddText(ImVec2(p.x + (box.x - ds.x) * 0.5f, p.y + box.y - caption + 3.0f), ui::col(pal.textDim), dims);
        ImGui::Dummy(box);
    }

    // İlerleme çubuğu + durum.
    std::string status;
    std::string outPath;
    double seconds = 0.0;
    bool succeeded = false;
    {
        std::lock_guard<std::mutex> lk(job.mutex);
        status = job.status;
        outPath = job.outputPath;
        seconds = job.seconds;
        succeeded = job.succeeded;
    }
    float frac = 0.0f;
    char overlay[128] = "";
    if (job.frames > 0) {
        frac = static_cast<float>(job.frame.load()) / static_cast<float>(std::max(1, job.frames.load()));
        std::snprintf(overlay, sizeof(overlay), "Kare %d / %d", job.frame.load(), job.frames.load());
    } else if (job.targetSpp > 0) {
        frac = static_cast<float>(job.spp.load()) / static_cast<float>(std::max(1, job.targetSpp.load()));
        std::snprintf(overlay, sizeof(overlay), "%d / %d örnek", job.spp.load(), job.targetSpp.load());
    }
    if (busy && frac > 0.01f && seconds > 0.5) {
        const double eta = seconds * (1.0 - frac) / frac;
        std::snprintf(overlay + std::strlen(overlay), sizeof(overlay) - std::strlen(overlay), "   •   kalan ~%s",
                      ui::formatDuration(eta).c_str());
    }
    if (batchActive() && !m_s.batch.current.empty()) {
        status = "Görüntü " + std::to_string(m_s.batch.started) + " / " + std::to_string(m_s.batch.total) + ": " + m_s.batch.current +
                 "  •  " + status;
    } else if (!busy && m_s.batch.started > 0 && outPath == m_s.batch.lastOutput) {
        status = batchSummary(m_s.batch) + "  •  " + status; // son iş toplu render'ın sonuncusu
    }
    // ── Alt satır: solda durum ve ilerleme, sağda düğmeler ──
    ImGui::Dummy(ImVec2(0, 2));
    const float bw = 178.0f * m_s.dpiScale, bh = ImGui::GetFrameHeight() + 12.0f;
    const float rowY = ImGui::GetCursorPosY(), rowW = ImGui::GetContentRegionAvail().x, startX = ImGui::GetCursorPosX();
    const bool hasResult = !busy && succeeded && !outPath.empty();
    constexpr const char* kRemote = ICON_BOXES "  Başka bilgisayarda render et…";
    const float remoteW = ImGui::CalcTextSize(kRemote).x + 32.0f;
    const float buttonsW = bw + (busy ? 0.0f : remoteW + 8.0f) + (hasResult ? bw + 8.0f : 0.0f);
    {
        const float leftW = std::max(40.0f, rowW - buttonsW - 20.0f);
        ImGui::BeginGroup();
        if (busy || succeeded) {
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, succeeded && !busy ? pal.success : pal.accent);
            ImGui::PushStyleColor(ImGuiCol_Text, pal.text);
            ImGui::ProgressBar(frac, ImVec2(leftW, 6.0f), "");
            ImGui::PopStyleColor(2);
        } else {
            ImGui::Dummy(ImVec2(leftW, 6.0f));
        }
        std::string line = status.empty() ? "Hazır" : status;
        if (busy && overlay[0]) line = std::string(overlay) + "   ·   " + line;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->PushClipRect(at, ImVec2(at.x + leftW, at.y + ImGui::GetFrameHeight()), true);
        ImGui::TextColored(pal.textDim, "%s", line.c_str());
        ImGui::GetWindowDrawList()->PopClipRect();
        ui::Tooltip(line.c_str());
        ImGui::EndGroup();
    }
    ImGui::SetCursorPos(ImVec2(startX + rowW - buttonsW, rowY));
    if (!busy) {
        if (hasResult) {
            if (ui::GhostButton(ICON_EXTERNAL_LINK "  Klasörde göster", ImVec2(bw, bh))) openInFileBrowser(outPath);
            ImGui::SameLine(0, 8);
        }
        if (ui::GhostButton(kRemote, ImVec2(remoteW, bh))) m_remoteRenderOpen = savePackageAs();
        ui::Tooltip("Sahneyi bütün dosyaları ve bu penceredeki ayarlarla tek dosyaya (.photonpack) kaydeder,\n"
                    "sonra daha güçlü bilgisayarda çalıştırılacak komutu gösterir");
        ImGui::SameLine(0, 8);
        if (batch) {
            char label[64];
            std::snprintf(label, sizeof(label), ICON_PLAY "  %zu görüntü render et", batch);
            if (ui::PrimaryButton(label, ImVec2(bw, bh))) startBatch(pickedLooks, pickedShots);
        } else if (ui::PrimaryButton(ICON_PLAY "  Render başlat", ImVec2(bw, bh))) {
            startFinalRender();
        }
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, pal.danger);
        if (ImGui::Button(ICON_CIRCLE_STOP "  Durdur ve kaydet", ImVec2(bw, bh))) {
            if (batchActive()) cancelBatch();
            else cancelFinalRender();
        }
        ImGui::PopStyleColor();
        ui::Tooltip(batchActive() ? "Şu ankini o ana kadarki örneklerle kaydeder, kalanları render etmez"
                                      : "Şu ana kadarki örneklerle bitirir ve kaydeder");
    }
    drawRemoteRenderPopup();
    ImGui::End();
}

} // namespace photon
