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

#include "ui/theme.h"
#include "app/app_state.h"
#include "core/platform/path.h"
#include "app/file_watcher.h"
#include "app/live_link.h"
#include "app/gl_texture.h"
#include "app/graph_worker.h"
#include "app/file_drag.h"
#include "app/material_preview.h"
#include "app/window_frame.h"
#include "scene/arrange.h"
#include "scene/image_styles.h"
#include "scene/light_mix.h"
#include "scene/material_starters.h"
#include "scene/texture_slots.h"
#include "scene/primitives.h"

#include <imgui.h>

#include <array>
#include <chrono>
#include <unordered_set>
#include <filesystem>
#include <functional>
#include <future>
#include <optional>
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
    std::string scene = "showcase";///< Boş belge yerine: "showcase" | "sample" | "cornell" | "empty"
    std::string uiState;         ///< Ekran görüntüsü için: "render", "material", ...
    std::string theme;           ///< "dark" | "light"; boş = kullanıcının tercihi
    std::string saveProjectPath; ///< Açılış sahnesini bu .photon dosyasına kaydet (test/ölçüm)
};

/// Dosya adından okunur ad: bilinen varlıkların Türkçe adı, yoksa "wood_table" → "Wood table".
std::string friendlyAssetName(const std::string& stem);

/// Proje dosyası mı (.photon ya da .photonpack)? Son dosyalar listesinde model ile ayırmak için.
bool isProjectPath(const std::string& path);

struct ProjectData;

/// Toplu render özeti: "3 görüntü render edildi" ya da "Toplu render durdu: 1 / 3 ..." (looks.cpp).
std::string batchSummary(const AppState::RenderBatch& b);
/// Örnek etiket görüntüsü (saydam kenarlı rozet, 512×256 PNG): --ui labels denemesi ve belgeler için.
bool writeDemoLabelImage(const std::string& path);
/// Adlı parçalardan örnek cihaz (OBJ + MTL): --ui templates denemesi ve belgeler için.
bool writeDemoAssemblyObj(const std::string& path);
/// Son render'ın varsayılan dosyası: Resimler/PhotonEngine/render_<tarih-saat>.<uzantı> (final_render.cpp).
std::string defaultRenderPath(int format);

/// Etkileşim denemesi olan --ui adları (smoke.cpp).
bool isSmokeUi(const std::string& ui);

class Application {
public:
    explicit Application(LaunchOptions options = {});
    ~Application();
    int run();

    /// @p x, y: bırakıldığı yer, pencere pikseli.
    void onDrop(const std::vector<std::string>& paths, float x, float y);
    void onFileHover(const std::vector<std::string>& paths, float x, float y);

private:
    GLFWwindow* m_window = nullptr;
    AppState m_s;
    LaunchOptions m_opts;
    std::vector<std::string> m_pendingDrops;
    ImVec2 m_dropAt{-FLT_MAX, -FLT_MAX}; ///< bırakıldığı yer; ImGui'nin imleci sürükleme boyunca pencerenin dışında kalır
    FileDrag m_fileDrag;
    unsigned int m_viewTex = 0;
    unsigned int m_gpuViewTex = 0; ///< RasterView'a ait GPU ton eşlenmiş görünüm dokusu (silinmez, F3.5)
    bool m_useGpuViewTex = false;
    ToneMapOperator m_lastGpuTmo = ToneMapOperator::PBRNeutral;
    float m_lastGpuEv = 0.0f;
    bool m_lastGpuClip = false;
    ImVec2 m_vpOrigin{0.0f, 0.0f}; ///< Son karede viewport'un ekran dikdörtgeni (dosya bırakma hedefi)
    ImVec2 m_vpSize{0.0f, 0.0f};
    int m_viewTexW = 0;
    int m_viewTexH = 0;
    bool m_viewHasAlpha = false;
    unsigned int m_checkerTex = 0;
    unsigned int m_logoTex = 0;
    bool m_layoutBuilt = false;
    bool m_running = false; ///< ana döngü başladı
    std::chrono::steady_clock::time_point m_lastFrame;
    bool m_resetLayout = false;     ///< menüden: panelleri varsayılan yerlerine koy
    bool m_redock = false;          ///< düzen sıfırlandı: alt pencereler kayıtlı yerlerine bakılmadan yerleşir
    bool m_uvDocked = false;       ///< UV penceresi bu oturumda yerine yerleştirildi mi
    // Tutamaç (gizmo): sürükleme boyunca sabit tutulan pivot matrisi. Her karede
    // değişim = yeni · eski⁻¹ seçili tüm düğümlere uygulanır (bkz. drawGizmo).
    Mat4f m_gizmoPivot = Mat4f::identity();
    bool m_gizmoUndoPushed = false;
    unsigned int m_viewportItem = 0; ///< görüntüyü kaplayan görünmez düğmenin ImGui kimliği (drawGizmo yok sayar)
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
    // ── uv_editor.cpp: UV penceresi, doku yerleşimi ──
    UvEditorState m_uvEditor;
    std::vector<std::pair<std::string, ImVec4>> m_uvWidgets; ///< tutamaçların ekran yeri (duman testleri)
    struct TexturePoint {
        uint64_t uid = 0;
        Vec3f point;
        Vec2f uv;             ///< yüzey UV'si (kutu eşlemede izdüşüm koordinatı)
        float density = 0.0f; ///< UV birimi / sahne birimi
        int axis = -1;        ///< kutu eşlemede baskın eksen; -1 = UV
    };
    struct TextureDrag {
        bool active = false, undoPushed = false;
        TexturePoint last;
        std::shared_ptr<Material> material;
    } m_textureDrag;
    bool pickTexturePoint(float u, float v, TexturePoint& out);
    bool handleTextureDrag(const ImVec2& origin, const ImVec2& size, bool hovered, bool gizmoBusy);
    void drawUvEditor();
    void drawTexturePlacement(const std::vector<SceneNode*>& parts, const std::shared_ptr<DisneyMaterial>& mat);
    /// Seçimdeki ilk yüzey malzemesi ve onu kullanan seçili mesh'ler.
    std::shared_ptr<DisneyMaterial> selectedTexturedParts(std::vector<SceneNode*>& parts);
    /// Parçalara UV üretir (Original: dosyadakine döner). Geri al noktası çağıranın işi.
    void applyUvProjection(const std::vector<SceneNode*>& nodes, const UvProjection& projection);
    /// Malzemeyi kullanan, UV'si olmayan parçalara kutu UV verir; düzeltilen parça sayısı.
    size_t ensureUvsFor(const Material* mat);

    // ── ui_arrange.cpp: yerleştirme araçları ──
    struct SnapLine { Vec3f a, b; };
    std::vector<SnapLine> m_snapLines;          ///< bu karede yapışılan hizalar (taşıma tutamacı)
    AABB m_gizmoStartBox = AABB::empty();       ///< sürükleme başındaki seçim kutusu
    Vec3f m_gizmoStartPos{0.0f};
    std::vector<AABB> m_gizmoNeighbors;         ///< seçilmeyen üst düzey nesnelerin kutuları (sürükleme başında)
    float m_quickBarW = 600.0f;
    std::vector<std::pair<std::string, ImVec2>> m_overlayButtons; ///< araç şeridi ve hızlı çubuk: ad ve ekran yeri (duman testleri tıklar)
    ArraySpec m_arraySpec;
    uint64_t m_arrayFor = 0;                    ///< aralık önerisi hangi nesne için hesaplandı
    std::shared_ptr<Material> m_pickedMaterial; ///< damlalığın aldığı malzeme
    std::string m_pickedName;
    /// Kütüphaneden sürüklenen malzemenin parçada canlı önizlemesi; bırakılmazsa eskisi döner.
    struct MaterialPreview {
        uint64_t uid = 0;
        std::string preset;
        std::vector<std::pair<uint64_t, std::shared_ptr<Material>>> saved;
        bool touched = false;   ///< bu karede de aynı parçanın üstünde
        uint64_t pendingUid = 0;
        float pendingTime = 0.0f;
    } m_matPreview;
    void shiftSelection(const Vec3f& delta, unsigned int undoKey = 0);
    void alignSelection(int axis, int edge);
    void distributeSelection(int axis);
    void rotateSelection(int axis, float degrees);
    void applyArray(const std::vector<Mat4f>& deltas);
    float moveStep() const; ///< adımlı taşıma: sahne boyuna göre yuvarlak bir uzunluk
    bool handleNudgeKeys();
    void drawQuickBar(const ImVec2& origin, const ImVec2& size);
    void drawAlignPopup();
    void alignMenuItems();
    void drawArrayWindow(const ImVec2& origin, const ImVec2& size);
    void drawArrangeOverlays(const ImVec2& origin, const ImVec2& size, bool hovered);
    void drawDropGhost(const ImVec2& origin, const ImVec2& size, float u, float v);
    void toggleMaterialPicker();
    void materialPickerClick(uint64_t uid, bool independent);
    void previewMaterial(uint64_t uid, const MaterialPreset& preset);
    void clearMaterialPreview();

    // ── ui_light_mix.cpp: canlı ışık karışımı ──
    std::vector<LightMixChannel> m_mixChannels; ///< derlenmiş sahnedeki kanallar (kazançların sırası)
    std::unordered_map<std::string, float> m_mixMuted; ///< kapatılan kanalın önceki kazancı
    std::vector<std::pair<std::string, ImVec4>> m_mixWidgets; ///< ad ve ekran dikdörtgeni (duman testleri)
    bool m_mixReveal = false;   ///< bir sonraki çizimde bölüm açılsın
    void setLightMix(bool on);
    void drawLightMix();

    // ── splash.cpp ve üst çubuk: kendi pencere çerçevemiz ──
    WindowFrame m_frame;
    WindowFrame::Placement m_windowPlacement; ///< tercihlerden: son kapanıştaki yer
    TexturePtr m_splashArt;                   ///< açılış görseli (Hakkında penceresi de kullanır)
    bool m_splashOn = false;
    bool m_inFrame = false;                   ///< iç içe kare çizilmesin (dosya penceresi kendi döngüsünü çalıştırır)
    double m_splashShown = 0.0;
    float m_splashFade = 0.0f;                ///< ana pencere açılırken görselin kalan saydamlığı
    void beginSplash();
    void splashStep(float progress, const char* text);
    /// @p focus: görselin yatayda kadrajda kalacak yeri (0..1), alan görselden darsa.
    void drawSplashArt(ImDrawList* dl, const ImVec2& a, const ImVec2& b, float alpha, float focus = 0.5f, float rounding = 0.0f) const;
    struct DemoScene {
        const char* name;
        std::string picture; ///< assets/branding altında
        std::function<void()> open;
        TexturePtr art;      ///< başlangıç ekranı ilk çizilirken yüklenir
    };
    std::vector<DemoScene> m_demos;
    bool m_demoArtLoaded = false;
    /// Programla gelen örnekler (showcase.cpp): başlangıç ekranı, Dosya menüsü ve kütüphane aynı listeyi gösterir.
    std::vector<DemoScene>& demoScenes();
    void drawHome();
    void drawAbout(const ImVec2& center);
    void endSplash();
    void paint();                             ///< süre ölçümü + frame() + ekrana verme
    void drawWindowButtons(float barHeight);

    // ── ui_shots.cpp: çekim şeridi, görüntü geçmişi, A/B karşılaştırma ──
    uint64_t m_docRev = 1;          ///< sahne her değiştiğinde artar (küçük resimlerin tazeliği)
    double m_docChangedAt = 0.0;
    bool m_shotsDocked = false;
    /// Süren son render'ın geçmişe eklenecek kimliği (startFinalRender doldurur).
    struct FinalPending {
        std::string name;
        OrbitCamera cam;
        ToneMapOperator tmo = ToneMapOperator::PBRNeutral;
        float ev = 0.0f;
    };
    std::optional<FinalPending> m_finalPending;
    std::vector<std::pair<std::string, ImVec4>> m_shotWidgets; ///< ad ve ekran dikdörtgeni (duman testleri)
    void touchDocument();
    /// Çekimin adı ve kamerası: @p index listenin sonundaysa yenisi eklenir.
    void storeShot(int index);
    void recallShot(int index);
    void deleteShot(int index);
    /// Eksik ya da eskimiş bir küçük resmi GPU ile çizer (kare başına en çok bir tane).
    void renderShotThumb();
    void drawShots();
    void drawSnapshotCards(float height);
    /// Ekrandaki görüntüyü geçmişe ekler.
    void takeSnapshot();
    /// Geçmişin başına ekler ve arka planda diske yazar. @p name boşsa sıradaki "Görüntü N".
    void addSnapshot(const std::string& name, const std::string& info, std::vector<uint8_t> px, int w, int h, const OrbitCamera& cam, bool final);
    /// Önceki oturumların görüntülerini (küçük resimleriyle) arka planda okur.
    void loadHistory();
    /// Tam görüntü; diskten gelmişse ilk istenişte okunur.
    const TexturePtr& snapshotTexture(AppState::Snapshot& s);
    void saveSnapshotName(AppState::Snapshot& s);
    void removeSnapshots(const std::vector<int>& ids);
    bool inCompare(int id) const;
    /// Biten son render'ı geçmişe ekler (ana döngüden).
    void tickFinalSnapshot();
    AppState::Snapshot* findSnapshot(int id);
    void toggleCompare();
    void setCompareQuad(bool quad);
    void drawCompareImages(const ImVec2& origin, const ImVec2& size);
    void drawCompareControls(const ImVec2& origin, const ImVec2& size);

    RenderHistory m_history{userDataDir() / "history"};
    bool m_historyOnDisk = true; ///< duman testlerinde kapalı: önceki koşunun görüntüleri sayılmasın

    // ── ui_region.cpp: bölge render ──
    bool m_regionDragging = false;
    ImVec2 m_regionAnchor;
    float m_toolStripRight = 0.0f; ///< araç şeridinin sağ kenarı (ekran x'i): geniş çubuklar altına girmesin
    std::vector<std::pair<std::string, ImVec2>> m_viewWidgets; ///< görüntünün üstündeki tutamaçlar (duman testleri tutar)
    void toggleRegion();
    /// Bölge çizme kipi; açıkken true döner (kamera ve seçim beklemede).
    bool handleRegionDraw(const ImVec2& origin, const ImVec2& size, bool hovered);
    void drawRegion(const ImVec2& origin, const ImVec2& size);

    // ── ui_histogram.cpp ──
    std::shared_ptr<const ImageHistogram> m_histogram; ///< ekrandaki karenin
    ImVec2 m_histogramWidget;                          ///< kırpılma düğmesinin yeri (duman testi)
    void toggleHistogram();
    /// Kartı sağ üst köşesi @p topRight olacak şekilde çizer; alt kenarının y'sini döndürür.
    float drawHistogram(const ImVec2& topRight);

    // ── ui_viewcube.cpp: yön küpü ──
    struct CameraTurn {
        float t = 1.0f;              ///< 0..1; 1 = dönüş yok
        float theta0 = 0.0f, phi0 = 0.0f, theta1 = 0.0f, phi1 = 0.0f;
        float theta = 0.0f, phi = 0.0f; ///< son yazılan açılar (kamerayı başkası oynattıysa dönüş bırakılır)
    } m_cameraTurn;
    bool m_cubeHeld = false, m_cubeDragged = false;
    void drawViewCube(const ImVec2& origin, const ImVec2& size);
    void turnCameraTo(const Vec3f& dir);

    // ── ui_styles.cpp: görüntü stilleri ──
    std::vector<ImageStyle> m_styles;            ///< hazır stiller + kullanıcınınkiler
    std::vector<TexturePtr> m_styleThumbs;       ///< m_styles ile aynı sıra
    std::shared_ptr<const Image> m_styleHdr;     ///< küçük resimlerin çıktığı viewport görüntüsü
    Image m_styleSource;                         ///< onun küçültülmüşü
    double m_styleTime = -10.0;
    float m_styleEv = 0.0f;
    size_t m_styleNext = 0;
    std::vector<std::pair<std::string, ImVec4>> m_styleWidgets; ///< stil kimliği ve ekran dikdörtgeni (duman testleri)
    std::string m_styleName;                     ///< kaydedilecek stilin adı
    std::optional<ImageStyle> m_styleCustom;     ///< bir stile geçmeden önceki özel ayarlar
    void loadImageStyles();
    void applyImageStyle(const ImageStyle& style);
    void drawImageStyles();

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
    /// Belgeyi GPU ile verilen kameradan çizer; dönen doku bir sonraki çizime kadar geçerlidir (alttan üste).
    unsigned int renderRaster(const OrbitCamera& camera, int width, int height, ViewMode mode, bool overlay, bool highlight);

    // ── application.cpp ──
    void initWindow();
    void initImGui();
    void initGraphics(); ///< viewport'un GPU kaynakları (açılış ekranı görünürken)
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
    void loadShowcaseScene(); ///< showcase.cpp: ilk açılıştaki ürün sahnesi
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
    void openRecent(const std::string& path);
    void applyMaterialPreset(uint64_t nodeUid, const MaterialPreset& preset);
    /// Düğümün malzemesinde bir doku yuvası; dosya arka planda okunur (setMaterialMap).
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
    /// Kaydetme işlevleri: dosya penceresi iptal edildiyse ya da yazılamadıysa false.
    bool saveProjectAs();
    bool saveProjectTo(const std::string& path); ///< kaydedilemezse belge eski dosyasına bağlı kalır
    bool savePackageAs();
    bool saveProject();
    void openProjectDialog();
    /// @p recovery: otomatik kayıt dosyası açılıyor; belge asıl dosyasına bağlanır ve
    /// kaydedilene kadar kaydedilmemiş sayılır, son dosyalara eklenmez.
    bool openProject(const std::string& path, bool recovery = false);
    /// Belgede kaydedilmemiş değişiklik varsa önce sorar (Kaydet / Kaydetme / Vazgeç), yoksa
    /// @p action hemen çalışır. Çıkış, yeni sahne ve proje açma bundan geçer.
    void confirmDiscard(std::function<void()> action);
    void openModelDialog();
    void openHdrDialog();
    void exportViewport();
    void saveMaterialToLibrary(const std::string& name);
    void copyMaterial();
    void pasteMaterial();
    template <typename F>
    void editLive(F&& fn) {
        m_s.viewport.edit(std::forward<F>(fn), true, SceneUpdateKind::Materials);
        m_s.documentDirty = true;
        touchDocument();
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
    /// Seçili varyasyonları ve çekimleri sırayla render eder (her biri ayrı dosya: <ad>_<varyasyon>_<çekim>.png).
    /// İkisi de doluysa her varyasyon her çekimde; boş olan taraf sahnenin şu anki hâlidir.
    void startBatch(const std::vector<int>& looks, const std::vector<int>& shots);
    /// Ana döngüden: önceki render bitince sıradakini başlatır.
    void tickBatch();
    void cancelBatch();
    /// Toplu render sürüyor mu (sırada iş var ya da sonuncusu render ediliyor).
    bool batchActive() const { return m_s.batch.running; }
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
    /// Bitmiş kare dizisinin (dir/frame_0000.png …) yanına video.mp4 yazar; durum satırına eklenecek metni döndürür.
    static std::string writeFrameVideo(FinalRenderJob& job, const std::filesystem::path& dir, float fps);
    // Kamera animasyonu (animation.cpp)
    void drawTimeline(const ImVec2& origin, const ImVec2& size);
    void tickAnimation(float dt);
    void applyTrackTime(float t);
    void startAnimationRender();
    bool m_animSmokeStarted = false; ///< --ui animrender denemesi başladı mı
    // Duman testleri (application.cpp smokeInput): --ui surfacedrag | reimport | pivot
    void smokeInput();
    bool smokeScript();
    int m_smokeStep = 0;             ///< 100 = bitti
    int m_smokeFrames = 0;
    ImVec2 m_smokeFrom{0.0f, 0.0f}, m_smokeTo{0.0f, 0.0f};
    Vec2f m_smokeTex; ///< duman testi: imlecin altındaki doku koordinatı
    float m_smokeRepeat = 1.0f;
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
    void drawToolStrip(const ImVec2& at, float maxHeight);
    void drawViewModeMenu();
    void drawRenderStatsMenu();
    std::optional<ui::Theme> m_themePending;    ///< sıradaki karenin başında uygulanır
    void switchTheme(ui::Theme theme);
    void togglePanels();
    void setTool(int gizmoOp);
    /// Etkin aracın durum çubuğundaki tek satırlık kullanımı.
    std::string toolHint() const;
    std::string environmentName() const;
    float cardWidth() const;                    ///< kütüphane kartının en az genişliği (seçilen boya göre)
    std::vector<ImVec4> m_libraryTabs, m_propsTabs; ///< yan şeritlerdeki sekmelerin ekran yeri (duman testleri)
    ImVec2 m_libraryNew{0, 0};                  ///< "Yeni malzeme" düğmesinin ortası (duman testleri)
    ImVec2 m_libraryCard{0, 0};                 ///< ilk malzeme kartının ortası (duman testleri sürükler)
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
    void drawImageSettings();
    void drawRenderDialog();
    void drawRemoteRenderPopup();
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
    std::vector<std::string> m_saveWarnings; ///< son kaydın uyarıları (pakete girmeyen dosyalar)
    bool m_remoteRenderOpen = false;         ///< "Başka bilgisayarda render et" penceresi bu kare açılsın
    bool textureSlot(const char* label, std::string& path);

    // ── ui_material.cpp: malzeme düzenleyici ──
    /// Düzenlenen malzeme: sahnedeki bir parçanınki ya da atölyedeki taslak (uid 0). Aynı düzenleyici ikisinde
    /// de çalışır; geri al, canlı güncelleme ve yeniden derleme hedefe göre değişir.
    struct MaterialEdit {
        std::shared_ptr<Material> mat;
        uint64_t uid = 0;
        bool draft() const { return uid == 0; }
    };
    void drawMaterialEditor(MaterialEdit& e);
    void drawGlassEditor(MaterialEdit& e);
    /// Geri al noktası, değişiklikten ÖNCE. Aynı @p key ile ardışık değişiklikler tek adımdır; 0 = her zaman yeni adım.
    void materialUndo(const MaterialEdit& e, unsigned int key = 0);
    void materialLive(const MaterialEdit& e, const std::function<void()>& change);
    /// Kaydırıcıdan fazlası değişti (yeni doku, ışık yayma, geçirgenlik): sahne yeniden derlenir.
    void materialRebuild(const MaterialEdit& e);
    void materialReplace(MaterialEdit& e, const std::shared_ptr<Material>& fresh);
    /// Haritayı arka planda okuyup yuvaya koyar; boş yol kaldırır.
    /// @p findUdim: dosya bir UDIM setinin karosuysa setin tamamı bağlanır.
    void setMaterialMap(const MaterialEdit& e, TextureSlot slot, const std::string& path, bool findUdim = true);
    /// Dokuyu kütüphanenin listesine ekler; UDIM karosu setiyle, var olan bir kez.
    void addTexture(const std::string& file);
    /// Dokunun setindeki öteki haritaları da bağlar.
    void connectTextureSet(const MaterialEdit& e, const std::string& path);
    void drawMapButton(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot);
    void drawMapDetails(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot);
    /// Bağlı haritanın dosya adı; kanal, yön, tersi ve kaldırma.
    void drawMapFileLabel(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot);
    void drawMapControls(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot);
    void acceptMapDrop(const MaterialEdit& e, TextureSlot slot);
    /// "pick" açılır penceresi: kütüphanedeki dokular ve dosya seçimi. true: @p chosen doldu ya da @p remove istendi.
    bool texturePicker(const char* title, const std::string& current, bool removable, const std::function<bool(TextureRole)>& suits, std::string& chosen, bool& remove);
    /// Malzeme hâlâ sahnede ya da atölyede mi (arka plandaki yükleme bitince).
    bool materialAlive(const MaterialEdit& e) const;
    std::vector<std::pair<std::string, ImVec4>> m_matWidgets; ///< düzenleyicideki öğelerin ekran yeri (duman testleri)

    // ── ui_material_maps.cpp: harita yuvaları ve Gezgin'den bırakılan haritalar ──
    /// Ekranda görünen bir yuva: üstüne bırakılan dosya oraya girer.
    struct MapTarget {
        TextureSlot slot = TextureSlot::Count;
        ImVec4 rect;
        MaterialEdit edit;
    };
    std::vector<MapTarget> m_mapTargets;     ///< son çizilen karedeki yuvalar
    struct {
        ImVec4 rect;
        MaterialEdit edit;
    } m_matPanel;                            ///< sağdaki Malzeme sekmesi (görünüyorsa)
    struct {
        bool active = false, images = false, models = false;
        int count = 0;
        ImVec2 at{0, 0};
        TextureSlot slot = TextureSlot::Count; ///< imlecin altındaki yuva
        bool draft = false;
    } m_fileHover;                           ///< Gezgin'den sürüklenmekte olan dosyalar
    struct {
        TextureSlot slot = TextureSlot::Count;
        bool draft = false;
    } m_openPicker;                          ///< sonraki karede doku seçicisi açılacak yuva
    struct UnplacedMaps {
        struct Item {
            std::string path;
            TextureSlot slot = TextureSlot::Count;
        };
        std::vector<Item> items;
        MaterialEdit target;                 ///< boş: atölyedeki taslak
        uint64_t session = 0;
        bool open = false;
    } m_unplaced;                            ///< görevi adından anlaşılmayan, kullanıcıya sorulan haritalar
    std::vector<std::pair<std::string, ImVec4>> m_unplacedWidgets; ///< duman testleri
    void beginMapFrame();                    ///< her karenin başında: imlecin altındaki yuva, sonra liste sıfırlanır
    void addMapTarget(const MaterialEdit& e, TextureSlot slot, ImVec4 rect);
    const MapTarget* mapTargetAt(const ImVec2& at) const;
    bool overStudio(const ImVec2& at) const;
    /// Buraya bırakılan resim harita mıdır (atölye, yuva ya da Malzeme sekmesi)?
    bool takesMaps(const ImVec2& at) const;
    /// Bırakılan resimler bir yuvaya, atölyeye ya da Malzeme sekmesine gidiyorsa true; birden çok malzemenin
    /// setiyse ya da tek resim başka yere bırakıldıysa false (çağıran karar verir).
    bool dropImages(const std::vector<std::string>& images, const ImVec2& at);
    /// Haritaları arka planda okuyup yuvalarına dağıtır: adından, olmazsa görüntüsünden; kalanı sorulur.
    void placeMaps(const MaterialEdit& e, const std::vector<std::string>& files);
    /// Atölyede haritalardan yeni malzeme; @p files boşsa boş PBR malzemesi.
    void openMapMaterial(const std::vector<std::string>& files);
    void newMaterialFromMaps();              ///< dosya penceresiyle
    std::vector<std::string> chooseMaps(const char* title);
    /// Arka plan işi bitince hedefin bugünkü hâli; atölye kapandıysa ya da parça silindiyse mat boş.
    MaterialEdit liveTarget(const MaterialEdit& e, uint64_t session);
    void drawMapSlot(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot, float size);
    /// İki satırlık yuva: solda büyük küçük resim, adı ve dosyası; sağda @p control ve kanal/yön ayarları.
    void drawMapRow(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, TextureSlot slot, const char* label, const char* tip, const std::function<void()>& control);
    void drawMapsBar(const MaterialEdit& e);
    /// Başlangıç ekranının ilk seçeneği: haritalardan malzeme.
    void drawMapsCard();
    void drawMapDropOverlay(const ImVec2& a, const ImVec2& b, const char* text);
    void drawUnplacedMaps();

    // ── ui_material_studio.cpp: malzeme atölyesi, doku setleri, kendi malzemelerim ──
    struct MaterialStudio {
        bool open = false;
        bool starting = false;               ///< "nereden başlayalım?" ekranı
        bool focused = false;                ///< kısayollar atölyeye gider (Ctrl+Z taslağı geri alır)
        bool dirty = false;                  ///< kaydedilmemiş değişiklik
        bool askClose = false;
        std::function<void()> next;          ///< "kaydedilsin mi?" sorusundan sonra yapılacak iş
        bool applied = false;                ///< taslak parçaya uygulandı: sonraki değişikliğe kadar viewport da çalışır
        std::shared_ptr<Material> mat;
        MaterialPreset info;                 ///< ad, kategori, kimlik (kayıtlıysa), dosya
        std::vector<MaterialPreset> undo, redo;
        unsigned int undoKey = 0;
        double undoTime = -10.0;
        uint64_t rev = 1, shown = 0;         ///< taslağın sürümü ve önizlemesi istenen sürüm
        PreviewView look;                    ///< önizleme nesnesi, bakış ve ışığın yönü
        std::string modelPath;               ///< kullanıcının önizleme modeli (tercihlerde saklanır)
        bool modelLoading = false;
        bool lighting = false;               ///< sürükleme ışığı çeviriyor
        int previewSize = 0;
        ImVec4 rect{0, 0, 0, 0};             ///< pencerenin ekran yeri (üstüne bırakılan resim taslağa gider)
        StudioPreview preview;
        std::vector<MaterialStarter> starters;
        uint64_t session = 0;                ///< her açılışta artar: arka planda biten kayıt başka malzemeye yazmasın
        uint64_t saving = 0;                 ///< dokuları pişen, kaydı süren oturum
    } m_studio;

    // ── ui_material_graph.cpp: atölyenin düğüm görünümü ──
    struct GraphEditor {
        bool view = false;                   ///< atölye düğümleri gösteriyor
        Vec2f pan{0.0f, 0.0f};               ///< tuvalin ortasına göre, piksel
        float zoom = 1.0f;
        bool fit = true;                     ///< sonraki karede bütün grafik sığsın
        std::vector<int> sel;
        enum class Drag { None, Pan, Move, Box, Link } drag = Drag::None;
        ImVec2 from{0, 0};                   ///< sürüklemenin başladığı yer
        bool moved = false;
        int button = 0;
        int pinNode = 0;                     ///< çekilen bağın sabit ucu
        std::string pinKey;
        bool pinOut = false;
        GraphLink detached;                  ///< var olan bir bağın ucu tutuldu (from 0: yeni bağ)
        bool pending = false;                ///< eklenecek düğüm çekilen bağa takılır
        Vec2f menuAt{0.0f, 0.0f};
        std::string search;
        int menuNode = 0;                    ///< sağ tıklanan düğüm
        GraphLink menuLink;                  ///< sağ tıklanan bağ
        int rampStop = 0;
        std::shared_ptr<const MaterialGraph> seen; ///< hesabı istenen grafik
        const void* seenMat = nullptr;
        uint64_t rev = 0, shown = 0;
        uint64_t base = 0;                   ///< bundan eski sonuçlar önceki malzemenindir
        bool finalShown = true;
        bool fresh = false;                  ///< bu karede yeni sonuç geldi
        ImVec4 canvas{0, 0, 0, 0};           ///< tuvalin ekran yeri
        bool widen = false;                  ///< pencere düğümlere yetecek kadar büyüsün
        GraphWorker worker;
        std::shared_ptr<DisneyMaterial> warm;
        unsigned int atlas = 0;              ///< düğüm küçük resimleri tek dokuda
        int atlasRows = 0;
        std::unordered_map<int, int> thumbs;
        std::vector<std::pair<int, std::string>> problems;
        std::vector<std::pair<std::string, ImVec4>> widgets; ///< düğüm ve uçların ekran yeri (duman testleri)
        bool busy() const { return shown != rev || !finalShown; }
    } m_graph;
    /// Grafiği değiştirir: geri al adımı, yeni bağlanan ve boşalan yuvaların ayarları. @p affects: false = yalnız yerleşim.
    void graphEdit(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, unsigned int key, const std::function<void(MaterialGraph&)>& fn, bool affects = true);
    void pollGraph();                        ///< hesap ister, biten sonucu taslağa ve küçük resimlere koyar
    void setGraphView(bool on);
    void drawGraphToolbar(MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d);
    void drawGraphCanvas(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d);
    void drawGraphMenus(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d);
    void drawGraphPanel(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d);
    bool drawRampEditor(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, int node);
    int addGraphNode(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, const char* type, Vec2f at, const std::string& file = {});
    /// Atölyenin taslağını dosyalı dokularla verir: grafik varsa arka planda tam çözünürlükte pişer. @p then UI'da çalışır.
    void withStudioFiles(const std::string& label, std::function<void(const std::shared_ptr<Material>&)> then);
    void drawStudioInfo();
    /// Atölyede çalışılırken makinenin gücü önizlemeye gider; viewport'a dönülünce ya da uygulanınca o sürer.
    bool studioHoldsViewport() const { return (m_viewTex || m_gpuViewTex) && m_studio.open && m_studio.focused && m_studio.mat && !m_studio.starting && !m_studio.applied; }
    void openMaterialStudio();               ///< yeni malzeme: başlangıç seçimi
    void openNodeStudio();                   ///< yeni malzeme: boş düğüm grafiği
    /// @p asCopy: hazır malzemenin kopyası (kaydedince yeni malzeme olur).
    void openMaterialStudio(const MaterialPreset& preset, bool asCopy);
    void drawMaterialStudio();
    /// Kaydedilmemiş taslak varsa önce sorar, @p next yanıttan sonra çalışır; taslak yoksa false.
    bool keepDraft(std::function<void()> next);
    void drawStudioPreview(float side);
    /// Önizleme nesnesini seçen satır: hazır şekiller, dosyadan model, sahnedeki parça.
    void drawPreviewObjectPicker(float width);
    void setPreviewShape(PreviewShape shape);
    void loadPreviewModel(const std::string& path, bool show = true);
    void usePartAsPreview(const SceneNode& part);
    void studioUndo(bool redo);
    void saveStudioMaterial(bool closeAfter = false);
    std::string userMaterialDir() const;
    void exportMaterialDialog(const MaterialPreset& preset, bool materialX = false);
    void exportMaterialX(const MaterialPreset& preset, const std::string& path);
    void openMaterialFileDialog();           ///< .photonmat ve .mtlx
    void importMaterialPackageFile(const std::string& path);
    std::string m_deleteMaterial;            ///< silme onayı bekleyen malzeme (kimlik)
    void drawDeleteMaterialPrompt();
    void refreshMaterialThumb(const MaterialPreset& p);

    struct TextureSetsUi {
        bool open = false;
        std::vector<TextureSet> sets;
        std::vector<uint8_t> pick;
        int sel = 0;
        bool focused = false;
        ImVec2 create{0, 0};                 ///< "oluştur" düğmesinin ortası (duman testleri)
        bool assign = true;                  ///< adı eşleşen parçalara da ata
        std::vector<std::string> signature;  ///< önizleme küresi hangi ayarla istendi
    } m_texSets;
    void openTextureSets(const std::vector<std::string>& images);
    void drawTextureSetsWindow();
    std::vector<uint64_t> partsMatchingName(const std::string& name) const;
};

} // namespace photon
