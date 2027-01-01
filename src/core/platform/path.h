// path.h — UTF-8 string ↔ std::filesystem::path dönüşümü.
// Windows'ta std::string'den path kurmak ANSI kod sayfasıyla çözer ve Türkçe karakterli
// yolları ("Masaüstü/şişe.obj") bozar; u8string üzerinden geçmek bunu engeller.
#pragma once

/// @file path.h
/// @brief UTF-8 <-> std::filesystem::path.
///
/// Every path string in the engine is UTF-8 (GLFW drops, ImGui text, project
/// files). On Windows, std::filesystem::path(std::string) decodes with the ANSI
/// code page instead, so "Masaüstü/şişe.obj" would be mangled. Go through these
/// two helpers whenever a std::string path meets std::filesystem.

#include <filesystem>
#include <string>
#include <string_view>

namespace photon {

inline std::filesystem::path pathFromUtf8(std::string_view utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

inline std::string pathToUtf8(const std::filesystem::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

/// Çalışan exe'nin bulunduğu klasör (bulunamazsa çalışma dizini).
std::filesystem::path executableDir();

/// assets/ klasörü (UTF-8): exe'nin yanında, yoksa üst klasörlerde aranır.
std::string findAssetsRoot();

/// Taşınabilir kullanıcı verisi klasörü: exe'nin klasöründen yukarı doğru (en çok 6 seviye) ilk
/// "photon-data" klasörü. Dağıtılan pakette exe'nin yanı, kaynak ağacında repo kökü (setup betikleri
/// oluşturur). Yoksa boş yol.
std::filesystem::path portableDataDir();
/// Aynı arama, verilen klasörden başlayarak (test edilebilir biçim).
std::filesystem::path findPortableDataDir(const std::filesystem::path& start);

/// Kullanıcı verisi klasörü (oluşturulur). Ayarlar, kullanıcı malzemeleri, küçük resimler, gömülü
/// doku önbelleği, otomatik kayıt. Sırayla: PHOTON_USER_DIR ortam değişkeni; taşınabilir klasör
/// (portableDataDir: uygulama kökünün dışına hiçbir şey yazılmaz); %APPDATA%/PhotonEngine (Windows)
/// ya da ~/.photon-engine.
std::filesystem::path userDataDir();

/// Açılmış bir .photonpack'in klasöründeki işaret dosyası (en son yazılır: yoksa çıkarma yarım kalmıştır).
inline constexpr const char* kPackageMarker = ".photonpack-complete";
/// @p file açılmış bir paketin içindeyse o paketin klasörü, değilse boş yol.
std::filesystem::path packageRootOf(const std::filesystem::path& file);

} // namespace photon
