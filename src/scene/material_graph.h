// material_graph.h — Malzeme düğüm grafiği: doku, desen, renk ve değer düğümleri birbirine bağlanır, sonuç
// malzemenin doku yuvalarına gider. Grafik malzemeyle birlikte taşınır (proje, kütüphane, .photonmat) ve hep
// düzenlenebilir kalır; render motoru ise grafiği hiç görmez: sonuçlar dokuya pişirilir, CPU, GPU ve gerçek
// zamanlı görünüm onları sıradan doku gibi okur.
//
// Hesap io/mtlx_graph.h'nin ara gösterimiyle yapılır. Alan her zaman bir doku karosudur ([0, 1]² UV) ve desenler
// dikişsizdir; karonun yüzeyde kaç kez tekrarlanacağı malzemenin "Doku yerleşimi" ayarıdır.
// Sınır: konuma ya da modele bağlı girdiler (kenar aşınması, eğrilik, 3B gürültü) yoktur.
#pragma once

#include "io/mtlx_graph.h"
#include "scene/material_starters.h"
#include "scene/texture_slots.h"

#include <nlohmann/json_fwd.hpp>

#include <atomic>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace photon {

// ── Düğüm türleri ────────────────────────────────────────────────────────

/// Bağlantı türü. Hepsi birbirine bağlanabilir: değer → renk gri olur, renk → değer kanal ortalamasıdır.
enum class PinType : uint8_t { Value, Color, Uv };

struct GraphParam {
    enum class Kind : uint8_t { Slider, Integer, Choice, Toggle, Color, Uv };
    const char* key = "";
    const char* name = "";
    Kind kind = Kind::Slider;
    mtlx::Value def;
    float lo = 0.0f, hi = 1.0f;
    bool pin = false; ///< başka bir düğüm bağlanabilir
    const char* tip = nullptr;
    std::vector<const char*> options; ///< Choice
    PinType type() const { return kind == Kind::Color ? PinType::Color : kind == Kind::Uv ? PinType::Uv : PinType::Value; }
};

struct GraphOutput {
    const char* key = "";
    const char* name = "";
    PinType type = PinType::Value;
};

struct GraphNodeDef {
    const char* type = "";     ///< dosyada yazan ad
    const char* name = "";
    const char* category = ""; ///< ekleme menüsündeki başlık; boş = menüde yok ("Malzeme")
    const char* hint = "";     ///< tek satır: ne işe yarar
    const char* tags = "";     ///< aramada İngilizce ve yakın anlamlı sözcükler
    std::vector<GraphParam> params;
    std::vector<GraphOutput> outputs;
    const GraphParam* param(std::string_view key) const;
};

/// Bütün türler, menüdeki sırayla. İlk eleman "output" (Malzeme).
const std::vector<GraphNodeDef>& graphNodeDefs();
const GraphNodeDef* graphNodeDef(std::string_view type);

/// "Malzeme" düğümünün girişi ↔ doku yuvası.
struct GraphSlotPin {
    const char* key;
    TextureSlot slot;
    PinType type;
    bool common; ///< hep görünür; ötekiler bağlanınca ya da "bütün yuvalar" açılınca
};
const std::vector<GraphSlotPin>& graphSlotPins();

// ── Grafik ───────────────────────────────────────────────────────────────

struct GraphNode {
    int id = 0;
    std::string type;
    Vec2f pos{0.0f};
    std::map<std::string, mtlx::Value, std::less<>> values; ///< yalnız varsayılandan farklı olanlar
    std::string file;                                       ///< yalnız "image": doku yolu (UDIM deseni olabilir)
};

struct GraphLink {
    int from = 0;
    std::string out;
    int to = 0;
    std::string in;
    bool operator==(const GraphLink&) const = default;
};

struct MaterialGraph {
    static constexpr size_t kMaxNodes = 256;
    std::vector<GraphNode> nodes;
    std::vector<GraphLink> links;
    int resolution = 0; ///< pişen dokunun kenarı; 0 = otomatik (görüntülerinki, yalnız desende 1024)

    GraphNode* find(int id);
    const GraphNode* find(int id) const;
    int output() const; ///< "Malzeme" düğümünün kimliği; yoksa 0
    const GraphLink* linkTo(int node, std::string_view in) const;
    mtlx::Value value(const GraphNode& n, std::string_view key) const;

    /// Yeni düğüm; bilinmeyen tür ya da sınır aşımında 0.
    int add(std::string_view type, Vec2f pos = Vec2f(0.0f));
    /// Varsayılana eşit değer saklanmaz.
    void set(int node, const std::string& key, const mtlx::Value& v);
    void set(int node, const std::string& key, float v) { set(node, key, mtlx::Value::splat(v)); }
    void set(int node, const std::string& key, const Color3f& c) { set(node, key, mtlx::Value{{c.r, c.g, c.b, 0.0f}}); }
    /// Girişin eski bağı değişir. Döngü kuran ya da olmayan uca giden bağ kurulmaz (false).
    bool connect(int from, std::string_view out, int to, std::string_view in);
    void disconnect(int to, std::string_view in);
    void remove(int node);
    /// Düğümlerin kopyaları (aralarındaki ve dışarıdan gelen bağlarla), biraz kaydırılmış. Yeni kimlikler döner.
    std::vector<int> duplicate(const std::vector<int>& ids, Vec2f offset);
    /// @p node, @p on düğümünün sonucuna (dolaylı da olsa) bağlı mı?
    bool dependsOn(int node, int on) const;
};

/// Grafiğin doldurduğu yuvalar.
std::vector<TextureSlot> graphDrivenSlots(const MaterialGraph& g);
bool graphDrives(const DisneyMaterial& d, TextureSlot slot);

/// Yalnız "Malzeme" düğümü olan grafik.
std::shared_ptr<MaterialGraph> emptyMaterialGraph();
/// Malzemenin dosyalı dokularından grafik: her doku bir düğüm, kanal / ters / aralık ayarları düğüme döner.
/// @p d'nin o ayarları sıfırlanır; görünüm değişmez.
std::shared_ptr<MaterialGraph> graphFromMaterial(DisneyMaterial& d);

/// Hazır grafikler: tuğla, mermer, aşınmış boya, karbon örgü... Kimlikleri "graph_…", grafikleri dolu, dokuları
/// henüz pişmemiştir (ensureGraphMaps). Metal, vernik gibi ayarları malzemededir.
const std::vector<MaterialStarter>& materialGraphTemplates();

/// Dosyalar (GraphNode::file) yazılmaz: preset'in "maps" listesindedir (presetMapSlots), öteki dokular gibi taşınır.
nlohmann::json materialGraphToJson(const MaterialGraph& g);
/// Bilinmeyen düğümler, kopuk bağlar ve döngüler atlanır, değerler aralığa kırpılır. "Malzeme" düğümü yoksa eklenir.
std::shared_ptr<MaterialGraph> materialGraphFromJson(const nlohmann::json& j);
/// presetMapSlots anahtarı: "graph12".
std::string graphFileKey(int node);

// ── Yerleşim ─────────────────────────────────────────────────────────────
// Arayüzün çizdiği ölçüler (yakınlaştırma 1'de piksel); otomatik yerleşim de bunları kullanır.
inline constexpr float kGraphNodeWidth = 168.0f, kGraphHeader = 26.0f, kGraphBand = 70.0f, kGraphRow = 19.0f, kGraphPad = 7.0f;

/// Düğümde satırı olan girişler: bağlanabilenler ("Malzeme"de sık kullanılanlar ve bağlı olanlar).
std::vector<const GraphParam*> graphVisibleInputs(const MaterialGraph& g, const GraphNode& n);
float graphNodeHeight(const MaterialGraph& g, const GraphNode& n);
/// Düğümleri sonuca doğru soldan sağa sütunlara dizer.
void layoutMaterialGraph(MaterialGraph& g);

// ── Pişirme ──────────────────────────────────────────────────────────────

/// Bir yuvanın sonucu: bellekte görüntü ya da dosya. Yuvaya doğrudan bağlı doku pişmez, dosyanın kendisi kullanılır.
struct GraphMap {
    std::shared_ptr<Image> image;
    std::string file;
    MapChannel channel = MapChannel::Auto;
};
using GraphMaps = std::vector<std::pair<TextureSlot, GraphMap>>;

/// Grafiği hesaplar. Okuduğu görüntüleri saklar: ardışık taslaklar dosyaya dönmez. Tek iş parçacığından kullanılır.
class GraphBaker {
public:
    struct Options {
        int size = 0;        ///< > 0: taslak kenarı (görüntüler de bu boya küçültülür); 0 = grafiğin kendi çözünürlüğü
        int samples = 2;
        const std::atomic<bool>* cancel = nullptr;
    };
    /// Bellekte: önizleme.
    GraphMaps images(const MaterialGraph& g, const Options& opt);
    /// Dosyaya (doku önbelleği): sahne, kütüphane, proje. İçerik aynıysa yeniden yazılmaz. Yazılamazsa boş ve @p error.
    GraphMaps files(const MaterialGraph& g, std::string* error = nullptr);
    /// Her düğümün ilk çıktısı, @p size² RGBA8 (sRGB).
    std::vector<std::pair<int, std::vector<uint8_t>>> thumbnails(const MaterialGraph& g, int size);
    /// Son hesapta okunamayan dokular: (düğüm, neden).
    const std::vector<std::pair<int, std::string>>& problems() const { return m_problems; }

private:
    struct Compiled;
    void compile(const MaterialGraph& g, int maxSide, Compiled& out);
    std::shared_ptr<const mtlx::GraphImage> load(const std::string& file, bool srgb, int maxSide);

    std::unordered_map<std::string, std::shared_ptr<const mtlx::GraphImage>> m_images;
    std::vector<std::string> m_used;
    std::vector<std::pair<int, std::string>> m_problems;
};

/// Sonuçları yuvalara koyar; kaydırıcılara (güç, aralık, renk tonu) dokunmaz.
void applyGraphMaps(DisneyMaterial& d, const GraphMaps& maps);
/// Yuva ilk kez bağlandı: çarpan olarak duran ayarlar nötre alınır ki grafiğin değeri olduğu gibi görünsün.
void openGraphSlot(DisneyMaterial& d, TextureSlot slot);
/// Yuvanın bağı kalktı: doku çıkar, kapalı durması gereken katman (vernik, geçirgenlik...) sıfıra döner.
void closeGraphSlot(DisneyMaterial& d, TextureSlot slot);
/// Grafikli malzemenin eksik dokularını üretir (önbelleği silinmiş proje, pişmemiş şablon). @p size > 0: bellekte
/// taslak; 0: dosyaya. Eksik yoksa bir şey yapmaz.
void ensureGraphMaps(DisneyMaterial& d, int size = 0);

} // namespace photon
