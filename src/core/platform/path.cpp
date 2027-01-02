// path.cpp — Çalışan exe'nin klasörü, assets/ kökü ve kullanıcı verisi klasörünün (taşınabilir kip dahil)
// bulunması (uygulama ve CLI ortak).
#include "core/platform/path.h"

#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace photon {

namespace fs = std::filesystem;

fs::path executableDir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return fs::path(buf).parent_path();
#elif defined(__linux__)
    std::error_code ec;
    if (const fs::path exe = fs::read_symlink("/proc/self/exe", ec); !ec && !exe.empty()) return exe.parent_path();
#endif
    return fs::current_path();
}

// Önce exe'nin yanı (dağıtılan paket), sonra çalışma dizini; her birinden birkaç
// seviye yukarı çıkılır (derleme klasöründen ya da repo kökünden çalıştırma).
std::string findAssetsRoot() {
    for (fs::path start : {executableDir(), fs::current_path()}) {
        fs::path cur = start;
        for (int i = 0; i < 6; ++i) {
            if (fs::exists(cur / "assets" / "materials")) return pathToUtf8(cur / "assets");
            if (!cur.has_parent_path() || cur.parent_path() == cur) break;
            cur = cur.parent_path();
        }
    }
    return "assets";
}

// @p start'tan yukarı doğru (en çok 6 seviye) "photon-data" adlı ilk klasör. Dağıtılan pakette
// exe'nin yanındadır; kaynak ağacında exe build/<preset>/src/app altındadır, klasör repo kökünde
// (setup betikleri oluşturur). assets/ köküne bakılmaz: derleme assets'i exe'nin yanına kopyalar.
fs::path findPortableDataDir(const fs::path& start) {
    std::error_code ec;
    fs::path cur = fs::absolute(start, ec);
    for (int i = 0; i < 6 && !cur.empty(); ++i) {
        const fs::path dir = cur / "photon-data";
        if (fs::is_directory(dir, ec)) return dir;
        if (!cur.has_parent_path() || cur.parent_path() == cur) break;
        cur = cur.parent_path();
    }
    return {};
}

fs::path portableDataDir() { return findPortableDataDir(executableDir()); }

// Öncelik: PHOTON_USER_DIR ortam değişkeni → taşınabilir klasör (photon-data) → işletim sisteminin
// kullanıcı klasörü. Taşınabilir kipte uygulama kendi kökünün dışına hiçbir şey yazmaz.
fs::path userDataDir() {
    fs::path base;
#ifdef _WIN32
    if (const wchar_t* over = _wgetenv(L"PHOTON_USER_DIR"); over && *over) base = fs::path(over);
#else
    if (const char* over = std::getenv("PHOTON_USER_DIR"); over && *over) base = fs::path(over);
#endif
    if (base.empty()) base = portableDataDir();
#ifdef _WIN32
    if (base.empty())
        if (const wchar_t* appdata = _wgetenv(L"APPDATA")) base = fs::path(appdata) / "PhotonEngine";
#else
    if (base.empty())
        if (const char* home = std::getenv("HOME")) base = fs::path(home) / ".photon-engine";
#endif
    if (base.empty()) base = fs::current_path() / "photon-user";
    std::error_code ec;
    fs::create_directories(base, ec);
    return base;
}

std::filesystem::path packageRootOf(const std::filesystem::path& file) {
    std::error_code ec;
    for (std::filesystem::path dir = file.parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (std::filesystem::is_regular_file(dir / kPackageMarker, ec)) return dir;
        if (dir == dir.parent_path()) break;
    }
    return {};
}

} // namespace photon
