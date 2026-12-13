// Kullanıcı verisi klasörü testleri (core/platform/path): PHOTON_USER_DIR ortam değişkeni her
// şeyin önündedir; yoksa assets/ kökünün yanındaki "photon-data" (taşınabilir kip) kullanılır.
// Taşınabilir kipte uygulama kendi kökünün dışına yazmaz (tek klasörde kurulum).
#include <gtest/gtest.h>
#include "core/platform/path.h"

#include <cstdlib>
#include <filesystem>
#include <string>

using namespace photon;
namespace fs = std::filesystem;

namespace {

// Windows'ta ortam değişkeni geniş karakterle yazılır: uygulama _wgetenv ile okur ve dar
// _putenv_s UTF-8 baytlarını ANSI kod sayfası sanıp Türkçe harfleri bozardı.
void setEnv(const char* name, const fs::path& value) {
#ifdef _WIN32
    const std::wstring wname(name, name + std::char_traits<char>::length(name));
    _wputenv_s(wname.c_str(), value.wstring().c_str()); // boş değer değişkeni siler
#else
    if (value.empty()) unsetenv(name);
    else setenv(name, value.c_str(), 1);
#endif
}

} // namespace

TEST(UserDataDir, EnvironmentOverrideWinsAndIsCreated) {
    const fs::path dir = fs::temp_directory_path() / "photon_user_dir_test" / "iç klasör";
    std::error_code ec;
    fs::remove_all(dir.parent_path(), ec);
    setEnv("PHOTON_USER_DIR", dir);
    const fs::path got = userDataDir();
    setEnv("PHOTON_USER_DIR", fs::path());
    EXPECT_TRUE(fs::equivalent(got, dir, ec)) << pathToUtf8(got);
    EXPECT_TRUE(fs::is_directory(dir, ec));
    fs::remove_all(dir.parent_path(), ec);
}

// Taşınabilir klasör exe'nin klasöründen yukarı doğru aranır: pakette exe'nin yanında, kaynak
// ağacında (exe build/<preset>/src/app altında) repo kökünde bulunur; çok yukarıdaki bulunmaz.
TEST(UserDataDir, PortableFolderIsFoundUpwardsFromExecutable) {
    std::error_code ec;
    const fs::path root = fs::temp_directory_path() / "photon_portable_test";
    fs::remove_all(root, ec);
    const fs::path exeDir = root / "build" / "fetch-release" / "src" / "app";
    fs::create_directories(exeDir, ec);
    EXPECT_TRUE(findPortableDataDir(exeDir).empty());

    fs::create_directories(root / "photon-data", ec); // kaynak ağacı: kökte
    EXPECT_TRUE(fs::equivalent(findPortableDataDir(exeDir), root / "photon-data", ec));
    fs::create_directories(exeDir / "photon-data", ec); // paket: exe'nin yanı önce gelir
    EXPECT_TRUE(fs::equivalent(findPortableDataDir(exeDir), exeDir / "photon-data", ec));

    // Dosya (klasör değil) sayılmaz; 6 seviyeden uzaktaki klasöre çıkılmaz.
    const fs::path deep = root / "a" / "b" / "c" / "d" / "e" / "f" / "g";
    fs::create_directories(deep, ec);
    EXPECT_TRUE(findPortableDataDir(deep).empty());
    fs::remove_all(root, ec);
}

// Ortam değişkeni yokken userDataDir, bulunan taşınabilir klasörle (varsa) aynıdır.
TEST(UserDataDir, UsesPortableFolderWhenPresent) {
    setEnv("PHOTON_USER_DIR", fs::path());
    std::error_code ec;
    const fs::path portable = portableDataDir();
    const fs::path got = userDataDir();
    if (!portable.empty()) EXPECT_TRUE(fs::equivalent(got, portable, ec)) << pathToUtf8(got);
    else EXPECT_NE(got.filename(), "photon-data");
    EXPECT_TRUE(fs::is_directory(got, ec));
}
