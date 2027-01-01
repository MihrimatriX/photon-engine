// zip.cpp — ZIP yerel/merkezi başlıkları, Zip64 kayıtları, CRC-32, stb zlib ile DEFLATE.
#include "core/io/zip.h"
#include "core/platform/path.h"

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>

// stb_image_write'ın zlib sıkıştırıcısı (image_io.cpp'de derlenir; başlıkta bildirilmez).
extern "C" unsigned char* stbi_zlib_compress(unsigned char* data, int data_len, int* out_len, int quality);

namespace photon {

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kLocalSig = 0x04034b50u;
constexpr uint32_t kCentralSig = 0x02014b50u;
constexpr uint32_t kEndSig = 0x06054b50u;
constexpr uint32_t kEnd64Sig = 0x06064b50u;
constexpr uint32_t kLocator64Sig = 0x07064b50u;
constexpr uint16_t kFlagUtf8 = 0x0800u;
constexpr uint16_t kVersion = 20;   // 2.0: DEFLATE
constexpr uint16_t kVersion64 = 45; // 4.5: Zip64
constexpr uint16_t kExtra64 = 0x0001u;
constexpr uint32_t kMax32 = 0xFFFFFFFFu; ///< alanda bu değer: gerçeği Zip64 kaydında
constexpr uint16_t kMax16 = 0xFFFFu;
constexpr size_t kEndBytes = 22, kEnd64Bytes = 56, kLocator64Bytes = 20;
constexpr size_t kCopyBytes = size_t{1} << 20; ///< akıtmada tampon
constexpr uint64_t kMaxDeflateRatio = 1032;    ///< DEFLATE'in kuramsal üst sınırı (1032:1)

/// 8 baytı birden işleyen tablolar (slicing-by-8): gigabaytlık dokuların CRC'si kaydı beklettirmesin.
const std::array<std::array<uint32_t, 256>, 8>& crcTable() {
    static const std::array<std::array<uint32_t, 256>, 8> table = [] {
        std::array<std::array<uint32_t, 256>, 8> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[0][i] = c;
        }
        for (size_t s = 1; s < 8; ++s)
            for (size_t i = 0; i < 256; ++i) t[s][i] = (t[s - 1][i] >> 8) ^ t[0][t[s - 1][i] & 0xFFu];
        return t;
    }();
    return table;
}

void put16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v));
    b.push_back(static_cast<uint8_t>(v >> 8));
}
void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
void put64(std::vector<uint8_t>& b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
uint16_t clamp16(uint64_t v) { return v >= kMax16 ? kMax16 : static_cast<uint16_t>(v); }
uint32_t clamp32(uint64_t v) { return v >= kMax32 ? kMax32 : static_cast<uint32_t>(v); }
uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t get64(const uint8_t* p) { return static_cast<uint64_t>(get32(p)) | (static_cast<uint64_t>(get32(p + 4)) << 32); }

bool fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

std::FILE* openFile(const fs::path& p, const char* mode) {
#ifdef _WIN32
    std::wstring m(mode, mode + std::strlen(mode));
    return _wfopen(p.c_str(), m.c_str());
#else
    return std::fopen(p.c_str(), mode);
#endif
}

bool seekTo(std::FILE* f, uint64_t pos) {
#ifdef _WIN32
    return _fseeki64(f, static_cast<long long>(pos), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(pos), SEEK_SET) == 0;
#endif
}

uint64_t fileSize(std::FILE* f) {
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END) != 0) return 0;
    return static_cast<uint64_t>(_ftelli64(f));
#else
    if (fseeko(f, 0, SEEK_END) != 0) return 0;
    return static_cast<uint64_t>(ftello(f));
#endif
}

} // namespace

uint32_t crc32(const void* data, size_t size, uint32_t crc) {
    const auto& t = crcTable();
    const auto* p = static_cast<const uint8_t*>(data);
    crc = ~crc;
    for (; size >= 8; size -= 8, p += 8) {
        crc ^= static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
               static_cast<uint32_t>(p[3]) << 24;
        crc = t[7][crc & 0xFFu] ^ t[6][(crc >> 8) & 0xFFu] ^ t[5][(crc >> 16) & 0xFFu] ^ t[4][crc >> 24] ^
              t[3][p[4]] ^ t[2][p[5]] ^ t[1][p[6]] ^ t[0][p[7]];
    }
    for (size_t i = 0; i < size; ++i) crc = t[0][(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

bool isSafeZipEntryName(const std::string& name) {
    if (name.empty() || name.size() > 1024) return false;
    if (name.front() == '/' || name.back() == '/') return false;
    for (const char ch : name) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x20 || c == 0x7F || c == '\\' || c == ':') return false;
    }
    size_t start = 0;
    while (start <= name.size()) {
        const size_t end = name.find('/', start);
        const std::string part = name.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (part.empty() || part == "." || part == "..") return false;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return true;
}

// ── Kayıtlar ─────────────────────────────────────────────────────────────

namespace ziprecord {

std::vector<uint8_t> localHeader(const ZipEntry& e) {
    // Yerel başlıktaki Zip64 alanı iki boyutu birlikte taşır (APPNOTE 4.5.3).
    const bool z64 = e.compressed >= kMax32 || e.uncompressed >= kMax32;
    std::vector<uint8_t> h;
    put32(h, kLocalSig);
    put16(h, z64 ? kVersion64 : kVersion);
    put16(h, kFlagUtf8);
    put16(h, e.method);
    put16(h, 0);      // saat
    put16(h, 0x21);   // tarih: 1980-01-01 (yeniden üretilebilir paketler)
    put32(h, e.crc);
    put32(h, z64 ? kMax32 : static_cast<uint32_t>(e.compressed));
    put32(h, z64 ? kMax32 : static_cast<uint32_t>(e.uncompressed));
    put16(h, static_cast<uint16_t>(e.name.size()));
    put16(h, z64 ? uint16_t{20} : uint16_t{0});
    h.insert(h.end(), e.name.begin(), e.name.end());
    if (z64) {
        put16(h, kExtra64);
        put16(h, 16);
        put64(h, e.uncompressed);
        put64(h, e.compressed);
    }
    return h;
}

std::vector<uint8_t> centralHeader(const ZipEntry& e) {
    // Merkezi kayıtta yalnız taşan alanlar yazılır, bu sırayla: açılmış boyut, sıkışmış boyut, yer.
    std::vector<uint8_t> extra;
    for (const uint64_t v : {e.uncompressed, e.compressed, e.localOffset})
        if (v >= kMax32) put64(extra, v);
    const bool z64 = !extra.empty();
    std::vector<uint8_t> h;
    put32(h, kCentralSig);
    put16(h, z64 ? kVersion64 : kVersion);
    put16(h, z64 ? kVersion64 : kVersion);
    put16(h, kFlagUtf8);
    put16(h, e.method);
    put16(h, 0);
    put16(h, 0x21);
    put32(h, e.crc);
    put32(h, clamp32(e.compressed));
    put32(h, clamp32(e.uncompressed));
    put16(h, static_cast<uint16_t>(e.name.size()));
    put16(h, static_cast<uint16_t>(z64 ? extra.size() + 4 : 0)); // ek alan
    put16(h, 0); // yorum
    put16(h, 0); // disk
    put16(h, 0); // iç öznitelik
    put32(h, 0); // dış öznitelik
    put32(h, clamp32(e.localOffset));
    h.insert(h.end(), e.name.begin(), e.name.end());
    if (z64) {
        put16(h, kExtra64);
        put16(h, static_cast<uint16_t>(extra.size()));
        h.insert(h.end(), extra.begin(), extra.end());
    }
    return h;
}

std::vector<uint8_t> endRecords(uint64_t count, uint64_t cdSize, uint64_t cdOffset) {
    std::vector<uint8_t> end;
    if (count >= kMax16 || cdSize >= kMax32 || cdOffset >= kMax32) {
        put32(end, kEnd64Sig);
        put64(end, kEnd64Bytes - 12); // kaydın geri kalanı
        put16(end, kVersion64);
        put16(end, kVersion64);
        put32(end, 0); // bu disk
        put32(end, 0); // dizinin diski
        put64(end, count);
        put64(end, count);
        put64(end, cdSize);
        put64(end, cdOffset);
        put32(end, kLocator64Sig);
        put32(end, 0);
        put64(end, cdOffset + cdSize); // Zip64 kaydının yeri: dizinin hemen arkası
        put32(end, 1);                 // disk sayısı
    }
    put32(end, kEndSig);
    put16(end, 0);
    put16(end, 0);
    put16(end, clamp16(count));
    put16(end, clamp16(count));
    put32(end, clamp32(cdSize));
    put32(end, clamp32(cdOffset));
    put16(end, 0);
    return end;
}

bool parseCentral(const std::vector<uint8_t>& cd, size_t& p, ZipEntry& e, uint16_t& flags) {
    if (p > cd.size() || cd.size() - p < 46 || get32(&cd[p]) != kCentralSig) return false;
    const uint8_t* h = &cd[p];
    flags = get16(h + 8);
    e.method = get16(h + 10);
    e.crc = get32(h + 16);
    e.compressed = get32(h + 20);
    e.uncompressed = get32(h + 24);
    const size_t nameLen = get16(h + 28), extraLen = get16(h + 30), commentLen = get16(h + 32);
    e.localOffset = get32(h + 42);
    if (cd.size() - p - 46 < nameLen + extraLen + commentLen) return false;
    e.name.assign(reinterpret_cast<const char*>(h + 46), nameLen);
    p += 46 + nameLen + extraLen + commentLen;

    uint64_t* const fields[] = {&e.uncompressed, &e.compressed, &e.localOffset};
    if (std::none_of(std::begin(fields), std::end(fields), [](const uint64_t* f) { return *f == kMax32; })) return true;
    // Taşan alan(lar)ın gerçeği Zip64 ek alanında, aynı sırayla; yoksa kayıt bozuktur.
    const uint8_t* x = h + 46 + nameLen;
    size_t left = extraLen;
    while (left >= 4) {
        const uint16_t id = get16(x);
        size_t size = get16(x + 2);
        x += 4;
        left -= 4;
        if (size > left) return false;
        if (id == kExtra64) {
            for (uint64_t* f : fields) {
                if (*f != kMax32) continue;
                if (size < 8) return false;
                *f = get64(x);
                x += 8;
                size -= 8;
            }
            return true;
        }
        x += size;
        left -= size;
    }
    return false;
}

} // namespace ziprecord

// ── Yazıcı ───────────────────────────────────────────────────────────────

ZipWriter::~ZipWriter() {
    if (m_file) std::fclose(m_file);
}

bool ZipWriter::open(const fs::path& path, std::string* error) {
    m_file = openFile(path, "wb");
    m_entries.clear();
    m_offset = 0;
    return m_file ? true : fail(error, "Paket dosyası yazılamıyor: " + pathToUtf8(path));
}

bool ZipWriter::write(const void* data, size_t size, std::string* error) {
    if (size > 0 && std::fwrite(data, 1, size, m_file) != size) return fail(error, "Paket yazma hatası (disk dolu mu?)");
    m_offset += size;
    return true;
}

ZipBlob makeZipBlob(const void* data, size_t size, bool compress) {
    ZipBlob b;
    b.crc = crc32(data, size);
    b.uncompressed = size;
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    if (compress && size > 64 && size < static_cast<size_t>(INT_MAX)) {
        int outLen = 0;
        const std::unique_ptr<unsigned char, decltype(&std::free)> deflated(
            stbi_zlib_compress(const_cast<unsigned char*>(bytes), static_cast<int>(size), &outLen, 8), &std::free);
        // zlib akışı: 2 bayt başlık + ham DEFLATE + 4 bayt Adler-32. ZIP ham DEFLATE ister.
        if (deflated && outLen > 6 && static_cast<size_t>(outLen - 6) < size) {
            b.data.assign(deflated.get() + 2, deflated.get() + outLen - 4);
            b.method = 8;
            return b;
        }
    }
    b.data.assign(bytes, bytes + size);
    return b;
}

bool ZipWriter::add(const std::string& name, const void* data, size_t size, bool compress, std::string* error) {
    return add(name, makeZipBlob(data, size, compress), error);
}

bool ZipWriter::add(const std::string& name, const ZipBlob& blob, std::string* error) {
    if (!m_file) return fail(error, "Paket açık değil");
    if (!isSafeZipEntryName(name)) return fail(error, "Geçersiz paket içi ad: " + name);
    ZipEntry e;
    e.name = name;
    e.crc = blob.crc;
    e.method = blob.method;
    e.uncompressed = blob.uncompressed;
    e.compressed = blob.data.size();
    e.localOffset = m_offset;
    const std::vector<uint8_t> h = ziprecord::localHeader(e);
    if (!write(h.data(), h.size(), error) || !write(blob.data.data(), blob.data.size(), error)) return false;
    m_entries.push_back(std::move(e));
    return true;
}

bool ZipWriter::addFile(const std::string& name, const fs::path& file, bool compress, std::string* error) {
    if (!m_file) return fail(error, "Paket açık değil");
    if (!isSafeZipEntryName(name)) return fail(error, "Geçersiz paket içi ad: " + name);
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> f(openFile(file, "rb"), &std::fclose);
    if (!f) return fail(error, "Dosya okunamadı: " + pathToUtf8(file));
    const uint64_t size = fileSize(f.get());
    if (!seekTo(f.get(), 0)) return fail(error, "Dosya okunamadı: " + pathToUtf8(file));
    if (compress && size < static_cast<uint64_t>(INT_MAX)) {
        std::vector<uint8_t> buf(static_cast<size_t>(size));
        if (size > 0 && std::fread(buf.data(), 1, buf.size(), f.get()) != buf.size())
            return fail(error, "Dosya okunamadı: " + pathToUtf8(file));
        return add(name, buf.data(), buf.size(), true, error);
    }
    // Saklama: başlık önce CRC'siz yazılır, veri akarken hesaplanan CRC sonradan yerine konur.
    ZipEntry e;
    e.name = name;
    e.compressed = e.uncompressed = size;
    e.localOffset = m_offset;
    const std::vector<uint8_t> h = ziprecord::localHeader(e);
    if (!write(h.data(), h.size(), error)) return false;
    std::vector<uint8_t> buf(static_cast<size_t>(std::min<uint64_t>(size, kCopyBytes)));
    for (uint64_t left = size; left > 0;) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
        if (std::fread(buf.data(), 1, n, f.get()) != n) return fail(error, "Dosya okunamadı: " + pathToUtf8(file));
        e.crc = crc32(buf.data(), n, e.crc);
        if (!write(buf.data(), n, error)) return false;
        left -= n;
    }
    std::vector<uint8_t> crc;
    put32(crc, e.crc);
    if (!seekTo(m_file, e.localOffset + 14) || std::fwrite(crc.data(), 1, crc.size(), m_file) != crc.size() ||
        !seekTo(m_file, m_offset))
        return fail(error, "Paket yazma hatası (disk dolu mu?)");
    m_entries.push_back(std::move(e));
    return true;
}

bool ZipWriter::close(std::string* error) {
    if (!m_file) return fail(error, "Paket açık değil");
    const uint64_t cdOffset = m_offset;
    bool ok = m_entries.size() <= ZipReader::kMaxEntries || fail(error, "Pakette çok fazla dosya var");
    for (size_t i = 0; ok && i < m_entries.size(); ++i) {
        const std::vector<uint8_t> h = ziprecord::centralHeader(m_entries[i]);
        ok = write(h.data(), h.size(), error);
    }
    const std::vector<uint8_t> end = ziprecord::endRecords(m_entries.size(), m_offset - cdOffset, cdOffset);
    ok = ok && write(end.data(), end.size(), error);
    const bool closed = std::fclose(m_file) == 0;
    m_file = nullptr;
    return ok && (closed || fail(error, "Paket yazma hatası (disk dolu mu?)"));
}

// ── Okuyucu ──────────────────────────────────────────────────────────────

ZipReader::~ZipReader() {
    if (m_file) std::fclose(m_file);
}

bool ZipReader::open(const fs::path& path, std::string* error) {
    if (m_file) std::fclose(m_file);
    m_entries.clear();
    m_file = openFile(path, "rb");
    if (!m_file) return fail(error, "Paket açılamadı: " + pathToUtf8(path));
    const uint64_t size = m_size = fileSize(m_file);
    if (size < kEndBytes) return fail(error, "Geçersiz paket (çok kısa)");
    // Dizin sonu kaydı: sondan en çok 22 + 65535 (yorum) bayt içinde; Zip64 yer göstericisi hemen önünde.
    const uint64_t tail = std::min<uint64_t>(size, kEndBytes + 65535 + kLocator64Bytes);
    std::vector<uint8_t> buf(static_cast<size_t>(tail));
    if (!seekTo(m_file, size - tail) || std::fread(buf.data(), 1, buf.size(), m_file) != buf.size())
        return fail(error, "Paket okunamadı");
    size_t endPos = std::string::npos;
    for (size_t i = buf.size() - kEndBytes + 1; i-- > 0;)
        if (get32(&buf[i]) == kEndSig) {
            endPos = i;
            break;
        }
    if (endPos == std::string::npos) return fail(error, "Geçersiz paket (ZIP dizini yok)");
    const uint8_t* end = &buf[endPos];
    uint64_t count = get16(end + 10);
    uint64_t cdSize = get32(end + 12);
    uint64_t cdOffset = get32(end + 16);
    uint64_t cdLimit = size - tail + endPos; // dizin bu yerden önce bitmeli
    const bool overflow = count == kMax16 || cdSize == kMax32 || cdOffset == kMax32;
    if (overflow && endPos >= kLocator64Bytes && get32(end - kLocator64Bytes) == kLocator64Sig) {
        const uint8_t* locator = end - kLocator64Bytes;
        const uint64_t recordPos = get64(locator + 8), locatorPos = cdLimit - kLocator64Bytes;
        uint8_t r[kEnd64Bytes];
        if (get32(locator + 4) != 0 || get32(locator + 16) > 1 || recordPos > locatorPos ||
            locatorPos - recordPos < kEnd64Bytes || !seekTo(m_file, recordPos) ||
            std::fread(r, 1, sizeof(r), m_file) != sizeof(r) || get32(r) != kEnd64Sig)
            return fail(error, "Bozuk paket (Zip64 kaydı)");
        const uint64_t recordSize = get64(r + 4), total = get64(r + 32), size64 = get64(r + 40), offset64 = get64(r + 48);
        // Kayıt yer göstericiye kadar sığmalı; tek disk; klasik kayıttaki taşmamış alanlar aynı değeri taşımalı.
        if (recordSize < kEnd64Bytes - 12 || recordSize > locatorPos - recordPos - 12 || get32(r + 16) != 0 ||
            get32(r + 20) != 0 || get64(r + 24) != total || (count != kMax16 && count != total) ||
            (cdSize != kMax32 && cdSize != size64) || (cdOffset != kMax32 && cdOffset != offset64))
            return fail(error, "Bozuk paket (Zip64 kaydı)");
        count = total;
        cdSize = size64;
        cdOffset = offset64;
        cdLimit = recordPos;
    } else if (cdSize == kMax32 || cdOffset == kMax32) {
        return fail(error, "Bozuk paket (Zip64 kaydı yok)");
    }
    if (cdOffset > cdLimit || cdSize > cdLimit - cdOffset) return fail(error, "Bozuk paket (dizin sınır dışında)");
    if (count > kMaxEntries || cdSize > kMaxDirectoryBytes) return fail(error, "Pakette çok fazla dosya var");
    std::vector<uint8_t> cd(static_cast<size_t>(cdSize));
    if (!seekTo(m_file, cdOffset) || (cdSize > 0 && std::fread(cd.data(), 1, cd.size(), m_file) != cd.size()))
        return fail(error, "Paket dizini okunamadı");
    size_t p = 0;
    uint64_t total = 0, stored = 0;
    for (uint64_t i = 0; i < count; ++i) {
        Entry e;
        uint16_t flags = 0;
        if (!ziprecord::parseCentral(cd, p, e, flags)) return fail(error, "Bozuk paket dizini");
        if (!e.name.empty() && e.name.back() == '/') continue; // klasör girdisi
        if (flags & 0x0001u) return fail(error, "Şifreli paket girdisi desteklenmiyor: " + e.name);
        if (e.method != 0 && e.method != 8) return fail(error, "Desteklenmeyen sıkıştırma: " + e.name);
        if (!isSafeZipEntryName(e.name)) return fail(error, "Güvensiz paket içi yol reddedildi: " + e.name);
        if (e.uncompressed > kMaxEntryBytes) return fail(error, "Paket girdisi çok büyük: " + e.name);
        total += e.uncompressed;
        if (total > kMaxTotalBytes) return fail(error, "Paket açılınca çok büyük");
        // Veri dosyanın içinde olmalı; girdilerin toplamı dosyayı aşıyorsa üst üste binmişlerdir.
        if (e.localOffset >= size || e.compressed > size - e.localOffset) return fail(error, "Bozuk paket girdisi: " + e.name);
        stored += e.compressed;
        if (stored > size) return fail(error, "Bozuk paket (girdiler üst üste biniyor)");
        // Bildirilen boyut sıkışmış veriden çıkamayacak kadar büyükse belleği ayırmadan reddet.
        if (e.method == 0 ? e.uncompressed != e.compressed : e.uncompressed / kMaxDeflateRatio > e.compressed)
            return fail(error, "Bozuk paket girdisi: " + e.name);
        m_entries.push_back(std::move(e));
    }
    return true;
}

const ZipReader::Entry* ZipReader::find(const std::string& name) const {
    for (const Entry& e : m_entries)
        if (e.name == name) return &e;
    return nullptr;
}

bool ZipReader::seekToData(const Entry& e, std::string* error) const {
    if (!m_file) return fail(error, "Paket açık değil");
    uint8_t h[30];
    if (!seekTo(m_file, e.localOffset) || std::fread(h, 1, 30, m_file) != 30 || get32(h) != kLocalSig)
        return fail(error, "Bozuk paket girdisi: " + e.name);
    const uint64_t pos = e.localOffset + 30 + get16(h + 26) + get16(h + 28);
    if (pos > m_size || e.compressed > m_size - pos || !seekTo(m_file, pos)) return fail(error, "Paket girdisi eksik: " + e.name);
    return true;
}

bool ZipReader::read(const Entry& e, std::vector<uint8_t>& out, std::string* error) const {
    if (!seekToData(e, error)) return false;
    std::vector<uint8_t> raw(static_cast<size_t>(e.compressed));
    if (!raw.empty() && std::fread(raw.data(), 1, raw.size(), m_file) != raw.size())
        return fail(error, "Paket girdisi eksik: " + e.name);
    if (e.method == 0) {
        out = std::move(raw);
    } else {
        if (raw.size() > static_cast<size_t>(INT_MAX) || e.uncompressed >= static_cast<uint64_t>(INT_MAX))
            return fail(error, "Paket girdisi çok büyük: " + e.name);
        // Bildirilenden bir bayt fazlası: daha uzun açılan akış tamponu aşamaz, boyut denetimine takılır.
        out.resize(static_cast<size_t>(e.uncompressed) + 1);
        const int n = stbi_zlib_decode_noheader_buffer(reinterpret_cast<char*>(out.data()), static_cast<int>(out.size()),
                                                       reinterpret_cast<const char*>(raw.data()), static_cast<int>(raw.size()));
        if (n < 0) return fail(error, "Paket girdisi açılamadı (bozuk DEFLATE): " + e.name);
        out.resize(static_cast<size_t>(n));
    }
    if (out.size() != e.uncompressed || crc32(out.data(), out.size()) != e.crc)
        return fail(error, "Paket girdisi bozuk (CRC uyuşmuyor): " + e.name);
    return true;
}

bool ZipReader::copyStored(const Entry& e, std::FILE* out, std::string* error) const {
    if (!seekToData(e, error)) return false;
    std::vector<uint8_t> buf(static_cast<size_t>(std::min<uint64_t>(e.compressed, kCopyBytes)));
    uint32_t crc = 0;
    for (uint64_t left = e.compressed; left > 0;) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
        if (std::fread(buf.data(), 1, n, m_file) != n) return fail(error, "Paket girdisi eksik: " + e.name);
        crc = crc32(buf.data(), n, crc);
        if (std::fwrite(buf.data(), 1, n, out) != n) return fail(error, "Çıkarma hatası (disk dolu mu?): " + e.name);
        left -= n;
    }
    return crc == e.crc || fail(error, "Paket girdisi bozuk (CRC uyuşmuyor): " + e.name);
}

bool ZipReader::extractAll(const fs::path& dir, std::string* error) const {
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path root = fs::weakly_canonical(dir, ec);
    uint64_t total = 0;
    for (const Entry& e : m_entries) total += e.uncompressed;
    if (const fs::space_info space = fs::space(dir, ec); !ec && space.available < total)
        return fail(error, "Paketi açmak için diskte yer yok: " + std::to_string((total >> 20) + 1) + " MB gerekli, " +
                               std::to_string(space.available >> 20) + " MB boş (" + pathToUtf8(dir) + ")");
    std::vector<uint8_t> data;
    for (const Entry& e : m_entries) {
        const fs::path target = (dir / pathFromUtf8(e.name)).lexically_normal();
        // Ad denetimine ek savunma: hedef çıkarma klasörünün içinde kalmalı.
        const fs::path canon = fs::weakly_canonical(target, ec);
        const auto rel = canon.lexically_relative(root);
        if (rel.empty() || *rel.begin() == "..") return fail(error, "Güvensiz paket içi yol reddedildi: " + e.name);
        if (e.method != 0 && !read(e, data, error)) return false;
        fs::create_directories(target.parent_path(), ec);
        std::FILE* f = openFile(target, "wb");
        if (!f) return fail(error, "Çıkarılamadı: " + pathToUtf8(target));
        bool ok = e.method == 0 ? copyStored(e, f, error)
                                : data.empty() || std::fwrite(data.data(), 1, data.size(), f) == data.size() ||
                                      fail(error, "Çıkarma hatası (disk dolu mu?): " + pathToUtf8(target));
        if (std::fclose(f) != 0 && ok) ok = fail(error, "Çıkarma hatası (disk dolu mu?): " + pathToUtf8(target));
        if (!ok) {
            fs::remove(target, ec); // bozuk ya da yarım dosya kalmasın
            return false;
        }
    }
    return true;
}


bool zlibInflate(const uint8_t* src, size_t srcLen, std::vector<uint8_t>& out) {
    if (!src || srcLen == 0 || srcLen > static_cast<size_t>(INT_MAX)) return false;
    int outLen = 0;
    std::unique_ptr<char, decltype(&std::free)> inflated(
        stbi_zlib_decode_malloc(reinterpret_cast<const char*>(src), static_cast<int>(srcLen), &outLen), &std::free);
    if (!inflated || outLen < 0) return false;
    out.assign(reinterpret_cast<const uint8_t*>(inflated.get()),
               reinterpret_cast<const uint8_t*>(inflated.get()) + outLen);
    return true;
}

} // namespace photon
