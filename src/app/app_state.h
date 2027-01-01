// app_state.h — Uygulamanın tüm durumu: belge (sahne, ışıklar, ortam), görünüm
// (kamera, render ayarları), seçim, kütüphaneler ve arayüz bayrakları.
//
// "Belge" kaydedilen ve geri alınabilen kısımdır (DocSnapshot). Görünüm ve arayüz
// durumu geri al geçmişine girmez (kamera hariç tutulur: KeyShot'ta da kamera
// hareketi geri alınmaz, kamera kayıtları ayrıdır).
#pragma once

#include "app/gl_texture.h"
#include "app/render_controller.h"
#include "app/raster_view.h"
#include "app/render_history.h"
#include "app/thumbnails.h"
#include "camera/render_region.h"
#include "scene/scene_graph.h"
#include "scene/material_library.h"
#include "scene/document.h"
#include "scene/look.h"
#include "scene/material_template.h"
#include "scene/camera_animation.h"
#include "scene/model_import.h"
#include "scene/undo_stack.h"
#include "core/math/texture_placement.h"
#include "geometry/uv_projection.h"
#include "scene/orbit_camera.h"
#include "engine/render_settings.h"

#include <atomic>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace photon {

/// Geri al için belgenin tam kopyası.
struct DocSnapshot {
    std::unique_ptr<SceneNode> root;
    std::vector<LightDesc> lights;
    EnvironmentDesc environment;
};

enum class SelectionKind { None, Node, Light, Ground };

/// Kütüphanedeki bir ortam (HDRI dosyası ya da prosedürel gökyüzü).
struct EnvAsset {
    std::string id;
    std::string name;
    std::string path;  ///< Boş = prosedürel
    Color3f zenith{0.75f, 0.8f, 0.95f};
    Color3f horizon{0.55f, 0.55f, 0.58f};
    bool sky = false;      ///< Fiziksel gök (path ve renkler kullanılmaz)
    SkyParams skyParams;
};

/// Son render (dosyaya) ayarları.
struct OutputSettings {
    int width = 1920;
    int height = 1080;
    int spp = 256;
    float maxSeconds = 0.0f;       ///< > 0 ise süre sınırı (örnek sayısından önce dolarsa durur)
    int format = 0;                ///< 0 PNG, 1 JPEG, 2 EXR
    std::string path;
    bool denoise = true;
    bool passes = false;           ///< EXR: render geçişleri tek dosyada (çok katmanlı)
    std::string device = "auto";   ///< Render cihazı kimliği (enumerateDevices): "auto", "cpu", "cuda:0"
    bool regionOnly = false;       ///< bölge çizilmişse yalnız onu render et
    bool regionFullFrame = false;  ///< bölge dosyası tam kare boyutunda, dışı şeffaf (kapalı: bölgeye kırpılmış)
    int turntableFrames = 36;
    int turntableSpp = 32;
};

/// Arka planda çalışan son render / turntable işi.
struct FinalRenderJob {
    std::atomic<bool> active{false};
    std::atomic<bool> cancel{false};
    std::atomic<int> spp{0};
    std::atomic<int> targetSpp{0};
    std::atomic<int> frame{0};
    std::atomic<int> frames{0};
    std::mutex mutex;              ///< Aşağıdaki alanları korur
    std::shared_ptr<const Image> preview;
    std::shared_ptr<const Image> previewAlpha; ///< şeffaf arka planda son görüntünün kapsaması
    bool previewNew = false;
    std::string status;
    std::string outputPath;
    double seconds = 0.0;
    bool succeeded = false;
    std::thread thread;
};

/// UV penceresinin durumu (uv_editor.cpp).
struct UvEditorState {
    struct Layout {
        std::vector<Vec2f> lines; ///< açılımın kenarları, uv0–uv1 çiftleri
        UvStats stats;
        bool boundaryOnly = false, truncated = false;
    };
    Vec2f center{0.5f, 0.5f};
    float zoom = 1.0f;
    bool fitPending = true, showWire = true, splitRepeat = false;
    int map = 0;                  ///< gösterilen harita
    int drag = 0;                 ///< 1 taşı, 2 döndür, 3 boyutlandır
    bool undoPushed = false;
    Vec2f anchorUv, anchorTex, grabUv;
    TexturePlacement startPlacement;
    float startRepeat = 1.0f;
    bool cursorValid = false;     ///< viewport'ta imlecin altındaki noktanın UV'si
    Vec2f cursor;
    Layout layout;
    std::vector<const TriangleMesh*> key;             ///< açılımı çıkarılan mesh'ler
    std::vector<std::shared_ptr<TriangleMesh>> held;
    std::future<Layout> job;
};

struct AppState {
    // ── Belge ──
    SceneGraph graph;
    std::vector<LightDesc> lights;
    EnvironmentDesc environment;
    std::string projectPath;
    bool documentDirty = false;
    UndoStack<DocSnapshot> undo;

    // ── Görünüm ──
    OrbitCamera camera;
    RenderSettings settings;
    ImagerSettings imager;      ///< Bloom, glare, beyaz dengesi... (viewport ve son render)
    float resolutionScale = 1.0f;  ///< Viewport render çözünürlüğü / ekran pikseli
    int previewSpp = 0;            ///< 0 = sınırsız
    bool denoise = true;
    bool showGrid = false;
    ViewMode viewMode = ViewMode::Render; ///< Render/Kil: ışın izleme; Katı/Tel kafes/Normaller: GPU
    bool wireOverlay = false;             ///< Render ve Kil'in üstüne tel kafes bindir
    RenderRegion region;                  ///< bölge render (B); yalnız bu oturumda
    bool regionDraw = false;              ///< bir sonraki sürükleme yeni bölgeyi çizer
    bool showHistogram = false;           ///< histogram kartı (J)
    bool showClipping = false;            ///< beyaza ve siyaha dayanan pikselleri işaretle
    bool lightMix = false;                ///< canlı ışık karışımı açık (scene/light_mix.h; projeyle saklanır)
    int lightMixSolo = -1;                ///< yalnız bu kanal görünür (-1 = hepsi); yalnız viewport'u etkiler

    // ── Kayıtlı kameralar (projeyle saklanır) ──
    struct SavedCamera {
        std::string name;
        OrbitCamera cam;
        TexturePtr thumb;       ///< çekim şeridindeki küçük resim (GPU, saklanmaz)
        uint64_t thumbKey = 0;  ///< küçük resim hangi sahne ve kamera için çizildi
    };
    std::vector<SavedCamera> savedCameras;
    int activeShot = -1;                   ///< son geçilen ya da kaydedilen çekim
    bool showShots = false;                ///< çekim şeridi penceresi (C)
    int shotsTab = 0;                      ///< 0 çekimler, 1 görüntü geçmişi
    bool renderShots = false;              ///< render penceresi: seçili çekimleri sırayla render et
    std::vector<uint8_t> shotRenderPick;   ///< render penceresinde seçili çekimler (savedCameras ile aynı sıra)

    // ── Görüntü geçmişi ve A/B karşılaştırma (yalnız bu oturum) ──
    struct Snapshot {
        int id = 0;
        std::string name;
        std::string info;       ///< "1920 × 1080 · 256 örnek · 12 sn"
        TexturePtr thumb;       ///< karttaki küçük resim
        TexturePtr tex;         ///< tam görüntü; diskten gelenlerde ilk gösterimde yüklenir (snapshotTexture)
        OrbitCamera cam;
        bool final = false;     ///< son render (viewport görüntüsü değil)
        HistoryEntry disk;      ///< dosyaları (render_history.h); henüz yazılmadıysa adı boş
    };
    std::vector<Snapshot> snapshots;       ///< en yenisi başta
    int nextSnapshotId = 1;
    struct Compare {
        bool on = false;
        int a = 0;              ///< sol / üst taraf (Snapshot::id)
        int b = 0;              ///< sağ / alt taraf; 0 = canlı görüntü
        int c = 0, d = 0;       ///< dörtlü düzen: sol alt ve sağ alt; 0 = canlı görüntü
        float split = 0.5f;
        float splitY = 0.5f;    ///< dörtlü düzende yatay çizginin yeri
        bool horizontal = false; ///< çizgi yatay: A üstte, B altta
        bool quad = false;      ///< dört görüntü, kesişen iki çizgi
    } compare;

    // ── Varyasyonlar (renk seçenekleri, model setleri; projeyle saklanır, look.h) ──
    std::vector<Look> looks;
    int activeLook = -1;                   ///< son uygulanan ya da kaydedilen varyasyon (vurgu)
    bool renderLooks = false;              ///< render penceresi: seçili varyasyonları sırayla render et
    std::vector<uint8_t> lookRenderPick;   ///< render penceresinde seçili varyasyonlar (looks ile aynı sıra)
    /// Toplu render sırası: her iş bitince sıradaki varyasyon ve çekim uygulanıp render başlatılır.
    /// Öğeler kopya tutar: sıra beklerken varyasyon ya da çekim silinse, yeri değişse de etkilenmez.
    struct RenderBatch {
        struct Item {
            std::optional<Look> look;
            std::optional<OrbitCamera> shot;
            std::string name;
            std::string path;
        };
        bool running = false;
        std::vector<Item> queue;           ///< render bekleyenler
        int total = 0;                     ///< sıraya alınan
        int started = 0;                   ///< render'ı başlatılan
        int done = 0;                      ///< dosyası yazılan
        std::string current;               ///< şu an render edilenin adı
        std::string lastOutput;            ///< son başlatılan dosya: pencerede özet yalnız bu iş içinse
    } batch;

    // ── Kamera animasyonu (zaman çizelgesi) ──
    std::vector<CameraTrack> cameraTracks; ///< projeyle ve paketle kaydedilir
    int activeTrack = -1;                  ///< zaman çizelgesindeki iz (-1 = yok)
    float animTime = 0.0f;                 ///< saniye
    bool animPlaying = false;
    bool animLoop = true;
    bool showTimeline = false;

    // ── Seçim ──
    // Çoklu seçim: selNodes tüm seçili düğümler; selUid bunlardan "birincil" olanı
    // (son tıklanan). Özellikler paneli ve malzeme düzenleme birincili gösterir;
    // sil/çoğalt/gizle/grupla/taşı hepsine uygulanır.
    SelectionKind selKind = SelectionKind::None;
    uint64_t selUid = 0;
    std::vector<uint64_t> selNodes;
    uint64_t selAnchor = 0;                ///< Shift ile aralık seçiminin başlangıcı
    int selLight = -1;
    uint64_t hoverUid = 0;                 ///< İmlecin altındaki parça (vurgulama)
    std::shared_ptr<Material> clipboardMaterial; ///< Malzeme kopyala / yapıştır

    // ── Sahne paneli ──
    std::string sceneFilter;               ///< Ada göre süzme
    uint64_t renamingUid = 0;              ///< Yeniden adlandırılan düğüm (0 = yok)
    int renamingLight = -1;                ///< Yeniden adlandırılan ışık (-1 = yok)
    std::string renameBuf;
    bool renameFocus = false;              ///< Ad kutusuna yalnız ilk karede odak ver
    std::vector<uint64_t> treeOrder;       ///< Son karede görünen satırlar (Shift aralığı, ok tuşları)

    // ── Kütüphaneler ──
    std::string assetsRoot;
    std::string userDir;           ///< %APPDATA%/PhotonEngine
    MaterialLibrary materials;
    std::vector<StudioPreset> studios;
    std::vector<EnvAsset> environments;
    std::vector<std::string> textures;
    std::vector<std::string> models;
    EnvironmentCache envCache;
    ThumbnailBaker thumbs;

    // ── Render ──
    RenderController viewport;
    std::shared_ptr<Scene> compiled;  ///< Son derlenen sahne (seçim ışınları için)
    bool sceneDirty = true;           ///< Bir sonraki karede yeniden derle
    bool sceneDirtyInteractive = false;
    OutputSettings output;
    FinalRenderJob finalJob;

    // ── İçe aktarma ──
    /// İçe aktarma penceresinin hatırlanan seçimleri (prefs.json).
    struct ImportPrefs {
        int unit = 0;            ///< 0 otomatik, 1 mm, 2 cm, 3 m, 4 inç (birimsiz biçimler: OBJ, Alembic)
        bool zUp = false;        ///< Z yukarı → Y yukarı
        int alembicFrame = 0;    ///< 0 = ilk örnek
        float alembicFps = 24.0f;
        bool dontAsk = false;    ///< pencereyi gösterme, bu ayarlarla aktar
        bool importLights = true;  ///< FBX: dosyadaki ışıkları sahneye ekle
        bool importCameras = true; ///< FBX: kameraları kayıtlı kamera / animasyon olarak ekle
        int cadQuality = 1;        ///< STEP/IGES üçgenleme: 0 taslak, 1 normal, 2 ince, 3 çok ince
        std::string materialTemplate; ///< içe aktarınca uygulanan malzeme şablonu (id; boş = yok)
        int placement = 0;         ///< ImportPlacement: 0 zemine oturt, 1 sahnenin yanına, 2 özgün konum
    } importPrefs;
    /// Son içe aktarılan modelde sezilen birim hatası (scene/placement.h suggestUnitFix):
    /// Özellikler → Nesne → Boyut'ta tek tıkla düzeltme olarak sunulur. uid 0 = öneri yok.
    struct UnitHint {
        uint64_t uid = 0;
        float factor = 1.0f;
        std::string description;
    } unitHint;
    /// Malzeme şablonları: önce uygulamayla gelenler (assets/material_templates), sonra kullanıcınınkiler.
    std::vector<MaterialTemplate> templates;
    struct TemplatesUi {
        bool open = false;
        int sel = 0;
        uint64_t target = 0;   ///< uygulanacak düğüm; 0 = tüm sahne
        bool dirty = false;    ///< seçili kullanıcı şablonu kaydedilmeyi bekliyor
        std::string matchKey;  ///< önizleme önbelleğinin anahtarı (şablon + hedef)
        double matchTime = -10.0;
        struct Row {
            std::string name;  ///< parçanın adı (önizleme listesi)
            int rule = -1;
        };
        std::vector<Row> preview;
    } templatesUi;
    /// Patlatılmış görünüm bölümü (ayarların kendisi montaj düğümünde: SceneNode::explode).
    struct ExplodeUi {
        bool focus = false;     ///< bir sonraki karede bölümü aç (menü, komut paleti)
        int motion = 0;         ///< animasyon: 0 aç, 1 kapat, 2 aç ve kapat
        float seconds = 3.0f;
        float fps = 30.0f;
        bool withCamera = false; ///< zaman çizelgesindeki kamera izi de oynar
        bool showGuides = true;  ///< viewport'ta kesikli montaj kılavuz çizgileri (F4.29)
        bool encodeMp4 = false;  ///< kare dizisi bittikten sonra ffmpeg ile video.mp4 üret (F4.29)
        uint64_t lastUid = 0;   ///< son uygulanan montaj (bilgi satırı)
        int lastUnits = 0;
        int lastMoved = 0;
    } explodeUi;
    bool liveLinkEnabled = true;    ///< 3ds Max / Maya / Blender'dan gönderme (yalnız bu bilgisayardan)
    bool autoReloadSources = false; ///< İçe aktarılan model dosyaları diskte değişince otomatik yenile (F4.34)
    std::vector<std::string> importQueue;  ///< pencerede onay bekleyen dosyalar
    bool importHasPoint = false;           ///< viewport'a bırakıldı: model bu noktaya konur
    Vec3f importPoint;
    bool showImportDialog = false;
    std::vector<std::string> recentFiles;  ///< son projeler ve modeller, en yeni başta (prefs.json)
    std::vector<std::string> favoriteMaterials; ///< kütüphanede yıldızlanan malzemeler (preset id; prefs.json)

    // ── Arayüz ──
    bool showRenderDialog = false;
    bool showAbout = false;
    bool showHome = false;
    bool homeAtStart = true;       ///< açılışta başlangıç ekranı (prefs.json)
    bool showShortcuts = false;
    bool showCommandPalette = false;
    int leftTab = 0;
    int rightTab = 0;
    bool showLibrary = true;       ///< sol panel
    bool showInspector = true;     ///< sağ paneller (sahne ağacı ve özellikler); Tab ikisini birden gizler
    int cardSize = 1;              ///< kütüphane kartları: 0 küçük, 1 orta, 2 büyük (prefs.json)
    std::string materialCategory;  ///< kütüphane süzgeci; boş = tümü
    bool showUvEditor = false;     ///< UV ve doku penceresi (U)
    bool textureTool = false;      ///< viewport'ta sürükleme dokuyu kaydırır (D)
    bool showDimensions = false;   ///< seçimin genişlik, yükseklik ve derinliği viewport'ta (M)
    bool showArray = false;        ///< Dizi penceresi
    bool smartGuides = true;       ///< taşırken komşu nesnelerin kenar ve ortalarına yapış
    int alignTo = 0;               ///< hizalama: 0 son seçilen, 1 seçimin kutusu, 2 sahnedeki ötekiler
    int materialPick = 0;          ///< malzeme damlalığı: 0 kapalı, 1 al, 2 sür (P)
    int gizmoOp = 0;               ///< 0 yok, 1 taşı, 2 döndür, 3 ölçekle
    bool gizmoLocal = false;       ///< Tutamaç eksenleri: nesnenin kendi eksenleri / dünya
    bool snap = false;             ///< Adımlı taşı/döndür/ölçekle (Ctrl basılıyken tersine döner)
    std::string librarySearch;
    std::string statusText;
    float statusTimer = 0.0f;
    bool statusError = false;
    float fps = 0.0f;
    float dpiScale = 1.0f;
    int viewportPxW = 0;
    int viewportPxH = 0;
    bool pickFocus = false;        ///< Viewport'ta tıklayınca odak mesafesini ayarla
    bool pickPivot = false;        ///< Viewport'ta tıklayınca seçili nesnenin özel pivotunu oraya koy
    /// Yüzeye oturarak taşıma: açıkken seçili nesne sürüklenince imlecin altındaki yüzeye
    /// (başka nesne, zemin) oturur; taşıma tutamacı gizlenir.
    bool surfaceSnap = false;
    bool surfaceSnapAlign = false; ///< Yüzeye oturarak taşırken +Y eksenini hedef normale hizala (veya Alt tuşu, F4.34)
    int pivotMode = 0;             ///< PivotMode (scene/placement.h): 0 merkez, 1 taban, 2 orijin
    bool pickHighlight = false;    ///< Viewport'ta tıklayınca seçili ışığın yansımasını oraya yerleştir
    /// Etiket yerleştirme kipi: viewport'ta tıklanan nokta, placingLabelNode parçasının malzemesindeki
    /// bu sıradaki etiketin merkezi olur. -1 = kapalı.
    int materialTab = 0;           ///< Malzeme sekmesinin alt sekmesi: 0 malzeme, 1 etiketler
    int placingLabel = -1;
    uint64_t placingLabelNode = 0;
    /// Viewport'ta bir parçanın üzerine görüntü bırakıldı: etiket mi, taban rengi dokusu mu diye sorulur.
    struct LabelDrop {
        bool open = false;         ///< bu kare menü açılsın
        std::string image;
        uint64_t nodeUid = 0;
        Vec3f point, normal;       ///< bırakılan yer (dünya uzayı) ve oradaki yüzey normali
        bool backFace = false;
        float screenX = 0.0f, screenY = 0.0f; ///< menünün açılacağı ekran noktası
    } labelDrop;
    int compositionGuide = 0;      ///< 0 yok, 1 üçler kuralı, 2 altın oran, 3 merkez + köşegenler
    bool showOutputFrame = false;  ///< Render çıktısının en-boy oranındaki kadrajı göster
};

} // namespace photon
