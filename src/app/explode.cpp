// explode.cpp — Patlatılmış görünüm: Özellikler → Nesne bölümü ve patlatma animasyonu render'ı.
//
// Hesap scene/explode.*'dadır; burada hedef montaj seçimi, geri al, kaydırıcılar ve kare dizisi var.
// Animasyon render'ı sahnenin (malzemeler dahil) özel bir kopyasıyla kendi iş parçacığında çalışır:
// her karede kopyadaki patlatma miktarı değişir ve render sahnesi yeniden kurulur. Kullanıcı render
// sürerken sahneyi düzenlese bile kareler etkilenmez.
#include "app/application.h"
#include "app/camera_keys.h"
#include "core/image/image_io.h"
#include "core/image/imager.h"
#include "core/platform/path.h"
#include "engine/denoiser.h"
#include "engine/render_session.h"
#include "scene/explode.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#ifdef _WIN32
#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace photon {

namespace fs = std::filesystem;

namespace {

int countParts(const SceneNode& n) {
    int c = (n.type == SceneNodeType::Mesh && n.mesh) || n.type == SceneNodeType::Sphere ? 1 : 0;
    for (const auto& ch : n.children) c += countParts(*ch);
    return c;
}

/// Kare dizisini harici ffmpeg ile MP4 videoya çevirir (kabuk kullanmadan, güvenli argümanlarla, F4.29).
bool encodeFramesWithFfmpeg(const fs::path& dir, float fps, std::string& outVideoPath) {
    const std::string fpsStr = std::to_string(std::max(1, static_cast<int>(std::lround(fps))));
    const std::string inputPattern = pathToUtf8(dir / "frame_%04d.png");
    const std::string outputFile = pathToUtf8(dir / "video.mp4");
    outVideoPath = outputFile;
    const char* argv[] = {"ffmpeg",       "-y",          "-framerate", fpsStr.c_str(), "-i",      inputPattern.c_str(),
                          "-c:v",         "libx264",     "-pix_fmt",   "yuv420p",      outputFile.c_str(),
                          nullptr};
#ifdef _WIN32
    const intptr_t rc = _spawnvp(_P_WAIT, "ffmpeg", argv);
    return rc == 0;
#else
    const pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        execvp("ffmpeg", const_cast<char* const*>(argv));
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return false;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

} // namespace

void Application::setExplodeAmount(SceneNode& root, float amount, bool interactive) {
    root.explode.amount = std::clamp(amount, 0.0f, 1.0f);
    const ExplodeResult r = applyExplode(root);
    m_s.explodeUi.lastUid = root.uid;
    m_s.explodeUi.lastUnits = r.units;
    m_s.explodeUi.lastMoved = r.moved;
    markDocumentChanged(interactive);
}

void Application::openExplode(uint64_t uid) {
    SceneNode* n = m_s.graph.findByUid(uid);
    SceneNode* target = n ? explodeTargetFor(n) : nullptr;
    if (!target) {
        // Seçim yoksa ya da montaj değilse: sahnedeki ilk montaj (çoğunlukla içe aktarılan dosya).
        for (auto& c : m_s.graph.root()->children)
            if ((target = explodeTargetFor(c.get()))) break;
    }
    if (!target) {
        setStatus("Patlatılacak montaj yok: en az iki parçalı bir grup seçin", true);
        return;
    }
    selectNode(target->uid);
    m_s.rightTab = 0;
    m_s.explodeUi.focus = true;
}

void Application::drawExplodeSection(SceneNode& node) {
    SceneNode* target = explodeTargetFor(&node);
    if (!target) return;
    const ui::Palette& pal = ui::palette();
    ExplodeSettings& e = target->explode;
    if (m_s.explodeUi.focus) {
        // Section'ın açık/kapalı durumu: aynı kimlik yığınıyla (PushID(başlık) + "open").
        ImGui::PushID("Patlatılmış görünüm");
        ImGui::GetStateStorage()->SetBool(ImGui::GetID("open"), true);
        ImGui::PopID();
        m_s.explodeUi.focus = false;
    }
    if (!ui::Section(ICON_EXPAND, "Patlatılmış görünüm", e.amount > 0.0f)) return;
    ImGui::PushID(static_cast<int>(target->uid & 0x7fffffff));

    if (target != &node) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.textDim, "Montaj: %s", target->name.c_str());
        ImGui::SameLine();
        if (ui::GhostButton("Seç")) selectNode(target->uid);
        ui::Tooltip("Patlatma bu parçanın montajına uygulanır");
    }

    bool changed = false, interactive = false;
    if (ui::BeginProps("explode", 0.36f)) {
        ui::Prop("Açıklık", "0: birleşik montaj, %100: parçalar tam ayrık. Sürükleyin, render anında güncellenir");
        float pct = e.amount * 100.0f;
        if (ui::SliderF("##amount", &pct, 0.0f, 100.0f, "%%%.0f")) {
            coalescedUndo(ImGui::GetID("##amount"));
            e.amount = pct / 100.0f;
            changed = interactive = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) changed = true; // bırakınca tam kalite

        ui::Prop("Yön", "Merkezden: her parça montajın merkezinden uzaklaşır. Eksen: yalnız o eksen boyunca "
                        "(Y dikey: üst üste dizilen parçalar için)");
        static const char* kDirs[] = {"Merkezden (her yöne)", "X ekseni", "Y ekseni (dikey)", "Z ekseni"};
        int dir = static_cast<int>(e.direction);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##dir", &dir, kDirs, 4)) {
            pushUndo();
            e.direction = static_cast<ExplodeSettings::Direction>(dir);
            changed = true;
        }

        ui::Prop("Hareket eden", "Alt montajlar birlikte: grubun doğrudan çocukları tek parça gibi taşınır. "
                                 "Tüm parçalar: her parça ayrı. Kademeli: her alt montaj kendi içinde de açılır");
        static const char* kLevels[] = {"Alt montajlar birlikte", "Tüm parçalar ayrı", "Kademeli"};
        int level = static_cast<int>(e.level);
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##level", &level, kLevels, 3)) {
            pushUndo();
            e.level = static_cast<ExplodeSettings::Level>(level);
            changed = true;
        }

        ui::Prop("Uzaklık", "Tam açıklıkta parçanın merkeze uzaklığına eklenen kat (1: uzaklık iki katına çıkar)");
        float spread = e.spread;
        if (ui::SliderF("##spread", &spread, 0.1f, 4.0f, "×%.2f", ImGuiSliderFlags_Logarithmic)) {
            coalescedUndo(ImGui::GetID("##spread"));
            e.spread = spread;
            changed = interactive = true;
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;

        ui::Prop("Gövde yerinde", "En büyük parça (gövde) kımıldamaz, diğerleri ondan uzaklaşır");
        bool anchor = e.anchorLargest;
        if (ui::Toggle("##anchor", &anchor)) {
            pushUndo();
            e.anchorLargest = anchor;
            changed = true;
        }
        ui::Prop("Zemin sabit", "Montajın en alt noktası aynı yükseklikte kalır: zemin ve kadraj oynamaz");
        bool ground = e.keepGround;
        if (ui::Toggle("##ground", &ground)) {
            pushUndo();
            e.keepGround = ground;
            changed = true;
        }
        ui::Prop("Kılavuz çizgileri", "Viewport'ta birleşik merkezden patlatılmış konuma kesikli montaj kılavuzu çizer");
        ui::Toggle("##guides", &m_s.explodeUi.showGuides);
        if (target != &node) {
            ui::Prop("Parça adımı", "Kademeli açılış sırası: 0 ilk açılan, 1 sonraki adım, ... (F4.29)");
            int step = node.explodeStep;
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::DragInt("##step", &step, 0.2f, 0, 16)) {
                pushUndo();
                node.explodeStep = std::clamp(step, 0, 16);
                changed = true;
            }
        }
        ui::EndProps();
    }

    const float bw = (ImGui::GetContentRegionAvail().x - 4.0f) * 0.5f;
    if (ui::GhostButton("Birleştir", ImVec2(bw, 0)) && e.amount > 0.0f) {
        pushUndo();
        e.amount = 0.0f;
        changed = true;
    }
    ImGui::SameLine(0, 4);
    if (ui::GhostButton("Tam patlat", ImVec2(bw, 0)) && e.amount < 1.0f) {
        pushUndo();
        e.amount = 1.0f;
        changed = true;
    }
    if (changed) setExplodeAmount(*target, e.amount, interactive);
    if (e.amount > 0.0f && m_s.explodeUi.lastUid == target->uid && m_s.explodeUi.lastUnits > 0)
        ImGui::TextColored(pal.textFaint, "%d birimden %d tanesi hareket ediyor  ·  %d parça", m_s.explodeUi.lastUnits,
                           m_s.explodeUi.lastMoved, countParts(*target));

    // ── Animasyon: açılış / kapanış kare dizisi ──
    ImGui::Spacing();
    ImGui::SeparatorText("Animasyon");
    AppState::ExplodeUi& a = m_s.explodeUi;
    const CameraTrack* track = m_s.activeTrack >= 0 && m_s.activeTrack < static_cast<int>(m_s.cameraTracks.size())
                                   ? &m_s.cameraTracks[static_cast<size_t>(m_s.activeTrack)]
                                   : nullptr;
    if (track && track->keys.size() < 2) track = nullptr;
    if (ui::BeginProps("explodeanim", 0.36f)) {
        ui::Prop("Hareket");
        static const char* kMotion[] = {"Aç", "Kapat", "Aç ve kapat"};
        ui::Segmented("##motion", &a.motion, kMotion, 3);
        ui::Prop("Süre");
        ui::SliderF("##secs", &a.seconds, 0.5f, 20.0f, "%.1f sn");
        ui::Prop("Kare hızı");
        ui::SliderF("##fps", &a.fps, 12.0f, 60.0f, "%.0f fps");
        if (track) {
            ui::Prop("Kamera izi", "Zaman çizelgesindeki kamera animasyonu da aynı anda oynar");
            ui::Toggle("##cam", &a.withCamera);
        }
        ui::Prop("MP4 video", "Kare dizisi tamamlanınca sistemdeki ffmpeg ile otomatik video.mp4 üretir");
        ui::Toggle("##mp4", &a.encodeMp4);
        ui::EndProps();
    }
    const int frames = explodeFrameCount();
    ImGui::BeginDisabled(m_s.finalJob.active.load() || lookBatchActive());
    if (ui::PrimaryButton(ICON_CLAPPERBOARD "  Animasyonu render et", ImVec2(-FLT_MIN, 0)))
        startExplodeAnimationRender(target->uid);
    ImGui::EndDisabled();
    ui::Tooltip("Kare dizisi (PNG) ve isteğe bağlı otomatik ffmpeg MP4 video çıktısı.");
    ImGui::TextColored(pal.textFaint, "%d kare  ·  %d × %d", frames, m_s.output.width, m_s.output.height);
    ImGui::PopID();
}

int Application::explodeFrameCount() const {
    return std::max(2, static_cast<int>(std::lround(m_s.explodeUi.seconds * m_s.explodeUi.fps)));
}

// Kare dizisi: sahnenin özel kopyasında her kare için patlatma miktarı uygulanır, render sahnesi kurulur,
// Final modlu oturumla render edilip PNG yazılır (kamera animasyonuyla aynı yol).
void Application::startExplodeAnimationRender(uint64_t rootUid) {
    FinalRenderJob& job = m_s.finalJob;
    if (job.active || lookBatchActive()) return;
    const SceneNode* target = m_s.graph.findByUid(rootUid);
    if (!target) return;
    joinFinalRender();

    // Özel kopya: geometri paylaşılır (değişmez), malzemeler kopyalanır (UI düzenlemesi yarışmasın).
    auto graph = std::make_shared<SceneGraph>();
    graph->setRoot(SceneGraph::cloneTree(*m_s.graph.root(), true));
    const std::vector<LightDesc> lights = m_s.lights;
    const EnvironmentDesc env = m_s.environment;
    const AppState::ExplodeUi anim = m_s.explodeUi;
    const int frames = explodeFrameCount();
    CameraTrack track;
    const bool withCamera = anim.withCamera && m_s.activeTrack >= 0 &&
                            m_s.activeTrack < static_cast<int>(m_s.cameraTracks.size()) &&
                            m_s.cameraTracks[static_cast<size_t>(m_s.activeTrack)].keys.size() >= 2;
    if (withCamera) track = m_s.cameraTracks[static_cast<size_t>(m_s.activeTrack)];

    fs::path base = m_s.projectPath.empty() ? fs::path(userDataDir()) / "renders" : pathFromUtf8(m_s.projectPath).parent_path();
    std::string name = target->name.empty() ? std::string("montaj") : target->name;
    for (char& c : name)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
    const fs::path dir = base / (name + "_patlatma");
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        setStatus("Çıktı klasörü oluşturulamadı: " + ec.message(), true);
        return;
    }

    RenderSettings rs = m_s.settings;
    rs.width = std::clamp(m_s.output.width, 16, 8192);
    rs.height = std::clamp(m_s.output.height, 16, 8192);
    rs.samplesPerPixel = std::max(1, m_s.output.turntableSpp);
    rs.motionBlur = false; // kareler arası nesne hareketi yok (patlatma kare başına sabit)
    const bool denoise = m_s.output.denoise;
    const std::string deviceId = m_s.output.device;
    const ToneMapOperator tmo = m_s.settings.tmo;
    const float ev = m_s.settings.displayEV();
    const ImagerSettings imager = m_s.imager;
    const OrbitCamera baseCam = m_s.camera;

    job.cancel = false;
    job.spp = 0;
    job.targetSpp = rs.samplesPerPixel;
    job.frame = 0;
    job.frames = frames;
    {
        std::lock_guard<std::mutex> lk(job.mutex);
        job.status = "Patlatma animasyonu render ediliyor…";
        job.outputPath = pathToUtf8(dir);
        job.preview.reset();
        job.succeeded = false;
    }
    m_s.showRenderDialog = true;
    job.active = true;
    job.thread = std::thread([this, graph, lights, env, anim, frames, rootUid, track, withCamera, rs, denoise, deviceId,
                              tmo, ev, imager, baseCam, dir]() {
        FinalRenderJob& j = m_s.finalJob;
        const auto t0 = std::chrono::steady_clock::now();
        try {
            SceneNode* root = graph->findByUid(rootUid);
            if (!root) throw std::runtime_error("montaj bulunamadı");
            std::unique_ptr<RenderDevice> device;
            SessionConfig sc;
            sc.mode = RenderMode::Final;
            sc.targetSpp = rs.samplesPerPixel;
            sc.aovs = denoise;
            Denoiser denoiser;
            const float aspect = static_cast<float>(rs.width) / static_cast<float>(rs.height);
            for (int i = 0; i < frames && !j.cancel; ++i) {
                root->explode.amount = explodeAnimationAmount(i, frames, anim.motion);
                applyExplode(*root);
                auto scene = buildRenderScene(*graph, lights, env, m_s.envCache, false, false);
                if (!device) {
                    std::string deviceError;
                    device = createDevice(deviceForScene(deviceId, scene.get()), &deviceError);
                    if (!device) throw std::runtime_error(deviceError);
                }
                device->setScene(scene);
                RenderSession session(*device);
                const float t = static_cast<float>(i) / std::max(1.0f, anim.fps);
                const OrbitCamera cam = withCamera ? orbitFromKey(track.evaluate(t), baseCam) : baseCam;
                RenderSettings frameRs = rs;
                frameRs.frameSeed = static_cast<uint32_t>(i); // kare başına ayrı gürültü deseni (F5.16)
                session.begin(makeCamera(cameraParamsFor(cam), aspect), frameRs, sc);
                while (session.advance(&j.cancel)) {
                }
                if (j.cancel) break;
                Image img = denoise ? session.resolveDenoised(denoiser, Denoiser::Quality::High) : session.resolve();
                applyImager(img, imager, ev);
                char fname[32];
                std::snprintf(fname, sizeof(fname), "frame_%04d.png", i);
                if (!saveImagePNG(img, pathToUtf8(dir / fname), tmo, ev))
                    throw std::runtime_error(std::string("Kare yazılamadı: ") + fname);
                j.frame = i + 1;
                auto prev = std::make_shared<Image>(std::move(img));
                std::lock_guard<std::mutex> lk(j.mutex);
                j.preview = prev;
                j.previewNew = true;
                j.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
            std::string videoMsg;
            if (!j.cancel && anim.encodeMp4) {
                std::string mp4Path;
                if (encodeFramesWithFfmpeg(dir, anim.fps, mp4Path)) {
                    videoMsg = " + video.mp4";
                } else {
                    videoMsg = " (ffmpeg bulunamadı veya MP4 kodlanamadı)";
                }
            }
            std::lock_guard<std::mutex> lk(j.mutex);
            j.succeeded = !j.cancel;
            j.status = j.cancel ? "Patlatma animasyonu durduruldu (" + std::to_string(j.frame.load()) + " kare)"
                                : "Patlatma animasyonu tamamlandı: " + std::to_string(frames) + " kare (" +
                                      std::to_string(static_cast<int>(std::lround(anim.fps))) + " fps)" + videoMsg;
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> lk(j.mutex);
            j.status = std::string("Hata: ") + e.what();
        }
        j.active = false;
    });
}

} // namespace photon
