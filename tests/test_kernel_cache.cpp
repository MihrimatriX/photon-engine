// test_kernel_cache.cpp — Diskteki GPU çekirdek önbelleği: yalnız sağlam ve bu karta ait veri sürücüye verilir.
#include "engine/vulkan_kernel_cache.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <fstream>

using namespace photon;
namespace fs = std::filesystem;

namespace {

KernelCacheTarget target() {
    KernelCacheTarget t;
    t.vendorId = 0x10DE;
    t.deviceId = 0x2484;
    t.driverVersion = 7;
    for (uint8_t i = 0; i < 16; ++i) t.uuid[i] = i;
    return t;
}

/// Vulkan başlığı + içerik.
std::vector<uint8_t> blob(const KernelCacheTarget& t, size_t payload) {
    std::vector<uint8_t> d(32 + payload, 0xAB);
    const uint32_t head[4] = {32, 1, t.vendorId, t.deviceId};
    std::memcpy(d.data(), head, 16);
    std::memcpy(d.data() + 16, t.uuid, 16);
    return d;
}

struct KernelCacheTest : ::testing::Test {
    fs::path dir = fs::temp_directory_path() / ("photon_kernels_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~KernelCacheTest() override {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

} // namespace

TEST_F(KernelCacheTest, RoundTripAndRejects) {
    const KernelCache cache(dir, target());
    const uint32_t spirv[] = {0x07230203, 1, 2, 3}, other[] = {0x07230203, 1, 2, 4};
    EXPECT_TRUE(cache.load(spirv, sizeof(spirv)).empty());
    const std::vector<uint8_t> data = blob(target(), 5000);
    ASSERT_TRUE(cache.store(spirv, sizeof(spirv), data));
    EXPECT_EQ(cache.load(spirv, sizeof(spirv)), data);
    EXPECT_TRUE(cache.load(other, sizeof(other)).empty()); // çekirdek değişti

    KernelCacheTarget updated = target();
    updated.driverVersion = 8;
    EXPECT_TRUE(KernelCache(dir, updated).load(spirv, sizeof(spirv)).empty()); // sürücü güncellendi
    EXPECT_FALSE(cache.store(spirv, sizeof(spirv), std::vector<uint8_t>(100, 1))); // Vulkan verisi değil

    // Bir bayt bozulursa ya da dosya yarımsa kullanılmaz.
    const fs::path file = cache.fileFor(spirv, sizeof(spirv));
    {
        std::fstream f(file, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(3000);
        f.put(0x11);
    }
    EXPECT_TRUE(cache.load(spirv, sizeof(spirv)).empty());
    ASSERT_TRUE(cache.store(spirv, sizeof(spirv), data));
    fs::resize_file(file, fs::file_size(file) / 2);
    EXPECT_TRUE(cache.load(spirv, sizeof(spirv)).empty());
}

TEST_F(KernelCacheTest, KeepsNewestFiles) {
    const KernelCache cache(dir, target());
    const std::vector<uint8_t> data = blob(target(), 10);
    for (uint32_t i = 0; i < KernelCache::kMaxFiles + 6; ++i) {
        ASSERT_TRUE(cache.store(&i, sizeof(i), data));
        fs::last_write_time(cache.fileFor(&i, sizeof(i)), fs::file_time_type::clock::now() - std::chrono::hours(1000 - i));
    }
    const uint32_t last = 999999;
    ASSERT_TRUE(cache.store(&last, sizeof(last), data));
    size_t files = 0;
    for (const auto& f : fs::directory_iterator(dir)) {
        EXPECT_EQ(f.path().extension(), ".bin"); // geçici dosya kalmadı
        ++files;
    }
    EXPECT_EQ(files, KernelCache::kMaxFiles);
    EXPECT_FALSE(cache.load(&last, sizeof(last)).empty());
    const uint32_t first = 0;
    EXPECT_TRUE(cache.load(&first, sizeof(first)).empty());
}
