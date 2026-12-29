// ui_command_palette.cpp — Ctrl+K: tek kutudan komut, malzeme, ortam, stüdyo ve sahnedeki nesne araması
// (Türkçe harfler ve yazım farkları önemsenmez). Boşken son kullanılanlar ve sık işler üstte durur.
#include "app/application.h"
#include "engine/denoiser.h"
#include "engine/render_device.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <functional>
#include <string>
#include <vector>

namespace photon {

namespace {

/// Türkçe harfleri küçük ASCII karşılığına katlar (İ/I/ı→i, Ğ/ğ→g, Ü/ü→u, Ş/ş→s, Ö/ö→o, Ç/ç→c).
std::string foldTurkish(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            out.push_back(static_cast<char>(std::tolower(c)));
            ++i;
        } else if (i + 1 < s.size()) {
            const unsigned char c2 = static_cast<unsigned char>(s[i + 1]);
            // UTF-8 2-baytlı Türkçe karakterler
            if (c == 0xC4 && (c2 == 0xB0 || c2 == 0xB1)) { out.push_back('i'); i += 2; }      // İ, ı
            else if (c == 0xC4 && (c2 == 0x9E || c2 == 0x9F)) { out.push_back('g'); i += 2; } // Ğ, ğ
            else if (c == 0xC3 && (c2 == 0x9C || c2 == 0xBC)) { out.push_back('u'); i += 2; } // Ü, ü
            else if (c == 0xC5 && (c2 == 0x9E || c2 == 0x9F)) { out.push_back('s'); i += 2; } // Ş, ş
            else if (c == 0xC3 && (c2 == 0x96 || c2 == 0xB6)) { out.push_back('o'); i += 2; } // Ö, ö
            else if (c == 0xC3 && (c2 == 0x87 || c2 == 0xA7)) { out.push_back('c'); i += 2; } // Ç, ç
            else { out.push_back(static_cast<char>(c)); ++i; }
        } else {
            ++i;
        }
    }
    return out;
}

/// Bulanık alt-dizi puanlaması: eşleşmezse -1, eşleşirse pozitif puan (ardışık ve kelime başı bonuslu).
int fuzzyScore(const std::string& queryFolded, const std::string& targetFolded) {
    if (queryFolded.empty()) return 100;
    size_t qi = 0;
    int score = 0;
    int streak = 0;
    for (size_t ti = 0; ti < targetFolded.size() && qi < queryFolded.size(); ++ti) {
        if (targetFolded[ti] == queryFolded[qi]) {
            score += 10 + streak * 6;
            if (ti == 0 || targetFolded[ti - 1] == ' ' || targetFolded[ti - 1] == ':' || targetFolded[ti - 1] == '/')
                score += 15;
            ++streak;
            ++qi;
        } else {
            streak = 0;
        }
    }
    if (qi < queryFolded.size()) return -1;
    // Kısa ve tam eşleşmelere hafif üstünlük
    score += std::max(0, 40 - static_cast<int>(targetFolded.size()));
    return score;
}

struct PaletteCommand {
    std::string category;
    std::string icon;
    std::string title;
    std::string keywords;
    std::string shortcut;
    std::function<void()> run;
};

} // namespace

void Application::drawCommandPalette() {
    if (!m_s.showCommandPalette) return;

    static std::string query;
    static int selected = 0;
    static bool justOpened = true;

    const ui::Palette& pal = ui::palette();
    ImGuiViewport* vp = ImGui::GetMainViewport();

    static std::vector<std::string> recent; // bu oturumda çalıştırılan komutlar, en yenisi başta
    ui::Scrim("##cpscrim", justOpened);

    // Komut listesini mevcut sahne ve cihazlara göre kur
    std::vector<PaletteCommand> cmds;
    cmds.reserve(56);

    auto add = [&](const char* cat, const char* icon, std::string title, const char* kw, std::string sc,
                   std::function<void()> fn) {
        cmds.push_back({cat, icon, std::move(title), kw, std::move(sc), std::move(fn)});
    };

    // ── Cihaz ve GPU yürütme modları ──
    add("Cihaz", ICON_CPU, "Render Cihazı: Otomatik", "device auto gpu cpu", "", [this] {
        m_s.output.device = "auto";
        savePrefs();
        setStatus("Render cihazı: Otomatik");
    });
    for (const DeviceInfo& d : enumerateDevices()) {
        if (!d.usable) continue;
        const std::string id = d.id;
        const std::string label = std::string("Render Cihazı: ") + deviceKindName(d.kind) + " · " + d.name;
        add("Cihaz", d.kind == DeviceKind::Cpu ? ICON_CPU : ICON_GAUGE, label, "device gpu vulkan hybrid cpu", "",
            [this, id, label] {
                m_s.output.device = id;
                savePrefs();
                setStatus(label);
            });
    }
    add("GPU", ICON_SPARKLES, "Ekran Kartı Modu: Otomatik", "gpu mode auto rt", "", [this] {
        m_s.settings.gpuMode = GpuMode::Auto;
        setStatus("GPU Modu: Otomatik");
    });
    add("GPU", ICON_SPARKLES, "Ekran Kartı Modu: Donanımsal Işın İzleme", "gpu mode ray query hardware rt", "", [this] {
        m_s.settings.gpuMode = GpuMode::RayQuery;
        setStatus("GPU Modu: Donanım RT");
    });
    add("GPU", ICON_LAYERS, "Ekran Kartı Modu: Wavefront", "gpu mode wavefront", "", [this] {
        m_s.settings.gpuMode = GpuMode::Wavefront;
        setStatus("GPU Modu: Wavefront");
    });
    add("GPU", ICON_GAUGE, "Ekran Kartı Modu: Compute", "gpu mode compute megakernel", "", [this] {
        m_s.settings.gpuMode = GpuMode::Megakernel;
        setStatus("GPU Modu: Compute");
    });

    // ── Görüntü modları ──
    add("Görünüm", ICON_SPARKLES, "Görünüm: Render (Işın İzleme)", "view path trace render", "Z",
        [this] { setViewMode(ViewMode::Render); });
    add("Görünüm", ICON_GAUGE, "Görünüm: Gerçek Zamanlı", "view realtime gpu ltc ssr", "Z",
        [this] { setViewMode(ViewMode::Realtime); });
    add("Görünüm", ICON_CIRCLE, "Görünüm: Kil (Clay)", "view clay mat", "Z",
        [this] { setViewMode(ViewMode::Clay); });
    add("Görünüm", ICON_CUBOID, "Görünüm: Katı (Solid)", "view solid", "Z",
        [this] { setViewMode(ViewMode::Solid); });
    add("Görünüm", ICON_GRID_3X3, "Görünüm: Tel Kafes (Wireframe)", "view wire wireframe", "Z",
        [this] { setViewMode(ViewMode::Wire); });
    add("Görünüm", ICON_CONTRAST, "Görünüm: Yüzey Normalleri", "view normals", "Z",
        [this] { setViewMode(ViewMode::Normals); });
    add("Görünüm", ICON_VECTOR_SQUARE, "Görünüm: UV Kontrol Deseni", "view uv checker stretch texel gerilme doku kontrol", "Z",
        [this] { setViewMode(ViewMode::Uv); });
    add("Doku", ICON_VECTOR_SQUARE, "UV ve Doku Penceresi", "uv editor unwrap acilim doku yerlesim", "U",
        [this] { m_s.showUvEditor = !m_s.showUvEditor; });
    add("Doku", ICON_HAND, "Dokuyu Elle Kaydır (viewport'ta sürükle)", "texture drag move uv kaydir", "D",
        [this] { m_s.textureTool = !m_s.textureTool; });
    add("Görünüm", ICON_RULER, "Seçimin Ölçüleri", "dimensions measure olcu boyut", "M", [this] { m_s.showDimensions = !m_s.showDimensions; });
    add("Görünüm", ICON_GRID_3X3, m_s.wireOverlay ? "Tel Kafes Bindirmeyi Kapat" : "Tel Kafes Bindirmeyi Aç",
        "wire overlay", "", [this] { m_s.wireOverlay = !m_s.wireOverlay; });

    // ── Şekil ve ışık ekleme ──
    add("Ekle", ICON_BOX, "Şekil Ekle: Küp", "add cube primitif", "", [this] { addPrimitive(PrimitiveKind::Cube); });
    add("Ekle", ICON_CIRCLE, "Şekil Ekle: Küre", "add sphere primitif", "", [this] { addPrimitive(PrimitiveKind::Sphere); });
    add("Ekle", ICON_CYLINDER, "Şekil Ekle: Silindir", "add cylinder primitif", "", [this] { addPrimitive(PrimitiveKind::Cylinder); });
    add("Ekle", ICON_CONE, "Şekil Ekle: Koni", "add cone primitif", "", [this] { addPrimitive(PrimitiveKind::Cone); });
    add("Ekle", ICON_TORUS, "Şekil Ekle: Halka (Torus)", "add torus simit", "", [this] { addPrimitive(PrimitiveKind::Torus); });
    add("Ekle", ICON_SQUARE, "Şekil Ekle: Düzlem", "add plane", "", [this] { addPrimitive(PrimitiveKind::Plane); });

    add("Işık", ICON_LAMP_CEILING, "Işık Ekle: Alan Işığı (Softbox)", "add area light softbox", "",
        [this] { addLight(LightDesc::Type::Area); });
    add("Işık", ICON_SUN, "Işık Ekle: Güneş (Yönlü Işık)", "add directional sun light", "",
        [this] { addLight(LightDesc::Type::Directional); });
    add("Işık", ICON_LIGHTBULB, "Işık Ekle: Nokta Işık", "add point light", "",
        [this] { addLight(LightDesc::Type::Point); });
    add("Işık", ICON_FLASHLIGHT, "Işık Ekle: Spot Işık (IES)", "add spot light ies", "",
        [this] { addLight(LightDesc::Type::Spot); });

    // ── Render ve fiziksel özellik anahtarları ──
    add("Render", ICON_CLAPPERBOARD, "Son Render Penceresini Aç", "final render output exr png", "Ctrl+P",
        [this] { m_s.showRenderDialog = true; });
    add("Render", ICON_WAND_SPARKLES,
        m_s.settings.pathGuiding ? "Path Guiding (SD-Tree): Kapat" : "Path Guiding (SD-Tree): Aç",
        "guiding sd-tree indirect variance", "", [this] {
            m_s.settings.pathGuiding = !m_s.settings.pathGuiding;
            setStatus(m_s.settings.pathGuiding ? "SD-Tree Path Guiding açıldı" : "Path Guiding kapatıldı");
        });
    add("Render", ICON_FILM,
        m_s.settings.motionBlur ? "Hareket Bulanıklığı (Motion Blur): Kapat" : "Hareket Bulanıklığı (Motion Blur): Aç",
        "motion blur shutter", "", [this] {
            m_s.settings.motionBlur = !m_s.settings.motionBlur;
            setStatus(m_s.settings.motionBlur ? "Hareket bulanıklığı açıldı" : "Hareket bulanıklığı kapatıldı");
        });
    add("Render", ICON_SPARKLES, m_s.denoise ? "Gürültü Giderme (OIDN): Kapat" : "Gürültü Giderme (OIDN): Aç",
        "denoise oidn", "", [this] { m_s.denoise = !m_s.denoise; });
    add("Render", ICON_SQUARE_DASHED, m_s.environment.groundEnabled ? "Zemini Kapat" : "Zemini Aç",
        "ground floor shadow catcher", "", [this] {
            pushUndo();
            m_s.environment.groundEnabled = !m_s.environment.groundEnabled;
            markDocumentChanged();
        });
    add("Varyasyon", ICON_SWATCH_BOOK, "Varyasyon Kaydet (renk seçeneği, model seti)", "look variant colorway studio model set kaydet",
        "", [this] {
            addLook();
            m_s.rightTab = 6;
        });
    add("Malzeme", ICON_PLUS, "Yeni Malzeme (Malzeme Atölyesi)", "new material studio create pbr kendi malzemem yap olustur harita map marmoset", "", [this] { openMaterialStudio(); });
    add("Malzeme", ICON_WORKFLOW, "Yeni Malzeme: Düğüm Grafiği", "node graph procedural shader dugum grafik desen prosedurel", "", [this] { openNodeStudio(); });
    add("Malzeme", ICON_IMAGES, "Haritalardan Malzeme (PBR)…", "texture set doku seti map pbr albedo normal roughness substance polyhaven marmoset indirilen", "", [this] { newMaterialFromMaps(); });
    add("Malzeme", ICON_FOLDER_OPEN, "Malzeme Dosyası Aç… (.photonmat, .mtlx)", "import material materialx ice aktar", "", [this] { openMaterialFileDialog(); });
    if (const SceneNode* part = selectedNode(); part && part->material)
        add("Malzeme", ICON_PALETTE, "Seçili Parçanın Malzemesini Atölyede Aç", "edit material studio duzenle kaydet", "", [this] {
            if (const SceneNode* n = selectedNode(); n && n->material) openMaterialStudio(MaterialLibrary::presetFromMaterial(*n->material, n->name), true);
        });
    add("Malzeme", ICON_WAND_SPARKLES, "Malzeme Şablonları (parça adına göre otomatik malzeme)",
        "material template auto assign cad şablon otomatik vida cam", "", [this] {
            const SceneNode* n = selectedNode();
            openMaterialTemplates(n ? n->uid : 0);
        });
    add("Düzen", ICON_EXPAND, "Patlatılmış Görünüm (montaj parçalarını ayır, animasyon)",
        "explode exploded view assembly patlat ayır montaj cad animasyon", "", [this] {
            const SceneNode* n = selectedNode();
            openExplode(n ? n->uid : 0);
        });
    add("Malzeme", ICON_TAG, "Etiketler (logo, ürün etiketi, çıkartma)", "label decal logo sticker etiket ekle",
        "", [this] {
            m_s.rightTab = 1;
            m_s.materialTab = 1;
        });
    for (int i = 0; i < static_cast<int>(m_s.looks.size()); ++i)
        add("Varyasyon", ICON_SWATCH_BOOK, "Varyasyon Uygula: " + m_s.looks[static_cast<size_t>(i)].name,
            "look variant colorway studio uygula", "", [this, i] { applyLookAt(i); });
    if (!m_s.looks.empty())
        add("Render", ICON_FILM, "Tüm Varyasyonları Render Et", "batch render looks variants queue toplu", "", [this] {
            m_s.renderLooks = true;
            m_s.showRenderDialog = true;
        });
    add("Render", ICON_REFRESH_CW, "Viewport Önizlemesini Yeniden Başlat", "restart preview", "F5",
        [this] { m_s.viewport.restart(false); });

    // ── Çekimler, geçmiş, karşılaştırma, görüntü ──
    add("Çekim", ICON_IMAGES, "Çekimler ve Geçmiş Şeridi", "shots cameras history strip kamera", "C", [this] { m_s.showShots = !m_s.showShots; });
    add("Çekim", ICON_PLUS, "Görünümü Çekim Olarak Ekle", "save camera shot add kamera kaydet", "Ctrl+1…9", [this] { storeShot(-1); });
    for (int i = 0; i < static_cast<int>(m_s.savedCameras.size()); ++i)
        add("Çekim", ICON_CAMERA, "Çekime Geç: " + m_s.savedCameras[static_cast<size_t>(i)].name, "shot camera recall kamera",
            i < 9 ? "Shift+" + std::to_string(i + 1) : std::string(), [this, i] { recallShot(i); });
    if (!m_s.savedCameras.empty())
        add("Render", ICON_IMAGES, "Tüm Çekimleri Render Et", "batch render shots cameras toplu", "", [this] {
            m_s.renderShots = true;
            m_s.showRenderDialog = true;
        });
    add("Görüntü", ICON_IMAGE_PLUS, "Görüntüyü Geçmişe Sakla", "snapshot history store sakla", "K", [this] { takeSnapshot(); });
    add("Görüntü", ICON_COLUMNS_2, "A/B Karşılaştır", "compare split before after once sonra", "X", [this] { toggleCompare(); });
    add("Görüntü", ICON_LAYOUT_GRID, "Dört Görüntüyü Karşılaştır", "compare quad abcd dortlu", "", [this] {
        if (!m_s.compare.on) toggleCompare();
        if (m_s.compare.on) setCompareQuad(true);
    });
    add("Render", ICON_CROP, m_s.region.on ? "Bölge Render: Kapat" : "Bölge Render", "region crop area bolge kirp", "B", [this] { toggleRegion(); });
    add("Görüntü", ICON_AREA_CHART, "Histogram", "histogram exposure clipping pozlama", "J", [this] { toggleHistogram(); });
    for (int i = 0; i < static_cast<int>(m_styles.size()); ++i)
        add("Görüntü", ICON_PALETTE, "Görüntü Stili: " + m_styles[static_cast<size_t>(i)].name, "image style look filter stil renk", "",
            [this, i] { applyImageStyle(m_styles[static_cast<size_t>(i)]); });
    add("Işık", ICON_SLIDERS_VERTICAL, m_s.lightMix ? "Işık Karışımı (LightMix): Kapat" : "Işık Karışımı (LightMix): Aç",
        "light mix mixer karistir", "", [this] {
            setLightMix(!m_s.lightMix);
            m_mixReveal = true;
            m_s.rightTab = 3;
        });

    // ── Kamera ──
    add("Kamera", ICON_FOCUS, "Seçime Odaklan", "frame selection zoom", "F", [this] { frameSelection(); });
    add("Kamera", ICON_MAXIMIZE, "Tüm Sahneyi Kadrajla", "frame all fit", "Shift+A", [this] { frameAll(); });
    add("Kamera", ICON_FRAME, "2 Nokta Perspektif (Mimari)", "two point perspective shift", "",
        [this] { applyTwoPointPerspective(); });
    add("Kamera", ICON_ORBIT, m_s.camera.turntable ? "Turntable Önizlemeyi Durdur" : "Turntable Önizlemeyi Başlat",
        "turntable orbit spin", "T", [this] { m_s.camera.turntable = !m_s.camera.turntable; });
    add("Kamera", ICON_FILM, m_s.showTimeline ? "Zaman Çizelgesini Gizle" : "Zaman Çizelgesini Göster",
        "timeline animation keyframe", "Alt+T", [this] { m_s.showTimeline = !m_s.showTimeline; });
    add("Kamera", ICON_CAMERA, "Kamera Açısı: Ön", "camera front", "1", [this] { applyCameraPreset("front"); });
    add("Kamera", ICON_CAMERA, "Kamera Açısı: Yan", "camera side", "2", [this] { applyCameraPreset("side"); });
    add("Kamera", ICON_CAMERA, "Kamera Açısı: Üst", "camera top", "3", [this] { applyCameraPreset("top"); });
    add("Kamera", ICON_CAMERA, "Kamera Açısı: Dörtte Üç", "camera three quarter 3/4", "4",
        [this] { applyCameraPreset("three_quarter"); });

    // ── Düzen ve Dosya ──
    add("Düzen", ICON_UNDO_2, "Geri Al", "undo", "Ctrl+Z", [this] { undo(); });
    add("Düzen", ICON_REDO_2, "Yinele", "redo", "Ctrl+Y", [this] { redo(); });
    add("Düzen", ICON_COPY, "Seçimi Çoğalt", "duplicate", "Ctrl+D", [this] { duplicateSelection(); });
    add("Düzen", ICON_GROUP, "Seçimi Grupla", "group", "Ctrl+G", [this] { groupSelection(); });
    add("Düzen", ICON_MOVE, "Seçimi Zemine Oturt", "ground snap place", "G", [this] { placeSelectionOnGround(); });
    add("Düzen", ICON_LAYOUT_GRID, "Dizi: Sıra, Izgara ya da Çember", "array pattern duplicate cogalt izgara cember", "",
        [this] { m_s.showArray = !m_s.showArray; });
    add("Düzen", ICON_MOUNTAIN_SNOW, "Yüzeye Oturarak Taşı", "surface snap place yerlestir otur", "S", [this] { m_s.surfaceSnap = !m_s.surfaceSnap; });
    add("Malzeme", ICON_PIPETTE, "Malzeme Damlalığı", "eyedropper pick copy material al sur", "P", [this] { toggleMaterialPicker(); });
    add("Düzen", ICON_EYE, "Tüm Nesneleri Göster", "show all unhide", "Alt+H", [this] { showAllNodes(); });
    add("Dosya", ICON_SAVE, "Projeyi Kaydet", "save project", "Ctrl+S", [this] { saveProject(); });
    add("Dosya", ICON_BOXES, "Paket Olarak Kaydet (.photonpack)", "package archive", "", [this] { savePackageAs(); });
    add("Dosya", ICON_FOLDER_OPEN, "Proje Aç…", "open project", "Ctrl+Shift+O", [this] { openProjectDialog(); });
    add("Dosya", ICON_BOX, "Model İçe Aktar…", "import fbx obj gltf", "Ctrl+O", [this] { openModelDialog(); });
    add("Dosya", ICON_IMAGE_DOWN, "Viewport Görüntüsünü Kaydet…", "export viewport png", "Ctrl+E",
        [this] { exportViewport(); });

    // Kütüphane ve sahne: yalnız bir şey yazılınca (liste binlerce satıra çıkmasın).
    if (query.size() >= 2) {
        const SceneNode* target = selectedNode();
        for (const MaterialPreset& p : m_s.materials.presets())
            add("Malzeme", ICON_PALETTE, target ? p.name + "  →  " + target->name : p.name, (p.category + " malzeme").c_str(), "", [this, p] {
                if (const SceneNode* n = selectedNode()) applyMaterialPreset(n->uid, p);
                else setStatus("Önce malzemeyi alacak parçayı seçin", true);
            });
        for (const EnvAsset& e : m_s.environments)
            add("Ortam", ICON_GLOBE, e.name, "ortam hdri environment", "", [this, e] { applyEnvironment(e); });
        for (const StudioPreset& s : m_s.studios)
            add("Stüdyo", ICON_LAMP_CEILING, s.name, "studyo isik duzeni lighting", "", [this, s] { applyStudio(s); });
        std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
            for (const auto& ch : n.children) {
                add("Nesne", ICON_BOX, "Seç: " + ch->name, "nesne parca sec select object", "", [this, uid = ch->uid] { selectNode(uid); });
                walk(*ch);
            }
        };
        if (const SceneNode* root = m_s.graph.root()) walk(*root);
    }

    // Süz ve puanla
    const std::string qFold = foldTurkish(query);
    struct Scored { int score; size_t idx; };
    std::vector<Scored> matches;
    matches.reserve(cmds.size());
    for (size_t i = 0; i < cmds.size(); ++i) {
        const std::string hay = foldTurkish(cmds[i].category + " " + cmds[i].title + " " + cmds[i].keywords);
        const int sc = fuzzyScore(qFold, hay);
        if (sc >= 0) matches.push_back({sc, i});
    }
    if (!qFold.empty()) {
        std::stable_sort(matches.begin(), matches.end(), [](const Scored& a, const Scored& b) {
            return a.score > b.score;
        });
    } else {
        // Boş arama: önce bu oturumda kullanılanlar, sonra sık işler; donanım ayarları en sonda.
        static const char* const kOrder[] = {"Ekle", "Dosya", "Düzen", "Malzeme", "Doku", "Işık", "Kamera", "Çekim", "Görüntü", "Görünüm", "Render", "Varyasyon"};
        for (Scored& s : matches) {
            const PaletteCommand& cmd = cmds[s.idx];
            const auto used = std::find(recent.begin(), recent.end(), cmd.title);
            const auto cat = std::find(std::begin(kOrder), std::end(kOrder), cmd.category);
            s.score = used != recent.end() ? static_cast<int>(used - recent.begin()) : 100 + static_cast<int>(cat - std::begin(kOrder));
        }
        std::stable_sort(matches.begin(), matches.end(), [](const Scored& a, const Scored& b) { return a.score < b.score; });
    }
    if (matches.empty()) selected = 0;
    else selected = std::clamp(selected, 0, static_cast<int>(matches.size()) - 1);

    const float modalW = std::min(580.0f, vp->Size.x - 40.0f);
    const float modalH = std::min(440.0f, vp->Size.y - 80.0f);
    const ImVec2 modalPos(vp->Pos.x + (vp->Size.x - modalW) * 0.5f, vp->Pos.y + std::max(56.0f, vp->Size.y * 0.14f));
    ImGui::SetNextWindowPos(modalPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(modalW, modalH), ImGuiCond_Always);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 12));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, pal.bg1);
    ImGui::PushStyleColor(ImGuiCol_Border, pal.border);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                   ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings;
    bool executed = false;
    bool closeNow = false;
    std::function<void()> pendingAction;
    std::string ranTitle;

    if (ImGui::Begin("##CommandPalette", nullptr, flags)) {
        // Arama satırı
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(pal.textDim, ICON_SEARCH);
        ImGui::SameLine(0, 8);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 54.0f);
        if (justOpened) {
            ImGui::SetKeyboardFocusHere();
            justOpened = false;
        }
        if (ImGui::InputTextWithHint("##cpq", "Ne yapmak istiyorsunuz?  Komut, malzeme, ortam ya da nesne adı yazın", &query)) {
            selected = 0;
        }
        ImGui::SameLine(0, 6);
        ImGui::TextColored(pal.textFaint, "Esc");

        // Klavye gezinimi
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) closeNow = true;
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow) && !matches.empty())
            selected = (selected + 1) % static_cast<int>(matches.size());
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow) && !matches.empty())
            selected = (selected + static_cast<int>(matches.size()) - 1) % static_cast<int>(matches.size());
        if ((ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) && !matches.empty()) {
            const PaletteCommand& c = cmds[matches[static_cast<size_t>(selected)].idx];
            pendingAction = c.run;
            ranTitle = c.title;
            executed = true;
        }

        // Dışarı tıklayınca kapat
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
            closeNow = true;
        }

        ImGui::Separator();
        ImGui::BeginChild("##cplist", ImVec2(0, 0), ImGuiChildFlags_None);
        if (matches.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(pal.textFaint, "  Eşleşen komut bulunamadı.");
        } else {
            for (int row = 0; row < static_cast<int>(matches.size()); ++row) {
                const PaletteCommand& c = cmds[matches[static_cast<size_t>(row)].idx];
                const bool isSel = (row == selected);
                ImGui::PushID(row);
                ImGui::PushStyleColor(ImGuiCol_Header, pal.bg3);
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, pal.bg2);
                const float rowH = ImGui::GetFrameHeight() + 4.0f;
                const ImVec2 p0 = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable("##row", isSel, ImGuiSelectableFlags_None, ImVec2(0, rowH))) {
                    pendingAction = c.run;
                    ranTitle = c.title;
                    executed = true;
                }
                if (isSel && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow)))
                    ImGui::SetScrollHereY(0.5f);
                ImGui::PopStyleColor(2);

                ImDrawList* dl = ImGui::GetWindowDrawList();
                const float midY = p0.y + (rowH - ImGui::GetFontSize()) * 0.5f;
                // Kategori rozeti
                const ImVec2 catSz = ImGui::CalcTextSize(c.category.c_str());
                const float badgeW = 62.0f;
                dl->AddRectFilled(ImVec2(p0.x + 6.0f, p0.y + 3.0f), ImVec2(p0.x + 6.0f + badgeW, p0.y + rowH - 3.0f),
                                  ui::col(isSel ? pal.accent : pal.bg2, isSel ? 0.22f : 1.0f), 4.0f);
                dl->AddText(ImVec2(p0.x + 6.0f + (badgeW - catSz.x) * 0.5f, midY),
                            ui::col(isSel ? pal.accent : pal.textDim), c.category.c_str());

                // İkon + başlık
                const std::string line = c.icon + "  " + c.title;
                dl->AddText(ImVec2(p0.x + badgeW + 16.0f, midY), ui::col(isSel ? pal.text : pal.textDim), line.c_str());

                // Kısayol ipucu (sağa yaslı)
                if (!c.shortcut.empty()) {
                    const ImVec2 scSz = ImGui::CalcTextSize(c.shortcut.c_str());
                    const float rightX = p0.x + ImGui::GetContentRegionAvail().x - scSz.x - 10.0f;
                    dl->AddText(ImVec2(rightX, midY), ui::col(pal.textFaint), c.shortcut.c_str());
                }
                ImGui::PopID();
            }
        }
        ImGui::EndChild();
    }
    ImGui::End();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);

    if (executed || closeNow) {
        m_s.showCommandPalette = false;
        query.clear();
        selected = 0;
        justOpened = true;
    }
    if (executed) {
        recent.erase(std::remove(recent.begin(), recent.end(), ranTitle), recent.end());
        recent.insert(recent.begin(), ranTitle);
        if (recent.size() > 5) recent.pop_back();
    }
    if (executed && pendingAction) pendingAction();
}

} // namespace photon
