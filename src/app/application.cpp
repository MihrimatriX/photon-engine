// application.cpp — Pencere/ImGui kurulumu, ana döngü, kısayollar, sürükle-bırak,
// kütüphane taraması ve otomatik ekran görüntüsü modu.
#include "app/application.h"
#include <imgui_internal.h>
#include "app/viewport_math.h"
#include "scene/arrange.h"
#include "ui/theme.h"
#include "ui/icons.h"
#include "ui/file_dialog.h"
#include "ui/widgets.h"
#include "scene/model_import.h"
#include "scene/material_package.h"
#include "scene/placement.h"
#include "materials/disney.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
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
#include <utility>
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

// Yalnız OLE sürükle-bırak hedefi kurulamadıysa gelir (FileDrag).
void dropCallback(GLFWwindow* window, int count, const char** paths) {
    if (!gApp || count <= 0) return;
    std::vector<std::string> v;
    for (int i = 0; i < count; ++i) v.emplace_back(paths[i]); // GLFW yolları UTF-8 verir
    double x = 0.0, y = 0.0;
    glfwGetCursorPos(window, &x, &y);
    gApp->onDrop(v, static_cast<float>(x), static_cast<float>(y));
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

std::string friendlyAssetName(const std::string& stem) {
    static const std::unordered_map<std::string, const char*> kNames = {
        {"brown_photostudio_02", "Loft stüdyo"}, {"kloppenheim_06", "Kapalı gök, kır"}, {"photo_studio_01", "Beyaz fotoğraf stüdyosu"},
        {"studio_small_09", "Softbox stüdyo"}, {"sunflowers_puresky", "Güneşli gökyüzü"},
        {"perfume_bottle", "Parfüm şişesi"}, {"serum_bottle", "Serum şişesi"}, {"cream_jar", "Krem kavanozu"}, {"display_set", "Vitrin dekoru"},
        {"product_stand", "Yuvarlak kaide"}, {"cube", "Küp"}, {"sphere", "Küre"}, {"floor", "Zemin"}, {"sample_box", "Dokulu kutu"}};
    if (const auto it = kNames.find(stem); it != kNames.end()) return it->second;
    std::string name = stem;
    std::replace(name.begin(), name.end(), '_', ' ');
    if (!name.empty()) name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(name[0])));
    return name;
}

Application::Application(LaunchOptions options) : m_opts(std::move(options)) {
    gApp = this;
    m_s.assetsRoot = findAssetsRoot();
    m_s.userDir = findUserDir();
    loadPrefs();
    if (m_opts.theme == "light") ui::setTheme(ui::Theme::Light);
    else if (m_opts.theme == "dark") ui::setTheme(ui::Theme::Dark);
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
        m_s.cardSize = std::clamp(j.value("cardSize", m_s.cardSize), 0, 2);
        m_s.homeAtStart = j.value("homeAtStart", m_s.homeAtStart);
        if (auto w = j.find("window"); w != j.end() && w->is_object())
            m_windowPlacement = {w->value("x", 0), w->value("y", 0), w->value("w", 0), w->value("h", 0), w->value("maximized", true)};
        if (auto s = j.find("studio"); s != j.end() && s->is_object()) {
            m_studio.modelPath = s->value("model", std::string());
            const int shape = s->value("shape", static_cast<int>(PreviewShape::Tester));
            if (shape > static_cast<int>(PreviewShape::Sphere) && shape <= static_cast<int>(PreviewShape::Model) && (shape != static_cast<int>(PreviewShape::Model) || !m_studio.modelPath.empty()))
                m_studio.look.shape = static_cast<PreviewShape>(shape);
        }
        if (j.value("theme", std::string("dark")) == "light") ui::setTheme(ui::Theme::Light);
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
    j["cardSize"] = m_s.cardSize;
    j["homeAtStart"] = m_s.homeAtStart;
    j["studio"] = {{"shape", static_cast<int>(m_studio.look.shape)}, {"model", m_studio.modelPath}};
    if (m_windowPlacement.w > 0)
        j["window"] = {{"x", m_windowPlacement.x}, {"y", m_windowPlacement.y}, {"w", m_windowPlacement.w}, {"h", m_windowPlacement.h},
                       {"maximized", m_windowPlacement.maximized}};
    j["theme"] = (m_themePending ? *m_themePending : ui::theme()) == ui::Theme::Light ? "light" : "dark";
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
    // Ekran kartı hazırlığı ya da süren bir kayıt kapanışı uzatabilir: pencere hemen kaybolsun.
    if (m_window) glfwHideWindow(m_window);
    for (AsyncJob& job : m_jobs) job.result.wait(); // yazılmakta olan otomatik kayıt geride kalmasın
    if (m_cleanExit) discardRecovery();
    m_liveLink.stop();
    cancelFinalRender();
    joinFinalRender();
    m_s.viewport.stop();
    m_studio.preview.stop();
    m_graph.worker.stop();
    m_s.thumbs.stop();
    if (m_window) {
        m_s.thumbs.clearTextures();
        m_studio.preview.clearTexture();
        if (m_graph.atlas) { glDeleteTextures(1, &m_graph.atlas); m_graph.atlas = 0; }
        if (m_viewTex) { glDeleteTextures(1, &m_viewTex); m_viewTex = 0; }
        if (m_checkerTex) { glDeleteTextures(1, &m_checkerTex); m_checkerTex = 0; }
        if (m_logoTex) { glDeleteTextures(1, &m_logoTex); m_logoTex = 0; }
        m_s.savedCameras.clear(); // dokular: GL bağlamı hâlâ geçerliyken
        m_s.snapshots.clear();
        m_styleThumbs.clear();
        m_raster.release();
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        ImGui::DestroyContext();
        m_splashArt.reset();
        for (TexturePtr& t : m_demoArt) t.reset();
        m_fileDrag.detach();
        m_frame.detach();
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
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE); // çerçeve ve içerik hazır olunca gösterilir
    if (!m_opts.screenshotPath.empty()) {
        glfwWindowHint(GLFW_FOCUSED, GLFW_FALSE);
        glfwWindowHint(GLFW_FOCUS_ON_SHOW, GLFW_FALSE);
    }
    m_window = glfwCreateWindow(m_opts.windowW, m_opts.windowH, "PhotonEngine", nullptr, nullptr);
    if (!m_window) throw std::runtime_error("OpenGL 3.3 penceresi açılamadı");
    glfwMakeContextCurrent(m_window);
    glfwSwapInterval(1);
    glfwSetDropCallback(m_window, dropCallback);
    float sx = 1.0f, sy = 1.0f;
    glfwGetWindowContentScale(m_window, &sx, &sy);
    m_s.dpiScale = std::max(1.0f, sx);
    m_frame.attach(m_window, [this] { paint(); });
    glfwSetWindowRefreshCallback(m_window, [](GLFWwindow*) { // boyutlandırılırken görüntü donmasın
        if (gApp) gApp->paint();
    });
    m_frame.setColors(ui::palette().bg0, ui::palette().light);
    m_fileDrag.attach(m_window, {[this](const std::vector<std::string>& paths, float x, float y) { onFileHover(paths, x, y); },
                                 [this] { m_fileHover.active = false; },
                                 [this](const std::vector<std::string>& paths, float x, float y) { onDrop(paths, x, y); }});
}

void Application::paint() {
    if (m_inFrame || m_splashOn || !m_running || !m_opts.screenshotPath.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::chrono::duration<float>(now - m_lastFrame).count();
    m_lastFrame = now;
    frame(dt);
    glfwSwapBuffers(m_window);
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
    iniPath = pathToUtf8(pathFromUtf8(m_s.userDir) / "layout_v4.ini");
    io.IniFilename = m_opts.screenshotPath.empty() ? iniPath.c_str() : nullptr;
    ui::loadFonts(m_s.assetsRoot);
    ui::applyTheme(m_s.dpiScale);
    // Ekran görüntüsü modu gerçek girdi almaz (duman testleri fareyi ve tuşları kendisi verir): o sırada
    // bilgisayarı kullanan kişinin tıklaması ya da imleci sonucu değiştirmesin.
    ImGui_ImplGlfw_InitForOpenGL(m_window, m_opts.screenshotPath.empty());
    ImGui_ImplOpenGL3_Init("#version 330");
}

void Application::initGraphics() {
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
        a.name = friendlyAssetName(base);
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
    addProcedural("proc_studio", "Gri stüdyo", Color3f(0.75f, 0.78f, 0.85f), Color3f(0.55f, 0.55f, 0.57f));
    addProcedural("proc_warm", "Sıcak stüdyo", Color3f(0.35f, 0.42f, 0.65f), Color3f(1.0f, 0.62f, 0.38f));
    addProcedural("proc_dark", "Karanlık stüdyo", Color3f(0.05f, 0.05f, 0.06f), Color3f(0.12f, 0.12f, 0.13f));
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
    addSky("sky_noon", "Öğle güneşi", 62.0f, 60.0f, 2.2f);
    addSky("sky_morning", "Sabah", 18.0f, -30.0f, 2.5f);
    addSky("sky_golden", "Altın saat", 6.0f, 140.0f, 3.0f);
    addSky("sky_sunset", "Gün batımı", 1.0f, 150.0f, 3.5f);
    addSky("sky_hazy", "Puslu gün", 40.0f, 80.0f, 7.0f);
}

void Application::scanFolderAssets() {
    m_s.models.clear();
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(pathFromUtf8(m_s.assetsRoot) / "models", ec))
        if (isSupportedModelFile(pathToUtf8(e.path()))) m_s.models.push_back(pathToUtf8(e.path()));
    std::sort(m_s.models.begin(), m_s.models.end());
    for (const auto& e : fs::directory_iterator(pathFromUtf8(m_s.assetsRoot) / "textures", ec))
        if (isImageFile(pathToUtf8(e.path())))
            m_s.textures.push_back(pathToUtf8(e.path()));
    m_s.textures = collapseUdim(m_s.textures);
}

void Application::loadAssets() {
    m_s.materials.loadFromDirectory(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "materials"));
    // Kullanıcının kaydettiği malzemeler ("Benim malzemelerim").
    MaterialLibrary user;
    if (user.loadFromDirectory(pathToUtf8(pathFromUtf8(m_s.userDir) / "materials"))) {
        for (const auto& p : user.presets()) {
            MaterialPreset copy = p;
            copy.user = true;
            m_s.materials.add(copy);
        }
    }
    m_s.studios = loadStudioPresets(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "studios"));
    loadMaterialTemplates();
    loadImageStyles();
    scanEnvironments();
    scanFolderAssets();
    m_historyOnDisk = m_opts.screenshotPath.empty() || m_opts.uiState == "history";
    loadHistory();

    std::string studioHdr;
    for (const auto& e : m_s.environments)
        if (e.id == "studio_small_09") studioHdr = e.path;
    m_s.thumbs.start(pathToUtf8(pathFromUtf8(m_s.userDir) / "thumbs"), pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "thumbs"), studioHdr,
                     &m_s.envCache);
    for (const auto& e : m_s.environments) {
        if (e.sky) m_s.thumbs.requestSky("env:" + e.id, e.skyParams);
        else m_s.thumbs.requestEnvironment("env:" + e.id, e.path, e.zenith, e.horizon);
    }
    for (const auto& p : m_s.materials.presets()) m_s.thumbs.requestMaterial("mat:" + p.id, libraryThumbnailPreset(p));
}

void Application::onDrop(const std::vector<std::string>& paths, float x, float y) {
    m_dropAt = ImVec2(x, y);
    m_fileHover.active = false;
    m_pendingDrops.insert(m_pendingDrops.end(), paths.begin(), paths.end());
}

// Dışarıdan bırakılan dosyalar türüne ve bırakıldıkları yere göre yönlendirilir: model → içe aktar (atölyede: önizleme
// nesnesi), .mtlx → malzeme kütüphanesi (+ seçili parça), HDR/EXR → ortam, .photon → proje, resim → harita
// (ui_material_maps.cpp): yuvanın üstündeyse oraya, değilse adından bulunan yere.
void Application::processDrops() {
    if (m_pendingDrops.empty()) return;
    std::vector<std::string> drops;
    drops.swap(m_pendingDrops);
    const ImVec2 at = std::exchange(m_dropAt, ImVec2(-FLT_MAX, -FLT_MAX));
    if (m_opts.screenshotPath.empty()) glfwFocusWindow(m_window); // odak Gezgin'de kalmasın
    const float u = m_vpSize.x > 0 ? (at.x - m_vpOrigin.x) / m_vpSize.x : -1.0f, v = m_vpSize.y > 0 ? (at.y - m_vpOrigin.y) / m_vpSize.y : -1.0f;
    const bool studio = overStudio(at), maps = takesMaps(at), overViewport = !studio && u >= 0.0f && v >= 0.0f && u < 1.0f && v < 1.0f;
    // Modeller birlikte içe aktarılır (tek pencere). Viewport'un üstüne bırakıldıysa imlecin
    // altındaki yüzey (zemin ya da bir nesne) hedef nokta olur.
    std::vector<std::string> models;
    for (const auto& p : drops)
        if (isSupportedModelFile(p)) models.push_back(p);
    const bool previewModel = studio && models.size() == 1 && drops.size() == 1 && m_studio.mat && !m_studio.starting;
    if (previewModel) {
        loadPreviewModel(models.front());
    } else if (!models.empty()) {
        Vec3f hit;
        const bool placed = overViewport && !m_s.graph.empty() && pickAt(u, v, &hit);
        requestImport(models, placed ? &hit : nullptr);
    }
    // EXR/HDR hem ortam hem harita olabilir: haritaların yerine bırakıldıysa ya da setin içinde adından tanınıyorsa haritadır.
    auto isMap = [&](const std::string& p, bool inSet) {
        return isImageFile(p) && (!hasExt(pathFromUtf8(p), {".exr", ".hdr"}) || maps || (inSet && textureRoleFromName(p) != TextureRole::Unknown));
    };
    std::vector<std::string> images;
    bool folder = false;
    for (const auto& p : drops) {
        if (fs::is_directory(pathFromUtf8(p))) {
            folder = true;
            for (const std::string& f : imagesInFolder(p))
                if (isMap(f, true)) images.push_back(f);
        } else if (isMap(p, drops.size() > 1)) {
            images.push_back(p);
        }
    }
    if (folder && images.empty()) setStatus("Klasörde harita bulunamadı", true);
    if (!images.empty() && !dropImages(images, at)) {
        if (images.size() > 1) {
            openTextureSets(images); // birden çok malzeme: hangileri kurulsun?
        } else {
            const std::string& p = images.front();
            addTexture(p);
            SceneNode* n = selectedNode();
            // Viewport'ta bir parçanın üstüne bırakıldıysa sorulur: etiket mi, doku mu?
            if (overViewport && openLabelDrop(p, u, v)) {
            } else if (n && std::dynamic_pointer_cast<DisneyMaterial>(n->material)) {
                placeMaps({n->material, n->uid}, images);
            } else {
                setStatus("Doku kütüphaneye eklendi. Bir parçaya uygulamak için önce parçayı seçin.");
            }
        }
    }
    for (const auto& p : drops) {
        const fs::path fp = pathFromUtf8(p);
        if (isSupportedModelFile(p) || fs::is_directory(fp) || std::find(images.begin(), images.end(), p) != images.end()) {
            continue;
        } else if (isMaterialPackage(p)) {
            importMaterialPackageFile(p);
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
    if (m_studio.focused || m_texSets.focused) {
        // Atölyede ve doku seti penceresinde kısayollar sahneye gitmez (Del parçayı silmesin); Ctrl+Z taslağı geri alır.
        if (!m_studio.focused) return;
        if (ctrl && pressed(ImGuiKey_Z)) studioUndo(shift);
        if (ctrl && pressed(ImGuiKey_Y)) studioUndo(true);
        if (ctrl && pressed(ImGuiKey_S) && m_studio.mat && !m_studio.starting) saveStudioMaterial();
        return;
    }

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
    // Çekimler: Ctrl + rakam o sıraya yazar, Shift + rakam oraya geçer (Lumion ve Twinmotion'daki gibi).
    for (int i = 0; i < 9; ++i)
        if ((ctrl || shift) && pressed(static_cast<ImGuiKey>(ImGuiKey_1 + i))) ctrl ? storeShot(i) : recallShot(i);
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
        if (m_s.regionDraw) {
            m_s.regionDraw = m_regionDragging = false;
        } else if (m_s.pickHighlight || m_s.pickFocus || m_s.pickPivot || m_s.placingLabel >= 0) {
            m_s.pickHighlight = m_s.pickFocus = m_s.pickPivot = false;
            m_s.placingLabel = -1;
        } else if (m_s.materialPick || m_s.textureTool || m_s.showArray) {
            m_s.textureTool = m_s.showArray = false;
            m_s.materialPick = 0;
        } else if (m_s.compare.on) {
            m_s.compare.on = false;
        } else {
            clearSelection();
        }
    }
    if (pressed(ImGuiKey_Tab)) togglePanels();
    if (pressed(ImGuiKey_Q)) setTool(0);
    if (pressed(ImGuiKey_W)) setTool(1);
    if (pressed(ImGuiKey_E)) setTool(2);
    if (pressed(ImGuiKey_R)) setTool(3);
    if (pressed(ImGuiKey_T)) m_s.camera.turntable = !m_s.camera.turntable;
    if (pressed(ImGuiKey_G)) placeSelectionOnGround();
    if (pressed(ImGuiKey_S)) {
        m_s.surfaceSnap = !m_s.surfaceSnap;
        if (m_s.surfaceSnap && m_s.gizmoOp > 1) m_s.gizmoOp = 1;
        setStatus(m_s.surfaceSnap ? "Yüzeye oturarak taşıma açık: seçili nesneyi sürükleyin" : "Yüzeye oturarak taşıma kapalı");
    }
    if (pressed(ImGuiKey_M)) m_s.showDimensions = !m_s.showDimensions;
    if (pressed(ImGuiKey_P)) toggleMaterialPicker();
    handleNudgeKeys();
    if (pressed(ImGuiKey_U)) m_s.showUvEditor = !m_s.showUvEditor;
    if (pressed(ImGuiKey_D)) {
        m_s.textureTool = !m_s.textureTool;
        setStatus(m_s.textureTool ? "Doku sürükleme açık: dokuyu parçanın üstünde tutup kaydırın (D ile kapanır)" : "Doku sürükleme kapalı");
    }
    if (pressed(ImGuiKey_F1)) m_s.showShortcuts = !m_s.showShortcuts;
    if (pressed(ImGuiKey_F5)) m_s.viewport.restart(false);
    if (pressed(ImGuiKey_C)) m_s.showShots = !m_s.showShots;
    if (pressed(ImGuiKey_K)) takeSnapshot();
    if (pressed(ImGuiKey_X)) toggleCompare();
    if (pressed(ImGuiKey_B)) toggleRegion();
    if (pressed(ImGuiKey_J)) toggleHistogram();
    if (shift) return; // Shift + rakam: çekimler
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
            if (m_s.settings.tmo != m_lastGpuTmo || ev != m_lastGpuEv || m_s.showClipping != m_lastGpuClip) {
                const unsigned int tex = m_raster.retonemapHdr(m_s.settings.tmo, ev, m_s.showClipping);
                if (tex) {
                    m_gpuViewTex = tex;
                    m_lastGpuTmo = m_s.settings.tmo;
                    m_lastGpuEv = ev;
                    m_lastGpuClip = m_s.showClipping;
                }
            }
        }
        return;
    }
    m_histogram = f.histogram;
    if (!f.hdrRgba.empty() && m_rasterOk && m_raster.canTonemap()) {
        const unsigned int tex = m_raster.tonemapHdr(f.hdrRgba.data(), f.width, f.height, f.tmo, f.exposure, f.showClipping);
        if (tex) {
            m_gpuViewTex = tex;
            m_useGpuViewTex = true;
            m_lastGpuTmo = f.tmo;
            m_lastGpuEv = f.exposure;
            m_lastGpuClip = f.showClipping;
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

void Application::switchTheme(ui::Theme theme) {
    m_themePending = theme; // çizim sürerken değişmez: yarım kalan karede renkler karışmasın
    savePrefs();
}

void Application::togglePanels() {
    const bool show = !m_s.showLibrary && !m_s.showInspector;
    m_s.showLibrary = m_s.showInspector = show;
}

// Taşı, döndür, ölçekle ya da seç'e geçince doku ve malzeme kipleri kapanır: aynı anda tek araç etkindir.
void Application::setTool(int gizmoOp) {
    m_s.gizmoOp = gizmoOp;
    m_s.textureTool = false;
    m_s.materialPick = 0;
}

void Application::frame(float dt) {
    m_inFrame = true;
    if (m_themePending) {
        ui::setTheme(*m_themePending);
        ui::applyTheme(m_s.dpiScale);
        m_frame.setColors(ui::palette().bg0, ui::palette().light);
        m_themePending.reset();
    }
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
    tickFinalSnapshot(); // tickBatch sıradakini başlatmadan önce
    tickBatch();
    tickAutosave(dt);
    compileIfDirty();

    // Kamera ve ekran ayarlarını render thread'ine ilet (değişmediyse etkisiz).
    m_s.viewport.setCamera(cameraParams(), true);
    if (m_s.settings.tmo == ToneMapOperator::Ocio) setOcioView(m_s.settings.ocio); // değişmediyse etkisiz
    m_s.viewport.setDisplay(m_s.settings.tmo, m_s.settings.displayEV());
    m_s.viewport.setImager(m_s.imager);
    if (m_s.lightMixSolo >= static_cast<int>(m_mixChannels.size())) m_s.lightMixSolo = -1;
    m_s.viewport.setLightMix(m_s.lightMix, m_s.lightMix ? lightMixGains(m_mixChannels, m_s.lights, m_s.environment, m_s.lightMixSolo)
                                                        : std::vector<Color3f>{});
    m_s.viewport.setSettings(m_s.settings);
    m_s.viewport.setDenoise(m_s.denoise);
    m_s.viewport.setTargetSpp(m_s.previewSpp);
    m_s.viewport.setRegion(m_s.region);
    m_s.viewport.setInspect(m_s.showHistogram, m_s.showClipping);
    m_s.viewport.setDevice(m_s.output.device);
    m_s.viewport.setTransparentPreview(m_s.environment.background.mode == Background::Mode::Transparent);
    // GPU modlarında ışın izleyici durur (CPU boşa yanmasın); sahne yine derlenir (seçim ışınları için).
    m_s.viewport.setPaused(m_s.finalJob.active.load() || isRasterMode(m_s.viewMode) || studioHoldsViewport());
    uploadViewportFrame();

    ImGui_ImplOpenGL3_NewFrame();
    const int queued = ImGui::GetCurrentContext()->InputEventsQueue.Size;
    ImGui_ImplGlfw_NewFrame();
    if (!m_opts.screenshotPath.empty()) {
        // Pencere odağı alırsa arka uç geri çağırmalar kapalıyken bile her karede gerçek imlecin yerini ekler;
        // o olaylar atılır, yoksa duman testinin sürüklemesi yarıda başka yere sıçrar.
        ImGui::GetCurrentContext()->InputEventsQueue.resize(queued);
        smokeInput();
    }
    ImGui::NewFrame();
    beginMapFrame();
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
    drawMaterialStudio();
    drawTextureSetsWindow();
    drawUnplacedMaps();
    drawDeleteMaterialPrompt();
    drawUvEditor();
    drawShots();
    drawAboutWindows();
    drawHome();
    drawDocumentDialogs();
    drawCommandPalette();
    ui::DrawFloatingShadows();
    if (m_splashFade > 0.0f) {
        const float k = m_splashFade * m_splashFade;
        drawSplashArt(ImGui::GetForegroundDrawList(), ImVec2(0, 0), ImGui::GetIO().DisplaySize, k);
        m_splashFade = std::max(0.0f, m_splashFade - std::min(dt, 0.05f) * 3.0f);
    }
    ImGui::Render();
    renderRasterView();

    int dw = 0, dh = 0;
    glfwGetFramebufferSize(m_window, &dw, &dh);
    glViewport(0, 0, dw, dh);
    const ImVec4 bg = ui::palette().bg0;
    glClearColor(bg.x, bg.y, bg.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    m_inFrame = false;
}

int Application::run() {
    initWindow();
    initImGui();
    beginSplash();
    m_splashShown = glfwGetTime();
    initGraphics();
    splashStep(0.25f, "Malzemeler, ortamlar ve stüdyolar yükleniyor");
    loadAssets();
    splashStep(0.5f, "Işın izleyici hazırlanıyor");
    m_s.viewport.start();
    // Ekran görüntüsü modunda kapalı (testler port açmasın); --ui livelink bunu dener.
    setLiveLink(m_s.liveLinkEnabled && (m_opts.screenshotPath.empty() || m_opts.uiState == "livelink"));

    splashStep(0.7f, m_opts.openPath.empty() ? "Sahne kuruluyor" : ("Açılıyor: " + ui::fileName(m_opts.openPath)).c_str());
    if (!m_opts.openPath.empty()) {
        if (isSupportedModelFile(m_opts.openPath)) importModel(m_opts.openPath, false);
        else openProject(m_opts.openPath);
    } else if (m_opts.scene == "cornell") {
        loadCornellScene();
    } else if (m_opts.scene == "empty") {
        newScene();
    } else if (m_opts.scene == "sample") {
        loadSampleScene();
    } else {
        loadShowcaseScene();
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
    else if (ui == "remoterender") m_s.showRenderDialog = m_remoteRenderOpen = true; // paket kaydedilmiş gibi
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
    else if (ui == "uvedit" || ui == "uvview" || ui == "texdrag" || ui == "uvtile" || ui == "uvhandles") {
        // Doku yerleşimi: küp ahşap (kutu UV), küreler dokulu; UV penceresi / kontrol deseni / sürükleme.
        auto assign = [&](const char* node, const char* preset, float repeat) {
            const MaterialPreset* p = m_s.materials.findById(preset);
            auto set = [&](auto&& self, SceneNode& n) -> void {
                if (n.mesh && p) {
                    n.material = MaterialLibrary::createMaterial(*p);
                    if (auto* d = dynamic_cast<DisneyMaterial*>(n.material.get())) {
                        d->setTextureMapping(DisneyMaterial::TextureMapping::UV);
                        d->setTextureScale(repeat);
                    }
                    if (n.uvProjection.mode == UvProjection::Mode::Original && std::string(node) == "Küp") {
                        UvProjection box;
                        box.mode = UvProjection::Mode::Box;
                        n.setUvProjection(box);
                    }
                }
                for (auto& c : n.children) self(self, *c);
            };
            for (auto& c : m_s.graph.root()->children)
                if (c->name == node) {
                    set(set, *c);
                    if (std::string(node) == "Küp") selectNode(c->uid);
                }
        };
        assign("Altın Küre", "metal_plate", 2.0f);
        assign("Küp", "wood_table", 1.0f);
        m_smokeRepeat = 1.0f;
        rebuildScene();
        m_s.rightTab = 1;
        m_s.showUvEditor = ui == "uvedit" || ui == "uvhandles";
        m_s.textureTool = ui == "texdrag";
        if (ui == "uvview") setViewMode(ViewMode::Uv);
    }
    else if (ui == "array" || ui == "dims") {
        // Dizi penceresi ve önizleme kutuları / ölçü çizgileri.
        for (auto& c : m_s.graph.root()->children)
            if (c->name == (ui == "dims" ? "Küp" : "Altın Küre")) selectNode(c->uid);
        m_s.showArray = ui == "array";
        m_s.showDimensions = ui == "dims";
        m_arraySpec.mode = ArraySpec::Mode::Circle;
        m_arraySpec.count = 9;
        m_s.rightTab = 0;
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
    else if (ui == "home") m_s.showHome = true;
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
    else if (ui == "studio" || ui == "studiomake" || ui == "mapdrop") openMaterialStudio();
    else if (ui == "studioglass") {
        for (const MaterialStarter& m : materialStarters(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "textures")))
            if (m.preset.id == "start_glass") openMaterialStudio(MaterialPreset(m.preset), true);
        m_studio.look.shape = PreviewShape::Ring;
    }
    else if (ui == "minelist") {
        // Kütüphanede "Benim malzemelerim" boşken.
        m_s.materialCategory = "\x01" "mine";
    }
    else if (ui.rfind("previewshape-", 0) == 0) { // görüntü: "previewshape-1" … (PreviewShape)
        if (const MaterialPreset* p = m_s.materials.findById("wood_table")) openMaterialStudio(MaterialPreset(*p), true);
        m_studio.look.shape = static_cast<PreviewShape>(std::clamp(std::atoi(ui.c_str() + 13), 1, 5));
    }
    else if (ui == "previewobj") {
        selectFirst();
        m_studio.look = {}; // önceki denemenin tercihi
        m_studio.modelPath.clear();
        if (const MaterialPreset* p = m_s.materials.findById("red_leather")) openMaterialStudio(MaterialPreset(*p), true);
    }
    else if (ui == "studioedit" || ui == "mappick" || ui == "studiosave" || ui == "studiospec") {
        // Atölye dokulu bir malzemeyle açık; "studiospec" aynı malzeme Specular/Parlaklık iş akışında.
        if (const MaterialPreset* p = m_s.materials.findById(ui == "studiosave" ? "metal_plate" : ui == "studioedit" || ui == "mappick" ? "red_leather" : "wood_table")) openMaterialStudio(MaterialPreset(*p), true);
        if (auto d = std::dynamic_pointer_cast<DisneyMaterial>(m_studio.mat); d && ui == "studiospec") setSpecGlossWorkflow(*d, true);
    }
    else if (ui == "nodegraph") { // duman testi: boş malzemeden grafik kurulur, seçili parçaya uygulanır
        selectFirst();
        openNodeStudio();
    }
    else if (ui == "nodes" || ui == "nodemenus" || ui.rfind("nodes-", 0) == 0) {
        // Düğüm görünümü bir hazır grafikle: "nodes", "nodes-marble", "nodes-red_leather" (malzemenin dokularından).
        const std::string id = ui == "nodes" ? "wornpaint" : ui == "nodemenus" ? "brick" : ui.substr(6);
        for (const MaterialStarter& t : materialGraphTemplates())
            if (t.preset.id == "graph_" + id) openMaterialStudio(MaterialPreset(t.preset), true);
        if (const MaterialPreset* p = m_studio.mat ? nullptr : m_s.materials.findById(id)) {
            openMaterialStudio(MaterialPreset(*p), true);
            setGraphView(true);
        }
        if (const auto d = std::dynamic_pointer_cast<DisneyMaterial>(m_studio.mat); d && d->graph())
            for (const GraphNode& n : d->graph()->nodes)
                if (n.type == "ramp") m_graph.sel = {n.id};
    }
    else if (ui == "texsets" || ui == "texsetmake") {
        openTextureSets(imagesInFolder(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "textures")));
        for (size_t i = 0; i < m_texSets.sets.size(); ++i) m_texSets.pick[i] = m_texSets.sets[i].files.size() > 1 ? 1 : 0;
    }
    else if (ui == "matedit") {
        // Malzeme sekmesi dokulu bir parçayla.
        for (auto& c : m_s.graph.root()->children)
            if (c->name == "Altın Küre")
                if (const MaterialPreset* p = m_s.materials.findById("metal_plate")) {
                    std::function<SceneNode*(SceneNode&)> first = [&](SceneNode& n) -> SceneNode* {
                        if (n.material) return &n;
                        for (auto& k : n.children)
                            if (SceneNode* f = first(*k)) return f;
                        return nullptr;
                    };
                    if (SceneNode* n = first(*c)) {
                        n->material = MaterialLibrary::createMaterial(*p);
                        selectNode(n->uid);
                    }
                }
        rebuildScene();
        m_s.rightTab = 1;
    }
    else if (ui == "matgraph") { // grafikli malzeme sahnedeki parçada: yuvalar "düğümlerden" yazar
        selectFirst();
        std::function<bool(SceneNode&)> put = [&](SceneNode& n) {
            if (n.material) {
                const auto d = std::dynamic_pointer_cast<DisneyMaterial>(MaterialLibrary::createMaterial(materialGraphTemplates().front().preset));
                ensureGraphMaps(*d);
                n.material = d;
                return true;
            }
            for (auto& c : n.children)
                if (put(*c)) return true;
            return false;
        };
        if (selectedNode() && put(*selectedNode())) rebuildScene();
        m_s.rightTab = 1;
    }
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
    else if (ui == "timeline") {
        storeShot(-1);
        m_s.camera.phi += 0.7f;
        storeShot(-1);
        buildTrackFromSavedCameras();
    }
    else if (ui == "import") requestImport({"perfume_bottle.obj"});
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
            startBatch({0, 1, 2}, {});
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
    if (m_opts.screenshotPath.empty() && m_opts.openPath.empty() && !m_recoveryPending) m_s.showHome = m_s.homeAtStart;
    if (ui == "recovered" && m_recoveryPending) {
        m_recoveryPending = false;
        openProject(pathToUtf8(recoveryFile()), true);
    }
    if (!m_opts.saveProjectPath.empty()) {
        m_s.projectPath = m_opts.saveProjectPath;
        saveProject();
    }

    endSplash();
    if (m_opts.uiState == "splash") return 0; // görüntü splashStep'te alındı
    m_running = true;
    m_lastFrame = std::chrono::steady_clock::now();
    const auto started = m_lastFrame;
    int frames = 0;
    bool shot = false; // --screenshot görüntüsü yazıldı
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
        const float dt = std::chrono::duration<float>(now - m_lastFrame).count();
        m_lastFrame = now;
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
                                  (isSmokeUi(m_opts.uiState) && m_smokeStep < 100) ||
                                  (m_opts.uiState == "livelink" && m_liveUpdates < 1); // bir yerinde güncelleme bekle
            const bool studio = studioHoldsViewport(); // viewport durur, beklenen atölyenin önizlemesidir
            const bool ready = frames > 30 && (studio ? m_studio.preview.progress() >= 1.0f && m_studio.shown == m_studio.rev && !m_graph.busy() : gpuView || (!st.interactive && (st.converged || st.spp >= m_opts.screenshotSpp))) &&
                               m_jobs.empty() && !m_s.thumbs.busy() && !m_s.finalJob.active.load() &&
                               !batchActive() && !waitAnim;
            if (ready || elapsed > m_opts.screenshotTimeout) {
                if (!ready)
                    std::printf("Zaman aşımı: %d kare, etkileşim %d, %d örnek, %zu iş, küçük resim %d, son render %d, bekleyen adım %d\n", frames,
                                st.interactive ? 1 : 0, st.spp, m_jobs.size(), m_s.thumbs.busy() ? 1 : 0, m_s.finalJob.active.load() ? 1 : 0,
                                waitAnim ? 1 : 0);
                shot = takeScreenshot(m_opts.screenshotPath);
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
    m_running = false;
    m_cleanExit = true;
    if (!m_opts.screenshotPath.empty() && !shot) {
        std::printf("SMOKE %s FAIL: görüntü alınmadan pencere kapatıldı\n", m_opts.uiState.c_str());
        return 1;
    }
    if (m_opts.screenshotPath.empty() && m_frame.active()) {
        m_windowPlacement = m_frame.placement();
        savePrefs();
    }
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
