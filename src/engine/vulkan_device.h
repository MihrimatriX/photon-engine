// vulkan_device.h — Evrensel Vulkan 1.1 Compute + VK_KHR_ray_query Donanım RT + Wavefront GPU arka ucu.
//
// Sıfır Vulkan SDK bağımlılığıyla çalışır (vulkan_abi.h üzerinden dinamik libvulkan.so.1 / vulkan-1.dll).
//   * Donanım RT (VK_KHR_ray_query + VK_KHR_acceleration_structure + VK_KHR_buffer_device_address):
//     TriangleMesh başına önbellekli BLAS + tek TLAS (görünürlük maskeli) + ikincil BVH2 (küre/hareket).
//   * Vulkan 1.1 Compute yedek yolu: tüm GPU'larda (GTX 1080 Pascal dahil) SAH BVH2 Megakernel.
//   * 4 aşamalı Wavefront yürütme: wf_gen → wf_intersect → wf_shade → wf_shadow (RT ya da BVH2). Ekran
//     kartında Auto bunu seçer: RTX 3070'te megakernel'in ~2 katı hızlı ve ilk derlemesi daha kısa.
//   * Artımlı güncelleme (F3.8): Materials → yalnız m_matBuf; Lights → yalnız m_lightBuf/m_linkBuf;
//     Transforms → önbellekli BLAS'lar korunarak yalnız TLAS yeniden kurulur.
//   * Bellek: sahne, hızlandırma yapısı, kuyruklar ve çıktı VRAM'dedir. Ayrık kartta sistem belleğindeki
//     bir BVH her düğüm okumasında PCIe'den geçer. Yükleme ara tamponla, geri okuma CPU önbellekli
//     (HOST_CACHED) tamponla yapılır; VRAM yetmezse sistem belleğine düşülür.
//   * Gönderim: bir parti ~0.1 sn'lik parçalara bölünür. Windows ~2 sn süren tek bir gönderimde ekran
//     kartını sıfırlar (TDR); kısa parçalar masaüstünü akıcı tutar ve iptali hızlandırır.
#pragma once

#include "engine/gpu_types.h"
#include "engine/render_device.h"
#include "engine/vulkan_abi.h"
#include "engine/vulkan_kernel_cache.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace photon {

class TriangleMesh;

/// Makinedeki Vulkan fiziksel cihazlarını sorgular (her biri usable = true).
std::vector<DeviceInfo> probeVulkanDevices();

/// Verilen "vulkan:N" cihazının gerçek donanım GPU'su (Discrete/Integrated) olup olmadığını döndürür.
/// Yazılım tarayıcıları (ör. Mesa Lavapipe) açıkça seçilebilir ama "auto" modunda CPU'yu ezmez.
bool isVulkanHardwareGpu(const std::string& id);

/// Belirli bir "vulkan:N" cihazı oluşturur; başarısızsa nullptr ve @p error dolar.
std::unique_ptr<RenderDevice> createVulkanDevice(int physicalIndex, const DeviceInfo& info, std::string* error);

/// Test ve tanılama için artımlı güncelleme istatistikleri.
struct VulkanUploadStats {
    uint64_t fullUploads = 0;
    uint64_t materialUpdates = 0;
    uint64_t lightUpdates = 0;
    uint64_t transformUpdates = 0;
    uint64_t blasBuilds = 0;
    uint64_t tlasBuilds = 0;
};

class VulkanDevice final : public RenderDevice {
public:
    VulkanDevice(int physicalIndex, DeviceInfo info);
    ~VulkanDevice() override;

    bool init(std::string* error);

    const DeviceInfo& info() const override { return m_info; }
    DeviceFeatures features() const override;

    void setScene(std::shared_ptr<const Scene> scene) override;
    void updateScene(std::shared_ptr<const Scene> scene, SceneUpdateKind kind) override;
    bool hasScene() const override { return m_scene != nullptr; }
    void prepare(const RenderSettings& settings) override;

    SampleBatchResult render(const Camera& camera, const RenderSettings& settings, RenderTargets& targets,
                             int firstSample, int count, const std::atomic<bool>* cancel) override;

    VulkanUploadStats uploadStats() const { return m_stats; }
    bool hasRayQuery() const { return m_hasRayQuery; }

private:
    struct GpuBuffer {
        vk::VkBuffer buf = vk::VK_NULL_HANDLE;
        vk::VkDeviceMemory mem = vk::VK_NULL_HANDLE;
        vk::VkDeviceSize size = 0;
        void* mapped = nullptr;
        vk::VkDeviceAddress addr = 0;
    };

    /// Tamponun evi: Device = VRAM (ayrık kartta eşlenmez), Upload = CPU yazar, Readback = CPU okur.
    enum class BufferHome : uint8_t { Device, Upload, Readback };

    struct CachedBlas {
        vk::VkAccelerationStructureKHR handle = vk::VK_NULL_HANDLE;
        GpuBuffer asBuf;
        GpuBuffer vertBuf; ///< yalnız kurulum girdisi; kurulum bitince bırakılır
        GpuBuffer idxBuf;  ///< yalnız kurulum girdisi; kurulum bitince bırakılır
        vk::VkDeviceAddress deviceAddress = 0;
        uint32_t triCount = 0;
    };

    struct StaticTlasEntry {
        const TriangleMesh* meshKey = nullptr; ///< nullptr ise bağımsız üçgen grubu
        uint32_t primBase = 0;
        uint32_t triCount = 0;
        uint8_t visibilityMask = VisAll;
        float transform3x4[3][4] = {};
        std::vector<float> standaloneVerts;    ///< meshKey == nullptr iken dünya üçgen köşeleri
    };

    struct MaterialSlotMap {
        std::vector<const Material*> ordered;
        std::unordered_map<const Material*, uint32_t> indexOf;
    };

    bool createBuffer(vk::VkDeviceSize size, vk::VkFlags usage, GpuBuffer& out, bool deviceAddress = false,
                      BufferHome home = BufferHome::Device);
    /// Eşlenmemiş (VRAM) tampona ara tampon üzerinden kopyalar. m_cmdBuf kayıttayken çağrılmaz.
    bool stagingUpload(const GpuBuffer& dst, const void* data, vk::VkDeviceSize bytes);
    bool beginCommands();
    /// Önceki tüm yazmaları sonraki komutlara (sonraki gönderimler dahil) görünür kılar.
    void fullBarrier();
    void destroyBuffer(GpuBuffer& b);
    bool uploadBuffer(const void* data, vk::VkDeviceSize bytes, vk::VkFlags usage, GpuBuffer& out,
                      bool deviceAddress = false);
    /// @p required bayraklarını taşıyan, @p avoid bayraklarını taşımayan ilk bellek türü; yoksa -1.
    int findMemoryType(uint32_t typeBits, vk::VkFlags required, vk::VkFlags avoid = 0) const;
    bool createPipelines(std::string* error);
    /// Çekirdeği derler; sürücünün sonucunu kullanıcı klasöründe saklar (vulkan_kernel_cache.h).
    bool compileComputePipe(const uint32_t* spv, size_t spvBytes, vk::VkPipelineLayout pl, vk::VkPipeline& out);
    bool ensureComputePipeline();
    bool ensureRtPipeline();
    bool ensureWfPipelines(bool wantRt);
    bool ensureCausticPipeline(bool wantRt);
    /// Kostik tamponlarını ve hedef kutularını bu kare için hazırlar.
    bool prepareCaustics(const CameraGpuDesc& camera, int width, int height);
    /// Örneğin fotonlarını atıp ızgaraya yazan geçişi m_cmdBuf'a kaydeder.
    void recordCausticPass(uint32_t sampleIdx, bool useRt);
    void destroyPipelines();
    void destroyTlas();
    void destroyAllBlas();

    void rebuildMaterialsAndTextures();
    /// @p images'ın piksellerini tek tampona yükler, @p infos'un boyut ve yerini doldurur. Bütçeyi aşarsa en büyük
    /// görüntüler yarılanır.
    void uploadTexturePixels(std::vector<std::pair<std::shared_ptr<const Image>, bool>> images, std::vector<gpu::GpuTexInfo>& infos);
    void rebuildLightsAndLinks();
    void rebuildVolumes();
    void rebuildGeometryAndBvh(bool keepBlasCache);
    bool buildOrReuseBlasForMesh(const TriangleMesh* mesh, CachedBlas& out);
    bool buildBlasForStandalone(const std::vector<float>& verts, CachedBlas& out);
    bool rebuildTlas(const std::vector<StaticTlasEntry>& entries);

    bool ensureOutputBuffers(int w, int h, bool wantAovs, uint32_t passStride, bool wantWavefront);
    void updateDescriptorSets(bool wantWavefront);
    bool submitAndWait(vk::VkCommandBuffer cmd);

    int m_physIndex = 0;
    DeviceInfo m_info;
    vk::VulkanApi m_vk{};
    vk::VkInstance m_instance = nullptr;
    vk::VkPhysicalDevice m_phys = nullptr;
    vk::VkDevice m_device = nullptr;
    vk::VkQueue m_queue = nullptr;
    uint32_t m_queueFamily = 0;
    vk::VkPhysicalDeviceMemoryProperties m_memProps{};
    std::unique_ptr<KernelCache> m_kernelCache;
    bool m_discrete = false;          ///< ayrı VRAM'i olan kart
    bool m_hardware = false;          ///< yazılım sürücüsü (llvmpipe) değil
    vk::VkDeviceSize m_vramBytes = 0; ///< en büyük VRAM yığını
    double m_pathsPerSecond = 0.0;    ///< gönderim boyu tahmini (piksel·örnek / sn)
    vk::VkCommandPool m_cmdPool = vk::VK_NULL_HANDLE;
    vk::VkCommandBuffer m_cmdBuf = nullptr;
    vk::VkFence m_fence = vk::VK_NULL_HANDLE;
    bool m_hasRayQuery = false;

    // Boru hatları ve tanımlayıcı kümeleri
    vk::VkDescriptorPool m_descPool = vk::VK_NULL_HANDLE;
    vk::VkDescriptorSetLayout m_dslCompute = vk::VK_NULL_HANDLE;
    vk::VkDescriptorSetLayout m_dslRt = vk::VK_NULL_HANDLE;
    vk::VkDescriptorSetLayout m_dslWf = vk::VK_NULL_HANDLE;
    vk::VkDescriptorSetLayout m_dslWfRt = vk::VK_NULL_HANDLE;
    vk::VkDescriptorSet m_dsCompute = vk::VK_NULL_HANDLE;
    vk::VkDescriptorSet m_dsRt = vk::VK_NULL_HANDLE;
    vk::VkDescriptorSet m_dsWf = vk::VK_NULL_HANDLE;
    vk::VkDescriptorSet m_dsWfRt = vk::VK_NULL_HANDLE;
    vk::VkPipelineLayout m_plCompute = vk::VK_NULL_HANDLE;
    vk::VkPipelineLayout m_plRt = vk::VK_NULL_HANDLE;
    vk::VkPipelineLayout m_plWf = vk::VK_NULL_HANDLE;
    vk::VkPipelineLayout m_plWfRt = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeCompute = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeRt = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeWfGen = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeWfIntersect = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeWfIntersectRt = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeWfShade = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeWfShadow = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeWfShadeRt = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeWfShadowRt = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeCaustics = vk::VK_NULL_HANDLE;
    vk::VkPipeline m_pipeCausticsRt = vk::VK_NULL_HANDLE;

    // Sahne tamponları
    std::shared_ptr<const Scene> m_scene;
    MaterialSlotMap m_matMap;
    std::unordered_map<uint64_t, uint32_t> m_uidToLinkSlot;
    std::unordered_map<uint32_t, uint32_t> m_emitterLightToPrim; ///< lightIdx → primIdx (dokulu TriangleLight)
    GpuBuffer m_uboBuf;
    GpuBuffer m_primBuf;
    GpuBuffer m_bvhBuf;
    GpuBuffer m_matBuf;
    GpuBuffer m_lightBuf;
    GpuBuffer m_texInfoBuf;
    GpuBuffer m_texPixBuf;
    /// m_texPixBuf'taki görüntüler ve sRGB bayrakları; liste değişmediyse pikseller yeniden yüklenmez.
    std::vector<std::pair<std::shared_ptr<const Image>, bool>> m_texUploaded;
    std::vector<gpu::GpuTexInfo> m_texUploadedInfo;
    GpuBuffer m_envPixBuf;
    GpuBuffer m_linkBuf;
    GpuBuffer m_motionBuf;
    GpuBuffer m_bsdfLutBuf;  ///< binding 20: mikro-yüzey enerji tabloları (bir kez yüklenir)
    GpuBuffer m_primTanBuf;  ///< binding 21: ilkel köşe teğetleri (anizotropi + normal haritası)
    GpuBuffer m_volBuf;      ///< binding 22: heterojen hacim tanımlayıcıları (F7.22)
    GpuBuffer m_volDataBuf;  ///< binding 23: hacim voksel + majorant float havuzu
    GpuBuffer m_labelBuf;    ///< binding 24: GPU etiket izdüşümleri (F4.25)
    GpuBuffer m_lightSampBuf; ///< binding 25: ortam alias tabloları + ışık seçim tablosu
    GpuBuffer m_lightNodeBuf; ///< binding 26: ışık BVH'si
    GpuBuffer m_causticGridBuf;   ///< binding 27: kostik fotonlarının ızgarası
    GpuBuffer m_causticPhotonBuf; ///< binding 28: fotonlar
    GpuBuffer m_causticInfoBuf;   ///< binding 29: foton sayısı, yarıçap, hedef kutuları
    std::vector<AABB> m_causticTargets;
    uint32_t m_causticPhotons = 0; ///< örnek başına foton (kostik açıkken)

    // Çıktı ve Wavefront tamponları
    GpuBuffer m_outBeautyBuf;
    GpuBuffer m_outAovBuf;
    GpuBuffer m_outPassBuf;
    GpuBuffer m_wfPathBuf;
    GpuBuffer m_wfRayABuf;
    GpuBuffer m_wfRayBBuf;
    GpuBuffer m_wfHitBuf;
    GpuBuffer m_wfShadowBuf;
    GpuBuffer m_wfCntBuf;
    GpuBuffer m_stagingBuf;  ///< CPU → VRAM ara tamponu
    GpuBuffer m_readbackBuf; ///< VRAM → CPU: beauty | AOV | geçişler art arda

    // Donanım RT BLAS önbelleği + TLAS
    std::unordered_map<const TriangleMesh*, CachedBlas> m_blasCache;
    std::unordered_map<uint64_t, CachedBlas> m_standaloneBlasCache;
    vk::VkAccelerationStructureKHR m_tlas = vk::VK_NULL_HANDLE;
    GpuBuffer m_tlasBuf;
    GpuBuffer m_tlasInstBuf;

    // Sahne meta sayıları
    uint32_t m_primCount = 0;
    uint32_t m_bvhNodeCount = 0;
    uint32_t m_secBvhRoot = 0;
    bool m_hasSecBvh = false;
    bool m_hasSubsurface = false; ///< SSS'li malzeme var: wavefront'ta ikinci gölge kuyruğu gerekir
    uint32_t m_lightCount = 0;
    uint32_t m_volumeCount = 0;
    uint32_t m_envW = 0;
    uint32_t m_envH = 0;
    bool m_hasEnv = false;
    bool m_envHasDist = false;
    std::array<uint32_t, 4> m_lightSel{}; ///< GpuUniforms::lightSel
    uint32_t m_envFullOffset = 0xFFFFFFFFu; ///< GpuUniforms::extra.x: gölge yakalayıcının ortam tabloları
    float m_envFullScale = 0.0f;
    uint32_t m_iesOffset = 0;    ///< GpuUniforms::extra.y
    uint32_t m_features = 0;     ///< GpuUniforms::extra.z
    bool m_hasThinWalls = false; ///< ince duvarlı cam var: düz geçişler wavefront'ta ek tur ister
    bool m_descriptorsDirty = true;
    uint64_t m_texBudget = 0; ///< dokulara ayrılabilen bayt: tek tampon sınırı ve kart belleğinin yarısı
    VulkanUploadStats m_stats{};
};

} // namespace photon
