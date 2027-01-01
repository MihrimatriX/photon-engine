// scene_ops.cpp — Belge üzerindeki tüm işlemler: sahne derleme, geri al/yinele,
// seçim, model içe aktarma, malzeme/ortam/stüdyo uygulama, ışıklar, kamera,
// proje kaydetme/açma ve viewport görüntüsünü dışa aktarma.
#include "app/application.h"
#include "scene/placement.h"
#include "scene/package.h"
#include "scene/project_camera.h"
#include "scene/model_import.h"
#include "scene/project_io.h"
#include "scene/cornell_box.h"
#include "volumes/vdb_file.h"
#include "materials/disney.h"
#include "materials/dielectric.h"
#include "ui/file_dialog.h"
#include "ui/widgets.h"
#include "core/image/image_io.h"
#include "core/math/constants.h"
#include "core/platform/path.h"

#include <optional>
#include <cctype>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <unordered_map>
#include <utility>

namespace photon {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

constexpr uint64_t kGroundUid = kGroundNodeUid;

void reassignUids(SceneNode& n) {
    n.uid = allocateNodeUid();
    for (auto& c : n.children) reassignUids(*c);
}

void forEachMesh(SceneNode& n, const std::function<void(SceneNode&)>& fn) {
    if (n.type == SceneNodeType::Mesh || n.type == SceneNodeType::Sphere) fn(n);
    for (auto& c : n.children) forEachMesh(*c, fn);
}

/// @p mat'ı @p node altındaki her parçaya atar ama parçanın etiketleri (logo, ürün etiketi) korunur:
/// etiketli eski malzeme başına @p mat'ın bir kopyası o etiketlerle kurulur. Malzeme denerken logo
/// kaybolmasın diye kütüphaneden bırakma ve yapıştırma bunu kullanır. Atanan parça sayısını döner.
int assignKeepingLabels(SceneNode& node, const std::shared_ptr<Material>& mat) {
    std::unordered_map<const Material*, std::shared_ptr<Material>> byOld;
    int count = 0;
    forEachMesh(node, [&](SceneNode& n) {
        ++count;
        const Material* old = n.material.get();
        if (!old || !old->hasLabels() || old == mat.get()) {
            n.material = mat;
            return;
        }
        std::shared_ptr<Material>& m = byOld[old];
        if (!m) {
            m = cloneMaterial(*mat);
            if (m) m->labels() = old->labels();
            else m = mat;
        }
        n.material = m;
    });
    return count;
}

} // namespace

// ── Derleme ──────────────────────────────────────────────────────────────

void Application::rebuildScene(bool interactive) {
    m_s.sceneDirty = true;
    m_s.sceneDirtyInteractive = m_s.sceneDirtyInteractive || interactive;
    touchDocument();
}

void Application::updateEnvironmentFast(bool interactive) {
    m_s.documentDirty = true;
    touchDocument();
    if (!m_s.compiled || m_s.sceneDirty) {
        rebuildScene(interactive);
        return;
    }
    EnvironmentDesc env = m_s.environment;
    if (m_s.lightMix) {
        // Karışımda ortam ayrı bir kanaldır: sahne kazançsız kurulur; kanal yeni doğduysa ya da kalktıysa
        // grupların sırası değişir.
        const bool hasChannel = !m_mixChannels.empty() && m_mixChannels.front().environment;
        if (hasChannel != (env.intensity > 0.0f)) {
            rebuildScene(interactive);
            return;
        }
        env.mixGain = 1.0f;
    }
    auto newEnv = buildEnvironment(env, m_s.envCache);
    const Background bg = m_s.environment.background;
    m_s.viewport.edit([&] {
        m_s.compiled->updateEnvironment(newEnv);
        m_s.compiled->setBackground(bg);
    }, interactive, SceneUpdateKind::Lights);
}

// Belgeden yeni, değişmez bir render sahnesi kurar ve viewport'a verir. Eski
// sahne render thread'i işini bitirene kadar shared_ptr ile yaşamaya devam eder.
// Kil yalnız viewport içindir: son render (isolate) her zaman gerçek malzemelerle.
std::shared_ptr<Scene> Application::buildScene(bool isolate) {
    const bool clay = !isolate && m_s.viewMode == ViewMode::Clay;
    if (!isolate && m_s.lightMix) {
        const LightMixScene mix = lightMixScene(m_s.lights, m_s.environment);
        m_mixChannels = lightMixChannels(m_s.lights, m_s.environment);
        return buildRenderScene(m_s.graph, mix.lights, mix.environment, m_s.envCache, false, clay, false, 0.0f, 0.0f,
                                mix.groups);
    }
    return buildRenderScene(m_s.graph, m_s.lights, m_s.environment, m_s.envCache, isolate, clay);
}

void Application::setLightMix(bool on) {
    if (on == m_s.lightMix) return;
    m_s.lightMix = on;
    m_s.lightMixSolo = -1;
    m_mixChannels.clear();
    m_s.documentDirty = true;
    rebuildScene();
}

void Application::setViewMode(ViewMode mode) {
    if (isRasterMode(mode) && !m_rasterOk) {
        setStatus("GPU görüntü modları bu ekran kartında kullanılamıyor", true);
        return;
    }
    const bool clayChanged = (mode == ViewMode::Clay) != (m_s.viewMode == ViewMode::Clay);
    m_s.viewMode = mode;
    if (clayChanged) rebuildScene();
    setStatus(std::string("Görüntü: ") + viewModeName(mode));
}

void Application::addPrimitive(PrimitiveKind kind, const Vec3f* at) {
    pushUndo();
    auto node = std::make_unique<SceneNode>(primitiveName(kind), SceneNodeType::Mesh);
    node->mesh = makePrimitiveMesh(kind);
    if (const MaterialPreset* p = m_s.materials.findById("matte_white_plastic"))
        node->material = MaterialLibrary::createMaterial(*p);
    else
        node->material = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.5f, 0.5f);
    // Boyut: sahnedeki nesnelerin TİPİK boyu (en üst seviye nesnelerin en büyük
    // kenarlarının ortancası). Sahnenin toplam boyuna bağlansaydı her yeni şekil
    // sahneyi büyütür, bir sonraki daha büyük gelirdi. Boş sahnede 1 birim.
    // Konum: bırakılan nokta ya da sahnenin sağında, zemin hizasında.
    const AABB box = m_s.graph.worldBounds();
    const bool empty = box.pMin.x > box.pMax.x;
    std::vector<float> sizes;
    for (const auto& c : m_s.graph.root()->children) {
        const AABB b = SceneGraph::nodeWorldBounds(*c);
        if (b.pMin.x <= b.pMax.x) sizes.push_back(std::max({b.pMax.x - b.pMin.x, b.pMax.y - b.pMin.y, b.pMax.z - b.pMin.z}));
    }
    float size = 1.0f;
    if (!sizes.empty()) {
        std::nth_element(sizes.begin(), sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2), sizes.end());
        size = std::max(1e-3f, sizes[sizes.size() / 2]);
    }
    Vec3f pos;
    if (at) pos = *at;
    else if (empty) pos = Vec3f(0.0f);
    else pos = Vec3f(box.pMax.x + size * 0.75f, box.pMin.y, (box.pMin.z + box.pMax.z) * 0.5f);
    node->localTransform = Transform::translate(pos) * Transform::scale(Vec3f(size));
    const uint64_t uid = node->uid;
    const std::string name = node->name;
    m_s.graph.root()->addChild(std::move(node));
    selectNode(uid);
    m_s.rightTab = 0;
    m_s.gizmoOp = 1; // hemen yerleştirilebilsin
    markDocumentChanged();
    setStatus("Eklendi: " + name + " (W ile taşıyın)");
}

void Application::compileIfDirty() {
    if (!m_s.sceneDirty) return;
    const bool interactive = m_s.sceneDirtyInteractive;
    m_s.sceneDirty = false;
    m_s.sceneDirtyInteractive = false;
    auto scene = buildScene(false);
    m_s.compiled = scene;
    m_s.viewport.setScene(scene, interactive);
    // Sahne uyarıları (atlanan sıfır ölçekli nesne, üst üste binen yayıcılar): değiştiğinde bir kez.
    std::string warning;
    for (const std::string& w : scene->warnings()) warning += (warning.empty() ? "" : " ") + w;
    if (warning != m_lastSceneWarning) {
        m_lastSceneWarning = warning;
        if (!warning.empty()) setStatus(warning, true);
    }
}

void Application::markDocumentChanged(bool interactive) {
    m_s.documentDirty = true;
    rebuildScene(interactive);
}

// ── Geri al ──────────────────────────────────────────────────────────────

void Application::pushUndo() {
    DocSnapshot s;
    s.root = SceneGraph::cloneTree(*m_s.graph.root(), true);
    s.lights = m_s.lights;
    s.environment = m_s.environment;
    m_s.undo.push(std::move(s));
    m_s.documentDirty = true;
}

void Application::undo() {
    clearMaterialPreview();
    DocSnapshot cur;
    cur.root = SceneGraph::cloneTree(*m_s.graph.root(), false);
    cur.lights = m_s.lights;
    cur.environment = m_s.environment;
    if (!m_s.undo.undo(cur)) {
        setStatus("Geri alınacak işlem yok");
        return;
    }
    m_s.graph.setRoot(std::move(cur.root));
    m_s.lights = std::move(cur.lights);
    m_s.environment = std::move(cur.environment);
    pruneSelection();
    markDocumentChanged();
    setStatus("Geri alındı");
}

void Application::redo() {
    clearMaterialPreview();
    DocSnapshot cur;
    cur.root = SceneGraph::cloneTree(*m_s.graph.root(), false);
    cur.lights = m_s.lights;
    cur.environment = m_s.environment;
    if (!m_s.undo.redo(cur)) {
        setStatus("Yinelenecek işlem yok");
        return;
    }
    m_s.graph.setRoot(std::move(cur.root));
    m_s.lights = std::move(cur.lights);
    m_s.environment = std::move(cur.environment);
    pruneSelection();
    markDocumentChanged();
    setStatus("Yinelendi");
}

// ── Seçim ────────────────────────────────────────────────────────────────

SceneNode* Application::selectedNode() {
    return m_s.selKind == SelectionKind::Node ? m_s.graph.findByUid(m_s.selUid) : nullptr;
}

std::vector<SceneNode*> Application::selectedNodes() {
    std::vector<SceneNode*> v;
    if (m_s.selKind != SelectionKind::Node) return v;
    for (uint64_t uid : m_s.selNodes)
        if (SceneNode* n = m_s.graph.findByUid(uid)) v.push_back(n);
    return m_s.graph.topmost(v);
}

bool Application::isNodeSelected(uint64_t uid) const {
    return m_s.selKind == SelectionKind::Node &&
           std::find(m_s.selNodes.begin(), m_s.selNodes.end(), uid) != m_s.selNodes.end();
}

void Application::selectNode(uint64_t uid) {
    if (uid == kGroundUid) {
        clearSelection();
        m_s.selKind = SelectionKind::Ground;
        m_s.rightTab = 2; // Ortam sekmesi zemin ayarlarını gösterir
        return;
    }
    if (!uid || !m_s.graph.findByUid(uid)) {
        clearSelection();
        return;
    }
    m_s.selKind = SelectionKind::Node;
    m_s.selUid = uid;
    m_s.selNodes = {uid};
    m_s.selAnchor = uid;
    m_s.selLight = -1;
    if (m_s.rightTab != 0 && m_s.rightTab != 1) m_s.rightTab = 1; // Malzeme
}

void Application::toggleNodeSelection(uint64_t uid) {
    if (!m_s.graph.findByUid(uid)) return;
    if (m_s.selKind != SelectionKind::Node) {
        selectNode(uid);
        return;
    }
    auto it = std::find(m_s.selNodes.begin(), m_s.selNodes.end(), uid);
    if (it != m_s.selNodes.end()) {
        m_s.selNodes.erase(it);
        if (m_s.selNodes.empty()) {
            clearSelection();
            return;
        }
        if (m_s.selUid == uid) m_s.selUid = m_s.selNodes.back();
    } else {
        m_s.selNodes.push_back(uid);
        m_s.selUid = uid;
    }
    m_s.selAnchor = uid;
}

void Application::selectNodeRange(uint64_t uid) {
    const auto& order = m_s.treeOrder;
    const auto a = std::find(order.begin(), order.end(), m_s.selAnchor);
    const auto b = std::find(order.begin(), order.end(), uid);
    if (m_s.selKind != SelectionKind::Node || a == order.end() || b == order.end()) {
        selectNode(uid);
        return;
    }
    const uint64_t anchor = m_s.selAnchor;
    m_s.selNodes.assign(std::min(a, b), std::max(a, b) + 1);
    m_s.selUid = uid;
    m_s.selAnchor = anchor; // çapa sabit: Shift ile aralık genişletilip daraltılabilir
}

void Application::selectAllNodes() {
    if (m_s.graph.empty()) return;
    m_s.selKind = SelectionKind::Node;
    m_s.selNodes.clear();
    for (const auto& c : m_s.graph.root()->children) m_s.selNodes.push_back(c->uid);
    m_s.selUid = m_s.selNodes.back();
    m_s.selAnchor = m_s.selNodes.front();
    m_s.selLight = -1;
}

void Application::selectLight(int index) {
    if (index < 0 || index >= static_cast<int>(m_s.lights.size())) {
        clearSelection();
        return;
    }
    clearSelection();
    m_s.selKind = SelectionKind::Light;
    m_s.selLight = index;
    m_s.rightTab = 3; // Işıklar
}

void Application::clearSelection() {
    m_s.selKind = SelectionKind::None;
    m_s.selUid = 0;
    m_s.selNodes.clear();
    m_s.selLight = -1;
}

void Application::pruneSelection() {
    if (m_s.selKind == SelectionKind::Node) {
        std::erase_if(m_s.selNodes, [&](uint64_t u) { return !m_s.graph.findByUid(u); });
        if (m_s.selNodes.empty()) clearSelection();
        else if (!m_s.graph.findByUid(m_s.selUid)) m_s.selUid = m_s.selNodes.back();
    } else if (m_s.selKind == SelectionKind::Light && m_s.selLight >= static_cast<int>(m_s.lights.size())) {
        clearSelection();
    }
    if (m_s.renamingUid && !m_s.graph.findByUid(m_s.renamingUid)) m_s.renamingUid = 0;
    if (m_s.renamingLight >= static_cast<int>(m_s.lights.size())) m_s.renamingLight = -1;
}

// ── Sahneler ─────────────────────────────────────────────────────────────

void Application::newScene() {
    m_s.graph.clear();
    m_s.lights.clear();
    m_s.lightMix = false;
    m_s.lightMixSolo = -1;
    m_s.environment = EnvironmentDesc{};
    for (const auto& e : m_s.environments)
        if (e.id == "studio_small_09") m_s.environment.hdrPath = e.path;
    m_s.undo.clear();
    m_s.projectPath.clear();
    m_s.savedCameras.clear();
    m_s.activeShot = -1;
    resetLooks({});
    m_s.cameraTracks.clear();
    m_s.activeTrack = -1;
    m_s.animTime = 0.0f;
    m_s.animPlaying = false;
    m_s.showTimeline = false;
    m_s.documentDirty = false;
    clearSelection();
    m_s.camera = OrbitCamera{};
    m_s.settings.exposure = 0.0f;
    m_s.settings.caustics = true;
    m_s.settings.photo = PhotoExposure{};
    markDocumentChanged();
    m_s.documentDirty = false;
}

// Ürün vitrini: siyah lake kaide, krom küre, cam küre, araç boyalı küp, altın küçük küre.
void Application::loadSampleScene() {
    newScene();
    const fs::path models = pathFromUtf8(m_s.assetsRoot) / "models";
    auto place = [&](const char* file, const char* name, const Transform& xf, const char* presetId) -> SceneNode* {
        std::string err;
        auto node = importModelFile(pathToUtf8(models / file), &err);
        if (!node) return nullptr;
        node->name = name;
        node->localTransform = xf;
        if (const MaterialPreset* p = m_s.materials.findById(presetId)) {
            auto mat = MaterialLibrary::createMaterial(*p);
            forEachMesh(*node, [&](SceneNode& n) { n.material = mat; });
        }
        return m_s.graph.root()->addChild(std::move(node));
    };
    place("product_stand.obj", "Kaide", Transform{}, "piano_black");
    place("sphere.obj", "Krom Küre", Transform::translate(Vec3f(0.0f, 0.95f, 0.0f)), "chrome");
    place("sphere.obj", "Cam Küre",
          Transform::translate(Vec3f(1.25f, 0.42f, 0.35f)) * Transform::scale(Vec3f(0.84f)), "clear_glass");
    place("cube.obj", "Küp",
          Transform::translate(Vec3f(-1.3f, 0.0f, 0.1f)) * Transform::rotateY(0.45f) * Transform::scale(Vec3f(0.78f)),
          "red_car_paint");
    place("sphere.obj", "Altın Küre",
          Transform::translate(Vec3f(-0.55f, 0.2f, 1.05f)) * Transform::scale(Vec3f(0.4f)), "gold");
    if (m_s.graph.empty()) {
        setStatus("Örnek modeller bulunamadı (assets/models)", true);
        return;
    }
    m_s.camera.theta = 1.2f;
    m_s.camera.phi = 1.15f;
    frameAll();
    for (const auto& s : m_s.studios)
        if (s.id == "product_softbox") applyStudio(s);
    m_s.undo.clear();
    m_s.camera.radius *= 0.92f;
    m_s.documentDirty = false;
    setStatus("Örnek ürün sahnesi yüklendi");
}

void Application::loadCornellScene() {
    newScene();
    buildCornellBox(m_s.graph);
    m_s.environment.groundEnabled = false;
    m_s.environment.hdrPath.clear();
    m_s.environment.zenith = Color3f(0.02f);
    m_s.environment.horizon = Color3f(0.02f);
    LightDesc l;
    l.name = "Tavan ışığı";
    l.type = LightDesc::Type::Area;
    l.position = Vec3f(278.0f, 548.0f, 279.5f);
    l.target = Vec3f(278.0f, 0.0f, 279.5f);
    l.width = 130.0f;
    l.height = 105.0f;
    l.intensity = 17.0f;
    m_s.lights.push_back(l);
    m_s.camera.target[0] = 278.0f;
    m_s.camera.target[1] = 273.0f;
    m_s.camera.target[2] = 277.5f;
    m_s.camera.fov = 40.0f;
    m_s.camera.theta = PI * 0.5f;
    m_s.camera.phi = -PI * 0.5f;
    m_s.camera.radius = 1050.0f;
    markDocumentChanged();
    m_s.undo.clear();
    m_s.documentDirty = false;
    setStatus("Cornell kutusu yüklendi");
}

// Model dosyası arka planda okunur (büyük OBJ/FBX'ler saniyeler sürebilir); sahneye
// ekleme, zemine oturtma ve kadrajlama UI thread'inde tamamlamada yapılır.
bool Application::importModel(const std::string& path, bool undoable, const Vec3f* placeAt) {
    importWithOptions(path, ModelImportOptions{}, undoable, placeAt);
    return true;
}

ModelImportOptions Application::importOptionsFor(const std::string& path) const {
    const AppState::ImportPrefs& ip = m_s.importPrefs;
    ModelImportOptions o;
    static constexpr float kUnits[] = {0.0f, 0.001f, 0.01f, 1.0f, 0.0254f};
    o.unitMeters = kUnits[std::clamp(ip.unit, 0, 4)];
    o.zUp = ip.zUp;
    if (ip.alembicFrame > 0 && ip.alembicFps > 0.0f) o.alembicTime = static_cast<double>(ip.alembicFrame) / ip.alembicFps;
    o.cadQuality = static_cast<CadQuality>(std::clamp(ip.cadQuality, 0, 3));
    (void)path;
    return o;
}

void Application::requestImport(const std::vector<std::string>& paths, const Vec3f* dropPoint) {
    if (paths.empty()) return;
    m_s.importHasPoint = dropPoint != nullptr;
    if (dropPoint) m_s.importPoint = *dropPoint;
    if (m_s.importPrefs.dontAsk) {
        for (const auto& p : paths) importWithOptions(p, importOptionsFor(p), true, dropPoint);
        return;
    }
    m_s.importQueue = paths;
    m_s.showImportDialog = true;
}

void Application::importWithOptions(const std::string& path, const ModelImportOptions& options, bool undoable,
                                    const Vec3f* placeAt, const std::string& liveKey) {
    const bool hasPoint = placeAt != nullptr;
    const Vec3f point = placeAt ? *placeAt : Vec3f(0.0f);
    runAsync("İçe aktarılıyor: " + ui::fileName(path), [this, path, undoable, options, hasPoint, point, liveKey]() -> std::function<void()> {
        auto err = std::make_shared<std::string>();
        auto warnings = std::make_shared<std::vector<std::string>>();
        auto extras = std::make_shared<ImportExtras>();
        auto holder = std::make_shared<std::unique_ptr<SceneNode>>(
            importModelFile(path, err.get(), options, warnings.get(), extras.get()));
        return [this, path, undoable, holder, err, warnings, extras, hasPoint, point, liveKey] {
            if (!*holder) {
                setStatus(err->empty() ? "Model yüklenemedi" : *err, true);
                return;
            }
            if (!liveKey.empty()) {
                // DCC'nin gönderdiği dosya geçici klasördedir ve istemci eskilerini siler: anahtar
                // başına kalıcı bir kopyaya taşınır ki proje (.photon) yeniden açılınca model kaybolmasın.
                // Her güncellemede kopya yenilenir; proje DCC'den gelen en son hâli açar.
                const std::string shown = liveKey.substr(liveKey.find('|') + 1);
                std::string safe;
                for (const unsigned char c : liveKey) safe.push_back(std::isalnum(c) || c >= 0x80 ? static_cast<char>(c) : '_');
                std::error_code ec;
                const auto dir = userDataDir() / "livelink";
                std::filesystem::create_directories(dir, ec);
                const auto stable = dir / pathFromUtf8(safe + pathToUtf8(pathFromUtf8(path).extension()));
                std::filesystem::copy_file(pathFromUtf8(path), stable, std::filesystem::copy_options::overwrite_existing, ec);
                if (!ec) (*holder)->sourcePath = pathToUtf8(stable);
                (*holder)->name = shown;
                // Canlı bağlantı: bu kaynaktan aynı ad daha önce geldiyse yerinde güncelle.
                if (auto it = m_liveNodes.find(liveKey); it != m_liveNodes.end() && m_s.graph.findByUid(it->second)) {
                    replaceLive(liveKey, it->second, std::move(*holder), *warnings, extras.get());
                    return;
                }
                m_liveNodes[liveKey] = (*holder)->uid;
            }
            // İçe aktarma ayarlarındaki malzeme şablonu (canlı bağlantıda DCC'nin malzemeleri kalır).
            const std::string tpl = liveKey.empty() ? applyImportTemplate(**holder) : std::string();
            attachImported(path, std::move(*holder), undoable, *warnings, hasPoint ? &point : nullptr, extras.get());
            if (!tpl.empty()) m_s.statusText += "  ·  " + tpl;
        };
    });
}

void Application::setLiveLink(bool enabled) {
    m_s.liveLinkEnabled = enabled;
    if (!enabled) {
        m_liveLink.stop();
        return;
    }
    if (m_liveLink.running()) return;
    std::string err;
    auto accepts = [](const std::string& p) {
        return isSupportedModelFile(p) || isPackageFile(p) || pathToUtf8(pathFromUtf8(p).extension()) == ".photon";
    };
    if (!m_liveLink.start(userDataDir() / "livelink.json", accepts, LiveLinkServer::kDefaultPort, &err))
        setStatus("Canlı bağlantı açılamadı: " + err, true);
}

void Application::processLiveLink() {
    LiveLinkRequest r;
    while (m_liveLink.poll(r)) {
        const std::string ext = pathToUtf8(pathFromUtf8(r.path).extension());
        if (isPackageFile(r.path) || ext == ".photon") {
            openProject(r.path);
            continue;
        }
        const std::string name = r.name.empty() ? pathToUtf8(pathFromUtf8(r.path).stem()) : r.name;
        const std::string key = r.replace ? (r.source.empty() ? "dcc" : r.source) + "|" + name : std::string();
        setStatus("Canlı bağlantı: " + (r.source.empty() ? std::string("DCC") : r.source) + " → " + name);
        importWithOptions(r.path, ModelImportOptions{}, true, nullptr, key);
    }
}

void Application::replaceLive(const std::string& liveKey, uint64_t oldUid, std::unique_ptr<SceneNode> node,
                              const std::vector<std::string>& warnings, ImportExtras* extras) {
    SceneNode* old = m_s.graph.findByUid(oldUid);
    if (!old || !old->parent) return;
    pushUndo();
    // Kullanıcının atadığı malzemeler parça adına göre korunur; yerleşim ve kullanıcının taşıması da.
    std::unordered_map<std::string, std::shared_ptr<Material>> mats;
    forEachMesh(*old, [&](SceneNode& n) { mats.emplace(n.name, n.material); });
    size_t parts = 0, kept = 0;
    forEachMesh(*node, [&](SceneNode& n) {
        ++parts;
        if (auto it = mats.find(n.name); it != mats.end() && it->second) {
            n.material = it->second;
            ++kept;
        }
    });
    node->localTransform = old->localTransform;
    if (extras && !extras->empty() && m_s.importPrefs.importCameras) {
        // Kameralar ada göre güncellenir; ışıklara dokunulmaz (kullanıcı ayarlamış olabilir).
        Transform world = node->localTransform;
        for (const SceneNode* p = old->parent; p; p = p->parent) world = p->localTransform * world;
        transformImportExtras(*extras, world);
        for (CameraTrack& t : extras->cameras) {
            if (t.keys.size() == 1) {
                const OrbitCamera cam = orbitFromKey(t.keys.front(), m_s.camera);
                auto it = std::find_if(m_s.savedCameras.begin(), m_s.savedCameras.end(),
                                       [&](const AppState::SavedCamera& s) { return s.name == t.name; });
                if (it != m_s.savedCameras.end()) it->cam = cam;
                else m_s.savedCameras.push_back({t.name, cam, nullptr, 0});
            } else {
                auto it = std::find_if(m_s.cameraTracks.begin(), m_s.cameraTracks.end(),
                                       [&](const CameraTrack& c) { return c.name == t.name; });
                if (it != m_s.cameraTracks.end()) *it = std::move(t);
                else m_s.cameraTracks.push_back(std::move(t));
            }
        }
    }
    SceneNode* parent = old->parent;
    const uint64_t uid = node->uid;
    node->parent = parent;
    for (auto& c : parent->children)
        if (c.get() == old) {
            c = std::move(node); // eski düğüm burada silinir
            break;
        }
    m_liveNodes[liveKey] = uid;
    ++m_liveUpdates;
    m_s.graph.bumpRevision();
    selectNode(uid);
    markDocumentChanged();
    std::string msg = "Canlı güncellendi: " + liveKey.substr(liveKey.find('|') + 1) + " (" + std::to_string(parts) +
                      " parça, " + std::to_string(kept) + " malzeme korundu)";
    for (const auto& w : warnings) msg += "  ·  " + w;
    setStatus(msg, !warnings.empty());
}

void Application::attachImported(const std::string& path, std::unique_ptr<SceneNode> node, bool undoable,
                                 const std::vector<std::string>& warnings, const Vec3f* placeAt,
                                 ImportExtras* extras) {
    if (undoable) pushUndo();
    const bool wasEmpty = m_s.graph.empty();
    // Zemine oturt: modelin en alt noktası y = 0 olsun; boş sahnede merkeze al. Viewport'a
    // bırakıldıysa tabanının ortası bırakılan noktaya gelir (yüzeyin üstüne konur).
    // Bırakma noktası yoksa içe aktarma ayarındaki yerleşim: zemine, var olan içeriğin yanına
    // ya da dosyadaki özgün konum (scene/placement.h).
    const AABB box = SceneGraph::nodeWorldBounds(*node);
    const float sceneTypicalSize = typicalObjectSize(m_s.graph);
    if (box.pMin.x <= box.pMax.x) {
        Vec3f shift;
        const Vec3f c = box.centroid();
        if (placeAt && !wasEmpty) {
            shift = Vec3f(placeAt->x - c.x, placeAt->y - box.pMin.y, placeAt->z - c.z);
        } else {
            const AABB sceneBox = wasEmpty ? AABB::empty() : m_s.graph.worldBounds();
            shift = placementShift(static_cast<ImportPlacement>(std::clamp(m_s.importPrefs.placement, 0, 2)), box, sceneBox);
        }
        node->localTransform = Transform::translate(shift) * node->localTransform;
    }
    // Birim hatası sezgisi: model sahnedeki nesnelere (boş sahnede ürün ölçeğine) göre aşırı
    // büyük ya da küçükse öneri saklanır; Nesne → Boyut'ta tek tıkla uygulanır.
    m_s.unitHint = AppState::UnitHint{};
    std::string unitNote;
    if (box.pMin.x <= box.pMax.x) {
        const Vec3f d = box.diagonal();
        const UnitSuggestion fix = suggestUnitFix(std::max({d.x, d.y, d.z}), sceneTypicalSize);
        if (fix.valid()) {
            m_s.unitHint = AppState::UnitHint{node->uid, fix.factor, fix.description};
            unitNote = "Model sahneye göre çok " + std::string(fix.factor < 1.0f ? "büyük" : "küçük") +
                       ": birim farklı olabilir (Nesne → Boyut: " + fix.description + ")";
        }
    }
    const uint64_t uid = node->uid;
    size_t parts = 0;
    forEachMesh(*node, [&](SceneNode&) { ++parts; });
    // DCC kameraları ve ışıkları grubun yerel uzayında geldi: yerleştirmeden sonraki dünya
    // dönüşümüyle taşınır, böylece 3ds Max / Maya / Blender'daki kadraj ve ışık düzeni korunur.
    int dccLights = 0, dccCams = 0, dccTracks = 0;
    bool dccEnvironment = false;
    std::optional<OrbitCamera> firstDccView;
    if (extras && !extras->empty()) {
        transformImportExtras(*extras, node->localTransform);
        if (m_s.importPrefs.importLights) {
            for (LightDesc& l : extras->lights) {
                m_s.lights.push_back(std::move(l));
                ++dccLights;
            }
            // USD kubbe ışığı sahnenin ortamı olur (zemin, arka plan ve gök ayarları korunur).
            if (extras->environment) {
                m_s.environment.kind = EnvironmentDesc::Kind::Image;
                m_s.environment.hdrPath = extras->environment->hdrPath;
                m_s.environment.intensity = extras->environment->intensity;
                m_s.environment.rotationDeg = extras->environment->rotationDeg;
                m_s.environment.mirrored = extras->environment->mirrored;
                dccEnvironment = true;
            }
        }
        if (m_s.importPrefs.importCameras)
            for (CameraTrack& t : extras->cameras) {
                if (!firstDccView) firstDccView = orbitFromKey(t.keys.front(), m_s.camera);
                if (t.keys.size() == 1) {
                    m_s.savedCameras.push_back({t.name, orbitFromKey(t.keys.front(), m_s.camera), nullptr, 0});
                    ++dccCams;
                } else {
                    m_s.cameraTracks.push_back(std::move(t));
                    m_s.activeTrack = static_cast<int>(m_s.cameraTracks.size()) - 1;
                    m_s.animTime = 0.0f;
                    m_s.showTimeline = true;
                    ++dccTracks;
                }
            }
    }
    m_s.graph.root()->addChild(std::move(node));
    if (wasEmpty) {
        // Dosya kendi ışıklarını getirdiyse varsayılan stüdyo ışıkları eklenmez ve ortam ışığı
        // kısılır: DCC'lerde (Max, Maya) varsayılan ortam siyahtır, sahneyi ışıklar aydınlatır.
        // Hafif bir dolgu yansımalar için kalır; Ortam sekmesinden geri açılır.
        if (m_s.lights.empty() && !dccEnvironment) {
            for (const auto& s : m_s.studios)
                if (s.id == "product_softbox") applyStudio(s);
        } else if (dccLights > 0 && !dccEnvironment) {
            m_s.environment.intensity = 0.15f;
        }
        // Dosyada kamera varsa onun kadrajı (DCC'deki görünüm); yoksa sahneye sığdır.
        if (firstDccView) m_s.camera = *firstDccView;
        else frameAll();
    }
    selectNode(uid); // applyStudio seçimi temizler; bu yüzden en sonda
    addRecent(path);
    m_fileWatcher.sync(m_s.graph);

    markDocumentChanged();
    if (const SceneNode* vol = m_s.graph.findByUid(uid); vol && vol->type == SceneNodeType::Volume && vol->volume) {
        std::string msg = "Hacim içe aktarıldı: " + ui::fileName(path) + " (";
        for (size_t i = 0; i < vol->volume->grids.size(); ++i)
            msg += (i ? ", " : "") + vol->volume->grids[i]->name();
        msg += " · " + ui::formatBytes(vol->volume->memoryBytes()) + ")";
        for (const auto& w : warnings) msg += "  ·  " + w;
        setStatus(msg, !warnings.empty());
        return;
    }
    std::string msg = "İçe aktarıldı: " + ui::fileName(path) + " (" + std::to_string(parts) + " parça";
    if (dccLights) msg += ", " + std::to_string(dccLights) + " ışık" + (wasEmpty && !dccEnvironment ? " (ortam ışığı kısıldı)" : "");
    if (dccEnvironment) msg += ", kubbe ortamı";
    if (dccCams) msg += ", " + std::to_string(dccCams) + " kamera";
    if (dccTracks) msg += ", " + std::to_string(dccTracks) + " kamera animasyonu";
    msg += ")";
    for (const auto& w : warnings) msg += "  ·  " + w;
    if (!unitNote.empty()) msg += "  ·  " + unitNote;
    setStatus(msg, !warnings.empty() || !unitNote.empty());
}

// ── Malzeme / ortam / stüdyo ─────────────────────────────────────────────

// Sürüklenen malzeme parçada hemen görünür (KeyShot gibi). Belge değişmiş sayılmaz, geri al
// noktası konmaz; imleç ayrılınca ya da bırakılınca eski malzemeler yerine döner.
void Application::previewMaterial(uint64_t uid, const MaterialPreset& preset) {
    MaterialPreview& pv = m_matPreview;
    if (pv.uid == uid && pv.preset == preset.id) {
        pv.touched = true;
        return;
    }
    const uint64_t pendingUid = pv.pendingUid;
    clearMaterialPreview();
    SceneNode* node = m_s.graph.findByUid(uid);
    if (!node) return;
    forEachMesh(*node, [&](SceneNode& n) { pv.saved.emplace_back(n.uid, n.material); });
    assignKeepingLabels(*node, MaterialLibrary::createMaterial(preset));
    pv.uid = uid;
    pv.preset = preset.id;
    pv.touched = true;
    pv.pendingUid = pendingUid;
    rebuildScene(true);
}

void Application::clearMaterialPreview() {
    if (!m_matPreview.uid) return;
    for (const auto& [uid, mat] : m_matPreview.saved)
        if (SceneNode* n = m_s.graph.findByUid(uid)) n->material = mat;
    m_matPreview = MaterialPreview{};
    rebuildScene(true);
}

void Application::applyMaterialPreset(uint64_t nodeUid, const MaterialPreset& preset) {
    SceneNode* node = m_s.graph.findByUid(nodeUid);
    if (!node) {
        setStatus("Malzemeyi bir parçanın üzerine bırakın", true);
        return;
    }
    pushUndo();
    const int count = assignKeepingLabels(*node, MaterialLibrary::createMaterial(preset));
    selectNode(nodeUid);
    m_s.rightTab = 1;
    markDocumentChanged();
    setStatus(preset.name + " → " + node->name + (count > 1 ? " (" + std::to_string(count) + " parça)" : ""));
}

// MaterialX: düğüm grafikleri pişirilir (gürültü, büyük dokular), arka planda okunur. Malzemeler dokularıyla
// birlikte kullanıcının kütüphanesine kaydedilir: kaynak dosya silinse de kalır, atölyede düzenlenebilir.
void Application::importMaterialXFile(const std::string& path) {
    SceneNode* sel = selectedNode();
    const uint64_t target = sel ? sel->uid : 0;
    runAsync("MaterialX okunuyor: " + ui::fileName(path), [this, path, target]() -> std::function<void()> {
        std::string err;
        std::vector<std::string> warnings;
        std::vector<NamedMaterial> mats = importMaterialFile(path, &err, &warnings);
        return [this, path, target, err, warnings, mats] {
            if (mats.empty()) {
                setStatus(err.empty() ? "Dosyada malzeme yok: " + ui::fileName(path) : err, true);
                return;
            }
            const std::string stem = pathToUtf8(pathFromUtf8(path).stem());
            std::vector<std::string> notes = warnings;
            std::string firstId;
            for (const NamedMaterial& m : mats) {
                MaterialPreset p = MaterialLibrary::presetFromMaterial(*m.material, m.name);
                p.category = "MaterialX";
                p.tags = {"mtlx", stem};
                std::string error;
                if (!m_s.materials.saveUserPreset(p, userMaterialDir(), &error)) {
                    // Diske yazılamadı: bu oturumda yine kullanılabilir.
                    notes.push_back(m.name + " kaydedilemedi: " + error);
                    p.id = "mtlx:" + stem + "/" + m.name;
                    m_s.materials.addOrReplace(p);
                }
                refreshMaterialThumb(p);
                if (firstId.empty()) firstId = p.id;
            }
            const MaterialPreset* first = m_s.materials.findById(firstId);
            std::string msg = mats.size() == 1 ? "Kütüphaneye eklendi: " + first->name
                                               : std::to_string(mats.size()) + " malzeme kütüphaneye eklendi (" + ui::fileName(path) + ")";
            if (target && m_s.graph.findByUid(target)) {
                applyMaterialPreset(target, *first);
                msg = first->name + " → " + m_s.graph.findByUid(target)->name + "  ·  " + msg;
            }
            m_s.leftTab = 0;
            m_s.materialCategory = first->category;
            constexpr size_t kShown = 3;
            for (size_t i = 0; i < std::min(notes.size(), kShown); ++i) msg += "  ·  " + notes[i];
            if (notes.size() > kShown) msg += "  ·  ve " + std::to_string(notes.size() - kShown) + " uyarı daha";
            setStatus(msg, !notes.empty());
        };
    });
}

// HDRI dosyası önce arka planda önbelleğe yüklenir; sahne ancak sonra derlenir
// (aksi hâlde büyük bir HDR'nin okunması UI'yi bir saniye dondururdu).
void Application::applyEnvironment(const EnvAsset& env) {
    if (env.sky) {
        // Gök ~0.1 s'de hesaplanır; önbelleğe arka planda alınır.
        runAsync("Gökyüzü hesaplanıyor: " + env.name, [this, env]() -> std::function<void()> {
            m_s.envCache.sky(env.skyParams);
            return [this, env] { applyEnvironmentNow(env); };
        });
        return;
    }
    if (!env.path.empty()) {
        runAsync("Ortam yükleniyor: " + env.name, [this, env]() -> std::function<void()> {
            m_s.envCache.get(env.path);
            return [this, env] { applyEnvironmentNow(env); };
        });
        return;
    }
    applyEnvironmentNow(env);
}

void Application::applyEnvironmentNow(const EnvAsset& env) {
    pushUndo();
    if (m_s.environment.mixGain <= 0.0f) m_s.environment.mixGain = 1.0f; // karışımda kapatılmış ortam: seçilen görünsün
    if (env.sky) {
        m_s.environment.kind = EnvironmentDesc::Kind::Sky;
        m_s.environment.sky = env.skyParams;
        m_s.environment.skyFromLocation = false;
    } else {
        m_s.environment.kind = EnvironmentDesc::Kind::Image;
        m_s.environment.hdrPath = env.path;
        m_s.environment.mirrored = false;
        m_s.environment.zenith = env.zenith;
        m_s.environment.horizon = env.horizon;
    }
    updateEnvironmentFast();
    setStatus("Ortam: " + env.name);
}

// Stüdyo: ortamı ve ışık düzenini birlikte uygular. Işıklar sahne sınırlarına
// göre yerleşir (document.cpp: placeStudioLights).
void Application::applyStudio(const StudioPreset& studio) {
    pushUndo();
    if (!studio.environment.empty()) {
        for (const auto& e : m_s.environments) {
            if (e.id == studio.environment || ui::fileName(e.path) == studio.environment) {
                m_s.environment.kind = EnvironmentDesc::Kind::Image;
                m_s.environment.hdrPath = e.path;
                m_s.environment.mirrored = false;
                m_s.environment.zenith = e.zenith;
                m_s.environment.horizon = e.horizon;
            }
        }
    }
    m_s.environment.rotationDeg = studio.rotationDeg;
    m_s.environment.intensity = studio.intensity;
    m_s.environment.mixGain = 1.0f;
    m_s.lightMixSolo = -1;
    if (studio.hasExposure) m_s.settings.exposure = studio.exposure;
    m_s.lights = placeStudioLights(studio, m_s.graph.worldBounds(), m_s.camera.phi * RAD_TO_DEG);
    clearSelection();
    markDocumentChanged();
    setStatus("Stüdyo: " + studio.name);
}

void Application::addLight(LightDesc::Type type) {
    pushUndo();
    const AABB box = m_s.graph.worldBounds();
    StudioPreset tmp;
    StudioPreset::Rig rig;
    rig.type = type;
    rig.azimuthDeg = 40.0f; // kameranın 40° yanından
    rig.elevationDeg = 45.0f;
    rig.distance = 2.2f;
    rig.size = 0.8f;
    rig.intensity = type == LightDesc::Type::Area ? 8.0f : type == LightDesc::Type::Directional ? 3.0f : 20.0f;
    rig.name = type == LightDesc::Type::Area ? "Alan ışığı"
             : type == LightDesc::Type::Directional ? "Güneş"
             : type == LightDesc::Type::Spot ? "Spot ışık" : "Nokta ışık";
    if (type == LightDesc::Type::Spot) rig.elevationDeg = 60.0f; // yukarıdan konuya
    tmp.lights.push_back(rig);
    LightDesc d = placeStudioLights(tmp, box, m_s.camera.phi * RAD_TO_DEG).front();
    if (type == LightDesc::Type::Point || type == LightDesc::Type::Spot) {
        // Nokta ışık yoğunluğu mesafenin karesiyle düşer; sahne ölçeğine göre ayarla.
        const float r = std::max(1e-3f, (box.pMax - box.pMin).length() * 0.5f);
        d.intensity *= r * r;
    }
    m_s.lights.push_back(d);
    selectLight(static_cast<int>(m_s.lights.size()) - 1);
    markDocumentChanged();
}

// ── Düzenleme ────────────────────────────────────────────────────────────

void Application::deleteSelection() {
    if (m_s.selKind == SelectionKind::Node) {
        const std::vector<SceneNode*> nodes = selectedNodes();
        if (nodes.empty()) return;
        pushUndo();
        const std::string what = nodes.size() == 1 ? nodes.front()->name : std::to_string(nodes.size()) + " nesne";
        for (SceneNode* n : nodes) m_s.graph.removeNode(n); // topmost: biri diğerinin içinde değil
        clearSelection();
        markDocumentChanged();
        setStatus("Silindi: " + what);
    } else if (m_s.selKind == SelectionKind::Light && m_s.selLight >= 0 &&
               m_s.selLight < static_cast<int>(m_s.lights.size())) {
        pushUndo();
        const std::string name = m_s.lights[static_cast<size_t>(m_s.selLight)].name;
        m_s.lights.erase(m_s.lights.begin() + m_s.selLight);
        clearSelection();
        markDocumentChanged();
        setStatus("Silindi: " + name);
    }
}

// Kopyalar malzemeyi paylaşır (KeyShot'taki bağlı kopya gibi: birini düzenlemek
// hepsini değiştirir; ayırmak için Malzeme sekmesinde "Bağımsız yap").
// Birden çok nesne birlikte kopyalanır ve birlikte, seçimin genişliği kadar kayar.
void Application::duplicateSelection() {
    if (m_s.selKind == SelectionKind::Light && m_s.selLight >= 0 &&
        m_s.selLight < static_cast<int>(m_s.lights.size())) {
        pushUndo();
        LightDesc l = m_s.lights[static_cast<size_t>(m_s.selLight)];
        l.name += " kopya";
        // Hedef etrafında 25° yana döndür: kopya üst üste binmesin, yine ürüne baksın.
        const float a = 25.0f * DEG_TO_RAD;
        const Vec3f d = l.position - l.target;
        l.position = l.target + Vec3f(d.x * std::cos(a) - d.z * std::sin(a), d.y, d.x * std::sin(a) + d.z * std::cos(a));
        l.azimuthDeg += 25.0f;
        m_s.lights.push_back(l);
        selectLight(static_cast<int>(m_s.lights.size()) - 1);
        markDocumentChanged();
        setStatus("Işık çoğaltıldı");
        return;
    }
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty()) return;
    pushUndo();
    AABB all = AABB::empty();
    for (SceneNode* n : nodes) all.merge(SceneGraph::nodeWorldBounds(*n));
    const float dx = all.pMin.x <= all.pMax.x ? (all.pMax.x - all.pMin.x) * 1.15f : 1.0f;
    std::vector<uint64_t> copies;
    for (SceneNode* n : nodes) {
        auto copy = SceneGraph::cloneTree(*n, false);
        reassignUids(*copy);
        SceneGraph::detachFromSource(*copy); // kaynak grubundaki parça kopyası: geometri projeye gömülür
        copy->name = n->name + " kopya";
        // Dünya X'inde kaydır: ebeveyn dönmüş/ölçeklenmiş olsa da kopya yana gider.
        const Mat4f world = Transform::translate(Vec3f(dx, 0, 0)).matrix() * n->worldTransform().matrix();
        copy->localTransform = Transform(n->parent->worldTransform().inverseMatrix() * world);
        copies.push_back(copy->uid);
        n->parent->addChild(std::move(copy));
    }
    m_s.selKind = SelectionKind::Node;
    m_s.selNodes = copies;
    m_s.selUid = copies.back();
    m_s.selAnchor = copies.front();
    markDocumentChanged();
    setStatus(copies.size() == 1 ? "Çoğaltıldı" : std::to_string(copies.size()) + " nesne çoğaltıldı");
}

// Kopyalar "<ad> dizisi" grubunda toplanır: hepsi birden taşınır, gizlenir ya da silinir.
void Application::applyArray(const std::vector<Mat4f>& deltas) {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty() || deltas.empty()) return;
    pushUndo();
    auto group = std::make_unique<SceneNode>(nodes.front()->name + " dizisi", SceneNodeType::Group);
    int index = 2;
    for (const Mat4f& d : deltas) {
        for (const SceneNode* n : nodes) {
            auto copy = SceneGraph::cloneTree(*n, false);
            reassignUids(*copy);
            SceneGraph::detachFromSource(*copy);
            copy->name = n->name + " " + std::to_string(index);
            copy->localTransform = Transform(d * n->worldTransform().matrix());
            group->addChild(std::move(copy));
        }
        ++index;
    }
    const size_t count = group->children.size();
    const std::string name = group->name;
    const uint64_t uid = group->uid;
    m_s.graph.root()->addChild(std::move(group));
    selectNode(uid);
    m_s.showArray = false;
    markDocumentChanged();
    setStatus(std::to_string(count) + " kopya oluşturuldu: " + name);
}

void Application::frameSelection() {
    AABB box = AABB::empty();
    for (SceneNode* n : selectedNodes()) box.merge(SceneGraph::nodeWorldBounds(*n));
    if (m_s.selKind == SelectionKind::Light && m_s.selLight >= 0 && m_s.selLight < static_cast<int>(m_s.lights.size())) {
        const LightDesc& l = m_s.lights[static_cast<size_t>(m_s.selLight)];
        if (l.type != LightDesc::Type::Directional) {
            // Işık ve baktığı nokta birlikte kadraja girsin.
            const float pad = std::max({l.width, l.height, 0.1f}) * 0.6f;
            box.merge(l.position - Vec3f(pad));
            box.merge(l.position + Vec3f(pad));
            if (l.type == LightDesc::Type::Area) box.merge(l.target);
        }
    }
    if (box.pMin.x > box.pMax.x) {
        frameAll();
        return;
    }
    const float aspect = m_s.viewportPxH > 0 ? static_cast<float>(m_s.viewportPxW) / m_s.viewportPxH : 1.6f;
    m_s.camera.frame(box, aspect);
}

// H: seçimde görünen varsa hepsini gizle, hiçbiri görünmüyorsa hepsini göster
// (karışık seçimde tek basış hep aynı sonucu verir).
void Application::toggleSelectionVisibility() {
    if (m_s.selKind == SelectionKind::Light && m_s.selLight >= 0 && m_s.selLight < static_cast<int>(m_s.lights.size())) {
        pushUndo();
        LightDesc& l = m_s.lights[static_cast<size_t>(m_s.selLight)];
        l.enabled = !l.enabled;
        markDocumentChanged();
        return;
    }
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty()) return;
    const bool anyVisible = std::any_of(nodes.begin(), nodes.end(), [](SceneNode* n) { return n->visible; });
    pushUndo();
    for (SceneNode* n : nodes) n->visible = !anyVisible;
    markDocumentChanged();
    setStatus(anyVisible ? "Gizlendi" : "Gösterildi");
}

// Yalnız seçili olanları göster: seçimin ataları görünür kalır (yoksa çocuk da
// gizlenirdi), seçimle ilgisi olmayan dallar gizlenir. Seçimin içindekilere
// dokunulmaz: kullanıcının daha önce gizlediği bir alt parça gizli kalır.
void Application::isolateSelection() {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty()) return;
    pushUndo();
    auto walk = [&](auto&& self, SceneNode& n) -> void {
        for (auto& c : n.children) {
            if (std::find(nodes.begin(), nodes.end(), c.get()) != nodes.end()) {
                c->visible = true;
            } else if (std::any_of(nodes.begin(), nodes.end(), [&](SceneNode* s) { return SceneGraph::isAncestor(*c, *s); })) {
                c->visible = true;
                self(self, *c);
            } else {
                c->visible = false;
            }
        }
    };
    walk(walk, *m_s.graph.root());
    markDocumentChanged();
    setStatus("Yalnız seçim gösteriliyor (Alt+H: hepsini göster)");
}

void Application::showAllNodes() {
    bool any = false;
    auto check = [&](auto&& self, const SceneNode& n) -> void {
        for (const auto& c : n.children) {
            any = any || !c->visible;
            self(self, *c);
        }
    };
    check(check, *m_s.graph.root());
    if (!any) return;
    pushUndo();
    auto walk = [&](auto&& self, SceneNode& n) -> void {
        for (auto& c : n.children) {
            c->visible = true;
            self(self, *c);
        }
    };
    walk(walk, *m_s.graph.root());
    markDocumentChanged();
    setStatus("Tüm nesneler gösteriliyor");
}

void Application::groupSelection() {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty()) return;
    pushUndo();
    SceneNode* g = m_s.graph.group(nodes, "Grup");
    if (!g) return;
    selectNode(g->uid);
    beginRename(); // yeni klasör gibi: ad kutusu hemen açılır, Enter "Grup" adını kabul eder
    markDocumentChanged();
    setStatus(std::to_string(nodes.size()) + " nesne gruplandı");
}

void Application::ungroupSelection() {
    std::vector<SceneNode*> groups;
    for (SceneNode* n : selectedNodes())
        if (n->type == SceneNodeType::Group && !n->children.empty()) groups.push_back(n);
    if (groups.empty()) {
        setStatus("Grubu çözmek için bir grup seçin", true);
        return;
    }
    pushUndo();
    std::vector<uint64_t> freed;
    for (SceneNode* g : groups)
        for (SceneNode* c : m_s.graph.ungroup(g)) freed.push_back(c->uid);
    m_s.selKind = SelectionKind::Node;
    m_s.selNodes = freed;
    m_s.selUid = freed.back();
    m_s.selAnchor = freed.front();
    markDocumentChanged();
    setStatus("Grup çözüldü");
}

void Application::moveNodes(const std::vector<uint64_t>& uids, uint64_t newParentUid, size_t index) {
    SceneNode* parent = newParentUid ? m_s.graph.findByUid(newParentUid) : m_s.graph.root();
    if (!parent) return;
    std::vector<SceneNode*> nodes;
    for (uint64_t u : uids)
        if (SceneNode* n = m_s.graph.findByUid(u)) nodes.push_back(n);
    nodes = m_s.graph.topmost(nodes);
    // Hedefin kendisi ya da atası taşınamaz (döngü); hepsi geçersizse geri al adımı da açma.
    std::erase_if(nodes, [&](SceneNode* n) { return n == parent || SceneGraph::isAncestor(*n, *parent); });
    if (nodes.empty()) return;
    pushUndo();
    m_s.graph.move(nodes, parent, index);
    markDocumentChanged();
    setStatus(nodes.size() == 1 ? "Taşındı: " + nodes.front()->name : std::to_string(nodes.size()) + " nesne taşındı");
}

void Application::beginRename() {
    if (SceneNode* n = selectedNode()) {
        m_s.renamingUid = n->uid;
        m_s.renameBuf = n->name;
        m_s.renameFocus = true;
    } else if (m_s.selKind == SelectionKind::Light && m_s.selLight >= 0 &&
               m_s.selLight < static_cast<int>(m_s.lights.size())) {
        m_s.renamingLight = m_s.selLight;
        m_s.renameBuf = m_s.lights[static_cast<size_t>(m_s.selLight)].name;
        m_s.renameFocus = true;
    }
}

void Application::frameAll() {
    AABB box = m_s.graph.worldBounds();
    if (box.pMin.x > box.pMax.x) return;
    const float aspect = m_s.viewportPxH > 0 ? static_cast<float>(m_s.viewportPxW) / m_s.viewportPxH : 1.6f;
    m_s.camera.frame(box, aspect);
}

// Her nesne ayrı ayrı zemine iner (yığın değil): en alt noktası y = 0 olur.
// Dünya uzayındaki kayma, ebeveyn dönüşümünün tersiyle yerel uzaya çevrilir.
void Application::placeSelectionOnGround() {
    bool pushed = false;
    int count = 0;
    for (SceneNode* n : selectedNodes()) {
        const AABB box = SceneGraph::nodeWorldBounds(*n);
        if (box.pMin.x > box.pMax.x || std::abs(box.pMin.y) < 1e-6f) continue;
        if (!pushed) pushUndo();
        pushed = true;
        const Mat4f world = Transform::translate(Vec3f(0.0f, -box.pMin.y, 0.0f)).matrix() * n->worldTransform().matrix();
        n->localTransform = Transform(n->parent->worldTransform().inverseMatrix() * world);
        ++count;
    }
    if (!pushed) return;
    markDocumentChanged();
    setStatus(count == 1 ? "Zemine oturtuldu" : std::to_string(count) + " nesne zemine oturtuldu");
}

void Application::applyCameraPreset(const char* id) {
    auto& c = m_s.camera;
    const std::string s = id;
    if (s == "front") { c.theta = PI * 0.5f; c.phi = PI * 0.5f; }
    else if (s == "side") { c.theta = PI * 0.5f; c.phi = 0.0f; }
    else if (s == "top") { c.theta = 0.03f; c.phi = PI * 0.5f; }
    else if (s == "three_quarter") { c.theta = 1.15f; c.phi = 1.05f; }
    else if (s == "low") { c.theta = 1.45f; c.phi = 1.2f; }
    else return;
    frameAll();
}

CameraParams Application::cameraParams() const { return cameraParamsFor(m_s.camera); }

// Viewport koordinatı (u sağa, v aşağı, [0,1]) → kamera ışını → derlenmiş sahnede
// en yakın kesişim → düğüm kimliği. BVH kullanır, büyük modellerde de anlıktır.
uint64_t Application::pickAt(float u, float v, Vec3f* hitPoint, Vec3f* hitNormal, bool* backFace) {
    if (backFace) *backFace = false;
    if (!m_s.compiled) return 0;
    const float aspect = m_s.viewportPxH > 0 ? static_cast<float>(m_s.viewportPxW) / m_s.viewportPxH : 1.0f;
    CameraParams p = cameraParams();
    p.apertureRadius = 0.0f;
    auto cam = makeCamera(p, aspect);
    Ray ray = cam->generateRay(u, 1.0f - v, Vec2f(0.5f, 0.5f));
    const Vec3f origin = ray.origin, dir = ray.direction.normalized();
    SurfaceInteraction isect;
    const bool surface = m_s.compiled->intersect(ray, isect);
    if (m_s.compiled->hasVolumes()) {
        // Hacim yüzeyin önündeyse ve yeterince yoğunsa (8 denemenin en az ikisinde çarpışma,
        // opaklık ≳ %25) o seçilir: ince sis tıklamayı arkadaki nesneye bırakır.
        const float tSurf = surface ? (isect.point - origin).length() : INFINITY_F;
        const GridVolume* best = nullptr;
        int bestHits = 0;
        float bestT = 0.0f;
        struct Count { const GridVolume* v; int n; float tSum; };
        std::vector<Count> counts;
        for (int s = 0; s < 8; ++s) {
            const VolumeSet::Hit h = m_s.compiled->volumes().sample(origin, dir, tSurf,
                                                                    VolumeSet::seedFrom((static_cast<float>(s) + 0.5f) / 8.0f, origin));
            if (!h.volume) continue;
            auto it = std::find_if(counts.begin(), counts.end(), [&](const Count& c) { return c.v == h.volume; });
            if (it == counts.end()) {
                counts.push_back({h.volume, 1, h.t});
            } else {
                ++it->n;
                it->tSum += h.t;
            }
        }
        for (const Count& c : counts) {
            if (c.n < 2 || c.n <= bestHits) continue;
            best = c.v;
            bestHits = c.n;
            bestT = c.tSum / static_cast<float>(c.n);
        }
        if (best) {
            if (hitPoint) *hitPoint = origin + dir * bestT;
            if (hitNormal) *hitNormal = -dir;
            return best->nodeUid();
        }
    }
    if (!surface) return 0;
    if (hitPoint) *hitPoint = isect.point;
    if (hitNormal) *hitNormal = isect.normal.dot(ray.direction) > 0.0f ? -isect.normal : isect.normal; // bakana dönük
    // Geometrik normal ışınla aynı yöne bakıyorsa modelin "arkasına" (ters sarım ya da içi) tıklandı.
    if (backFace) *backFace = (isect.ng.lengthSquared() > 0.0f ? isect.ng : isect.normal).dot(dir) > 0.0f;
    return m_s.compiled->nodeUidOf(isect);
}

// Yansıma yerleştirme (hesap placeLightForHighlight'ta). Uzaklık korunur ki aydınlık değişmesin;
// pürüzlü yüzeyde parlama genişler ama yeri aynı kalır.
void Application::placeHighlight(const Vec3f& point, const Vec3f& normal) {
    if (m_s.selKind != SelectionKind::Light || m_s.selLight < 0 || m_s.selLight >= static_cast<int>(m_s.lights.size())) {
        setStatus("Önce yerleştirilecek ışığı seçin", true);
        return;
    }
    pushUndo();
    LightDesc& l = m_s.lights[static_cast<size_t>(m_s.selLight)];
    const AABB b = m_s.graph.worldBounds();
    const Vec3f r = placeLightForHighlight(l, m_s.camera.position(), point, normal, std::max(0.5f, (b.pMax - b.pMin).length()));
    markDocumentChanged();
    setStatus("Işık yerleştirildi: \"" + l.name + "\" yansıması tıklanan noktada" +
              (r.y < -0.2f ? " (ışık zeminin altında kaldı; daha yukarıdan bir noktaya tıklayın)" : ""), r.y < -0.2f);
}

void Application::applyTwoPointPerspective() {
    OrbitCamera& c = m_s.camera;
    if (c.orthographic) return;
    // Bakışın aşağı/yukarı açısı α; yatay bakışa getirilince konu kare merkezinden tan(α) kadar
    // kayar. Dikey kaydırma bunu karşılar: shiftY = −tan(α) / (2·tan(fov/2)) (kare yüksekliği cinsinden).
    const Vec3f eye = c.position(), target = c.targetVec();
    const Vec3f d = target - eye;
    const float horiz = std::sqrt(d.x * d.x + d.z * d.z);
    if (horiz < 1e-4f) {
        setStatus("Tam yukarıdan/aşağıdan bakışta iki noktalı perspektif yapılamaz", true);
        return;
    }
    pushUndo();
    const float tanA = d.y / horiz; // yukarı bakış pozitif
    const float tanHalf = std::tan(c.fov * DEG_TO_RAD * 0.5f);
    c.shiftY = std::clamp(tanA / (2.0f * tanHalf) + c.shiftY, -2.0f, 2.0f);
    // Göz yerinde, hedef göz yüksekliğine iner: θ = 90° (yatay).
    const Vec3f newTarget(target.x, eye.y, target.z);
    c.target[0] = newTarget.x;
    c.target[1] = newTarget.y;
    c.target[2] = newTarget.z;
    c.radius = horiz;
    c.theta = 0.5f * PI;
    c.phi = std::atan2(eye.z - newTarget.z, eye.x - newTarget.x);
    setStatus("İki noktalı perspektif: dikeyler paralel (lens kaydırma " + std::to_string(c.shiftY).substr(0, 5) + ")");
}

// ── Proje ────────────────────────────────────────────────────────────────

ProjectData Application::currentProjectData() const {
    ProjectData d;
    d.camera = cameraJson(m_s.camera);
    d.render = {{"toneMap", static_cast<int>(m_s.settings.tmo)}, {"ocio", ocioViewToJson(m_s.settings.ocio)},
                {"exposure", m_s.settings.exposure},
                {"photoExposure", {{"enabled", m_s.settings.photo.enabled}, {"fNumber", m_s.settings.photo.fNumber},
                                   {"shutter", m_s.settings.photo.shutterSeconds}, {"iso", m_s.settings.photo.iso}}},
                {"maxBounces", m_s.settings.maxBounces}, {"denoise", m_s.denoise},
                {"imager", imagerToJson(m_s.imager)}, {"clampIndirect", m_s.settings.clampIndirect},
                {"caustics", m_s.settings.caustics},
                {"adaptive", m_s.settings.adaptiveSampling}, {"noiseThreshold", m_s.settings.noiseThreshold},
                {"pixelFilter", pixelFilterName(m_s.settings.filter.type)}, {"filterWidth", m_s.settings.filter.width},
                {"sampler", samplingPatternName(m_s.settings.samplingPattern)}, {"lightMix", m_s.lightMix},
                {"pathGuiding", m_s.settings.pathGuiding}, {"motionBlur", m_s.settings.motionBlur},
                {"shutterAngle", m_s.settings.shutterAngle}, {"activeTrack", m_s.activeTrack},
                // Render penceresi: photon_render aynı paketi bu ayarlarla render eder (scene/render_job.h).
                // Cihaz, GPU modu ve dosya yolu bu makineye özgü, projeye girmez.
                {"output", {{"width", m_s.output.width}, {"height", m_s.output.height},
                            {"spp", m_s.output.spp}, {"format", m_s.output.format}, {"passes", m_s.output.passes},
                            {"denoise", m_s.output.denoise}, {"maxSeconds", m_s.output.maxSeconds},
                            {"turntableSpp", m_s.output.turntableSpp}}}};
    {
        json cams = json::array();
        for (const auto& sc : m_s.savedCameras) cams.push_back({{"name", sc.name}, {"camera", cameraJson(sc.cam)}});
        d.render["cameras"] = cams;
    }
    d.environment = m_s.environment;
    d.lights = m_s.lights;
    d.cameraTracks = m_s.cameraTracks;
    d.looks = m_s.looks;
    return d;
}

fs::path Application::recoveryFile() const {
    return pathFromUtf8(m_s.userDir) / "autosave" / "recovery.photon";
}

void Application::discardRecovery() {
    if (!m_ownsRecovery || m_recoveryPending) return;
    std::error_code ec;
    fs::remove(recoveryFile(), ec);
}

// ponytail: tek kurtarma dosyası: aynı anda iki pencere birbirininkini ezer ve ikinci açılış
// ötekinin canlı dosyasını sorar. Gerekirse süreç kimliğiyle adlandır, ölü süreçlerinkini sor.
void Application::tickAutosave(float dt) {
    m_autosaveTimer += dt;
    if (m_autosaveTimer < kAutosaveSeconds || m_autosaveBusy) return;
    m_autosaveTimer = 0.0f;
    if (!m_ownsRecovery || m_recoveryPending || !m_s.documentDirty) return;
    if (m_matPreview.uid) { // sürüklenen malzemenin önizlemesi belgeye yazılmasın: birazdan yeniden
        m_autosaveTimer = kAutosaveSeconds - 2.0f;
        return;
    }
    m_autosaveBusy = true;
    // Geri al yığınıyla aynı anlık görüntü: geometri paylaşılır, kopya ucuz. Yazım arka planda;
    // büyük gömülü geometride JSON saniyeler sürebilir, arayüz takılmaz.
    auto snapshot = std::make_shared<SceneGraph>();
    snapshot->setRoot(SceneGraph::cloneTree(*m_s.graph.root(), true));
    auto data = std::make_shared<ProjectData>(currentProjectData());
    data->render["recoveryOrigin"] = m_s.projectPath;
    runAsync("Otomatik kayıt", [this, snapshot, data, file = recoveryFile()]() -> std::function<void()> {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        std::string err;
        const bool ok = ::photon::saveProject(pathToUtf8(file), *snapshot, *data, &err);
        return [this, ok, err] {
            m_autosaveBusy = false;
            if (!ok) setStatus("Otomatik kayıt yazılamadı: " + err, true);
        };
    });
}

void Application::confirmDiscard(std::function<void()> action) {
    if (m_s.documentDirty) m_pendingDiscard = std::move(action);
    else action();
}

bool Application::saveProject() {
    if (m_s.projectPath.empty()) return saveProjectAs();
    const ProjectData d = currentProjectData();
    std::string err;
    std::vector<std::string> warnings;
    // Paket (.photonpack): dokular, HDRI, IES ve geometri dosyanın içinde; değilse JSON proje.
    const bool package = isPackageFile(m_s.projectPath);
    const bool ok = package ? savePackage(m_s.projectPath, m_s.graph, d, &err, &warnings)
                            : ::photon::saveProject(m_s.projectPath, m_s.graph, d, &err);
    if (!ok) {
        setStatus("Kaydedilemedi: " + err, true);
        return false;
    }
    m_s.documentDirty = false;
    discardRecovery();
    addRecent(m_s.projectPath);
    std::string msg = (package ? "Paket kaydedildi: " : "Kaydedildi: ") + ui::fileName(m_s.projectPath);
    for (const auto& w : warnings) msg += "  ·  " + w;
    setStatus(msg, !warnings.empty());
    m_saveWarnings = std::move(warnings);
    return true;
}

bool Application::saveProjectAs() {
    // Yeni sahne tek dosyaya kaydedilir, içinde her şey vardır. Dosyaları yolla gösteren .photon, yalnız belge zaten
    // öyleyse ya da kullanıcı seçerse: taşınınca dokularını kaybeder.
    const bool linked = !m_s.projectPath.empty() && !isPackageFile(m_s.projectPath);
    std::string path = m_s.projectPath.empty() ? "urun.photonpack" : m_s.projectPath;
    FileDialogFilter f[] = {{"Photon sahnesi (dokular ve modeller içinde)", "*.photonpack"},
                            {"Photon projesi (dokular ve modeller dışarıda)", "*.photon"}};
    if (linked) std::swap(f[0], f[1]); // pencerenin varsayılan uzantısı ilk türdür
    if (!showFileDialog(path, FileDialogMode::Save, "Sahneyi kaydet", f, 2)) return false;
    return saveProjectTo(path);
}

bool Application::saveProjectTo(const std::string& path) {
    const std::string before = std::exchange(m_s.projectPath, path);
    if (saveProject()) return true;
    m_s.projectPath = before;
    return false;
}

bool Application::savePackageAs() {
    std::string path = m_s.projectPath.empty() ? "urun.photonpack"
                                               : pathToUtf8(pathFromUtf8(m_s.projectPath).replace_extension(".photonpack"));
    FileDialogFilter f[] = {{"Photon paketi (dokular ve modeller içinde)", "*.photonpack"}};
    if (!showFileDialog(path, FileDialogMode::Save, "Paket olarak kaydet", f, 1)) return false;
    if (!isPackageFile(path)) path += ".photonpack";
    return saveProjectTo(path);
}

void Application::openProjectDialog() {
    confirmDiscard([this] {
        std::string path = m_s.projectPath;
        FileDialogFilter f[] = {{"Photon sahnesi", "*.photonpack;*.photon"}, {"Tüm dosyalar", "*.*"}};
        if (showFileDialog(path, FileDialogMode::Open, "Proje aç", f, 2)) openProject(path);
    });
}

bool Application::openProject(const std::string& path, bool recovery) {
    ProjectData d;
    std::string err;
    SceneGraph loaded;
    bool ok = false;
    try { // bozuk dosya açık belgeyi kapatmasın
        ok = isPackageFile(path) ? loadPackage(path, loaded, d, &err) : loadProject(path, loaded, d, &err);
    } catch (const std::exception& e) {
        err = std::string("Proje açılamadı: ") + e.what();
    }
    if (!ok) {
        setStatus(err.empty() ? "Proje açılamadı" : err, true);
        return false;
    }
    m_s.graph.setRoot(SceneGraph::cloneTree(*loaded.root(), false));
    m_s.lights = d.lights;
    m_s.environment = d.environment;
    m_s.cameraTracks = d.cameraTracks;
    resetLooks(d.looks);
    m_s.activeTrack = m_s.cameraTracks.empty() ? -1 : 0;
    m_s.animTime = 0.0f;
    m_s.animPlaying = false;
    m_s.showTimeline = !m_s.cameraTracks.empty();
    // Kamera ve render alanları uygulamaya özgü ve serbest biçimli: yanlış türde bir değer (ör.
    // NaN'ın JSON'da null yazılması) eskiden istisnayla uygulamayı kapatıyordu. O ana kadar
    // okunanlar kalır, kalanı varsayılanda kalır, kullanıcıya uyarı gösterilir.
    try {
    readCamera(d.camera, m_s.camera);
    m_s.settings.tmo = static_cast<ToneMapOperator>(
        std::clamp(d.render.value("toneMap", static_cast<int>(m_s.settings.tmo)), 0, kToneMapOperatorMax));
    m_s.settings.ocio = ocioViewFromJson(d.render.value("ocio", json::object()));
    m_s.settings.exposure = d.render.value("exposure", m_s.settings.exposure);
    m_s.settings.photo = PhotoExposure{};
    if (auto pe = d.render.find("photoExposure"); pe != d.render.end() && pe->is_object()) {
        PhotoExposure& ph = m_s.settings.photo;
        ph.enabled = pe->value("enabled", false);
        ph.fNumber = std::clamp(pe->value("fNumber", ph.fNumber), 0.5f, 64.0f);
        ph.shutterSeconds = std::clamp(pe->value("shutter", ph.shutterSeconds), 1e-5f, 60.0f);
        ph.iso = std::clamp(pe->value("iso", ph.iso), 25.0f, 409600.0f);
    }
    m_s.settings.maxBounces = std::clamp(d.render.value("maxBounces", m_s.settings.maxBounces), 1, 256);
    m_s.imager = imagerFromJson(d.render.value("imager", json::object()));
    m_s.settings.clampIndirect = d.render.value("clampIndirect", 0.0f);
    m_s.settings.caustics = d.render.value("caustics", false); // alanı olmayan eski projenin görüntüsü değişmez
    m_s.settings.adaptiveSampling = d.render.value("adaptive", m_s.settings.adaptiveSampling);
    m_s.settings.noiseThreshold = d.render.value("noiseThreshold", m_s.settings.noiseThreshold);
    // Filtre alanı olmayan eski projeler kutu filtreyle render edilmişti; öyle kalır.
    {
        PixelFilter pf{PixelFilterType::Box, 1.0f};
        const std::string name = d.render.value("pixelFilter", std::string("box"));
        if (parsePixelFilter(name.c_str(), pf.type)) pf.width = d.render.value("filterWidth", pf.type == PixelFilterType::Box ? 1.0f : 1.5f);
        m_s.settings.filter = pf;
    }
    // Örnekleme deseni yalnız gürültünün dağılımını değiştirir (beklenen görüntü aynı); alanı
    // olmayan eski projeler de varsayılan mavi gürültüyle açılır.
    {
        SamplingPattern sp = SamplingPattern::BlueNoise;
        parseSamplingPattern(d.render.value("sampler", std::string("blue-noise")).c_str(), sp);
        m_s.settings.samplingPattern = sp;
    }
    m_s.settings.pathGuiding = d.render.value("pathGuiding", m_s.settings.pathGuiding);
    m_s.settings.motionBlur = d.render.value("motionBlur", m_s.settings.motionBlur);
    m_s.settings.shutterAngle = std::clamp(d.render.value("shutterAngle", m_s.settings.shutterAngle), 0.0f, 360.0f);
    if (!m_s.cameraTracks.empty())
        m_s.activeTrack = std::clamp(d.render.value("activeTrack", 0), 0, static_cast<int>(m_s.cameraTracks.size()) - 1);
    m_s.denoise = d.render.value("denoise", m_s.denoise);
    m_s.lightMix = d.render.value("lightMix", false);
    m_s.lightMixSolo = -1;
    if (auto o = d.render.find("output"); o != d.render.end() && o->is_object()) {
        // Sınırlar projectOutput (render_job.cpp) ile aynı: paket başkasından gelebilir.
        m_s.output.width = std::clamp(o->value("width", m_s.output.width), 16, 16384);
        m_s.output.height = std::clamp(o->value("height", m_s.output.height), 16, 16384);
        m_s.output.spp = std::clamp(o->value("spp", m_s.output.spp), 1, 65536);
        m_s.output.format = std::clamp(o->value("format", m_s.output.format), 0, 2);
        m_s.output.passes = o->value("passes", m_s.output.passes);
        m_s.output.denoise = o->value("denoise", m_s.output.denoise);
        m_s.output.maxSeconds = std::max(0.0f, o->value("maxSeconds", m_s.output.maxSeconds));
        m_s.output.turntableSpp = std::clamp(o->value("turntableSpp", m_s.output.turntableSpp), 1, 65536);
    }
    m_s.savedCameras.clear();
    m_s.activeShot = -1;
    for (const auto& cj : d.render.value("cameras", json::array())) {
        AppState::SavedCamera sc;
        sc.name = cj.value("name", std::string("Kamera"));
        sc.cam = m_s.camera;
        readCamera(cj.value("camera", json::object()), sc.cam);
        m_s.savedCameras.push_back(sc);
    }
    } catch (const json::exception& e) {
        err += (err.empty() ? "" : "; ") + std::string("kamera/render ayarlarının bir kısmı okunamadı (") + e.what() + ")";
    }
    if (recovery) {
        const auto origin = d.render.find("recoveryOrigin");
        m_s.projectPath = origin != d.render.end() && origin->is_string() ? origin->get<std::string>() : std::string();
    } else {
        // Programla gelen örnek adsız açılır: Ctrl+S onun üzerine yazmasın, yeni dosya sorsun.
        std::error_code ec;
        const bool sample = fs::equivalent(fs::absolute(pathFromUtf8(path), ec).parent_path(), pathFromUtf8(m_s.assetsRoot) / "scenes", ec);
        m_s.projectPath = sample ? std::string() : path;
        if (!sample) addRecent(path);
    }
    m_s.undo.clear();
    clearSelection();
    m_fileWatcher.sync(m_s.graph);
    markDocumentChanged();
    m_s.documentDirty = recovery;
    if (recovery) setStatus("Otomatik kayıt kurtarıldı; saklamak için kaydedin", !err.empty());
    else setStatus(err.empty() ? "Proje açıldı: " + ui::fileName(path) : "Proje açıldı, uyarılar: " + err, !err.empty());
    return true;
}

bool Application::pickSurfaceExcluding(float u, float v, const std::unordered_set<uint64_t>& skip, Vec3f& point,
                                       Vec3f& normal) {
    const float aspect = m_s.viewportPxH > 0 ? static_cast<float>(m_s.viewportPxW) / m_s.viewportPxH : 1.0f;
    CameraParams p = cameraParams();
    p.apertureRadius = 0.0f;
    auto cam = makeCamera(p, aspect);
    Ray ray = cam->generateRay(u, 1.0f - v, Vec2f(0.5f, 0.5f));
    const Vec3f dir = ray.direction.normalized();
    if (m_s.compiled) {
        // Sürüklenen nesnenin kendi yüzeyleri atlanır: ışın isabetin hemen arkasından sürdürülür.
        Vec3f o = ray.origin;
        for (int i = 0; i < 64; ++i) {
            Ray r(o, dir);
            SurfaceInteraction isect;
            if (!m_s.compiled->intersect(r, isect)) break;
            if (!skip.count(m_s.compiled->nodeUidOf(isect))) {
                point = isect.point;
                normal = isect.normal.dot(dir) > 0.0f ? -isect.normal : isect.normal; // bakana dönük
                return true;
            }
            const float t = (isect.point - o).length();
            o = isect.point + dir * (1e-4f * (1.0f + t));
        }
    }
    // Hiçbir yüzey yok (zemin kapalı, boş sahne): y = 0 düzlemi.
    if (dir.y < -1e-5f) {
        const float t = -ray.origin.y / dir.y;
        if (t > 0.0f) {
            point = ray.origin + dir * t;
            normal = Vec3f(0.0f, 1.0f, 0.0f);
            return true;
        }
    }
    return false;
}

SceneNode* Application::sourceRootOf(SceneNode* node) {
    for (SceneNode* n = node; n && n->parent; n = n->parent)
        if (!n->sourcePath.empty()) return n;
    return nullptr;
}

// Kaynaktan yenile / başka dosyayla değiştir. Dosya arka planda okunur; düğüm UI thread'inde
// yerinde değiştirilir (replaceImportedNode).
void Application::reimportSource(uint64_t uid, const std::string& newPath) {
    SceneNode* cur = m_s.graph.findByUid(uid);
    SceneNode* root = cur ? sourceRootOf(cur) : nullptr;
    if (!root && newPath.empty()) {
        setStatus("Bu nesnenin kaynak dosyası yok", true);
        return;
    }
    SceneNode* target = root ? root : cur;
    if (!target) return;
    const bool same = newPath.empty();
    const std::string path = same ? target->sourcePath : newPath;
    std::error_code ec;
    if (!std::filesystem::exists(pathFromUtf8(path), ec)) {
        setStatus("Kaynak dosya bulunamadı: " + path, true);
        return;
    }
    ModelImportOptions options;
    if (target->cadQuality >= 0) options.cadQuality = static_cast<CadQuality>(std::clamp(target->cadQuality, 0, 3));
    options.legacyFlatGltf = same && target->legacyFlatImport;
    const uint64_t targetUid = target->uid;
    runAsync((same ? "Yeniden yükleniyor: " : "Değiştiriliyor: ") + ui::fileName(path),
             [this, path, options, targetUid, same]() -> std::function<void()> {
        auto err = std::make_shared<std::string>();
        auto holder = std::make_shared<std::unique_ptr<SceneNode>>(importModelFile(path, err.get(), options));
        return [this, holder, err, targetUid, same, path] {
            if (!*holder) {
                setStatus(err->empty() ? "Model yüklenemedi" : *err, true);
                return;
            }
            replaceImportedNode(targetUid, std::move(*holder), same);
            if (!same) addRecent(path);
        };
    });
}

// Yenilenen model eskisinin yerine geçer. Aynı kaynakta kullanıcının dönüşümü (yer, döndürme,
// birim düzeltmesi) aynen korunur. Başka dosyada yeni modelin kendi dönüşümü geçerlidir ama
// tabanının ortası eskisinin durduğu yere gelir. İki durumda da malzemeler parça adına göre,
// ad (aynı kaynakta), görünürlük ve özel pivot korunur.
void Application::replaceImportedNode(uint64_t oldUid, std::unique_ptr<SceneNode> node, bool sameSource) {
    SceneNode* old = m_s.graph.findByUid(oldUid);
    if (!old || !old->parent || !node) return;
    pushUndo();
    size_t parts = 0;
    forEachMesh(*node, [&](SceneNode&) { ++parts; });
    const size_t kept = transferMaterialsByName(*old, *node);
    SceneNode* parent = old->parent;
    node->visible = old->visible;
    node->visibilityMask = old->visibilityMask;
    if (sameSource) {
        node->name = old->name;
        node->localTransform = old->localTransform;
        node->hasPivot = old->hasPivot;
        node->pivot = old->pivot;
    } else {
        // Eski modelin dünya uzayındaki taban ortası hedef; yeni model ebeveynin uzayına taşınır.
        const AABB oldBox = SceneGraph::nodeWorldBounds(*old);
        node->parent = parent;
        const AABB newBox = SceneGraph::nodeWorldBounds(*node);
        if (oldBox.pMin.x <= oldBox.pMax.x && newBox.pMin.x <= newBox.pMax.x) {
            const Vec3f oc = oldBox.centroid(), nc = newBox.centroid();
            const Vec3f shift(oc.x - nc.x, oldBox.pMin.y - newBox.pMin.y, oc.z - nc.z);
            const Mat4f world = Transform::translate(shift).matrix() * node->worldTransform().matrix();
            node->localTransform = Transform(parent->worldTransform().inverseMatrix() * world);
        }
    }
    const uint64_t uid = node->uid;
    node->parent = parent;
    for (auto& [key, liveUid] : m_liveNodes)
        if (liveUid == oldUid) liveUid = uid;
    for (auto& c : parent->children)
        if (c.get() == old) {
            c = std::move(node); // eski düğüm burada silinir
            break;
        }
    if (m_s.unitHint.uid == oldUid) m_s.unitHint = AppState::UnitHint{};
    m_s.graph.bumpRevision();
    selectNode(uid);
    m_fileWatcher.sync(m_s.graph);
    markDocumentChanged();
    setStatus(std::string(sameSource ? "Kaynaktan yenilendi" : "Model değiştirildi") + " (" + std::to_string(parts) +
              " parça, " + std::to_string(kept) + " parçanın malzemesi korundu)");
}

void Application::openModelDialog() {
    std::string path;
    const std::string all = supportedModelPatterns();
    std::vector<FileDialogFilter> f = {{"3B modeller ve hacimler (FBX, USD, glTF, Alembic, OBJ, VDB, Max, Maya, Blender)", all.c_str()},
                                       {"FBX (Maya, 3ds Max, Blender, C4D)", "*.fbx"},
                                       {"3ds Max / Maya / Blender sahnesi (kurulu uygulamayla)", "*.max;*.ma;*.mb;*.blend"},
                                       {"Alembic önbelleği", "*.abc"},
                                       {"glTF 2.0", "*.gltf;*.glb"},
                                       {"Wavefront OBJ", "*.obj"}};
    if (vdbSupported()) f.push_back({"OpenVDB hacmi (duman, bulut, ateş)", "*.vdb"});
    f.push_back({"Tüm dosyalar", "*.*"});
    if (showFileDialog(path, FileDialogMode::Open, "Model içe aktar", f.data(), static_cast<int>(f.size()))) requestImport({path});
}

void Application::openHdrDialog() {
    std::string path;
    FileDialogFilter f[] = {{"HDR ortam haritası", "*.hdr;*.exr"}, {"Tüm dosyalar", "*.*"}};
    if (!showFileDialog(path, FileDialogMode::Open, "Ortam haritası aç", f, 2)) return;
    m_pendingDrops.push_back(path); // bırakma ile aynı yol: kütüphaneye ekle + uygula
}

void Application::exportViewport() {
    std::shared_ptr<const Image> hdr, alpha;
    m_s.viewport.lastImages(hdr, alpha);
    if (!hdr || hdr->width() <= 0) {
        setStatus("Henüz dışa aktarılacak görüntü yok", true);
        return;
    }
    std::string path = "goruntu.png";
    FileDialogFilter f[] = {{"PNG", "*.png"}, {"JPEG", "*.jpg"}, {"OpenEXR (HDR)", "*.exr"}};
    if (!showFileDialog(path, FileDialogMode::Save, "Viewport görüntüsünü kaydet", f, 3)) return;
    std::string ext = pathToUtf8(pathFromUtf8(path).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    bool ok = false;
    Image shown = *hdr;
    applyImager(shown, m_s.imager, m_s.settings.displayEV());
    if (ext == ".exr") ok = saveImageEXR(*hdr, path);
    else if (ext == ".jpg" || ext == ".jpeg") ok = saveImageJPG(shown, path, m_s.settings.tmo, m_s.settings.displayEV());
    else if (m_s.environment.background.mode == Background::Mode::Transparent && alpha)
        ok = saveImagePNGAlpha(shown, *alpha, path, m_s.settings.tmo, m_s.settings.displayEV());
    else ok = saveImagePNG(shown, path, m_s.settings.tmo, m_s.settings.displayEV());
    setStatus(ok ? "Kaydedildi: " + path : "Kaydedilemedi: " + path, !ok);
}

void Application::saveMaterialToLibrary(const std::string& name) {
    SceneNode* n = selectedNode();
    std::shared_ptr<Material> mat = n ? n->material : nullptr;
    if (n && !mat) forEachMesh(*n, [&](SceneNode& m) { if (!mat) mat = m.material; });
    if (!mat) return;
    MaterialPreset p = MaterialLibrary::presetFromMaterial(*mat, name);
    std::string error;
    if (m_s.materials.saveUserPreset(p, userMaterialDir(), &error)) {
        refreshMaterialThumb(p);
        setStatus("Kütüphaneye eklendi: " + name);
    } else {
        setStatus("Malzeme kaydedilemedi: " + error, true);
    }
}

} // namespace photon

namespace photon {

// Malzeme panosu: kopyalanan malzemenin bir KOPYASI saklanır (sonradan asıl malzeme
// düzenlense bile pano değişmez); yapıştırırken de yeni bir kopya atanır.
void Application::copyMaterial() {
    SceneNode* n = selectedNode();
    std::shared_ptr<Material> src;
    if (n) {
        std::function<void(SceneNode&)> find = [&](SceneNode& s) {
            if (!src && s.material) src = s.material;
            for (auto& c : s.children) find(*c);
        };
        find(*n);
    }
    if (!src) {
        setStatus("Kopyalanacak malzeme yok: önce bir parça seçin", true);
        return;
    }
    m_s.clipboardMaterial = cloneMaterial(*src);
    setStatus("Malzeme kopyalandı");
}

void Application::pasteMaterial() {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty() || !m_s.clipboardMaterial) {
        setStatus(m_s.clipboardMaterial ? "Yapıştırmak için bir parça seçin" : "Panoda malzeme yok", true);
        return;
    }
    pushUndo();
    // Tek kopya tüm seçime: yapıştırılan parçalar aynı malzemeyi paylaşır.
    auto mat = cloneMaterial(*m_s.clipboardMaterial);
    for (SceneNode* n : nodes) assignKeepingLabels(*n, mat);
    markDocumentChanged();
    setStatus(nodes.size() == 1 ? "Malzeme yapıştırıldı → " + nodes.front()->name
                                : "Malzeme yapıştırıldı → " + std::to_string(nodes.size()) + " nesne");
}

} // namespace photon
