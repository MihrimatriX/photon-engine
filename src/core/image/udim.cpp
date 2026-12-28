// udim.cpp — Karo dosyalarını klasör listesinden bulma.
#include "core/image/udim.h"

#include "core/platform/path.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <unordered_set>

namespace photon {

namespace fs = std::filesystem;

namespace {

constexpr size_t kTokenSize = 6; // "<UDIM>"

bool digit(char c) { return c >= '0' && c <= '9'; }
bool alnum(char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; }

/// name[at..at+4) 1001..1999 mu (değilse 0)?
int numberAt(const std::string& name, size_t at) {
    if (at + 4 > name.size()) return 0;
    int n = 0;
    for (size_t i = at; i < at + 4; ++i) {
        if (!digit(name[i])) return 0;
        n = n * 10 + (name[i] - '0');
    }
    return n >= 1001 && n <= 1999 ? n : 0;
}

/// Windows'ta dosya adı büyük/küçük harf ayırmaz.
bool sameText(const std::string& a, size_t at, const std::string& b) {
    if (at + b.size() > a.size()) return false;
    for (size_t i = 0; i < b.size(); ++i) {
#ifdef _WIN32
        if (std::tolower(static_cast<unsigned char>(a[at + i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
#else
        if (a[at + i] != b[i]) return false;
#endif
    }
    return true;
}

} // namespace

bool isUdimPattern(const std::string& path) { return path.find(kUdimToken) != std::string::npos; }

std::string udimTilePath(const std::string& pattern, int number) {
    std::string out = pattern;
    if (const size_t at = out.find(kUdimToken); at != std::string::npos) out.replace(at, kTokenSize, std::to_string(number));
    return out;
}

std::vector<UdimFile> udimFiles(const std::string& pattern) {
    std::vector<UdimFile> out;
    const size_t token = pattern.find(kUdimToken);
    if (token == std::string::npos) return out;
    const size_t slash = pattern.find_last_of("/\\", token);
    if (pattern.find_first_of("/\\", token) != std::string::npos) { // numara klasör adında: tek tek dene
        std::error_code ec;
        for (int n = 1001; n <= 1099; ++n)
            if (std::string p = udimTilePath(pattern, n); fs::is_regular_file(pathFromUtf8(p), ec)) out.push_back({n, std::move(p)});
        return out;
    }
    const size_t nameAt = slash == std::string::npos ? 0 : slash + 1;
    const std::string head = pattern.substr(nameAt, token - nameAt), tail = pattern.substr(token + kTokenSize);
    std::error_code ec;
    const fs::path folder = nameAt == 0 ? fs::path(".") : pathFromUtf8(pattern.substr(0, nameAt));
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = pathToUtf8(it->path().filename());
        if (name.size() != head.size() + 4 + tail.size() || !sameText(name, 0, head) || !sameText(name, head.size() + 4, tail)) continue;
        std::error_code fileError;
        if (const int n = numberAt(name, head.size()); n != 0 && it->is_regular_file(fileError)) out.push_back({n, udimTilePath(pattern, n)});
    }
    std::sort(out.begin(), out.end(), [](const UdimFile& a, const UdimFile& b) { return a.number < b.number; });
    return out;
}

std::string udimPatternOf(const std::string& file) {
    if (isUdimPattern(file)) return file;
    const size_t slash = file.find_last_of("/\\");
    const size_t nameAt = slash == std::string::npos ? 0 : slash + 1;
    // Sondan başa: "ahsap_1001_1002.png"de karo numarası uzantıya yakın olandır.
    for (size_t i = file.size(); i-- > nameAt + 1;) {
        if (numberAt(file, i) == 0 || alnum(file[i - 1]) || (i + 4 < file.size() && alnum(file[i + 4]))) continue;
        std::string pattern = file;
        pattern.replace(i, 4, kUdimToken);
        const std::vector<UdimFile> tiles = udimFiles(pattern);
        if (tiles.size() >= 2 && tiles.front().number == 1001) return pattern;
    }
    return {};
}

std::vector<std::string> collapseUdim(const std::vector<std::string>& paths) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;    // eklenmiş desenler
    std::unordered_set<std::string> members; // desenlerin karoları: klasör her karo için yeniden taranmaz
    out.reserve(paths.size());
    for (const std::string& p : paths) {
        if (members.count(p)) continue;
        const std::string pattern = udimPatternOf(p);
        if (pattern.empty()) {
            out.push_back(p);
            continue;
        }
        if (!seen.insert(pattern).second) continue;
        for (const UdimFile& f : udimFiles(pattern)) members.insert(f.path);
        out.push_back(pattern);
    }
    return out;
}

std::vector<std::string> textureFiles(const std::string& path) {
    std::vector<std::string> out;
    if (isUdimPattern(path)) {
        for (UdimFile& f : udimFiles(path)) out.push_back(std::move(f.path));
        return out;
    }
    std::error_code ec;
    if (!path.empty() && fs::is_regular_file(pathFromUtf8(path), ec)) out.push_back(path);
    return out;
}

} // namespace photon
