// scene.h — Render'a hazır, "düzleştirilmiş" sahne: dünya uzayına bake edilmiş
// geometri, ışıklar, ortam ışığı ve tek bir BVH hızlandırma yapısı.
//
// Düzenlenebilir sahne ağacı (SceneGraph) her değişiklikte bu yapıya derlenir.
// Render thread'i yalnız bu nesneyi okur. Scene, referans verdiği malzemeleri
// shared_ptr ile tutar; böylece UI bir malzemeyi silse bile render sürerken
// bellek serbest kalmaz.
#pragma once

#include "geometry/bvh.h"
#include "engine/embree_accel.h"
#include "lights/light.h"
#include "lights/environment_light.h"
#include "lights/light_sampler.h"
#include "materials/material.h"
#include "volumes/volume_set.h"
#include <vector>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace photon {

/// Kameradan doğrudan görülen arka plan (yansımalar her zaman ortamı görür).
struct Background {
    enum class Mode { Environment, Color, Transparent };
    Mode mode = Mode::Environment;
    Color3f color{0.18f};
};

/// @brief Render edilebilir tüm öğeleri içeren sahne konteyneri.
class Scene {
public:
    Scene() = default;
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    /// Geometrik şekil ekle. Emisyonlu malzemeli mesh'lerin her üçgeni ayrıca bir TriangleLight
    /// olarak kaydedilir (doğrudan ışık örneklemesi ve ışık BVH'si için).
    void addShape(std::shared_ptr<Shape> shape);

    /// Işık kaynağı ekle. Alan ışıkları BVH'ye görünür bir dörtgen olarak da girer.
    /// BVH'yi KURMAZ: tüm şekil ve ışıklar eklendikten sonra buildAccelerator() çağrılır.
    void addLight(std::shared_ptr<Light> light);

    /// Ortam haritası / arka plan ışığı.
    void setEnvironment(std::shared_ptr<EnvironmentLight> envLight);

    /// BVH / Embree hızlandırıcısını yeniden kurmadan ortamı ve ışık gruplarını günceller (F3.8).
    void updateEnvironment(std::shared_ptr<EnvironmentLight> envLight);

    /// BVH / Embree'ye dokunmadan ışık örnekleyicisini, ışık/gölge bağlarını, ışık gruplarını
    /// ve gölge geçirgenlik / etiket bayraklarını yerinde yeniler (F3.8).
    void refreshLightsAndMaterials();

    void setBackground(const Background& bg) { m_background = bg; }
    const Background& background() const { return m_background; }

    /// Heterojen hacim (OpenVDB duman/bulut/ateş). BVH'ye girmez: integratör her ışın aralığında
    /// VolumeSet ile ayrıca izler. Geçersiz (boş) hacimler yok sayılır.
    void addVolume(std::shared_ptr<const GridVolume> volume) { m_volumes.add(std::move(volume)); }
    bool hasVolumes() const { return !m_volumes.empty(); }
    const VolumeSet& volumes() const { return m_volumes; }

    /// Malzemeyi sahne ömrü boyunca canlı tut (mesh'ler ham işaretçi saklar).
    void retainMaterial(std::shared_ptr<const Material> material);

    /// Eklenen tüm şekiller üzerinde BVH'yi kur. Derlemenin son adımı.
    void buildAccelerator();

    /// Embree varken bile kendi BVH'mizi kullan (testler ve karşılaştırma için).
    static void setPreferOwnBvh(bool own);
    /// Kesişim Embree ile mi yapılıyor (yoksa yerleşik BVH)?
    bool usesEmbree() const { return m_embree != nullptr; }

    /// Tüm içeriği temizle.
    void reset();

    /// En yakın kesişim.
    bool intersect(Ray& ray, SurfaceInteraction& isect) const;

    /// 8 ışınlı SIMD paket kesişimi (Embree rtcIntersect8; BVH yedekte skaler).
    /// Etiketli malzemelerde her isabet için resolveAt uygulanır.
    int intersect8(Ray rays[8], SurfaceInteraction isects[8], bool hits[8], int count = 8) const;

    /// Gölge ışını: [tMin, tMax] aralığında herhangi bir engel var mı?
    bool intersectAny(const Ray& ray) const;

    const std::vector<const Light*>& lights() const { return m_lightPtrs; }

    /// Kesişim bir ışığın geometrisindeyse (alan ışığı dörtgeni, yayıcı mesh) o ışığın
    /// lights() içindeki sırası; değilse −1. O(1) karma araması.
    int emitterIndex(const SurfaceInteraction& isect) const {
        if (auto it = m_emitterOfShape.find(isect.hitObject); it != m_emitterOfShape.end()) return it->second;
        if (auto it = m_meshEmitterBase.find(isect.hitObject); it != m_meshEmitterBase.end() && isect.primIndex >= 0)
            return it->second + isect.primIndex;
        return -1;
    }

    /// Işık seçimi (az ışıkta kapsamlı, çok ışıkta ışık BVH'si). buildAccelerator() kurar.
    const LightSampler& lightSampler() const { return m_lightSampler; }

    /// Sahnede gölge ışınlarını geçiren (ince duvarlı cam) bir malzeme var mı? Varsa
    /// integratör gölge testini geçirgenlik toplayan yavaş yoldan yapar.
    bool hasShadowTransmitters() const { return m_shadowTransmitters; }
    /// Etiketli malzeme var mı (retainMaterial ile eklenen LabeledMaterial)?
    bool hasLabels() const { return m_hasLabels; }
    /// Saç / kürk eğrileri var mı? GPU yolu henüz eğri izlemez: deviceForScene CPU'ya yönlendirir.
    bool hasHair() const { return m_hasHair; }
    /// Sahnede GPU çekirdeklerinin henüz izlemediği ilk özelliğin adı ("IES ışık profili" gibi); yoksa
    /// nullptr. Bu sahneler GPU'da sessizce yanlış çıkardı: deviceForScene onları CPU'ya yönlendirir.
    const char* cpuOnlyFeature() const;

    /// Gölge yakalayıcı yüzey (otomatik zemin). Kamera onu görmez; gölgesini görür.
    void setShadowCatcher(const void* shape) { m_shadowCatcher = shape; }
    bool isShadowCatcher(const SurfaceInteraction& isect) const {
        return m_shadowCatcher && isect.hitObject == m_shadowCatcher;
    }

    /// Kamera ışınları bu yüzeyin içinden geçer mi? (kameraya görünmez ışık dörtgeni)
    bool cameraInvisible(const SurfaceInteraction& isect) const {
        return !m_cameraInvisible.empty() && m_cameraInvisible.count(isect.hitObject) > 0;
    }
    const EnvironmentLight* environment() const { return m_environment.get(); }
    size_t shapeCount() const { return m_shapes.size(); }
    const std::vector<std::shared_ptr<Shape>>& shapes() const { return m_shapes; }
    const void* shadowCatcherShape() const { return m_shadowCatcher; }

    /// Tüm geometrinin (ve hacimlerin) dünya uzayındaki sınırlayıcı kutusu.
    AABB bounds() const;

    /// Bake edilmiş şekli kaynak sahne düğümünün kimliğiyle etiketle (tıklayarak seçim).
    void tagShape(const void* shape, uint64_t nodeUid) { m_shapeOwner[shape] = nodeUid; }
    /// Kesişimdeki nesnenin düğüm kimliği; bilinmiyorsa 0.
    uint64_t nodeUidOf(const SurfaceInteraction& isect) const {
        auto it = m_shapeOwner.find(isect.hitObject);
        return it == m_shapeOwner.end() ? 0 : it->second;
    }
    const std::unordered_map<const void*, uint64_t>& shapeOwners() const { return m_shapeOwner; }

    /// Cryptomatte ve GPU dışa aktarımı için nesne/malzeme adları.
    void setShapeName(const void* shape, std::string name) { m_shapeNames[shape] = std::move(name); }

    /// Derleme sırasında fark edilen, görüntüyü sessizce bozabilecek durumlar (atlanan dejenere
    /// nesneler, üst üste binen yayıcılar). Uygulama durum çubuğunda, CLI stderr'de gösterir.
    void addWarning(std::string text) { m_warnings.push_back(std::move(text)); }
    /// Dönüşümü tersinir olmadığı için sahneye alınmayan düğüm (buildAccelerator tek uyarıda toplar).
    void noteDegenerateNode(std::string name) { m_degenerateNodes.push_back(std::move(name)); }
    const std::vector<std::string>& warnings() const { return m_warnings; }
    const std::string& shapeNameOf(const SurfaceInteraction& isect) const;
    const std::unordered_map<const void*, std::string>& shapeNames() const { return m_shapeNames; }
    void setMaterialName(const Material* mat, std::string name) { m_materialNames[mat] = std::move(name); }
    const std::string& materialNameOf(const Material* mat) const;
    const std::unordered_map<const Material*, std::string>& materialNames() const { return m_materialNames; }

    // ── Light Linking & Shadow Linking (O(1) arama, buildAccelerator kurar) ──
    bool hasLightLinks() const { return m_hasLightLinks; }
    bool hasShadowLinks() const { return m_hasShadowLinks; }
    bool hasShadowLinkFor(int lightIdx) const;
    bool isLightLinked(int lightIdx, uint64_t receiverUid) const;
    bool isShadowLinked(int lightIdx, uint64_t blockerUid) const;

    // ── Light Groups (EXR LG_* katmanları, buildAccelerator kurar) ──
    const std::vector<std::string>& lightGroupNames() const { return m_lightGroupNames; }
    /// Grupları bu sırayla baştan ayırır (canlı ışık karışımı: kanal i = grup i). 0. grup hiçbir ışığa
    /// ait olmayan katkınındır: ışık listesinde olmayan yayıcılar, hacim emisyonu ve düz renk arka plan.
    /// Boş liste = kapalı (gruplar ışıkların adlarından türetilir). buildAccelerator'dan önce çağrılır.
    void reserveLightGroups(std::vector<std::string> names) { m_reservedLightGroups = std::move(names); }
    /// Düz renk arka planın yazıldığı grup: ayrılmış sırada 0, değilse ortamın grubu.
    int backgroundLightGroupIndex() const { return m_reservedLightGroups.empty() ? m_envLightGroupIndex : 0; }
    int lightGroupIndex(int lightIdx) const;
    int envLightGroupIndex() const { return m_envLightGroupIndex; }

    /// Eşdüzlemli çakışan alan/disk ışık çiftlerini algılar ve uyarı iletileri üretir (sınırlayan
    /// daire testi: kabadır). @p disksOnly: yalnız en az biri disk olan çiftler; dikdörtgen alan
    /// ışıkları ve yayıcı üçgenler countOverlappingEmitters ile kesin olarak sayılır.
    std::vector<std::string> detectOverlappingLights(bool disksOnly = false) const;

private:
    struct CompiledLightLink {
        LightLinkSet::Mode mode = LightLinkSet::Mode::All;
        std::unordered_set<uint64_t> uids;
        LightLinkSet::Mode shadowMode = LightLinkSet::Mode::All;
        std::unordered_set<uint64_t> shadowUids;
    };

    // İlk bildirilen son yok edilir: malzemeler, onlara işaret eden üçgenlerden uzun yaşar.
    std::vector<std::shared_ptr<const Material>> m_materials;
    std::vector<std::shared_ptr<Material>> m_emissiveMaterials;
    std::vector<std::shared_ptr<Shape>> m_shapes;
    std::vector<std::shared_ptr<Light>> m_lights;
    std::shared_ptr<EnvironmentLight> m_environment;
    Background m_background;
    VolumeSet m_volumes;

    BVH m_bvh;                            ///< Kendi BVH'miz (Embree yoksa / testlerde)
    std::unique_ptr<EmbreeAccel> m_embree; ///< Varsa üretim hızlandırıcısı

    // Integrator'ün hızlı erişimi için ham işaretçi önbelleği.
    std::vector<const Light*> m_lightPtrs;
    std::unordered_map<const void*, uint64_t> m_shapeOwner;
    std::unordered_map<const void*, std::string> m_shapeNames;
    std::vector<std::string> m_warnings;
    std::vector<std::string> m_degenerateNodes; ///< sıfır ölçek yüzünden atlanan düğümlerin adları
    std::unordered_map<const Material*, std::string> m_materialNames;
    std::unordered_map<const void*, int> m_emitterOfShape;
    std::unordered_map<const void*, int> m_meshEmitterBase; ///< yayıcı mesh → ilk üçgen ışığının sırası
    LightSampler m_lightSampler;
    bool m_built = false;
    std::unordered_set<const void*> m_cameraInvisible;
    const void* m_shadowCatcher = nullptr;
    bool m_shadowTransmitters = false;
    bool m_hasLabels = false;
    bool m_hasHair = false;

    std::vector<CompiledLightLink> m_lightLinks;
    bool m_hasLightLinks = false;
    bool m_hasShadowLinks = false;

    std::vector<std::string> m_reservedLightGroups;
    std::vector<std::string> m_lightGroupNames;
    std::vector<int> m_lightToGroup;
    int m_envLightGroupIndex = -1;
};

} // namespace photon
