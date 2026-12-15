// application.h — Masaüstü uygulamasının ana sınıfı.
//
// Uygulama tek bir sınıf, ama kodu sorumluluklarına göre birkaç dosyaya bölünmüş:
//   application.cpp   pencere, ImGui, ana döngü, kısayollar, ekran görüntüsü
//   scene_ops.cpp     belge işlemleri: içe aktarma, malzeme/ortam/stüdyo uygulama,
//                     ışıklar, seçim, geri al, sahne derleme, proje kaydet/aç
//   final_render.cpp  son render ve turntable (arka plan iş parçacığı)
//   ui_*.cpp          paneller: menü, kütüphane, viewport, sahne, özellikler, render
// Hepsi aynı AppState'i paylaşır; paneller yalnız UI thread'inde çalışır.
#pragma once

#include "app/app_state.h"
#include "app/file_watcher.h"
#include "app/live_link.h"
#include "scene/primitives.h"

#include <imgui.h>

#include <unordered_set>
#include <filesystem>
#include <functional>
#include <future>
#include <string>
#include <unordered_map>

struct GLFWwindow;

namespace photon {

struct LaunchOptions {
    std::string screenshotPath;  ///< Doluysa: kareleri çiz, ekran görüntüsü al, çık
    int screenshotSpp = 16;      ///< Görüntü almadan önce beklenen viewport örnek sayısı
    float screenshotTimeout = 60.0f;
    int windowW = 1600;
    int windowH = 940;
    std::string openPath;        ///< Açılışta yüklenecek proje ya da model
    std::string scene = "sample";///< Boş belge yerine: "sample" | "cornell" | "empty"
    std::string uiState;         ///< Ekran görüntüsü için: "render", "material", ...
    std::string saveProjectPath; ///< Açılış sahnesini bu .photon dosyasına kaydet (test/ölçüm)
};

struct ProjectData;

/// Kameranın proje JSON'u (scene_ops.cpp): projede, kayıtlı kameralarda ve varyasyonlarda ortak.
nlohmann::json cameraJson(const OrbitCamera& c);
void readCamera(const nlohmann::json& j, OrbitCamera& c);
/// Toplu render özeti: "3 varyasyon render edildi" ya da "Toplu render durdu: 1 / 3 ..." (looks.cpp).
std::string lookBatchSummary(const AppState::LookBatch& b);
/// Örnek etiket görüntüsü (saydam kenarlı rozet, 512×256 PNG): --ui labels denemesi ve belgeler için.
bool writeDemoLabelImage(const std::string& path);
/// Adlı parçalardan örnek cihaz (OBJ + MTL): --ui templates denemesi ve belgeler için.
bool writeDemoAssemblyObj(const std::string& path);
/// Son render'ın varsayılan dosyası: Resimler/PhotonEngine/render_<tarih-saat>.<uzantı> (final_render.cpp).
std::string defaultRenderPath(int format);

class Application {
public:
    explicit Application(LaunchOptions options = {});
    ~Application();
    int run();

    void onDrop(const std::vector<std::string>& paths);

private:
    GLFWwindow* m_window = nullptr;
    AppState m_s;
    LaunchOptions m_opts;
    std::vector<std::string> m_pendingDrops;
    unsigned int m_viewTex = 0;
    unsigned int m_gpuViewTex = 0; ///< RasterView'a ait GPU ton eşlenmiş görünüm dokusu (silinmez, F3.5)
    bool m_useGpuViewTex = false;
    ToneMapOperator m_lastGpuTmo = ToneMapOperator::PBRNeutral;
    float m_lastGpuEv = 0.0f;
    ImVec2 m_vpOrigin{0.0f, 0.0f}; ///< Son karede viewport'un ekran dikdörtgeni (dosya bırakma hedefi)
    ImVec2 m_vpSize{0.0f, 0.0f};
    int m_viewTexW = 0;
    int m_viewTexH = 0;
    bool m_viewHasAlpha = false;
    unsigned int m_checkerTex = 0;
    unsigned int m_logoTex = 0;
    bool m_layoutBuilt = false;
    // Tutamaç (gizmo): sürükleme boyunca sabit tutulan pivot matrisi. Her karede
    // değişim = yeni · eski⁻¹ seçili tüm düğümlere uygulanır (bkz. drawGizmo).
    Mat4f m_gizmoPivot = Mat4f::identity();
    bool m_gizmoUndoPushed = false;
    /// Yüzeye oturarak taşıma sürüklemesi (ui_viewport.cpp handleSurfaceDrag).
    struct SurfaceDrag {
        bool active = false;
        bool undoPushed = false;
        ImVec2 grabOffset{0.0f, 0.0f}; ///< imleç − nesnenin taban ortasının ekran izdüşümü (başta sıçramasın)
    } m_surfaceDrag;
    /// Etkileşimli viewport etiket tutamacı (F4.25: taşı / boyutlandır / döndür).
    struct LabelGizmo {
        int activeIndex = -1;
        int mode = 0; ///< 0 yok, 1 taşı, 2 boyutlandır, 3 döndür
        bool undoPushed = false;
        float startWidth = 0.1f;
        float startRotation = 0.0f;
        float startDistPx = 1.0f;
        float startAngleRad = 0.0f;
    } m_labelGizmo;
    SceneFileWatcher m_fileWatcher; ///< Kaynak model değişikliği izleyicisi (F4.34)
    float m_watchTimer = 0.0f;
    float m_modeBlend = 0.0f;       ///< Raster → Path-traced yumuşak geçiş (0..1, F8.6)
    ViewMode m_prevViewMode = ViewMode::Render;
    uint64_t m_treePendingUid = 0;    ///< Seçili satıra basıldı: bırakınca tek seçime in (sürüklenmediyse)
    RasterView m_raster;               ///< GPU görüntü modları (Katı, Tel kafes, Normaller, bindirme)
    bool m_rasterOk = false;           ///< Sürücü gerekli GL işlevlerini verdi mi
    unsigned int m_rasterTex = 0;      ///< Son GPU çiziminin dokusu (kimlik sabit kalır)
    // Gerçek zamanlı mod: ortam ve ton eşleme yalnız girdileri değişince yeniden hazırlanır.
    RasterView::Realtime m_rtInputs;
    std::string m_rtEnvKey;
    int m_rtLutOp = -1;
    uint64_t m_rtLutGen = 0;
    // OCIO görünümü paneli: yapılandırmanın içeriği yalnız yapılandırma değişince yeniden okunur.
    OcioConfigInfo m_ocioInfo;
    std::string m_ocioInfoFor;
    bool m_ocioInfoValid = false;
    void drawOcioViewProps();
    void drawExplodeGuides(const ImVec2& origin, const ImVec2& size);
    bool handleLabelGizmo(const ImVec2& origin, const ImVec2& size, bool hovered);
    size_t m_rasterTris = 0;           ///< Son GPU çizimindeki üçgen sayısı (rozet)
    /// ImGui::Render() sonrası, çizim listesi GPU'ya gitmeden hemen önce: GPU modunun
    /// dokusunu bu karenin kamerasıyla günceller (bir kare gecikme olmaz).
    void renderRasterView();

    // ── application.cpp ──
    void initWindow();
    void initImGui();
    void loadAssets();
    void frame(float dt);
    void handleShortcuts();
    void processDrops();
    void uploadViewportFrame();
    bool takeScreenshot(const std::string& path);
    void setStatus(const std::string& msg, bool error = false);
    std::string m_lastSceneWarning; ///< son gösterilen sahne uyarısı (aynısı her derlemede yinelenmez)

    /// Arka plan işi: @p work başka bir thread'de çalışır ve UI thread'inde çalıştırılacak
    /// bir "tamamlama" fonksiyonu döndürür (belge yalnız UI thread'inde değişir).
    void runAsync(std::string label, std::function<std::function<void()>()> work);
    void pollAsync();
    struct AsyncJob {
        std::string label;
        std::future<std::function<void()>> result;
    };
    std::vector<AsyncJob> m_jobs;
    void scanEnvironments();
    void scanFolderAssets();

    // ── scene_ops.cpp ──
public:
    // Paneller (ui_*.cpp) bunları çağırır.
    void rebuildScene(bool interactive = false);
    /// Yalnız ortam/gök/arka plan değiştiğinde BVH/Embree'yi yeniden kurmadan sahneyi yerinde günceller (F3.8).
    void updateEnvironmentFast(bool interactive = false);
    void compileIfDirty();
    /// Belgeden render sahnesi. isolate: malzemeler kopyalanır (son render için).
    std::shared_ptr<Scene> buildScene(bool isolate);
    void pushUndo();
    void undo();
    void redo();
    void markDocumentChanged(bool interactive = false);
    /// Birincil seçili düğüm (çoklu seçimde son tıklanan).
    SceneNode* selectedNode();
    /// Tüm seçili düğümler; içi de seçili grupların çocukları atılır, ağaç sırasıyla.
    std::vector<SceneNode*> selectedNodes();
    bool isNodeSelected(uint64_t uid) const;
    /// Tek seçim (öncekiler bırakılır). kGroundNodeUid zemini seçer.
    void selectNode(uint64_t uid);
    /// Ctrl+tık: seçime ekle / çıkar.
    void toggleNodeSelection(uint64_t uid);
    /// Shift+tık: çapadan bu düğüme kadar sahne panelinde görünen satırlar.
    void selectNodeRange(uint64_t uid);
    void selectAllNodes();
    void selectLight(int index);
    void clearSelection();
    /// Geri al/yinele sonrası artık var olmayan düğümleri seçimden çıkarır.
    void pruneSelection();

    // Sahne düzenleme (seçime uygulanır)
    void toggleSelectionVisibility();
    void isolateSelection();
    void showAllNodes();
    void groupSelection();
    void ungroupSelection();
    /// Sürükle-bırak: düğümleri @p newParent altına @p index sırasına taşır.
    void moveNodes(const std::vector<uint64_t>& uids, uint64_t newParentUid, size_t index);
    void beginRename();
    /// Temel şekil ekler. @p at doluysa tabanı o noktaya (sürükle-bırak), değilse
    /// sahnenin yanına; boyutu sahneye göre. Seçilir ve taşıma tutamacı açılır.
    void addPrimitive(PrimitiveKind kind, const Vec3f* at = nullptr);
    /// Görüntü modunu değiştirir (Render ↔ Kil sahneyi yeniden derler).
    void setViewMode(ViewMode mode);
    void newScene();
    void loadSampleScene();
    void loadCornellScene();
    /// Kütüphane modeli ya da proje: pencere yok, varsayılan seçenekler.
    bool importModel(const std::string& path, bool undoable = true, const Vec3f* placeAt = nullptr);
    /// Dışarıdan gelen dosyalar (bırakma, dosya diyaloğu): içe aktarma penceresi (ya da "bir daha
    /// sorma" seçiliyse doğrudan). @p dropPoint: viewport'ta bırakılan yer.
    void requestImport(const std::vector<std::string>& paths, const Vec3f* dropPoint = nullptr);
    void importWithOptions(const std::string& path, const ModelImportOptions& options, bool undoable,
                           const Vec3f* placeAt, const std::string& liveKey = {});
    // Canlı bağlantı (live_link.h): DCC'den gelen istekler
    void processLiveLink();
    void setLiveLink(bool enabled);
    void replaceLive(const std::string& liveKey, uint64_t oldUid, std::unique_ptr<SceneNode> node,
                     const std::vector<std::string>& warnings, ImportExtras* extras);
    void attachImported(const std::string& path, std::unique_ptr<SceneNode> node, bool undoable,
                        const std::vector<std::string>& warnings = {}, const Vec3f* placeAt = nullptr,
                        ImportExtras* extras = nullptr);
    ModelImportOptions importOptionsFor(const std::string& path) const;
    void drawImportDialog();
    void loadPrefs();
    void savePrefs();
    void addRecent(const std::string& path);
    enum class TextureSlot { Albedo, Normal, Roughness, Metalness, Opacity, Emission, Displacement };
    void applyMaterialPreset(uint64_t nodeUid, const MaterialPreset& preset);
    /// Kopyala-yaz (copy-on-write) eşzamansız doku yuvası yükleme: UI takılmaz ve hedef UID korunur (F1.3).
    void applyTextureSlotAsync(uint64_t nodeUid, TextureSlot slot, const std::string& path);
    /// MaterialX dosyasının malzemeleri kütüphaneye ("MaterialX" kategorisi); seçili parça varsa ilki ona.
    void importMaterialXFile(const std::string& path);
    void applyEnvironment(const EnvAsset& env);
    void applyEnvironmentNow(const EnvAsset& env);
    void applyStudio(const StudioPreset& studio);
    void addLight(LightDesc::Type type);
    void deleteSelection();
    void duplicateSelection();
    void frameSelection();
    void frameAll();
    void placeSelectionOnGround();
    void applyCameraPreset(const char* id);
    CameraParams cameraParams() const;
    CameraParams cameraParamsFor(const OrbitCamera& c) const;
    /// pickAt gibi ama @p skip kümesindeki düğümlerin (sürüklenen nesnenin) arkasına bakar; hiçbir
    /// yüzey yoksa zemin düzlemi (y = 0). Yüzeye oturarak taşıma için.
    bool pickSurfaceExcluding(float u, float v, const std::unordered_set<uint64_t>& skip, Vec3f& point, Vec3f& normal);
    /// Seçimin viewport sürüklemesiyle yüzeye oturarak taşınması; true: sürükleme sürüyor (kamera dönmez).
    bool handleSurfaceDrag(const ImVec2& origin, const ImVec2& size, bool hovered, bool gizmoBusy);
    /// İçe aktarılmış modeli kaynağından yeniden yükler (@p newPath boş) ya da başka bir dosyayla
    /// değiştirir; kullanıcının malzemeleri parça adına göre, yeri ve boyutu korunur.
    void reimportSource(uint64_t uid, const std::string& newPath = {});
    void replaceImportedNode(uint64_t oldUid, std::unique_ptr<SceneNode> node, bool sameSource);
    /// @p node'un ait olduğu içe aktarma kökü (sourcePath taşıyan ata ya da kendisi); yoksa nullptr.
    SceneNode* sourceRootOf(SceneNode* node);
    uint64_t pickAt(float u, float v, Vec3f* hitPoint = nullptr, Vec3f* hitNormal = nullptr,
                    bool* backFace = nullptr);
    /// Seçili ışığı, yansıması tıklanan noktada görünecek yere taşır (Maverick/KeyShot "highlight").
    void placeHighlight(const Vec3f& point, const Vec3f& normal);
    /// Kamerayı yatay bakışa getirir, konuyu kadrajda tutmak için dikey lens kaydırması uygular.
    void applyTwoPointPerspective();
    void drawCompositionGuides(const ImVec2& origin, const ImVec2& size);
    /// Gerçek zamanlı modun girdileri: ortam/LUT önbellekten, ışıklar ve zemin her kare.
    void prepareRealtime(const AABB& sceneBounds);
    void saveProjectAs();
    void savePackageAs();
    void saveProject();
    void openProjectDialog();
    /// @p recovery: otomatik kayıt dosyası açılıyor; belge asıl dosyasına bağlanır ve
    /// kaydedilene kadar kaydedilmemiş sayılır, son dosyalara eklenmez.
    bool openProject(const std::string& path, bool recovery = false);
    /// Belgede kaydedilmemiş değişiklik varsa önce sorar (Kaydet / Kaydetme / Vazgeç), yoksa
    /// @p action hemen çalışır. Çıkış, yeni sahne ve proje açma bundan geçer.
    void confirmDiscard(std::function<void()> action);
    void openModelDialog();
    void openHdrDialog();
    void openMaterialXDialog();
    void exportViewport();
    void saveMaterialToLibrary(const std::string& name);
    void copyMaterial();
    void pasteMaterial();
    template <typename F>
    void editLive(F&& fn) {
        m_s.viewport.edit(std::forward<F>(fn), true, SceneUpdateKind::Materials);
        m_s.documentDirty = true;
    }

    // ── looks.cpp: varyasyonlar ──
    /// Yeni / açılan belgenin varyasyonları (seçimler sıfırlanır, sıradaki toplu render bırakılır).
    void resetLooks(std::vector<Look> looks);
    /// Sahnenin şu anki halini yeni varyasyon olarak kaydeder (malzemeler ve görünürlük).
    void addLook();
    /// Varyasyonu uygular (geri alınabilir); kamera içeriyorsa kamerayı da.
    void applyLookAt(int index);
    /// Varyasyonu sahnenin şu anki haliyle günceller (adı ve içerdiği kısımlar kalır).
    void updateLook(int index);
    void deleteLook(int index);
    /// Seçili varyasyonları sırayla render eder (her biri ayrı dosya: <ad>_<varyasyon>.png).
    void startLookBatch(const std::vector<int>& indices);
    /// Ana döngüden: önceki render bitince sıradakini başlatır.
    void tickLookBatch();
    void cancelLookBatch();
    /// Toplu render sürüyor mu (sırada varyasyon var ya da sonuncusu render ediliyor).
    bool lookBatchActive() const { return m_s.lookBatch.running; }
    void drawLooksPanel(); ///< Özellikler → Varyasyonlar sekmesi

    // ── material_templates.cpp: malzeme şablonları ──
    void loadMaterialTemplates();
    const MaterialTemplate* findTemplate(const std::string& id) const;
    /// Şablon penceresini açar; @p targetUid uygulanacak düğüm (0 = tüm sahne).
    void openMaterialTemplates(uint64_t targetUid);
    /// Şablonu uygular (geri alınabilir) ve sonucu durum çubuğunda söyler.
    void applyTemplateTo(const MaterialTemplate& t, uint64_t targetUid);
    /// İçe aktarılan modele içe aktarma ayarlarındaki şablonu uygular; durum metnine eklenecek özet.
    std::string applyImportTemplate(SceneNode& imported);
    void drawMaterialTemplatesWindow();
    /// Şablon seçici (içe aktarma penceresi): @p allowNone "Yok" seçeneği ekler.
    bool templateCombo(const char* id, std::string& templateId, bool allowNone);
    /// Kütüphane malzemesi seçici (kategoriye göre, küçük resimli).
    bool libraryMaterialCombo(const char* id, std::string& materialId);

    // ── explode.cpp: patlatılmış görünüm ──
    /// Seçimin montajını bulur, seçer ve Nesne → Patlatılmış görünüm bölümünü açar.
    void openExplode(uint64_t uid);
    /// Patlatma miktarını ayarlayıp uygular (geri al noktası çağıranın işi).
    void setExplodeAmount(SceneNode& root, float amount, bool interactive = false);
    void drawExplodeSection(SceneNode& node);
    int explodeFrameCount() const;
    /// Montajın açılış / kapanış animasyonunu kare dizisi olarak render eder.
    void startExplodeAnimationRender(uint64_t rootUid);

    // ── labels.cpp: etiketler (logo, ürün etiketi) ──
    /// Parçanın malzemesine etiket ekler. Konum verilmezse parçanın ekrandaki ortasına, kameraya dönük.
    bool addLabel(uint64_t nodeUid, const std::string& image, const Vec3f* pointW = nullptr,
                  const Vec3f* normalW = nullptr, bool backFace = false);
    /// Yerleştirme kipindeki etiketi tıklanan noktaya taşır (dünya uzayında nokta ve yüzey normali).
    void placeLabelAt(uint64_t hitUid, const Vec3f& pointW, const Vec3f& normalW, bool backFace);
    void setLabelPlacement(Label& l, const SceneNode& node, const Vec3f& pointW, const Vec3f& normalW,
                           bool backFace);
    void drawLabelsSection(SceneNode& node, const std::shared_ptr<Material>& mat);
    /// Viewport'ta (u, v) noktasına görüntü bırakıldı: altında malzemeli bir parça varsa "etiket mi,
    /// taban rengi dokusu mu?" menüsünü açar ve true döner.
    bool openLabelDrop(const std::string& image, float u, float v);
    void drawLabelDropMenu(); ///< Viewport'a görüntü bırakınca açılan menü
    /// Aynı kontrolün ardışık değişikliklerini tek geri al adımında toplar (ui_properties.cpp).
    void coalescedUndo(unsigned int key);

    // ── final_render.cpp ──
    void startFinalRender();
    void startTurntable();
    // Kamera animasyonu (animation.cpp)
    void drawTimeline(const ImVec2& origin, const ImVec2& size);
    void tickAnimation(float dt);
    void applyTrackTime(float t);
    void startAnimationRender();
    bool m_animSmokeStarted = false; ///< --ui animrender denemesi başladı mı
    // Duman testleri (application.cpp smokeInput): --ui surfacedrag | reimport | pivot
    void smokeInput();
    int m_smokeStep = 0;             ///< 100 = bitti
    int m_smokeFrames = 0;
    ImVec2 m_smokeFrom{0.0f, 0.0f}, m_smokeTo{0.0f, 0.0f};
    std::shared_ptr<Material> m_smokeMaterial;
    Mat4f m_smokeMatrix = Mat4f::identity();
    uint64_t m_smokeUid = 0;
    LiveLinkServer m_liveLink;
    std::unordered_map<std::string, uint64_t> m_liveNodes; ///< "kaynak|ad" → canlı güncellenen düğüm
    int m_liveUpdates = 0; ///< yerinde güncelleme sayısı (--ui livelink denemesi bekler)
    void buildTrackFromSavedCameras();
    void cancelFinalRender();
    void joinFinalRender();

private:
    // ── ui_*.cpp ──
    void drawDockspace();
    void buildDefaultLayout(unsigned int dockId);
    void drawMenuBar();
    void drawStatusBar();
    void drawLibrary();
    void drawLibraryMaterials();
    void drawLibraryEnvironments();
    void drawLibraryStudios();
    void drawLibraryModels();
    void drawLibraryTextures();
    void drawViewport();
    void drawViewportOverlay(const ImVec2& origin, const ImVec2& size);
    void drawSelectionOutline(const ImVec2& origin, const ImVec2& size);
    void drawGizmo(const ImVec2& origin, const ImVec2& size);
    void drawWelcome(const ImVec2& origin, const ImVec2& size);
    void drawSceneTree();
    void drawProperties();
    void drawMaterialProps();
    void drawEnvironmentProps();
    void drawLightProps();
    void drawVolumeProps(SceneNode& node);
    void drawPhotoExposureProps(); ///< Görüntü sekmesi: diyafram, enstantane, ISO
    void drawSizeSection(SceneNode& node); ///< Nesne sekmesi: gerçek boyut, birim düzeltme, 90° döndürme
    void drawCameraProps();
    void drawImageProps();
    void drawRenderDialog();
    void drawAboutWindows();
    void drawDocumentDialogs();
    void drawCommandPalette();

    // ── Otomatik kayıt ve kurtarma (scene_ops.cpp) ──
    static constexpr float kAutosaveSeconds = 120.0f;
    ProjectData currentProjectData() const;
    std::filesystem::path recoveryFile() const;
    void discardRecovery();
    void tickAutosave(float dt);
    float m_autosaveTimer = 0.0f;
    bool m_autosaveBusy = false;
    bool m_ownsRecovery = false;    ///< Ekran görüntüsü çalıştırmaları kullanıcının dosyasına dokunmaz
    bool m_recoveryPending = false; ///< Soru cevaplanana dek dosya ne ezilir ne silinir
    bool m_cleanExit = false;       ///< run() istisnayla düşerse kurtarma dosyası kalmalı
    bool m_quitConfirmed = false;
    std::function<void()> m_pendingDiscard;
    bool textureSlot(const char* label, std::string& path);
};

} // namespace photon
