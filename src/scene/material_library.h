// material_library.h — Hazır malzeme kütüphanesi (assets/materials/*.json).
//
// Her JSON dosyası bir "preset"tir: ad, kategori, tür (genel/cam) ve fiziksel
// parametreler. Kütüphane panelinde küçük resimleriyle listelenir; bir parçaya
// sürüklenince createMaterial() ile gerçek bir Material nesnesine dönüşür.
// Dokusuz preset'lerin çoğu scripts/gen_material_library.py ile üretilir (<n>g_*.json); "tags"
// İngilizce arama sözcükleridir, presetMatchesSearch bunlarla birlikte Türkçe katlamalı arar.
#pragma once

#include "materials/disney.h"
#include "materials/material.h"
#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace photon {

/// Malzemenin hangi BSDF sınıfıyla oluşturulacağı.
enum class MaterialKind {
    Generic, ///< Disney Principled: plastik, metal, boya, kumaş, ışık yayan...
    Glass,   ///< Dielectric: cam, su, kristal (kırılma + Fresnel)
};

struct MaterialPreset {
    std::string id;
    std::string name;
    std::string category;
    std::string file;      ///< Yüklendiği JSON (boş = bellekte oluşturuldu)
    std::vector<std::string> tags; ///< arama için ek sözcükler (İngilizce adlar, ticari adlar: "steel", "abs")
    MaterialKind kind = MaterialKind::Generic;
    Color3f baseColor{0.8f};
    float metallic = 0.0f;
    float roughness = 0.5f;
    float specular = 0.5f;
    float clearCoat = 0.0f;
    float clearCoatRoughness = 0.03f;
    float anisotropy = 0.0f;
    float sheen = 0.0f;
    float diffuseTransmission = 0.0f;
    float emissive = 0.0f;  ///< Işık yayma gücü
    Color3f emissionColor{1.0f};   ///< Yayılan ışığın rengi; hasEmissionColor kapalıyken baseColor kullanılır
    bool hasEmissionColor = false;
    float ior = 1.5f;       ///< Yalnız cam: kırılma indisi
    std::string albedoMap;  ///< Mutlak yol (JSON'da assets/textures'a göreli)
    std::string normalMap;
    std::string roughnessMap;
    std::string metalnessMap; ///< B kanalı (glTF kuralı); gri dokuda hepsi aynı
    std::string opacityMap;  ///< Maske: alfa ya da gri (yaprak, file, etiket)
    std::string emissionMap; ///< Dokulu ışık yayma haritası (ekran, LED panel; sRGB)
    std::string displacementMap; ///< Yükseklik / vektör yer değiştirme haritası (doğrusal)
    float opacity = 1.0f;    ///< Doku varsa onunla çarpılır
    bool boxMapping = false; ///< UV yerine kutu (triplanar) eşleme
    float texScale = 1.0f;
    TexturePlacement texPlacement; ///< kaydırma, döndürme, U/V tekrar oranı

    // ── Gelişmiş: cam hacmi ve dispersiyon (yalnız cam) ──
    Color3f absorbColor{1.0f};     ///< absorbDistance kadar yol alınca ulaşılan renk
    float absorbDistance = 1.0f;   ///< sahne birimi
    float scatterDensity = 0.0f;   ///< bulanıklık (1/birim); 0 = berrak
    Color3f scatterColor{1.0f};
    float scatterAnisotropy = 0.0f;
    float abbe = 0.0f;             ///< 0 = dispersiyon yok

    // ── Gelişmiş: Principled / Birleşik OpenPBR ──
    float specularTransmission = 0.0f; ///< Birleşik OpenPBR speküler geçirgenlik (cam)
    float coatIor = 1.5f;              ///< Vernik kırılma indisi
    Color3f coatTint{1.0f};            ///< Vernik renk tonu
    Color3f sheenColor{1.0f};          ///< Kumaş parlaması rengi
    bool hasCustomSheenColor = false;
    float diffuseRoughness = 0.0f; ///< EON difüz pürüzlülüğü (0 = Lambert)
    float sheenRoughness = 0.3f;   ///< Charlie sheen lif dağınıklığı
    float subsurface = 0.0f;
    Color3f subsurfaceRadius{1.0f, 0.2f, 0.1f};
    float subsurfaceScale = 0.05f;
    float subsurfaceAnisotropy = 0.0f;
    Color3f edgeTint{1.0f};        ///< metal: sıyırma açısındaki renk (F82 tonu)
    float thinFilmThickness = 0.0f;///< nm; 0 = ince film yok
    float thinFilmIor = 1.4f;
    float flakeDensity = 0.0f;     ///< metalik boya pulları; 0 = yok
    float flakeSize = 0.004f;      ///< sahne birimi
    float flakeRoughness = 0.3f;   ///< pul yönlerinin dağınıklığı
    Color3f flakeColor{0.9f};
    float displacementScale = 0.0f;
    float displacementMidlevel = 0.5f;
    int displacementSubdivLevel = 2;
    bool displacementVector = false;
    float roundEdges = 0.0f;       ///< yuvarlatılmış kenar yarıçapı (her tür)
    std::shared_ptr<const MaterialGraph> graph; ///< dokuları üreten düğüm grafiği (scene/material_graph.h); yoksa boş
    PbrMaps pbr;                   ///< kanal ve aralık ayarları, Specular/Glossiness, AO, kabartma ve katman haritaları
    bool thinWalled = false;       ///< cam: ince duvar (pencere, köpük); film kalınlığı thinFilmThickness
    bool user = false;             ///< kullanıcının kendi malzemesi (düzenlenebilir, silinebilir); dosyaya yazılmaz

    Color3f emission() const { return (hasEmissionColor ? emissionColor : baseColor) * emissive; }
};

/// Gelişmiş alanları JSON'a yaz / JSON'dan oku (yalnız varsayılandan farklı olanlar yazılır).
/// Preset dosyaları ve proje dosyası aynı anahtarları kullanır.
void presetAdvancedToJson(const MaterialPreset& p, nlohmann::json& j);
void presetAdvancedFromJson(const nlohmann::json& j, MaterialPreset& p);

/// Preset'in tamamı (preset dosyası ve malzeme paketi). Doku yolları olduğu gibi yazılır; okurken göreli yol
/// @p textureDir altında aranır.
nlohmann::json presetToJson(const MaterialPreset& p);
MaterialPreset presetFromJson(const nlohmann::json& j, const std::string& textureDir);

/// Preset'in bütün doku yuvaları: (JSON "maps" anahtarı, yol). Kaydetme, proje, küçük resim özeti ve
/// dokuları kütüphaneye kopyalama aynı listeyi gezer; yeni yuva yalnız buraya eklenir. Düğüm grafiğinin okuduğu
/// dosyalar da sondadır ("graph12"); değiştirilebilir listede grafik preset'e özel bir kopya olur.
std::vector<std::pair<std::string, std::string*>> presetMapSlots(MaterialPreset& p);
std::vector<std::pair<std::string, std::string>> presetMapSlots(const MaterialPreset& p);

/// Kütüphane araması: sorgunun her sözcüğü adda, kategoride, kimlikte ya da etiketlerde geçmeli.
/// Büyük/küçük harf ve Türkçe aksanlar yok sayılır ("celik" → "Çelik", "STEEL" → steel etiketi).
bool presetMatchesSearch(const MaterialPreset& p, const std::string& query);

/// Kütüphane kartının küçük resmi için preset. Soğurma mesafesi sahne birimindedir ve renkli cam /
/// sıvı / mücevher preset'leri gerçek parça kalınlığına (mm–cm) göre yazılır; 2 birim çaplı önizleme
/// küresinde hepsi siyaha dönerdi. Kartta malzemenin adındaki renk görünsün diye mesafe küre çapına
/// (kThumbnailSphereDiameter) eşlenir: ortadan geçen ışık tam absorbColor'a ulaşır. Seçili malzemenin
/// önizlemesi ve render gerçek değerleri kullanır.
inline constexpr float kThumbnailSphereDiameter = 2.0f;
MaterialPreset libraryThumbnailPreset(const MaterialPreset& p);

/// Tüm parametrelerin kararlı metin özeti (küçük resim önbelleği, değişiklik algılama).
std::string presetSignature(const MaterialPreset& p);

class MaterialLibrary {
public:
    bool loadFromDirectory(const std::string& path);
    const std::vector<MaterialPreset>& presets() const { return m_presets; }
    const MaterialPreset* findById(const std::string& id) const;
    void add(MaterialPreset p) { m_presets.push_back(std::move(p)); }
    /// Aynı id'li preset varsa yerine koyar (yeniden içe aktarılan dosya), yoksa ekler.
    void addOrReplace(MaterialPreset p);
    std::vector<std::string> categories() const;
    std::vector<const MaterialPreset*> byCategory(const std::string& cat) const;

    /// Preset'ten yeni, bağımsız bir Material nesnesi.
    static std::shared_ptr<Material> createMaterial(const MaterialPreset& p);

    /// Preset'in gelişmiş alanlarını (SSS, hacim, dispersiyon, kenar tonu, ince film,
    /// pullar) var olan bir malzemeye uygula. Tür uyuşmayan alanlar yok sayılır.
    static void applyAdvanced(const MaterialPreset& p, Material& m);

    /// Var olan bir malzemenin parametrelerini preset'e çevir (kütüphaneye kaydetmek için).
    static MaterialPreset presetFromMaterial(const Material& m, const std::string& name);

    /// Kullanıcının malzemesini kendi kütüphanesine yazar: yeni malzeme boş bir kimlik alır (hazır malzemenin
    /// yerine geçmez), var olanın üstüne yazılır. Dokular <dir>/../textures/<kimlik>/ içine kopyalanır; asıl
    /// dosyalar taşınsa ya da silinse de malzeme bozulmaz. @p p yeni kimlik ve yollarla güncellenir.
    bool saveUserPreset(MaterialPreset& p, const std::string& dir, std::string* error = nullptr);
    /// Kullanıcının malzemesini kütüphaneden kaldırır ve dosyasını siler. Kopyalanmış dokular durur: onları
    /// kullanan projeler açılmaya devam eder.
    bool removeUserPreset(const std::string& id);

private:
    std::vector<MaterialPreset> m_presets;
    bool loadFile(const std::string& path);
};

/// Malzemenin derin kopyası: render sahnesi kullanıcının düzenlediği nesneden
/// bağımsız olsun diye (son render ve turntable). Dokular paylaşılır (değişmezler).
std::shared_ptr<Material> cloneMaterial(const Material& m);

} // namespace photon
