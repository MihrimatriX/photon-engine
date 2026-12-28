// vulkan_kernel_cache.h — Sürücünün derlediği GPU çekirdeklerinin diskte saklanması.
//
// Büyük yüzey çekirdeğinin derlenmesi sürücüde 20-50 saniye sürer. Sürücülerin kendi önbelleği programa
// bağlıdır (uygulama güncellenince boşalır) ve silinebilir; bu yüzden sonuç kullanıcı klasöründe de
// durur (gpu_cache). Her çekirdek ayrı dosyadır; adı çekirdeğin kodunu, kartı ve sürücüyü içerir:
// biri değişirse eski dosya kullanılmaz. Uygulama, komut satırı ve eklentiler aynı dosyaları paylaşır.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace photon {

/// Dosyaların hangi kart ve sürücü için geçerli olduğu.
struct KernelCacheTarget {
    uint32_t vendorId = 0;
    uint32_t deviceId = 0;
    uint32_t driverVersion = 0;
    uint8_t uuid[16] = {}; ///< VkPhysicalDeviceProperties::pipelineCacheUUID
};

class KernelCache {
public:
    static constexpr size_t kMaxFiles = 24; ///< fazlası (eski sürümlerin çekirdekleri) silinir

    KernelCache(std::filesystem::path dir, const KernelCacheTarget& target) : m_dir(std::move(dir)), m_target(target) {}

    /// Çekirdeğin saklanmış verisi; yoksa, bozuksa ya da başka kart/sürücü içinse boş.
    std::vector<uint8_t> load(const void* spirv, size_t bytes) const;
    /// @p data vkGetPipelineCacheData çıktısı. Önce geçici dosyaya yazılır: yarım dosya kalmaz.
    bool store(const void* spirv, size_t bytes, const std::vector<uint8_t>& data) const;

    std::filesystem::path fileFor(const void* spirv, size_t bytes) const;

private:
    std::filesystem::path m_dir;
    KernelCacheTarget m_target;
};

} // namespace photon
