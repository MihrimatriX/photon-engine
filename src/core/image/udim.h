// udim.h — UDIM doku setleri: "deri_<UDIM>.png" deseni diskteki deri_1001.png, deri_1002.png... karolarını
// anlatır. Malzeme, proje ve paket deseni tek bir dosya yolu gibi taşır; dosyaya inen her yer buradan geçer.
// Karo numarası 1001 + sütun + 10 · satır; satırlar UV'de yukarı doğru artar.
#pragma once

#include <string>
#include <vector>

namespace photon {

inline constexpr const char* kUdimToken = "<UDIM>";

bool isUdimPattern(const std::string& path);

struct UdimFile {
    int number = 1001;
    std::string path;
    int column() const { return (number - 1001) % 10; }
    int row() const { return (number - 1001) / 10; }
};

/// Desenin diskte var olan karoları (1001..1999), numara sırasıyla.
std::vector<UdimFile> udimFiles(const std::string& pattern);

/// Tek karonun adı: desendeki "<UDIM>" yerine numara.
std::string udimTilePath(const std::string& pattern, int number);

/// "deri_1002.png" → "deri_<UDIM>.png". Yalnız adında ayrı duran bir karo numarası varsa ve klasörde 1001 ile en
/// az bir karo daha bulunuyorsa; yoksa boş ("foto_1024.jpg" tek dosyadır).
std::string udimPatternOf(const std::string& file);

/// Listedeki karolar tek desene iner, öteki dosyalar olduğu gibi kalır; sıra korunur.
std::vector<std::string> collapseUdim(const std::vector<std::string>& paths);

/// Bir doku yolunun diskteki dosyaları: desende karolar, değilse dosyanın kendisi. Bulunamazsa boş.
std::vector<std::string> textureFiles(const std::string& path);

} // namespace photon
