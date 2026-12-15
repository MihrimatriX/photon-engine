// profiler.cpp — Dahili kapsam profilleyici uygulaması: iş parçacığı güvenli bölge
// biriktirme, tablo ve JSON rapor üretimi (F2.12).
#include "core/profiling/profiler.h"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <unordered_map>

namespace photon {

std::atomic<bool> Profiler::s_enabled{false};

namespace {

struct ProfilerStore {
    std::mutex mu;
    std::unordered_map<std::string, ProfileZoneStat> zones;
};

ProfilerStore& store() {
    static ProfilerStore s;
    return s;
}

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else out.push_back(c);
    }
    return out;
}

} // namespace

void Profiler::reset() {
    auto& s = store();
    std::lock_guard<std::mutex> lk(s.mu);
    s.zones.clear();
}

void Profiler::record(const char* name, double ms) {
    if (!name || !*name) return;
    auto& s = store();
    std::lock_guard<std::mutex> lk(s.mu);
    auto& z = s.zones[name];
    if (z.calls == 0) {
        z.name = name;
        z.minMs = ms;
        z.maxMs = ms;
    } else {
        z.minMs = std::min(z.minMs, ms);
        z.maxMs = std::max(z.maxMs, ms);
    }
    ++z.calls;
    z.totalMs += ms;
}

std::vector<ProfileZoneStat> Profiler::snapshot() {
    std::vector<ProfileZoneStat> out;
    {
        auto& s = store();
        std::lock_guard<std::mutex> lk(s.mu);
        out.reserve(s.zones.size());
        for (const auto& [k, v] : s.zones) out.push_back(v);
    }
    std::sort(out.begin(), out.end(), [](const ProfileZoneStat& a, const ProfileZoneStat& b) {
        if (a.totalMs != b.totalMs) return a.totalMs > b.totalMs;
        return a.name < b.name;
    });
    return out;
}

std::string Profiler::formatTable() {
    const auto zones = snapshot();
    std::ostringstream oss;
    oss << "Profil Ozeti (ms):\n";
    oss << "  Bolge                             Cagri     Toplam       Ort.       Maks\n";
    oss << "  ----------------------------------------------------------------------\n";
    char line[256];
    for (const auto& z : zones) {
        std::snprintf(line, sizeof(line), "  %-32.32s %6llu %10.2f %10.2f %10.2f\n",
                      z.name.c_str(), static_cast<unsigned long long>(z.calls),
                      z.totalMs, z.avgMs(), z.maxMs);
        oss << line;
    }
    return oss.str();
}

std::string Profiler::formatJson() {
    const auto zones = snapshot();
    std::ostringstream oss;
    oss << "{\n  \"zones\": [\n";
    char num[256];
    for (size_t i = 0; i < zones.size(); ++i) {
        const auto& z = zones[i];
        std::snprintf(num, sizeof(num),
                      "    {\"name\": \"%s\", \"calls\": %llu, \"totalMs\": %.4f, \"avgMs\": %.4f, \"minMs\": %.4f, \"maxMs\": %.4f}%s\n",
                      jsonEscape(z.name).c_str(), static_cast<unsigned long long>(z.calls),
                      z.totalMs, z.avgMs(), z.minMs, z.maxMs, (i + 1 < zones.size() ? "," : ""));
        oss << num;
    }
    oss << "  ]\n}\n";
    return oss.str();
}

} // namespace photon
