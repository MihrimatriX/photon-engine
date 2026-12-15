// look.h — Varyasyonlar: sahnenin kaydedilmiş varyasyonları (KeyShot'ta Studio, Material Variation
// ve Model Set'in karşılığı).
//
// Ürün görselinde aynı model birkaç renk seçeneğiyle, bazı parçaları açık/kapalı, farklı kamera ya da
// ışıkla render edilir. Varyasyon bunların anlık kaydıdır: hangi kısımları (malzemeler, görünürlük,
// kamera, ortam + ışıklar) içerdiği seçilir, uygulanınca yalnız o kısımlar değişir. Toplu render her
// varyasyonu sırayla ayrı dosyaya yazar.
//
// Düğümler kimlikle (uid) eşlenir: sonradan silinen parçalar atlanır, sonradan eklenenler olduğu gibi
// kalır. Malzemeler varyasyona kopyalanır (aynı malzemeyi paylaşan parçalar kopyada da paylaşır):
// varyasyon kaydedildikten sonra sahnede yapılan düzenleme onu değiştirmez.
#pragma once

#include "scene/document.h"
#include "scene/scene_node.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace photon {

struct Look {
    /// Varyasyonun içerdiği kısımlar (bit maskesi).
    enum Part : uint8_t {
        Materials = 1,   ///< parça malzemeleri (renk seçeneği)
        Visibility = 2,  ///< parça görünürlüğü (model seti)
        Camera = 4,      ///< kamera (uygulamanın kendi JSON'u)
        Environment = 8, ///< ortam ve ışıklar
        AllParts = 15,
    };

    struct RenderOverride {
        bool enabled = false;
        int width = 0;
        int height = 0;
        int spp = 0;
    };

    std::string name;
    uint8_t parts = Materials | Visibility;
    std::vector<std::pair<uint64_t, std::shared_ptr<Material>>> materials; ///< düğüm uid → malzeme
    std::vector<std::pair<uint64_t, bool>> visibility;                      ///< düğüm uid → görünür
    nlohmann::json camera = nlohmann::json::object();                       ///< uygulama tanımlı
    EnvironmentDesc environment;
    std::vector<LightDesc> lights;
    RenderOverride renderOverride; ///< Varyasyona özel çözünürlük / SPP geçersiz kılma (F4.23)
    std::string thumbnailKey;      ///< Önizleme küçük resim önbellek anahtarı (F4.23)

    bool has(Part p) const { return (parts & p) != 0; }
};

/// Renk (malzeme) × Model Seti (görünürlük) Kartezyen çarpım matrisi (F4.23).
struct LookMatrix {
    std::vector<Look> colorLooks;
    std::vector<Look> modelSetLooks;
};

/// İki varyasyonu birleştirir: @p overlay alanları (parça maskesine göre) @p base üzerine yazılır.
Look mergeLooks(const Look& base, const Look& overlay, std::string name);

/// Renk × Model Seti matrisindeki tüm kombinasyonları tek boyutlu Look listesine açar (F4.23).
std::vector<Look> expandLookMatrix(const LookMatrix& matrix);

/// Varyasyon içeriğinden deterministik küçük resim önbellek anahtarı (16-hex) üretir (F4.23).
std::string computeLookThumbnailKey(const Look& look);

/// Sahnenin şu anki halinden varyasyon (kamera hariç: onu uygulama doldurur). @p copyMaterials false ise
/// malzemeler kopyalanmaz, aynı nesnelere işaret eder: geçici geri yükleme için (toplu render).
Look captureLook(const SceneNode& root, const std::vector<LightDesc>& lights, const EnvironmentDesc& environment,
                 std::string name, uint8_t parts, bool copyMaterials = true);

struct LookApplyResult {
    size_t materials = 0;  ///< malzemesi değişen parça
    size_t visibility = 0; ///< görünürlüğü değişen düğüm
    size_t missing = 0;    ///< artık sahnede olmayan düğüm (atlandı)
    bool environment = false;
};

/// Varyasyonun içerdiği kısımları sahneye uygular (kamera hariç). Malzemeler yine kopyalanır: sonradan
/// sahnede yapılan düzenleme kayıtlı varyasyonu değiştirmez. @p copyMaterials false: varyasyonun
/// nesneleri doğrudan atanır (captureLook(..., false) ile alınmış bir kaydı birebir geri yüklemek için).
LookApplyResult applyLook(const Look& look, SceneNode& root, std::vector<LightDesc>& lights,
                          EnvironmentDesc& environment, bool copyMaterials = true);

/// Toplu render dosya adları: "klasör/urun.png" ve {"Kırmızı", "Mavi"} → "klasör/urun_Kırmızı.png",
/// "klasör/urun_Mavi.png". Dosya adında kullanılamayan karakterler '_' olur; boş ad "Varyasyon N";
/// aynı adlar _2, _3 ile ayrılır.
std::vector<std::string> lookOutputPaths(const std::string& basePath, const std::vector<std::string>& names);

} // namespace photon
