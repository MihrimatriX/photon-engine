// zip.h — Küçük ZIP okuyucu/yazıcı (.photonpack paketleri için).
//
// Biçim: PKWARE APPNOTE'un temel alt kümesi. Yöntem 0 (saklama) ve 8 (DEFLATE), UTF-8 adlar
// (bayrak bit 11). 4 GB'ı ya da 65534 girdiyi aşan arşiv Zip64 kayıtlarıyla yazılır; kayıtlar yalnız
// gerektiğinde eklenir, küçük arşiv bayt bayt eskisiyle aynıdır. Sıkıştırma ve açma stb'nin zlib
// kodlarıyla yapılır (stb_image_write / stb_image; projede zaten derleniyor).
//
// Saklanan (sıkıştırılmamış) dosyalar parça parça kopyalanır: 10 GB'lık bir .vdb paketlenirken ve
// çıkarılırken belleğe alınmaz.
//
// Okuyucu güvenilmeyen dosyaya karşı yazılmıştır (paketler başkasından gelebilir):
//   - girdi adları denetlenir: mutlak yol, sürücü harfi, ters bölü, ".." bileşeni, denetim
//     karakteri reddedilir ("zip slip": paket dışındaki bir dosyanın üzerine yazılması);
//   - CRC-32 ve açılmış boyut doğrulanır; şifreli girdi ve bilinmeyen yöntem reddedilir;
//   - Zip64 kayıtları dosyanın içinde, birbirleriyle ve 32 bitlik alanlarla tutarlı olmalıdır;
//   - girdilerin verisi dosyaya sığmalı ve üst üste binmemelidir, açılmış boyut DEFLATE'in en büyük
//     oranını aşamaz; boyut ve sayı sınırları (girdi başına ve toplam) bellek ve disk tüketmeyi sınırlar.
#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace photon {

/// Paket içi ad güvenli mi? ("a/b.png" evet; "/a", "C:x", "a\\b", "../a", "a/../b" hayır.)
bool isSafeZipEntryName(const std::string& name);

uint32_t crc32(const void* data, size_t size, uint32_t crc = 0);

/// Zlib başlıklı sıkıştırılmış akışı açar (KTX2 ZLIB süper sıkıştırması vb. için).
bool zlibInflate(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out);

/// Merkezi dizindeki bir girdi.
struct ZipEntry {
    std::string name;
    uint16_t method = 0;
    uint32_t crc = 0;
    uint64_t compressed = 0;
    uint64_t uncompressed = 0;
    uint64_t localOffset = 0;
};

/// Kayıtların bayt kodlaması: yazıcı ve okuyucunun ortağı. Ayrı durur ki 4 GB'ı aşan değerler o boyda
/// dosya yazmadan denenebilsin.
namespace ziprecord {

std::vector<uint8_t> localHeader(const ZipEntry& e);
std::vector<uint8_t> centralHeader(const ZipEntry& e);
/// Dizin sonu: gerekiyorsa Zip64 kaydı ve yer göstericisi, ardından klasik kayıt. @p cdOffset dizinin
/// dosyadaki yeri; kayıtlar dizinin hemen arkasına yazılır.
std::vector<uint8_t> endRecords(uint64_t count, uint64_t cdSize, uint64_t cdOffset);

/// @p p konumundaki merkezi kaydı çözer ve @p p'yi sonraki kayda ilerletir. @p flags genel amaçlı
/// bayraklar. Sınır dışına taşan kayıt ya da eksik Zip64 alanı: false.
bool parseCentral(const std::vector<uint8_t>& cd, size_t& p, ZipEntry& e, uint16_t& flags);

} // namespace ziprecord

/// Yazılmaya hazır girdi: CRC'si hesaplanmış, küçülüyorsa DEFLATE edilmiş. Yazıcıdan bağımsız hazırlanır ki
/// sıkıştırma (kaydın en uzun işi) iş parçacıklarına bölünebilsin.
struct ZipBlob {
    std::vector<uint8_t> data;
    uint64_t uncompressed = 0;
    uint32_t crc = 0;
    uint16_t method = 0;
};
ZipBlob makeZipBlob(const void* data, size_t size, bool compress);

class ZipWriter {
public:
    ZipWriter() = default;
    ~ZipWriter();
    ZipWriter(const ZipWriter&) = delete;
    ZipWriter& operator=(const ZipWriter&) = delete;

    bool open(const std::filesystem::path& path, std::string* error = nullptr);
    /// @p compress: DEFLATE dene (küçülmezse saklanır). Ad isSafeZipEntryName olmalıdır.
    bool add(const std::string& name, const void* data, size_t size, bool compress, std::string* error = nullptr);
    bool add(const std::string& name, const ZipBlob& blob, std::string* error = nullptr);
    /// Diskteki dosyayı ekler. Saklanan dosya (ve sıkıştırıcının sınırını, 2 GB'ı aşan) akıtılır.
    bool addFile(const std::string& name, const std::filesystem::path& file, bool compress, std::string* error = nullptr);
    /// Merkezi dizini yazar ve dosyayı kapatır.
    bool close(std::string* error = nullptr);

private:
    bool write(const void* data, size_t size, std::string* error);

    std::FILE* m_file = nullptr;
    std::vector<ZipEntry> m_entries;
    uint64_t m_offset = 0;
};

class ZipReader {
public:
    using Entry = ZipEntry;

    ZipReader() = default;
    ~ZipReader();
    ZipReader(const ZipReader&) = delete;
    ZipReader& operator=(const ZipReader&) = delete;

    /// Merkezi dizini okur ve her girdiyi denetler (güvensiz ad varsa açma başarısız olur).
    bool open(const std::filesystem::path& path, std::string* error = nullptr);
    const std::vector<Entry>& entries() const { return m_entries; }
    const Entry* find(const std::string& name) const;
    /// Girdiyi belleğe açar; CRC ve boyut doğrulanır.
    bool read(const Entry& e, std::vector<uint8_t>& out, std::string* error = nullptr) const;
    /// Tüm girdileri @p dir altına çıkarır (klasörler oluşturulur). Diskte yer yoksa hiç başlamaz.
    bool extractAll(const std::filesystem::path& dir, std::string* error = nullptr) const;

    static constexpr uint64_t kMaxEntryBytes = 64ull << 30;      ///< girdi başına (açılmış): büyük .vdb ve EXR'ler sığar
    static constexpr uint64_t kMaxTotalBytes = 256ull << 30;     ///< tüm arşiv (açılmış)
    static constexpr uint64_t kMaxEntries = 1ull << 20;          ///< girdi sayısı
    static constexpr uint64_t kMaxDirectoryBytes = 256ull << 20; ///< merkezi dizin (belleğe alınır)

private:
    /// Girdinin verisinin dosyadaki yeri (yerel başlık okunup denetlenir); dosya oraya konumlanır.
    bool seekToData(const Entry& e, std::string* error) const;
    /// Saklanan girdiyi belleğe almadan dosyaya kopyalar; CRC doğrulanır.
    bool copyStored(const Entry& e, std::FILE* out, std::string* error) const;

    std::FILE* m_file = nullptr;
    uint64_t m_size = 0;
    std::vector<Entry> m_entries;
};

} // namespace photon
