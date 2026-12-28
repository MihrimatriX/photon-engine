// render_history.cpp — Geçmiş dosyalarının yazılması, listelenmesi ve silinmesi.
#include "app/render_history.h"

#include "core/image/image_io.h"
#include "core/platform/path.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>

namespace photon {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

/// Kutu ortalamasıyla küçültür (uzun kenar @p side'ı aşmaz).
std::vector<uint8_t> shrink(const std::vector<uint8_t>& px, int w, int h, int side, int& tw, int& th) {
    const int longest = std::max(w, h);
    tw = longest > side ? std::max(1, w * side / longest) : w;
    th = longest > side ? std::max(1, h * side / longest) : h;
    if (tw == w && th == h) return px;
    std::vector<uint8_t> out(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4);
    for (int y = 0; y < th; ++y)
        for (int x = 0; x < tw; ++x) {
            const int x0 = x * w / tw, x1 = std::max(x0 + 1, (x + 1) * w / tw);
            const int y0 = y * h / th, y1 = std::max(y0 + 1, (y + 1) * h / th);
            uint32_t sum[4] = {};
            for (int sy = y0; sy < y1; ++sy)
                for (int sx = x0; sx < x1; ++sx)
                    for (size_t k = 0; k < 4; ++k)
                        sum[k] += px[(static_cast<size_t>(sy) * static_cast<size_t>(w) + static_cast<size_t>(sx)) * 4 + k];
            const uint32_t n = static_cast<uint32_t>((x1 - x0) * (y1 - y0));
            for (size_t k = 0; k < 4; ++k)
                out[(static_cast<size_t>(y) * static_cast<size_t>(tw) + static_cast<size_t>(x)) * 4 + k] = static_cast<uint8_t>((sum[k] + n / 2) / n);
        }
    return out;
}

/// Yalnız bu sınıfın ürettiği adlar: "20261228-193012-001".
bool validId(const std::string& id) {
    return id.size() == 19 && std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isdigit(c) || c == '-'; });
}

} // namespace

std::vector<uint8_t> RenderHistory::thumbnail(const std::vector<uint8_t>& rgba, int w, int h, int& tw, int& th) {
    return shrink(rgba, w, h, kThumbSide, tw, th);
}

std::string RenderHistory::newId() const {
    static std::atomic<int> counter{0};
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char stamp[32], id[40];
    std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    std::snprintf(id, sizeof(id), "%s-%03d", stamp, counter++ % 1000);
    return id;
}

std::string RenderHistory::imagePath(const std::string& id) const { return pathToUtf8(m_dir / (id + ".png")); }
std::string RenderHistory::thumbPath(const std::string& id) const { return pathToUtf8(m_dir / (id + "_t.png")); }

bool RenderHistory::writeInfo(const HistoryEntry& e) const {
    if (!validId(e.id)) return false;
    const fs::path file = m_dir / (e.id + ".json"), tmp = m_dir / (e.id + ".json.tmp");
    {
        std::ofstream out(tmp);
        if (!out) return false;
        out << json{{"name", e.name}, {"info", e.info}, {"project", e.project}, {"final", e.final}, {"camera", e.camera}}.dump(1);
        if (!out) return false;
    }
    std::error_code ec;
    fs::rename(tmp, file, ec);
    return !ec;
}

bool RenderHistory::save(const HistoryEntry& e, const std::vector<uint8_t>& rgba, int w, int h) const {
    if (!validId(e.id) || w <= 0 || h <= 0 || rgba.size() < static_cast<size_t>(w) * static_cast<size_t>(h) * 4) return false;
    std::error_code ec;
    fs::create_directories(m_dir, ec);
    int tw = 0, th = 0;
    const std::vector<uint8_t> small = thumbnail(rgba, w, h, tw, th);
    if (!saveRGBA8PNG(rgba.data(), w, h, imagePath(e.id), false) || !saveRGBA8PNG(small.data(), tw, th, thumbPath(e.id), false) || !writeInfo(e)) {
        remove(e.id);
        return false;
    }
    const std::vector<HistoryEntry> all = list();
    for (size_t i = kMaxEntries; i < all.size(); ++i) remove(all[i].id);
    return true;
}

void RenderHistory::remove(const std::string& id) const {
    if (!validId(id)) return;
    std::error_code ec;
    for (const char* suffix : {".json", ".png", "_t.png"}) fs::remove(m_dir / (id + suffix), ec);
}

std::vector<HistoryEntry> RenderHistory::list() const {
    std::vector<HistoryEntry> out;
    std::error_code ec;
    for (const auto& f : fs::directory_iterator(m_dir, ec)) {
        if (f.path().extension() != ".json") continue;
        HistoryEntry e;
        e.id = pathToUtf8(f.path().stem());
        if (!validId(e.id) || !fs::exists(m_dir / (e.id + ".png"), ec)) continue;
        std::ifstream in(f.path());
        const json j = json::parse(in, nullptr, false);
        if (!j.is_object()) continue;
        try {
            e.name = j.value("name", std::string());
            e.info = j.value("info", std::string());
            e.project = j.value("project", std::string());
            e.final = j.value("final", false);
            e.camera = j.value("camera", json::object());
        } catch (const json::exception&) {
            continue;
        }
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const HistoryEntry& a, const HistoryEntry& b) { return a.id > b.id; });
    return out;
}

} // namespace photon
