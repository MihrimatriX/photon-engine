// material_template.h — Malzeme şablonları (KeyShot "Material Templates"): parça adı, üst grup adları
// ve kaynak dosyadaki malzeme adından kütüphane malzemesine kurallar. CAD montajında yüzlerce parça
// adlarıyla gelir ("Vida M3", "Lens_Cam", "Conta"); şablon onları tek adımda gerçek malzemelere çevirir.
//
// Eşleştirme: kurallar sırayla denenir, ilk eşleşen kazanır. Adlar karşılaştırmadan önce katlanır
// (küçük harf, Türkçe ve Latin aksanlar ASCII'ye: "CIVATA" = "cıvata" = "civata"). Varsayılan "kelime"
// kipinde ad kelimelere bölünür (boşluk, _, -, ., rakam ↔ harf ve camelCase sınırları) ve desen bütün
// kelime olarak aranır; "cam" "Camera"yı yakalamaz ama "Cam_Kapak"ı, "Camlar"ı (çoğul) yakalar.
#pragma once

#include "scene/material_library.h"
#include "scene/scene_node.h"

#include <nlohmann/json_fwd.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace photon {

struct MaterialRule {
    /// Color: parçanın rengi (CAD'de kaynak renk "#RRGGBB", yoksa şimdiki malzemenin taban rengi)
    /// desendeki renklerden birine @ref tolerance kadar yakınsa. CAD montajlarında malzeme adı
    /// çoğu zaman yoktur ama renk vardır; aynı parça ailesinin renkleri de dosyadan dosyaya
    /// birkaç ton oynar ("kırmızıya yakın her şey → kırmızı ABS").
    enum class Field { Any, Part, Material, Color };
    /// Regex: desen ECMAScript düzenli ifadesidir (büyük/küçük harf duyarsız); Color alanında kullanılmaz.
    enum class Match { Word, Contains, Exact, StartsWith, Regex };
    Field field = Field::Any;  ///< Any: parça adı, üst grupları ve kaynak malzeme adı
    Match match = Match::Word;
    std::string pattern;       ///< virgülle ayrılmış seçenekler ("vida, screw, bolt"); "*" her parça; Regex kipinde düzenli ifade
    std::string materialId;    ///< kütüphane malzemesi (MaterialPreset::id)
    /// Parçanın şimdiki rengini (ve renk dokusunu) koru: CAD'de renk anlamlıdır, malzeme türü değil.
    bool keepColor = false;
    /// Field::Color için renk uzaklığı eşiği: CIELAB ΔE (2 ≈ zor fark edilir, 10 ≈ aynı rengin
    /// tonları, 25 ≈ aynı renk ailesi). Diğer alanlarda kullanılmaz.
    float tolerance = 10.0f;
};

struct MaterialTemplate {
    std::string id;     ///< dosya adı (uzantısız); kullanıcı şablonlarında benzersiz
    std::string name;
    bool builtin = false; ///< uygulamayla gelir: düzenlenmez, çoğaltılır
    std::string file;     ///< yüklendiği dosya (boş = bellekte)
    std::vector<MaterialRule> rules;
};

/// Karşılaştırma için katlanmış ad: ASCII küçük harf, Türkçe/Latin aksanlı harfler ASCII tabanına.
std::string foldName(std::string_view s);
/// Adın kelimeleri (katlanmış): ayraçlar, harf ↔ rakam ve küçük → BÜYÜK harf geçişleri bölünür.
std::vector<std::string> nameTokens(std::string_view s);

/// Bir parçanın şablonla eşleşen adları (ve isteğe bağlı mevcut taban rengi).
struct PartNames {
    std::string part;
    std::vector<std::string> groups; ///< üst gruplar (en yakından uzağa)
    std::string material;            ///< kaynak dosyadaki malzeme adı (SceneNode::sourceMaterial)
    bool hasColor = false;           ///< renk kuralları için: parçanın rengi biliniyor mu
    Color3f color;                   ///< doğrusal RGB
};

/// "#RRGGBB" ya da "#RGB" (sRGB) → doğrusal renk. Biçim tutmazsa false.
bool parseHexColor(std::string_view text, Color3f& linear);
/// Doğrusal rengi "#RRGGBB" (sRGB) olarak yazar.
std::string hexColor(const Color3f& linear);
/// İki doğrusal rengin CIELAB ΔE (1976) uzaklığı.
float colorDeltaE(const Color3f& a, const Color3f& b);

bool ruleMatches(const MaterialRule& rule, const PartNames& names);
/// İlk eşleşen kuralın sırası, yoksa -1.
int matchTemplate(const MaterialTemplate& t, const PartNames& names);

/// @p node'un adları; üst gruplar @p root'a kadar (dahil) ama içe aktarılan dosyanın kök grubu
/// (sourcePath'li, adı dosya adıdır) ve sahne kökü katılmaz.
PartNames partNamesOf(const SceneNode& node, const SceneNode* root);

struct TemplateMatch {
    SceneNode* node = nullptr;
    int rule = -1; ///< -1 = eşleşmedi
};

/// @p root altındaki her parçanın (mesh, küre) eşleşmesi; sahne ağacı sırasıyla.
std::vector<TemplateMatch> matchTemplateTree(const MaterialTemplate& t, SceneNode& root);

struct TemplateApplyResult {
    int parts = 0;
    int matched = 0;
    std::vector<int> perRule;             ///< kural başına eşleşen parça
    std::vector<std::string> missing;     ///< kütüphanede bulunamayan malzeme kimlikleri
};

/// Şablonu @p root altındaki parçalara uygular. Aynı kurala düşen parçalar tek malzemeyi paylaşır
/// (birini düzenlemek hepsini değiştirir); "rengi koru"da renk başına bir malzeme. Parçanın etiketleri
/// yeni malzemeye taşınır. Eşleşmeyen parçalar değişmez.
TemplateApplyResult applyMaterialTemplate(const MaterialTemplate& t, SceneNode& root, const MaterialLibrary& lib);

/// Sahnedeki atamalardan şablon üretir ("bu montajı öğren"): kütüphane malzemesi atanmış parçalar
/// malzemeye göre gruplanır ve her grup için bir kural yazılır. Kural sırasıyla şunlardan ilk
/// ayırt edici olanı kullanır: kaynak malzeme adı, kaynak renk (CAD), parça adlarının ortak kökü
/// (sondaki sıra numarası atılır: "Vida 1", "Vida 2" → "vida"), olmazsa tam parça adları. Malzemesi
/// kütüphanedekinden yalnız rengiyle ayrılan parçalar "rengi koru" kuralı olur. Kütüphanede karşılığı
/// olmayan malzemeler atlanır (@p skipped sayısını verir).
MaterialTemplate learnTemplate(SceneNode& root, const MaterialLibrary& lib, const std::string& name,
                               int* skipped = nullptr);

nlohmann::json templateToJson(const MaterialTemplate& t);
MaterialTemplate templateFromJson(const nlohmann::json& j);

/// Klasördeki *.json şablonları (bozuk dosyalar atlanır), ada göre sıralı. @p builtin işaretlenir.
std::vector<MaterialTemplate> loadTemplatesFromDirectory(const std::string& dir, bool builtin);
/// Şablonu @p dir/<id>.json olarak yazar (id boşsa addan türetilir ve @p t'ye yazılır).
bool saveTemplate(MaterialTemplate& t, const std::string& dir);

} // namespace photon
