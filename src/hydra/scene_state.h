// scene_state.h — hdPhoton'un Hydra'dan senkronlanan sahnesi (yalnız hdPhoton eklentisinin içinde).
//
// Hydra prim'leri (mesh, ışık, malzeme, hacim) Sync() sırasında buraya kaydedilir; render geçişi
// sahne sürümü değiştiğinde bu kayıtlardan motorun belge ağacını (SceneGraph + LightDesc +
// EnvironmentDesc) kurar ve uygulamanın son render'ıyla aynı yoldan (buildRenderScene) derler.
// Malzeme, ışık ve mesh çevirisi içe aktarıcınınkidir (io/usd_convert.h): bir sahne doğrudan içe
// aktarıldığında da Hydra'dan geldiğinde de aynı malzemeyi, ışığı ve üçgenleri verir.
#pragma once

#include "io/usd_convert.h"
#include "scene/document.h"

#include <pxr/pxr.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/types.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/path.h>

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace photon {
class Scene;
class SceneGraph;
}

namespace photon::hydra {

/// GeomSubset malzeme dilimi.
struct SubsetRecord {
    std::string name;
    pxr::SdfPath material;
    std::vector<int> faces;
};

struct MeshRecord {
    std::string name;
    usdconv::MeshInput geom; ///< uvs boş: malzemenin istediği küme sahne kurulurken seçilir
    std::map<std::string, usdconv::PrimvarData<pxr::GfVec2f>> uvSets; ///< float2 primvar'lar
    pxr::SdfPath material;
    std::vector<SubsetRecord> subsets;
    /// Örtük yüzey (UsdGeom tür adı küçük harfle: sphere, cube...); boşsa çokgen mesh.
    pxr::TfToken shapeType;
    std::map<pxr::TfToken, pxr::VtValue> shapeParams; ///< radius, size, height, width, length, axis
    pxr::GfMatrix4d world{1.0};
    pxr::VtMatrix4dArray instances; ///< örnekleyiciden (boş: örneklenmemiş)
    bool instanced = false;          ///< örnekleyicisi var (0 örnek = görünmez)
    bool visible = true;
    uint64_t version = 0;
    // Üçgenlenmiş parçaların önbelleği (mesh ve malzeme sürümleri değişmedikçe).
    std::vector<ImportedMesh> parts;
    std::string partsKey;
};

struct MaterialRecord {
    usdconv::ConvertedMaterial converted;
    uint64_t version = 0;
};

struct LightRecord {
    std::vector<LightDesc> lights;            ///< alan, nokta, spot, yönlü
    std::optional<EnvironmentDesc> environment; ///< kubbe
};

struct FieldRecord {
    std::string filePath;  ///< çözülmüş .vdb yolu
    std::string fieldName; ///< dosyadaki ızgara adı (boşsa alanın adı)
};

struct VolumeRecord {
    std::string name;
    std::vector<std::pair<std::string, pxr::SdfPath>> fields; ///< alan adı → alan prim'i
    pxr::GfMatrix4d world{1.0};
    bool visible = true;
};

/// Render ayarları (HdRenderSettingsMap'ten).
struct HydraSettings {
    int spp = 256;                    ///< convergedSamplesPerPixel
    int maxBounces = 16;
    bool lightsVisibleToCamera = false; ///< photon:lightsVisibleToCamera (UsdLux'ta standart karşılığı yok)
    bool domeVisibleToCamera = true;  ///< domeLightCameraVisibility
    double timeLimit = 0.0;           ///< photon:timeLimit (saniye, 0 = sınırsız)
    std::string device = "auto";      ///< photon:device (auto, cpu, vulkan...; hacimli sahne CPU'ya gider)
    std::string pixelFilter;          ///< photon:pixelFilter (box, triangle, gaussian, blackmanHarris; boş = varsayılan)
    float pixelFilterWidth = 0.0f;    ///< photon:pixelFilterWidth (piksel; 0 = varsayılan)
};

/// Delegenin tüm prim kayıtları. Sync'ler (Hydra rprim'leri paralel senkronlar) ve render geçişi
/// aynı kilidi kullanır; her değişiklik sürümü artırır.
class SceneState {
public:
    std::mutex mutex;
    std::atomic<int> version{1};

    std::unordered_map<pxr::SdfPath, MeshRecord, pxr::SdfPath::Hash> meshes;
    std::unordered_map<pxr::SdfPath, MaterialRecord, pxr::SdfPath::Hash> materials;
    std::unordered_map<pxr::SdfPath, LightRecord, pxr::SdfPath::Hash> lights;
    std::unordered_map<pxr::SdfPath, FieldRecord, pxr::SdfPath::Hash> fields;
    std::unordered_map<pxr::SdfPath, VolumeRecord, pxr::SdfPath::Hash> volumes;

    /// İçe aktarıcının çeviricisi (malzeme ve ışık sprim'leri seri senkronlanır; yine de kilitli).
    usdconv::Converter converter;
    std::mutex converterMutex;

    std::vector<std::string> syncWarnings; ///< Sync sırasında (kilitli); build() teslim eder

    /// Son render'ın durumu (render iş parçacığı yazar; delege istatistik, sürücü uyarı olarak okur).
    struct Status {
        std::mutex mutex;
        std::vector<std::string> warnings; ///< son sahne kurulumunun uyarıları
        std::string device;                ///< kullanılan cihaz (ör. "cpu")
        std::atomic<int> samples{0}, target{0};
        std::atomic<double> seconds{0.0};
    } status;

    void touch() { version.fetch_add(1, std::memory_order_acq_rel); }
    uint64_t nextVersion() { return m_counter.fetch_add(1, std::memory_order_relaxed) + 1; }

    /// Kayıtlardan render sahnesi. @p warnings'e çeviri uyarıları eklenir. Kilit içeride alınır.
    std::shared_ptr<Scene> build(const HydraSettings& settings, EnvironmentCache& envCache,
                                 std::vector<std::string>* warnings);

private:
    std::atomic<uint64_t> m_counter{0};
};

} // namespace photon::hydra
