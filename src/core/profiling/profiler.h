// profiler.h — Hafif dahili kapsam profilleyici (F2.12). İsteğe bağlı olarak
// PHOTON_ENABLE_TRACY tanımlıysa Tracy bölgelerine de köprülenir; varsayılan olarak
// kapalıyken sıfıra yakın (tek atomik okuma) ek yük taşır. --profile ile etkinleşir.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

#ifdef PHOTON_ENABLE_TRACY
#include <tracy/Tracy.hpp>
#endif

namespace photon {

struct ProfileZoneStat {
    std::string name;
    uint64_t calls = 0;
    double totalMs = 0.0;
    double minMs = 0.0;
    double maxMs = 0.0;

    double avgMs() const { return calls > 0 ? totalMs / static_cast<double>(calls) : 0.0; }
};

class Profiler {
public:
    static bool enabled() noexcept { return s_enabled.load(std::memory_order_relaxed); }
    static void setEnabled(bool on) noexcept { s_enabled.store(on, std::memory_order_relaxed); }

    /// Tüm kayıtlı bölge istatistiklerini sıfırlar.
    static void reset();
    /// Bir bölgenin süresini (milisaniye) iş parçacığı güvenli olarak kaydeder.
    static void record(const char* name, double ms);
    /// Kayıtlı bölgelerin toplam süreye göre azalan sıralı anlık görüntüsünü döner.
    static std::vector<ProfileZoneStat> snapshot();
    /// İnsan okunabilir tablo çıktısı üretir.
    static std::string formatTable();
    /// JSON biçiminde rapor üretir.
    static std::string formatJson();

private:
    static std::atomic<bool> s_enabled;
};

class ScopedProfileZone {
public:
    explicit ScopedProfileZone(const char* name) noexcept
        : m_name(name), m_active(Profiler::enabled()) {
        if (m_active) m_start = std::chrono::steady_clock::now();
    }

    ~ScopedProfileZone() noexcept {
        if (!m_active) return;
        const auto dt = std::chrono::steady_clock::now() - m_start;
        const double ms = std::chrono::duration<double, std::milli>(dt).count();
        Profiler::record(m_name, ms);
    }

    ScopedProfileZone(const ScopedProfileZone&) = delete;
    ScopedProfileZone& operator=(const ScopedProfileZone&) = delete;

private:
    const char* m_name;
    bool m_active;
    std::chrono::steady_clock::time_point m_start;
};

} // namespace photon

#define PHOTON_PROF_CONCAT_IMPL(a, b) a##b
#define PHOTON_PROF_CONCAT(a, b) PHOTON_PROF_CONCAT_IMPL(a, b)

#ifdef PHOTON_ENABLE_TRACY
#define PHOTON_PROFILE_SCOPE(zoneName)                                                \
    ZoneScopedN(zoneName);                                                            \
    ::photon::ScopedProfileZone PHOTON_PROF_CONCAT(_photonProfZone_, __LINE__)(zoneName)
#else
#define PHOTON_PROFILE_SCOPE(zoneName) \
    ::photon::ScopedProfileZone PHOTON_PROF_CONCAT(_photonProfZone_, __LINE__)(zoneName)
#endif
