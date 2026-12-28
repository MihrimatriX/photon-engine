// vulkan_kernel_cache.cpp — Çekirdek dosyalarının doğrulanarak okunması ve yazılması.
#include "engine/vulkan_kernel_cache.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <thread>

namespace photon {

namespace fs = std::filesystem;

namespace {

uint64_t fnv(const void* data, size_t n, uint64_t h = 1469598103934665603ull) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

/// Dosyanın başı. Sürücüye bozuk veri verilmesin diye boy ve özet denetlenir.
struct FileHeader {
    char magic[8] = {'P', 'H', 'K', 'E', 'R', 'N', '0', '1'};
    uint64_t size = 0;
    uint64_t hash = 0;
};

/// Vulkan'ın kendi başlığı (VkPipelineCacheHeaderVersionOne): veri bu karta mı ait?
bool headerMatches(const std::vector<uint8_t>& data, const KernelCacheTarget& t) {
    if (data.size() < 32) return false;
    uint32_t v[4];
    std::memcpy(v, data.data(), sizeof(v));
    return v[0] >= 32 && v[1] == 1 && v[2] == t.vendorId && v[3] == t.deviceId && std::memcmp(data.data() + 16, t.uuid, 16) == 0;
}

} // namespace

fs::path KernelCache::fileFor(const void* spirv, size_t bytes) const {
    uint64_t target = fnv(&m_target.vendorId, sizeof(uint32_t));
    target = fnv(&m_target.deviceId, sizeof(uint32_t), target);
    target = fnv(&m_target.driverVersion, sizeof(uint32_t), target);
    target = fnv(m_target.uuid, sizeof(m_target.uuid), target);
    char name[64];
    std::snprintf(name, sizeof(name), "%016llx_%08llx.bin", static_cast<unsigned long long>(fnv(spirv, bytes)),
                  static_cast<unsigned long long>(target & 0xffffffffull));
    return m_dir / name;
}

std::vector<uint8_t> KernelCache::load(const void* spirv, size_t bytes) const {
    const fs::path file = fileFor(spirv, bytes);
    std::error_code ec;
    const uintmax_t size = fs::file_size(file, ec);
    if (ec || size <= sizeof(FileHeader) || size > (256u << 20)) return {};
    std::ifstream in(file, std::ios::binary);
    FileHeader h;
    const FileHeader want;
    std::vector<uint8_t> data(static_cast<size_t>(size) - sizeof(FileHeader));
    if (!in.read(reinterpret_cast<char*>(&h), sizeof(h)) || !in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size())))
        return {};
    if (std::memcmp(h.magic, want.magic, sizeof(h.magic)) != 0 || h.size != data.size() || h.hash != fnv(data.data(), data.size()) ||
        !headerMatches(data, m_target))
        return {};
    return data;
}

bool KernelCache::store(const void* spirv, size_t bytes, const std::vector<uint8_t>& data) const {
    if (!headerMatches(data, m_target)) return false;
    std::error_code ec;
    fs::create_directories(m_dir, ec);
    const fs::path file = fileFor(spirv, bytes);
    // Aynı anda iki program yazabilir: geçici ad iş parçacığına özgü, son adlandırma bölünmez.
    fs::path tmp = file;
    tmp += "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()) ^ fnv(&data, sizeof(void*))) + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary);
        FileHeader h;
        h.size = data.size();
        h.hash = fnv(data.data(), data.size());
        out.write(reinterpret_cast<const char*>(&h), sizeof(h));
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out) {
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, file, ec);
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    // Eski sürümlerden kalanlar birikmesin.
    std::vector<std::pair<fs::file_time_type, fs::path>> files;
    for (const auto& f : fs::directory_iterator(m_dir, ec))
        if (f.path().extension() == ".bin") files.emplace_back(f.last_write_time(ec), f.path());
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = kMaxFiles; i < files.size(); ++i) fs::remove(files[i].second, ec);
    return true;
}

} // namespace photon
