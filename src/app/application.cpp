// application.cpp — Pencere/ImGui kurulumu, ana döngü, kısayollar, sürükle-bırak,
// kütüphane taraması ve otomatik ekran görüntüsü modu.
#include "app/application.h"
#include "ui/theme.h"
#include "ui/icons.h"
#include "ui/file_dialog.h"
#include "ui/widgets.h"
#include "scene/model_import.h"
#include "scene/placement.h"
#include "materials/disney.h"
#include "core/image/image_io.h"
#include "core/platform/path.h"

#include <nlohmann/json.hpp>

#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <ImGuizmo.h>

#include <algorithm>
#include <functional>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unordered_set>
#include <cstdio>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F // Windows gl.h yalnız OpenGL 1.1 tanımlarını içerir
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace photon {

namespace fs = std::filesystem;

namespace {

Application* gApp = nullptr;

void dropCallback(GLFWwindow*, int count, const char** paths) {
    if (!gApp || count <= 0) return;
    std::vector<std::string> v;
    for (int i = 0; i < count; ++i) v.emplace_back(paths[i]); // GLFW yolları UTF-8 verir
    gApp->onDrop(v);
}

// Kullanıcı verisi: %APPDATA%/PhotonEngine (Windows) ya da ~/.photon-engine.
std::string findUserDir() { return pathToUtf8(userDataDir()); }

unsigned int makeCheckerTexture() {
    constexpr int N = 16;
    std::vector<uint8_t> px(N * N * 4);
    for (int y = 0; y < N; ++y)
        for (int x = 0; x < N; ++x) {
            const uint8_t v = ((x / 8 + y / 8) % 2) ? 58 : 44;
            const size_t i = static_cast<size_t>(y * N + x) * 4;
            px[i] = px[i + 1] = px[i + 2] = v;
            px[i + 3] = 255;
        }
    unsigned int tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, N, N, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

bool hasExt(const fs::path& p, std::initializer_list<const char*> exts) {
    std::string e = pathToUtf8(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* x : exts)
        if (e == x) return true;
    return false;
}

} // namespace

Application::Application(LaunchOptions options) : m_opts(std::move(options)) {
    gApp = this;
    m_s.assetsRoot = findAssetsRoot();
    m_s.userDir = findUserDir();
    loadPrefs();
}

// Kullanıcı tercihleri (prefs.json): içe aktarma penceresinin seçimleri ve son kullanılanlar.
// Bozuk ya da eksik dosya sessizce varsayılanlara döner.
void Application::loadPrefs() {
    std::ifstream in(pathFromUtf8(m_s.userDir) / "prefs.json");
    if (!in) return;
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return;
    try {
        if (auto ip = j.find("import"); ip != j.end() && ip->is_object()) {
            AppState::ImportPrefs& p = m_s.importPrefs;
            p.unit = std::clamp(ip->value("unit", p.unit), 0, 4);
            p.zUp = ip->value("zUp", p.zUp);
            p.alembicFps = std::clamp(ip->value("alembicFps", p.alembicFps), 1.0f, 1000.0f);
            p.dontAsk = ip->value("dontAsk", p.dontAsk);
            p.importLights = ip->value("lights", p.importLights);
            p.importCameras = ip->value("cameras", p.importCameras);
            p.cadQuality = std::clamp(ip->value("cadQuality", p.cadQuality), 0, 3);
            p.materialTemplate = ip->value("materialTemplate", p.materialTemplate);
            p.placement = std::clamp(ip->value("placement", p.placement), 0, 2);
        }
        for (const auto& r : j.value("recent", nlohmann::json::array()))
            if (r.is_string()) m_s.recentFiles.push_back(r.get<std::string>());
        for (const auto& f : j.value("favoriteMaterials", nlohmann::json::array()))
            if (f.is_string()) m_s.favoriteMaterials.push_back(f.get<std::string>());
        m_s.output.device = j.value("renderDevice", m_s.output.device);
        m_s.liveLinkEnabled = j.value("liveLink", m_s.liveLinkEnabled);
    } catch (const nlohmann::json::exception&) {
        // yanlış türde alan: o ana kadar okunanlar kalır
    }
}

void Application::savePrefs() {
    const AppState::ImportPrefs& p = m_s.importPrefs;
    nlohmann::json j;
    j["import"] = {{"unit", p.unit}, {"zUp", p.zUp}, {"alembicFps", p.alembicFps}, {"dontAsk", p.dontAsk},
                   {"lights", p.importLights}, {"cameras", p.importCameras}, {"cadQuality", p.cadQuality},
                   {"materialTemplate", p.materialTemplate}, {"placement", p.placement}};
    j["recent"] = m_s.recentFiles;
    j["favoriteMaterials"] = m_s.favoriteMaterials;
    j["renderDevice"] = m_s.output.device; // makineye özgü: projeye değil tercihlere
    j["liveLink"] = m_s.liveLinkEnabled;
    const fs::path file = pathFromUtf8(m_s.userDir) / "prefs.json";
    const fs::path tmp = fs::path(file).concat(".tmp");
    {
        std::ofstream out(tmp);
        if (!out) return;
        out << j.dump(2);
    }
    std::error_code ec;
    fs::rename(tmp, file, ec);
}

void Application::addRecent(const std::string& path) {
    auto& r = m_s.recentFiles;
    r.erase(std::remove(r.begin(), r.end(), path), r.end());
    r.insert(r.begin(), path);
    if (r.size() > 12) r.resize(12);
    savePrefs();
}

Application::~Application() {
    for (AsyncJob& job : m_jobs) job.result.wait(); // yazılmakta olan otomatik kayıt geride kalmasın
    if (m_cleanExit) discardRecovery();
    m_liveLink.stop();
    cancelFinalRender();
    joinFinalRender();
    m_s.viewport.stop();
    m_s.thumbs.stop();
    if (m_window) {
        m_s.thumbs.clearTextures();
        if (m_viewTex) { glDeleteTextures(1, &m_viewTex); m_viewTex = 0; }
        if (m_checkerTex) { glDeleteTextures(1, &m_checkerTex); m_checkerTex = 0; }
        if (m_logoTex) { glDeleteTextures(1, &m_logoTex); m_logoTex = 0; }
        m_raster.release(); // GL bağlamı hâlâ geçerliyken
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        glfwDestroyWindow(m_window);
        m_window = nullptr;
    }
    glfwTerminate();
    gApp = nullptr;
}

void Application::initWindow() {
    if (!glfwInit()) throw std::runtime_error("GLFW başlatılamadı");
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
    if (!m_opts.screenshotPath.empty()) glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
    m_window = glfwCreateWindow(m_opts.windowW, m_opts.windowH, "PhotonEngine", nullptr, nullptr);
    if (!m_window) throw std::runtime_error("OpenGL 3.3 penceresi açılamadı");
    if (m_opts.screenshotPath.empty()) glfwMaximizeWindow(m_window);
    glfwMakeContextCurrent(m_window);
    glfwSwapInterval(1);
    glfwSetDropCallback(m_window, dropCallback);
    float sx = 1.0f, sy = 1.0f;
    glfwGetWindowContentScale(m_window, &sx, &sy);
    m_s.dpiScale = std::max(1.0f, sx);
}

void Application::initImGui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    io.ConfigDockingWithShift = false;
    // Panel yerleşimi kullanıcı klasöründe saklanır (çalışma dizinine dosya yazılmaz).
    static std::string iniPath;
    iniPath = pathToUtf8(pathFromUtf8(m_s.userDir) / "layout_v3.ini");
    io.IniFilename = m_opts.screenshotPath.empty() ? iniPath.c_str() : nullptr;
    ui::loadFonts(m_s.assetsRoot);
    ui::applyTheme(m_s.dpiScale);
    ImGui_ImplGlfw_InitForOpenGL(m_window, true);
    ImGui_ImplOpenGL3_Init("#version 330");
    m_checkerTex = makeCheckerTexture();
    m_rasterOk = m_raster.init();
    m_s.viewport.setGpuTonemap(m_rasterOk && m_raster.canTonemap());
    if (!m_rasterOk) m_s.viewMode = ViewMode::Render;
}

void Application::setStatus(const std::string& msg, bool error) {
    m_s.statusText = msg;
    m_s.statusTimer = error ? 8.0f : 4.0f;
    m_s.statusError = error;
}

void Application::scanEnvironments() {
    m_s.environments.clear();
    const fs::path dir = pathFromUtf8(m_s.assetsRoot) / "environments";
    std::error_code ec;
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(dir, ec)) files.push_back(e.path());
    std::sort(files.begin(), files.end());
    // Aynı HDRI'ın 1k ve 2k sürümleri varsa yalnız en büyüğü listelenir.
    for (const auto& p : files) {
        if (!hasExt(p, {".hdr", ".exr"})) continue;
        std::string stem = pathToUtf8(p.stem());
        std::string base = stem;
        for (const char* suf : {"_1k", "_2k", "_4k"})
            if (base.size() > 3 && base.compare(base.size() - 3, 3, suf) == 0) base = base.substr(0, base.size() - 3);
        auto it = std::find_if(m_s.environments.begin(), m_s.environments.end(),
                               [&](const EnvAsset& a) { return a.id == base; });
        if (it != m_s.environments.end()) {
            if (stem > pathToUtf8(pathFromUtf8(it->path).stem())) it->path = pathToUtf8(p);
            continue;
        }
        EnvAsset a;
        a.id = base;
        std::string name = base;
        std::replace(name.begin(), name.end(), '_', ' ');
        if (!name.empty()) name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
        a.name = name;
        a.path = pathToUtf8(p);
        m_s.environments.push_back(a);
    }
    // Prosedürel gökyüzleri (dosya gerektirmez).
    auto addProcedural = [&](const char* id, const char* name, const Color3f& zenith, const Color3f& horizon) {
        EnvAsset a;
        a.id = id;
        a.name = name;
        a.zenith = zenith;
        a.horizon = horizon;
        m_s.environments.push_back(a);
    };
    addProcedural("proc_studio", "Stüdyo Gri (prosedürel)", Color3f(0.75f, 0.78f, 0.85f), Color3f(0.55f, 0.55f, 0.57f));
    addProcedural("proc_warm", "Sıcak Gün Batımı (prosedürel)", Color3f(0.35f, 0.42f, 0.65f), Color3f(1.0f, 0.62f, 0.38f));
    addProcedural("proc_dark", "Karanlık Stüdyo (prosedürel)", Color3f(0.05f, 0.05f, 0.06f), Color3f(0.12f, 0.12f, 0.13f));
    // Fiziksel gök hazırları (Nishita): güneş yüksekliği, yönü ve pus.
    auto addSky = [&](const char* id, const char* name, float el, float az, float turbidity) {
        EnvAsset a;
        a.id = id;
        a.name = name;
        a.sky = true;
        a.skyParams.sunElevationDeg = el;
        a.skyParams.sunAzimuthDeg = az;
        a.skyParams.turbidity = turbidity;
        a.horizon = Color3f(0.6f, 0.7f, 0.9f);
        m_s.environments.push_back(a);
    };
    addSky("sky_noon", "Öğle güneşi (fiziksel gök)", 62.0f, 60.0f, 2.2f);
    addSky("sky_morning", "Sabah (fiziksel gök)", 18.0f, -30.0f, 2.5f);
    addSky("sky_golden", "Altın saat (fiziksel gök)", 6.0f, 140.0f, 3.0f);
    addSky("sky_sunset", "Gün batımı (fiziksel gök)", 1.0f, 150.0f, 3.5f);
    addSky("sky_hazy", "Puslu gün (fiziksel gök)", 40.0f, 80.0f, 7.0f);
}

void Application::scanFolderAssets() {
    m_s.models.clear();
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(pathFromUtf8(m_s.assetsRoot) / "models", ec))
        if (isSupportedModelFile(pathToUtf8(e.path()))) m_s.models.push_back(pathToUtf8(e.path()));
    std::sort(m_s.models.begin(), m_s.models.end());
    for (const auto& e : fs::directory_iterator(pathFromUtf8(m_s.assetsRoot) / "textures", ec))
        if (hasExt(e.path(), {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".webp"}))
            m_s.textures.push_back(pathToUtf8(e.path()));
}

void Application::loadAssets() {
    m_s.materials.loadFromDirectory(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "materials"));
    // Kullanıcının kaydettiği malzemeler ("Benim" kategorisi).
    MaterialLibrary user;
    if (user.loadFromDirectory(pathToUtf8(pathFromUtf8(m_s.userDir) / "materials"))) {
        for (const auto& p : user.presets()) {
            MaterialPreset copy = p;
            copy.category = "Benim";
            m_s.materials.add(copy);
        }
    }
    m_s.studios = loadStudioPresets(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "studios"));
    loadMaterialTemplates();
    scanEnvironments();
    scanFolderAssets();

    std::string studioHdr;
    for (const auto& e : m_s.environments)
        if (e.id == "studio_small_09") studioHdr = e.path;
    m_s.thumbs.start(pathToUtf8(pathFromUtf8(m_s.userDir) / "thumbs"), studioHdr, &m_s.envCache);
    for (const auto& e : m_s.environments) {
        if (e.sky) m_s.thumbs.requestSky("env:" + e.id, e.skyParams);
        else m_s.thumbs.requestEnvironment("env:" + e.id, e.path, e.zenith, e.horizon);
    }
    for (const auto& p : m_s.materials.presets()) m_s.thumbs.requestMaterial("mat:" + p.id, libraryThumbnailPreset(p));
}

void Application::onDrop(const std::vector<std::string>& paths) {
    for (const auto& p : paths) m_pendingDrops.push_back(p);
}

// Dışarıdan bırakılan dosyalar türüne göre yönlendirilir: model → içe aktar, .mtlx → malzeme
// kütüphanesi (+ seçili parça), HDR/EXR → ortam, .photon → proje, resim → seçili malzemenin taban
// rengi dokusu.
void Application::processDrops() {
    if (m_pendingDrops.empty()) return;
    std::vector<std::string> drops;
    drops.swap(m_pendingDrops);
    // Modeller birlikte içe aktarılır (tek pencere). Viewport'un üstüne bırakıldıysa imlecin
    // altındaki yüzey (zemin ya da bir nesne) hedef nokta olur.
    std::vector<std::string> models;
    for (const auto& p : drops)
        if (isSupportedModelFile(p)) models.push_back(p);
    if (!models.empty()) {
        const ImVec2 mp = ImGui::GetIO().MousePos;
        Vec3f hit;
        const bool overViewport = m_vpSize.x > 0 && m_vpSize.y > 0 && mp.x >= m_vpOrigin.x && mp.y >= m_vpOrigin.y &&
                                  mp.x < m_vpOrigin.x + m_vpSize.x && mp.y < m_vpOrigin.y + m_vpSize.y;
        const bool placed = overViewport && !m_s.graph.empty() &&
                            pickAt((mp.x - m_vpOrigin.x) / m_vpSize.x, (mp.y - m_vpOrigin.y) / m_vpSize.y, &hit);
        requestImport(models, placed ? &hit : nullptr);
    }
    for (const auto& p : drops) {
        const fs::path fp = pathFromUtf8(p);
        if (isSupportedModelFile(p)) {
            continue;
        } else if (isSupportedMaterialFile(p)) {
            importMaterialXFile(p);
        } else if (hasExt(fp, {".hdr", ".exr"})) {
            EnvAsset a;
            a.id = pathToUtf8(fp.stem());
            a.name = a.id;
            a.path = p;
            if (std::none_of(m_s.environments.begin(), m_s.environments.end(), [&](const EnvAsset& e) { return e.path == p; })) {
                m_s.environments.insert(m_s.environments.begin(), a);
                m_s.thumbs.requestEnvironment("env:" + a.id, a.path, a.zenith, a.horizon);
            }
            applyEnvironment(a);
        } else if (hasExt(fp, {".photon", ".photonpack"})) {
            confirmDiscard([this, p] { openProject(p); });
        } else if (hasExt(fp, {".png", ".jpg", ".jpeg", ".tga", ".bmp", ".webp"})) {
            if (std::find(m_s.textures.begin(), m_s.textures.end(), p) == m_s.textures.end()) m_s.textures.push_back(p);
            // Viewport'ta bir parçanın üstüne bırakıldıysa sorulur: etiket mi, taban rengi dokusu mu?
            const ImVec2 mp = ImGui::GetIO().MousePos;
            if (drops.size() == 1 && m_vpSize.x > 0 && m_vpSize.y > 0 && mp.x >= m_vpOrigin.x && mp.y >= m_vpOrigin.y &&
                mp.x < m_vpOrigin.x + m_vpSize.x && mp.y < m_vpOrigin.y + m_vpSize.y &&
                openLabelDrop(p, (mp.x - m_vpOrigin.x) / m_vpSize.x, (mp.y - m_vpOrigin.y) / m_vpSize.y))
                continue;
            SceneNode* n = selectedNode();
            auto d = n ? std::dynamic_pointer_cast<DisneyMaterial>(n->material) : nullptr;
            if (d) {
                applyTextureSlotAsync(n->uid, TextureSlot::Albedo, p);
            } else {
                setStatus("Doku kütüphaneye eklendi. Bir parçaya uygulamak için önce parçayı seçin.");
            }
        } else if (fs::is_directory(fp)) {
            setStatus("Klasör bırakılamaz; dosyaları seçip bırakın", true);
        } else {
            setStatus("Desteklenmeyen dosya: " + ui::fileName(p), true);
        }
    }
}

void Application::handleShortcuts() {
    ImGuiIO& io = ImGui::GetIO();
    const bool ctrl = io.KeyCtrl;
    const bool shift = io.KeyShift;
    auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };

    if (ctrl && pressed(ImGuiKey_K)) {
        m_s.showCommandPalette = !m_s.showCommandPalette;
        return;
    }
    if (m_s.showCommandPalette || io.WantTextInput) return;

    if (ctrl && pressed(ImGuiKey_Z)) { shift ? redo() : undo(); }
    if (ctrl && pressed(ImGuiKey_Y)) redo();
    if (ctrl && pressed(ImGuiKey_S)) { shift ? saveProjectAs() : saveProject(); }
    if (ctrl && pressed(ImGuiKey_O)) { shift ? openProjectDialog() : openModelDialog(); }
    if (ctrl && pressed(ImGuiKey_N)) confirmDiscard([this] { newScene(); });
    if (ctrl && pressed(ImGuiKey_P)) m_s.showRenderDialog = true;
    if (ctrl && pressed(ImGuiKey_E)) exportViewport();
    if (ctrl && pressed(ImGuiKey_D)) duplicateSelection();
    if (ctrl && pressed(ImGuiKey_C)) copyMaterial();
    if (ctrl && pressed(ImGuiKey_V)) pasteMaterial();
    if (ctrl && pressed(ImGuiKey_A)) selectAllNodes();
    if (ctrl && pressed(ImGuiKey_G)) { shift ? ungroupSelection() : groupSelection(); }
    if (ctrl) return;
    if (pressed(ImGuiKey_H)) { io.KeyAlt ? showAllNodes() : toggleSelectionVisibility(); }
    if (io.KeyAlt && pressed(ImGuiKey_T)) m_s.showTimeline = !m_s.showTimeline;
    if (io.KeyAlt) return; // Alt+F4 vb. tek tuş kısayollarını tetiklemesin
    if (m_s.showTimeline && pressed(ImGuiKey_Space) && m_s.activeTrack >= 0) {
        m_s.animPlaying = !m_s.animPlaying;
        const CameraTrack& t = m_s.cameraTracks[static_cast<size_t>(m_s.activeTrack)];
        if (m_s.animPlaying && m_s.animTime >= t.duration()) m_s.animTime = 0.0f;
    }
    if (pressed(ImGuiKey_I)) isolateSelection();
    if (pressed(ImGuiKey_Z)) {
        // Z: görüntü modları arasında kViewModeOrder sırasıyla döngü (GPU yoksa yalnız Render ↔ Kil).
        int pos = 0;
        for (int i = 0; i < kViewModeCount; ++i)
            if (kViewModeOrder[i] == m_s.viewMode) pos = i;
        const int step = shift ? kViewModeCount - 1 : 1;
        do pos = (pos + step) % kViewModeCount;
        while (!m_rasterOk && isRasterMode(kViewModeOrder[pos]));
        setViewMode(kViewModeOrder[pos]);
    }
    if (pressed(ImGuiKey_F2)) beginRename();
    // Tek tuşlu kısayollar yalnız viewport ya da sahne paneli üzerindeyken değil,
    // metin girişi yokken her yerde çalışır (KeyShot gibi).
    if (pressed(ImGuiKey_F)) frameSelection();
    if (pressed(ImGuiKey_A) && shift) frameAll();
    if (pressed(ImGuiKey_Delete) || pressed(ImGuiKey_Backspace)) deleteSelection();
    if (pressed(ImGuiKey_Escape)) {
        if (m_s.pickHighlight || m_s.pickFocus || m_s.pickPivot || m_s.placingLabel >= 0) {
            m_s.pickHighlight = m_s.pickFocus = m_s.pickPivot = false;
            m_s.placingLabel = -1;
        } else {
            clearSelection();
        }
    }
    if (pressed(ImGuiKey_Q)) m_s.gizmoOp = 0;
    if (pressed(ImGuiKey_W)) m_s.gizmoOp = 1;
    if (pressed(ImGuiKey_E)) m_s.gizmoOp = 2;
    if (pressed(ImGuiKey_R)) m_s.gizmoOp = 3;
    if (pressed(ImGuiKey_T)) m_s.camera.turntable = !m_s.camera.turntable;
    if (pressed(ImGuiKey_G)) placeSelectionOnGround();
    if (pressed(ImGuiKey_F1)) m_s.showShortcuts = !m_s.showShortcuts;
    if (pressed(ImGuiKey_F5)) m_s.viewport.restart(false);
    if (pressed(ImGuiKey_1)) applyCameraPreset("front");
    if (pressed(ImGuiKey_2)) applyCameraPreset("side");
    if (pressed(ImGuiKey_3)) applyCameraPreset("top");
    if (pressed(ImGuiKey_4)) applyCameraPreset("three_quarter");
}

void Application::uploadViewportFrame() {
    DisplayFrame f;
    if (!m_s.viewport.fetchFrame(f) || f.width <= 0) {
        // Yeni kare gelmese bile pozlama/ton eğrisi değiştiyse GPU'da anında yeniden ton eşle (F3.5).
        if (m_useGpuViewTex && m_gpuViewTex && m_raster.canTonemap() && !isOcioToneMap(m_s.settings.tmo) &&
            m_s.imager.isIdentity()) {
            const float ev = m_s.settings.displayEV();
            if (m_s.settings.tmo != m_lastGpuTmo || ev != m_lastGpuEv) {
                const unsigned int tex = m_raster.retonemapHdr(m_s.settings.tmo, ev);
                if (tex) {
                    m_gpuViewTex = tex;
                    m_lastGpuTmo = m_s.settings.tmo;
                    m_lastGpuEv = ev;
                }
            }
        }
        return;
    }
    if (!f.hdrRgba.empty() && m_rasterOk && m_raster.canTonemap()) {
        const unsigned int tex = m_raster.tonemapHdr(f.hdrRgba.data(), f.width, f.height, f.tmo, f.exposure);
        if (tex) {
            m_gpuViewTex = tex;
            m_useGpuViewTex = true;
            m_lastGpuTmo = f.tmo;
            m_lastGpuEv = f.exposure;
            m_viewHasAlpha = f.hasAlpha;
            return;
        }
    }
    if (f.rgba.empty()) return;
    m_useGpuViewTex = false;
    if (!m_viewTex) {
        glGenTextures(1, &m_viewTex);
        glBindTexture(GL_TEXTURE_2D, m_viewTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    glBindTexture(GL_TEXTURE_2D, m_viewTex);
    // RGBA (4 bayt/piksel) satırları her zaman 4'e hizalıdır: GL_UNPACK_ALIGNMENT sorunu yok.
    if (f.width != m_viewTexW || f.height != m_viewTexH) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, f.width, f.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, f.rgba.data());
        m_viewTexW = f.width;
        m_viewTexH = f.height;
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f.width, f.height, GL_RGBA, GL_UNSIGNED_BYTE, f.rgba.data());
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    m_viewHasAlpha = f.hasAlpha;
}

bool Application::takeScreenshot(const std::string& path) {
    int w = 0, h = 0;
    glfwGetFramebufferSize(m_window, &w, &h);
    if (w <= 0 || h <= 0) return false;
    std::vector<uint8_t> px(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadBuffer(GL_BACK);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    return saveRGBA8PNG(px.data(), w, h, path, true);
}

// Duman testleri (--screenshot ... --ui surfacedrag | reimport | pivot): etkileşimi kullanıcının
// yaptığı yoldan dener ve sonucu stdout'a "SMOKE ..." satırıyla yazar; ekran görüntüsü adımlar
// bitince alınır. Fare olayları ImGui'ye GLFW arka ucundan SONRA verilir (aynı karede sonuncu geçerli).
void Application::smokeInput() {
    const std::string& ui = m_opts.uiState;
    if ((ui != "surfacedrag" && ui != "reimport" && ui != "pivot") || m_smokeStep >= 100) return;
    ++m_smokeFrames;
    ImGuiIO& io = ImGui::GetIO();
    auto ownUids = [](const SceneNode& root) {
        std::unordered_set<uint64_t> s;
        std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
            s.insert(n.uid);
            for (const auto& c : n.children) walk(*c);
        };
        walk(root);
        return s;
    };
    auto eachMesh = [](SceneNode& root, const std::function<void(SceneNode&)>& fn) {
        std::function<void(SceneNode&)> walk = [&](SceneNode& n) {
            if (n.mesh) fn(n);
            for (auto& c : n.children) walk(*c);
        };
        walk(root);
    };
    auto findTop = [this](const char* name) -> SceneNode* {
        for (auto& c : m_s.graph.root()->children)
            if (c->name == name) return c.get();
        return nullptr;
    };
    // Bir düğümün ekrandaki piksellerinin ortası (viewport [0,1] koordinatı); @p topOnly: yalnız yukarı bakan yüzler.
    auto screenCentroid = [this](const std::unordered_set<uint64_t>& ids, bool topOnly, float& cu, float& cv) {
        float su = 0, sv = 0, n = 0;
        for (int y = 0; y < 90; ++y)
            for (int x = 0; x < 120; ++x) {
                const float u = (x + 0.5f) / 120.0f, v = (y + 0.5f) / 90.0f;
                Vec3f p, nn;
                if (!ids.count(pickAt(u, v, &p, &nn)) || (topOnly && nn.y < 0.9f)) continue;
                su += u, sv += v, n += 1;
            }
        if (n <= 0) return false;
        cu = su / n, cv = sv / n;
        return true;
    };
    auto toScreen = [this](float u, float v) { return ImVec2(m_vpOrigin.x + u * m_vpSize.x, m_vpOrigin.y + v * m_vpSize.y); };

    if (ui == "surfacedrag") {
        SceneNode* ball = findTop("Altın Küre");
        SceneNode* cube = findTop("Küp");
        if (!ball || !cube) { m_smokeStep = 100; return; }
        if (m_smokeStep == 0) {
            if (m_smokeFrames < 10 || !m_s.compiled || !m_jobs.empty() || m_vpSize.x <= 0) return;
            float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
            if (!screenCentroid(ownUids(*ball), false, u0, v0) || !screenCentroid(ownUids(*cube), true, u1, v1)) {
                std::printf("SMOKE surfacedrag FAIL: küre ya da küpün üst yüzü ekranda bulunamadı\n");
                m_smokeStep = 100;
                return;
            }
            m_smokeFrom = toScreen(u0, v0);
            m_smokeTo = toScreen(u1, v1);
            io.AddMousePosEvent(m_smokeFrom.x, m_smokeFrom.y);
            m_smokeStep = 1;
        } else if (m_smokeStep == 1) {
            io.AddMouseButtonEvent(0, true);
            m_smokeStep = 2;
        } else if (m_smokeStep <= 21) {
            // Sürüklemenin başındaki tutma farkı korunur (nesne tutulduğu yerden kayar): kürenin
            // tabanı hedefe gelsin diye imleç hedefin tutma farkı kadar yanına götürülür.
            const float t = static_cast<float>(m_smokeStep - 1) / 20.0f;
            const ImVec2 to(m_smokeTo.x + m_surfaceDrag.grabOffset.x, m_smokeTo.y + m_surfaceDrag.grabOffset.y);
            io.AddMousePosEvent(m_smokeFrom.x + (to.x - m_smokeFrom.x) * t, m_smokeFrom.y + (to.y - m_smokeFrom.y) * t);
            ++m_smokeStep;
        } else if (m_smokeStep == 22) {
            io.AddMouseButtonEvent(0, false);
            m_smokeStep = 23;
        } else if (m_smokeStep == 23) {
            const AABB b = SceneGraph::nodeWorldBounds(*ball), c = SceneGraph::nodeWorldBounds(*cube);
            const Vec3f bc = b.centroid();
            const bool onTop = std::abs(b.pMin.y - c.pMax.y) < 1e-3f * std::max(1.0f, c.pMax.y);
            const bool inside = bc.x > c.pMin.x && bc.x < c.pMax.x && bc.z > c.pMin.z && bc.z < c.pMax.z;
            std::printf("SMOKE surfacedrag %s: küre tabanı y=%.4f, küp üstü y=%.4f, küre merkezi (%.3f, %.3f), küp x[%.3f, %.3f] z[%.3f, %.3f], geri al %s\n",
                        onTop && inside ? "OK" : "FAIL", b.pMin.y, c.pMax.y, bc.x, bc.z, c.pMin.x, c.pMax.x, c.pMin.z, c.pMax.z,
                        m_s.undo.canUndo() ? "var" : "YOK");
            m_smokeStep = 100;
        }
        return;
    }
    if (ui == "pivot") {
        // Küpün üst yüzüne "Modelde seç" ile pivot konur (tıklama gerçek yoldan).
        SceneNode* cube = findTop("Küp");
        if (!cube) { m_smokeStep = 100; return; }
        if (m_smokeStep == 0) {
            if (m_smokeFrames < 10 || !m_s.compiled || !m_jobs.empty() || m_vpSize.x <= 0) return;
            float u = 0.0f, v = 0.0f;
            if (!screenCentroid(ownUids(*cube), true, u, v)) { std::printf("SMOKE pivot FAIL: küp bulunamadı\n"); m_smokeStep = 100; return; }
            selectNode(cube->uid);
            m_s.gizmoOp = 2;
            m_s.pickPivot = true;
            m_smokeTo = toScreen(u, v);
            io.AddMousePosEvent(m_smokeTo.x, m_smokeTo.y);
            m_smokeStep = 1;
        } else if (m_smokeStep == 1) {
            io.AddMouseButtonEvent(0, true);
            m_smokeStep = 2;
        } else if (m_smokeStep == 2) {
            io.AddMouseButtonEvent(0, false);
            m_smokeStep = 3;
        } else if (m_smokeStep < 6) {
            ++m_smokeStep;
        } else {
            const AABB c = SceneGraph::nodeWorldBounds(*cube);
            const Vec3f p = nodePivotWorld(*cube, PivotMode::Center);
            const bool ok = cube->hasPivot && std::abs(p.y - c.pMax.y) < 1e-3f * std::max(1.0f, c.pMax.y) && !m_s.pickPivot;
            std::printf("SMOKE pivot %s: özel pivot %s, dünya (%.3f, %.3f, %.3f), küp üstü y=%.3f\n", ok ? "OK" : "FAIL",
                        cube->hasPivot ? "var" : "yok", p.x, p.y, p.z, c.pMax.y);
            m_smokeStep = 100;
        }
        return;
    }
    // reimport: komut satırındaki model içe aktarılır, parçaya malzeme ve dönüşüm verilir,
    // kaynaktan yenilenir; malzeme ve dönüşüm korunmalı.
    SceneNode* src = nullptr;
    for (auto& c : m_s.graph.root()->children)
        if (!c->sourcePath.empty()) src = c.get();
    if (m_smokeStep == 0) {
        if (m_smokeFrames < 10 || !m_jobs.empty() || !src) {
            if (m_smokeFrames > 600) { std::printf("SMOKE reimport FAIL: kaynaklı model yok\n"); m_smokeStep = 100; }
            return;
        }
        m_smokeMaterial = std::make_shared<DisneyMaterial>(Color3f(0.1f, 0.8f, 0.2f), 0.0f, 0.4f, 0.5f);
        eachMesh(*src, [&](SceneNode& n) { n.material = m_smokeMaterial; });
        src->localTransform = Transform::translate(Vec3f(0.3f, 0.0f, -0.2f)) * Transform::scale(Vec3f(0.002f));
        m_smokeMatrix = src->localTransform.matrix();
        m_smokeUid = src->uid;
        reimportSource(src->uid);
        m_smokeStep = 1;
    } else if (m_smokeStep == 1) {
        if (!m_jobs.empty() || !src || src->uid == m_smokeUid) {
            if (m_smokeFrames > 900) { std::printf("SMOKE reimport FAIL: yenileme tamamlanmadı\n"); m_smokeStep = 100; }
            return;
        }
        size_t parts = 0, kept = 0;
        eachMesh(*src, [&](SceneNode& n) { ++parts; kept += n.material == m_smokeMaterial ? 1 : 0; });
        bool sameXf = true;
        const Mat4f m = src->localTransform.matrix();
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) sameXf = sameXf && std::abs(m(r, c) - m_smokeMatrix(r, c)) < 1e-6f;
        const bool ok = parts > 0 && kept == parts && sameXf && m_s.selUid == src->uid;
        std::printf("SMOKE reimport %s: %zu parça, %zu malzeme korundu, dönüşüm %s, seçim %s\n", ok ? "OK" : "FAIL", parts, kept,
                    sameXf ? "aynı" : "FARKLI", m_s.selUid == src->uid ? "yeni düğümde" : "KAYIP");
        m_smokeStep = 100;
    }
}

void Application::frame(float dt) {
    m_s.fps = m_s.fps * 0.92f + 0.08f * (dt > 0.0f ? 1.0f / dt : 0.0f);
    if (m_s.statusTimer > 0.0f) {
        m_s.statusTimer -= dt;
        if (m_s.statusTimer <= 0.0f) m_s.statusText.clear();
    }
    if (m_s.camera.turntable) m_s.camera.tick(dt);
    tickAnimation(dt);

    m_s.thumbs.uploadReady();
    processDrops();
    processLiveLink();
    pollAsync();
    if (m_s.autoReloadSources && m_jobs.empty() && m_opts.screenshotPath.empty()) {
        m_watchTimer += dt;
        if (m_watchTimer >= 1.0f) {
            m_watchTimer = 0.0f;
            for (const auto& entry : m_fileWatcher.poll(m_s.graph)) reimportSource(entry.nodeUid);
        }
    }
    tickLookBatch();
    tickAutosave(dt);
    compileIfDirty();

    // Kamera ve ekran ayarlarını render thread'ine ilet (değişmediyse etkisiz).
    m_s.viewport.setCamera(cameraParams(), true);
    if (m_s.settings.tmo == ToneMapOperator::Ocio) setOcioView(m_s.settings.ocio); // değişmediyse etkisiz
    m_s.viewport.setDisplay(m_s.settings.tmo, m_s.settings.displayEV());
    m_s.viewport.setImager(m_s.imager);
    m_s.viewport.setSettings(m_s.settings);
    m_s.viewport.setDenoise(m_s.denoise);
    m_s.viewport.setTargetSpp(m_s.previewSpp);
    m_s.viewport.setDevice(m_s.output.device);
    m_s.viewport.setTransparentPreview(m_s.environment.background.mode == Background::Mode::Transparent);
    // GPU modlarında ışın izleyici durur (CPU boşa yanmasın); sahne yine derlenir (seçim ışınları için).
    m_s.viewport.setPaused(m_s.finalJob.active.load() || isRasterMode(m_s.viewMode));
    uploadViewportFrame();

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    if (!m_opts.screenshotPath.empty()) smokeInput(); // duman testleri: gerçek fare olayları (arka uçtan sonra)
    ImGui::NewFrame();
    ImGuizmo::BeginFrame();
    handleShortcuts();
    drawDockspace();
    drawLibrary();
    drawViewport();
    drawSceneTree();
    drawProperties();
    drawRenderDialog();
    drawImportDialog();
    drawMaterialTemplatesWindow();
    drawAboutWindows();
    drawDocumentDialogs();
    drawCommandPalette();
    ImGui::Render();
    renderRasterView();

    int dw = 0, dh = 0;
    glfwGetFramebufferSize(m_window, &dw, &dh);
    glViewport(0, 0, dw, dh);
    const ImVec4 bg = ui::palette().bg0;
    glClearColor(bg.x, bg.y, bg.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

int Application::run() {
    initWindow();
    initImGui();
    loadAssets();
    m_s.viewport.start();
    // Ekran görüntüsü modunda kapalı (testler port açmasın); --ui livelink bunu dener.
    setLiveLink(m_s.liveLinkEnabled && (m_opts.screenshotPath.empty() || m_opts.uiState == "livelink"));

    if (!m_opts.openPath.empty()) {
        if (isSupportedModelFile(m_opts.openPath)) importModel(m_opts.openPath, false);
        else openProject(m_opts.openPath);
    } else if (m_opts.scene == "cornell") {
        loadCornellScene();
    } else if (m_opts.scene == "empty") {
        newScene();
    } else {
        loadSampleScene();
    }
    // Ekran görüntüsü / tanıtım için hazır arayüz durumları (--ui ...).
    const std::string& ui = m_opts.uiState;
    auto selectFirst = [&] {
        for (auto& c : m_s.graph.root()->children)
            if (c->name == "Krom Küre" || c.get() == m_s.graph.root()->children.back().get()) {
                selectNode(c->uid);
                break;
            }
    };
    if (ui == "render") m_s.showRenderDialog = true;
    else if (ui == "palette") m_s.showCommandPalette = true;
    else if (ui == "finalrender") {
        // Son render yolunun uçtan uca denemesi: küçük çıktı geçici klasöre, pencere açık.
        m_s.showRenderDialog = true;
        m_s.output.width = 480;
        m_s.output.height = 270;
        m_s.output.spp = 16;
        m_s.output.format = 0;
        m_s.output.path = pathToUtf8(fs::temp_directory_path() / "photon_final_smoke.png");
        startFinalRender();
    }
    else if (ui == "surfacedrag") {
        // Yüzeye oturarak taşıma duman testi: altın küre seçili, kip açık; sürükleme smokeInput'ta.
        for (auto& c : m_s.graph.root()->children)
            if (c->name == "Altın Küre") selectNode(c->uid);
        m_s.surfaceSnap = true;
        m_s.gizmoOp = 1;
        m_s.rightTab = 0;
    }
    else if (ui == "reimport" || ui == "pivot") m_s.rightTab = 0; // adımlar smokeInput'ta
    else if (ui == "shortcuts") m_s.showShortcuts = true;
    else if (ui == "about") m_s.showAbout = true;
    else if (ui == "multi" || ui == "group") {
        // Krom + cam küre birlikte seçili; "group" ayrıca gruplar (sahne paneli görsel kontrolü).
        for (auto& c : m_s.graph.root()->children)
            if (c->name == "Krom Küre" || c->name == "Cam Küre") toggleNodeSelection(c->uid);
        if (ui == "group") groupSelection();
        m_s.rightTab = 0;
        m_s.gizmoOp = 1;
    }
    else if (ui == "filter") m_s.sceneFilter = "küre";
    else if (ui == "volume") {
        // İlk hacim düğümü seçili, Nesne sekmesinde hacim ayarları (hacim panelinin görsel kontrolü).
        std::function<SceneNode*(SceneNode&)> firstVolume = [&](SceneNode& n) -> SceneNode* {
            if (n.type == SceneNodeType::Volume) return &n;
            for (auto& c : n.children)
                if (SceneNode* v = firstVolume(*c)) return v;
            return nullptr;
        };
        if (SceneNode* v = firstVolume(*m_s.graph.root())) selectNode(v->uid);
        m_s.rightTab = 0;
    }
    else if (ui == "solid") setViewMode(ViewMode::Solid);
    else if (ui == "wire") { setViewMode(ViewMode::Wire); selectFirst(); }
    else if (ui == "normals") setViewMode(ViewMode::Normals);
    else if (ui == "clay") setViewMode(ViewMode::Clay);
    else if (ui == "realtime") setViewMode(ViewMode::Realtime);
    else if (ui == "textured" || ui == "realtime-tex") {
        // Dokulu malzemeler (albedo + normal + pürüzlülük, kutu eşleme) ve gölge yakalayıcı zemin.
        auto assign = [&](const char* node, const char* preset) {
            const MaterialPreset* p = m_s.materials.findById(preset);
            auto set = [](auto&& self, SceneNode& n, const std::shared_ptr<Material>& m) -> void {
                n.material = m;
                for (auto& c : n.children) self(self, *c, m);
            };
            for (auto& c : m_s.graph.root()->children)
                if (p && c->name == node) set(set, *c, MaterialLibrary::createMaterial(*p));
        };
        assign("Kaide", "wood_table");
        assign("Küp", "red_leather");
        assign("Altın Küre", "metal_plate");
        rebuildScene();
        if (ui == "realtime-tex") setViewMode(ViewMode::Realtime);
    }
    else if (ui == "catcher" || ui == "realtime-catcher") {
        // Gölge yakalayıcı zemin + düz beyaz arka plan (ürün fotoğrafı / web görseli).
        m_s.environment.groundShadowOnly = true;
        m_s.environment.background.mode = Background::Mode::Color;
        m_s.environment.background.color = Color3f(0.9f);
        rebuildScene();
        if (ui == "realtime-catcher") setViewMode(ViewMode::Realtime);
    }
    else if (ui == "sun" || ui == "realtime-sun") {
        // Güneşi HDRI'nin içinde olan açık gök: ışın izleyici ile gerçek zamanlı modun gölgeleri.
        for (const auto& st : m_s.studios)
            if (st.id == "outdoor_sun") applyStudio(st);
        if (ui == "realtime-sun") setViewMode(ViewMode::Realtime);
    }
    else if (ui == "overlay") m_s.wireOverlay = true;
    else if (ui == "shapes") {
        for (int k = 0; k < kPrimitiveCount; ++k) addPrimitive(static_cast<PrimitiveKind>(k));
        m_s.leftTab = 3;
        frameAll();
    }
    else if (ui == "lightgizmo") {
        selectLight(0);
        m_s.gizmoOp = 1;
        frameSelection();
    }
    else if (ui == "material") { selectFirst(); m_s.rightTab = 1; }
    else if (ui == "object") { selectFirst(); m_s.rightTab = 0; m_s.gizmoOp = 1; }
    else if (ui == "env") { m_s.rightTab = 2; m_s.leftTab = 1; }
    else if (ui == "light") { selectLight(0); m_s.leftTab = 2; }
    else if (ui == "camera") { m_s.rightTab = 4; m_s.leftTab = 3; }
    else if (ui == "protools") {
        // Işık araçları: Kelvin (halojen), üçler kuralı, 4:5 çıktı kadrajı; parlama yerleştirme
        // sahne derlenince döngüde yapılır (tıklama gibi pickAt üzerinden).
        selectLight(0);
        m_s.leftTab = 2;
        m_s.lights[0].temperatureK = 3200.0f;
        m_s.compositionGuide = 1;
        m_s.showOutputFrame = true;
        m_s.output.width = 1080;
        m_s.output.height = 1350;
    }
    else if (ui == "twopoint") {
        // Mimari çekim: yukarıdan bakan varsayılan kamera → yatay bakış + dikey lens kaydırma.
        m_s.rightTab = 4;
        applyTwoPointPerspective();
        m_s.compositionGuide = 3;
    }
    else if (ui == "image") m_s.rightTab = 5;
    else if (ui == "photo") { // fotoğrafik pozlama: f/8, 1/125 sn, ISO 400 → +2 EV
        m_s.rightTab = 5;
        m_s.settings.photo.enabled = true;
        m_s.settings.photo.iso = 400.0f;
    }
    else if (ui == "ocio") { m_s.rightTab = 5; m_s.settings.tmo = ToneMapOperator::Ocio; } // OCIO görünüm paneli
    else if (ui.rfind("import:", 0) == 0) {
        // İçe aktarma penceresi, bir modelin viewport'a bırakılmış hâli (imleç ortada).
        const Vec3f dropPoint(0.6f, 0.0f, 0.4f);
        requestImport({ui.substr(7)}, &dropPoint);
    }
    else if (ui == "autosave") {
        // Çökme denemesi (scripts/smoke_recovery.ps1): belge değişir, otomatik kayıt hemen düşer.
        addPrimitive(PrimitiveKind::Torus);
        m_autosaveTimer = kAutosaveSeconds;
    }
    else if (ui == "exitprompt") {
        m_s.documentDirty = true;
        confirmDiscard([] {});
    }
    else if (ui == "looks" || ui == "lookbatch") {
        // Üç renk seçeneği: kırmızı (örnek sahne), mavi metalik, krom yerine bakır ve cam küre gizli.
        // "looks" ilkini uygulanmış gösterir; "lookbatch" üçünü küçük çözünürlükte sırayla render eder.
        auto assign = [&](const char* node, const char* preset) {
            const MaterialPreset* p = m_s.materials.findById(preset);
            auto set = [](auto&& self, SceneNode& n, const std::shared_ptr<Material>& m) -> void {
                n.material = m;
                for (auto& c : n.children) self(self, *c, m);
            };
            for (auto& c : m_s.graph.root()->children)
                if (p && c->name == node) set(set, *c, MaterialLibrary::createMaterial(*p));
        };
        auto show = [&](const char* node, bool visible) {
            for (auto& c : m_s.graph.root()->children)
                if (c->name == node) c->visible = visible;
        };
        addLook();
        m_s.looks.back().name = "Kırmızı";
        assign("Küp", "metallic_blue");
        addLook();
        m_s.looks.back().name = "Mavi";
        assign("Küp", "champagne_paint");
        assign("Krom Küre", "copper");
        show("Cam Küre", false);
        addLook();
        m_s.looks.back().name = "Şampanya, camsız";
        applyLookAt(0);
        m_s.rightTab = 6;
        if (ui == "lookbatch") {
            m_s.showRenderDialog = true;
            m_s.renderLooks = true;
            m_s.output.width = 320;
            m_s.output.height = 180;
            m_s.output.spp = 8;
            m_s.output.format = 0;
            m_s.output.path = pathToUtf8(fs::temp_directory_path() / "photon_looks_smoke.png");
            startLookBatch({0, 1, 2});
        }
    }
    else if (ui == "labels" || ui == "labeldrop") {
        // Küpün kameraya bakan yüzüne ve cam kürenin önüne aynı rozet; Malzeme sekmesinde küpün etiketi.
        // "labeldrop": ayrıca küpün üzerine görüntü bırakılmış gibi menü açılır (çalışma döngüsünde).
        const std::string logo = pathToUtf8(fs::temp_directory_path() / "photon_label_smoke.png");
        writeDemoLabelImage(logo);
        compileIfDirty();
        auto firstMesh = [&](const char* name) -> SceneNode* {
            SceneNode* found = nullptr;
            std::function<void(SceneNode&)> walk = [&](SceneNode& n) {
                if (!found && n.material) found = &n;
                for (auto& c : n.children) walk(*c);
            };
            for (auto& c : m_s.graph.root()->children)
                if (c->name == name) walk(*c);
            return found;
        };
        SceneNode* cube = firstMesh("Küp");
        if (SceneNode* glass = firstMesh("Cam Küre")) addLabel(glass->uid, logo);
        if (cube) {
            addLabel(cube->uid, logo);
            selectNode(cube->uid);
        }
        m_s.rightTab = 1;
    }
    else if (ui == "templates" || ui == "templateresult" || ui == "explode" || ui == "explodeanim") {
        // Adlı parçalardan örnek cihaz yeni sahneye aktarılır ve hazır şablon uygulanır. "templates"
        // şablon penceresini de açık gösterir (kurallar, parça sayıları, hedef).
        const fs::path dir = fs::temp_directory_path() / "photon_template_demo";
        std::error_code ec;
        fs::create_directories(dir, ec);
        const std::string obj = pathToUtf8(dir / "cihaz.obj");
        writeDemoAssemblyObj(obj);
        newScene();
        std::string err;
        if (auto node = importModelFile(obj, &err)) {
            const uint64_t uid = node->uid;
            attachImported(obj, std::move(node), false, {}, nullptr, nullptr);
            m_s.camera.phi = 1.2f; // önden üç çeyrek: cam, vidalar ve LED görünsün
            if (const MaterialTemplate* t = findTemplate("varsayilan")) applyTemplateTo(*t, uid);
            if (ui == "templates") {
                openMaterialTemplates(uid);
                for (size_t i = 0; i < m_s.templates.size(); ++i)
                    if (m_s.templates[i].id == "varsayilan") m_s.templatesUi.sel = static_cast<int>(i);
            }
            // "explode": aynı cihaz tam patlatılmış, Nesne → Patlatılmış görünüm açık. "explodeanim": küçük
            // çözünürlükte 4 karelik açılış animasyonu render eder (pencere son kareyi gösterir).
            if (SceneNode* root = ui.rfind("explode", 0) == 0 ? m_s.graph.findByUid(uid) : nullptr) {
                openExplode(uid);
                setExplodeAmount(*root, 1.0f);
                frameSelection();
                if (ui == "explodeanim") {
                    m_s.output.width = 320;
                    m_s.output.height = 180;
                    m_s.output.turntableSpp = 4;
                    m_s.explodeUi.seconds = 0.5f;
                    m_s.explodeUi.fps = 8.0f;
                    startExplodeAnimationRender(uid);
                }
            }
        } else {
            setStatus(err, true);
        }
    }
    // Ekran görüntüsü çalıştırmaları kullanıcının kurtarma dosyasına dokunmaz.
    m_ownsRecovery = m_opts.screenshotPath.empty() || ui == "autosave" || ui == "recovery" || ui == "recovered";
    std::error_code recoveryError;
    m_recoveryPending = m_ownsRecovery && fs::exists(recoveryFile(), recoveryError);
    if (ui == "recovered" && m_recoveryPending) {
        m_recoveryPending = false;
        openProject(pathToUtf8(recoveryFile()), true);
    }
    if (!m_opts.saveProjectPath.empty()) {
        m_s.projectPath = m_opts.saveProjectPath;
        saveProject();
    }

    auto last = std::chrono::steady_clock::now();
    const auto started = last;
    int frames = 0;
    while (!glfwWindowShouldClose(m_window)) {
        glfwPollEvents();
        // Kaydedilmemiş iş varken kapatma isteği: kapanmayı durdur, sor.
        if (glfwWindowShouldClose(m_window) && m_s.documentDirty && !m_quitConfirmed && m_opts.screenshotPath.empty()) {
            glfwSetWindowShouldClose(m_window, GLFW_FALSE);
            confirmDiscard([this] {
                m_quitConfirmed = true;
                glfwSetWindowShouldClose(m_window, GLFW_TRUE);
            });
        }
        // Pencere küçültülmüşse CPU harcama.
        if (glfwGetWindowAttrib(m_window, GLFW_ICONIFIED)) {
            glfwWaitEventsTimeout(0.1);
            continue;
        }
        const auto now = std::chrono::steady_clock::now();
        const float dt = std::chrono::duration<float>(now - last).count();
        last = now;
        frame(dt);
        ++frames;

        if (!m_opts.screenshotPath.empty()) {
            // Çökme benzetimi: otomatik kayıt diske inince süreç temizlik yapmadan ölür.
            std::error_code autosaveError;
            if (m_opts.uiState == "autosave" && !m_autosaveBusy && fs::exists(recoveryFile(), autosaveError)) std::_Exit(3);
            const float elapsed = std::chrono::duration<float>(now - started).count();
            const ViewportStats st = m_s.viewport.stats();
            const bool gpuView = isRasterMode(m_s.viewMode);
            // Animasyon render denemesi (--ui animrender): içe aktarma bitip iz oluşunca küçük
            // çözünürlükte başlar; ekran görüntüsü iş bitince alınır.
            if (m_opts.uiState == "animrender" && !m_animSmokeStarted && m_jobs.empty() && m_s.activeTrack >= 0) {
                m_s.output.width = 160;
                m_s.output.height = 90;
                m_s.output.turntableSpp = 4;
                startAnimationRender();
                m_animSmokeStarted = true;
            }
            if (m_opts.uiState == "protools" && !m_animSmokeStarted && frames > 5 && m_jobs.empty() && m_s.compiled) {
                // Krom kürenin ekrandaki kapladığı alanı bul, sol üst çeyreğine "tıkla".
                const SceneNode* chrome = nullptr;
                for (const auto& c : m_s.graph.root()->children)
                    if (c->name == "Krom Küre") chrome = c.get();
                float su = 0, sv = 0, n = 0, minU = 1, minV = 1;
                for (int y = 0; y < 60 && chrome; ++y)
                    for (int x = 0; x < 80; ++x) {
                        const float u = (x + 0.5f) / 80.0f, v = (y + 0.5f) / 60.0f;
                        if (pickAt(u, v) != chrome->uid) continue;
                        su += u, sv += v, n += 1, minU = std::min(minU, u), minV = std::min(minV, v);
                    }
                if (n > 0) {
                    Vec3f p, nn;
                    const float u = 0.5f * (su / n + minU), v = 0.5f * (sv / n + minV);
                    if (pickAt(u, v, &p, &nn)) placeHighlight(p, nn);
                }
                m_animSmokeStarted = true;
            }
            if (m_opts.uiState == "labeldrop" && !m_animSmokeStarted && frames > 5 && m_s.compiled) {
                // Küpün ekrandaki ortasına görüntü "bırak": parça seçimi ve menü gerçek yoldan geçer.
                const SceneNode* cube = nullptr;
                for (const auto& c : m_s.graph.root()->children)
                    if (c->name == "Küp" && !c->children.empty()) cube = c->children.front().get();
                float su = 0, sv = 0, n = 0;
                for (int y = 0; y < 60 && cube; ++y)
                    for (int x = 0; x < 80; ++x) {
                        const float u = (x + 0.5f) / 80.0f, v = (y + 0.5f) / 60.0f;
                        if (pickAt(u, v) != cube->uid) continue;
                        su += u, sv += v, n += 1;
                    }
                if (n > 0) openLabelDrop(pathToUtf8(fs::temp_directory_path() / "photon_label_smoke.png"), su / n, sv / n);
                m_animSmokeStarted = true;
            }
            const bool waitAnim = m_opts.uiState == "autosave" ||
                                  (m_opts.uiState == "labeldrop" && !m_animSmokeStarted) ||
                                  (m_opts.uiState == "animrender" && !m_animSmokeStarted) ||
                                  (m_opts.uiState == "protools" && !m_animSmokeStarted) ||
                                  ((m_opts.uiState == "surfacedrag" || m_opts.uiState == "reimport" ||
                                    m_opts.uiState == "pivot") && m_smokeStep < 100) ||
                                  (m_opts.uiState == "livelink" && m_liveUpdates < 1); // bir yerinde güncelleme bekle
            const bool ready = frames > 30 && !st.interactive && (gpuView || st.converged || st.spp >= m_opts.screenshotSpp) &&
                               m_jobs.empty() && !m_s.thumbs.busy() && !m_s.finalJob.active.load() &&
                               !lookBatchActive() && !waitAnim;
            if (ready || elapsed > m_opts.screenshotTimeout) {
                takeScreenshot(m_opts.screenshotPath);
                glfwSwapBuffers(m_window);
                break;
            }
        }
        glfwSwapBuffers(m_window);
        std::string title = "PhotonEngine";
        if (!m_s.projectPath.empty()) title += "  —  " + ui::fileName(m_s.projectPath);
        if (m_s.documentDirty) title += " •";
        static std::string lastTitle;
        if (title != lastTitle) {
            glfwSetWindowTitle(m_window, title.c_str());
            lastTitle = title;
        }
    }
    m_cleanExit = true;
    return 0;
}

} // namespace photon

namespace photon {

void Application::runAsync(std::string label, std::function<std::function<void()>()> work) {
    AsyncJob job;
    job.label = std::move(label);
    job.result = std::async(std::launch::async, [work = std::move(work)]() -> std::function<void()> {
        try {
            return work();
        } catch (const std::exception& e) {
            std::string msg = e.what();
            return [msg] { std::fprintf(stderr, "Arka plan işi hatası: %s\n", msg.c_str()); };
        }
    });
    m_jobs.push_back(std::move(job));
}

// Biten işlerin tamamlama fonksiyonlarını UI thread'inde, başlatılma sırasıyla çalıştır.
void Application::pollAsync() {
    while (!m_jobs.empty() &&
           m_jobs.front().result.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        std::function<void()> done = m_jobs.front().result.get();
        m_jobs.erase(m_jobs.begin());
        if (done) done();
    }
}

} // namespace photon
