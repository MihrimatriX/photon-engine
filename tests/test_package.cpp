// .photonpack ve ZIP katmanı testleri:
//   - ZIP: saklama ve DEFLATE girdileri birebir geri okunur; sıkışan veri DEFLATE ile yazılır;
//   - güvenlik: "../" içeren, mutlak, ters bölülü adlar reddedilir (yazarken ve okurken);
//     elle bozulmuş arşivdeki "zip slip" adı açılmaz; bozulmuş veri CRC ile yakalanır;
//   - Zip64: 65535'ten çok girdi gerçekten yazılıp okunur, 4 GB'ı aşan alanlar kayıt düzeyinde denenir;
//     küçük arşiv Zip64 kaydı taşımaz; bozulmuş Zip64 kayıtları ve rastgele bozulmuş dizin reddedilir;
//   - ikili mesh: kodla/çöz birebir; bozuk boyut ve sınır dışı indeks reddedilir;
//   - paket kendi kendine yeter: dokular, IES, HDRI, FBX'ten gelen geometri, kamera izi pakete
//     girer; özgün doku ve IES dosyaları silinse de paket aynı sahneyi açar; paylaşılan mesh bir kez;
//   - dosya tutan her yer (bütün malzeme yuvaları, etiket, düğüm grafiği, hacim, kullanılmayan varyasyon) pakettedir;
//   - yeniden kaydedilip açılan paketin değişmeyen dokuları önbellekte ikinci kez yer tutmaz;
//   - başka klasöre taşınan, özgün dosyaları olmayan paket birebir aynı görüntüyü verir.
#include <gtest/gtest.h>
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/io/zip.h"
#include "core/platform/path.h"
#include "materials/disney.h"
#include "scene/material_graph.h"
#include "scene/material_library.h"
#include "scene/mesh_binary.h"
#include "scene/model_import.h"
#include "scene/package.h"
#include "scene/primitives.h"
#include "scene/project_camera.h"
#include "engine/render_session.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <set>

using namespace photon;
namespace fs = std::filesystem;

namespace {

fs::path freshDir(const char* name) {
    const fs::path d = fs::temp_directory_path() / name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d;
}

std::vector<uint8_t> readAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void writeAll(const fs::path& p, const std::vector<uint8_t>& b) {
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

int countNodes(const SceneNode& n) {
    int c = 1;
    for (const auto& ch : n.children) c += countNodes(*ch);
    return c;
}

void collectMeshes(const SceneNode& n, std::vector<const SceneNode*>& out) {
    if (n.type == SceneNodeType::Mesh) out.push_back(&n);
    for (const auto& ch : n.children) collectMeshes(*ch, out);
}

void put(std::vector<uint8_t>& b, size_t at, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) b[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
}
uint64_t get(const std::vector<uint8_t>& b, size_t at, int bytes) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= static_cast<uint64_t>(b[at + static_cast<size_t>(i)]) << (8 * i);
    return v;
}
bool contains(const std::vector<uint8_t>& b, const char* signature) {
    return std::search(b.begin(), b.end(), signature, signature + 4) != b.end();
}

/// Arşiv açılıp bütün girdileri okunabiliyor mu?
bool readsFully(const fs::path& p, std::string* err = nullptr) {
    ZipReader r;
    if (!r.open(p, err)) return false;
    std::vector<uint8_t> out;
    return std::all_of(r.entries().begin(), r.entries().end(), [&](const ZipEntry& e) { return r.read(e, out, err); });
}

/// CPU'da küçük, sabit tohumlu render.
std::vector<float> renderPixels(const SceneGraph& graph, const ProjectData& data) {
    EnvironmentCache cache;
    auto scene = buildRenderScene(graph, data.lights, data.environment, cache, false);
    EXPECT_TRUE(scene->warnings().empty());
    RenderSettings rs;
    rs.width = 64;
    rs.height = 48;
    rs.maxBounces = 4;
    rs.seed = 11;
    rs.denoiseEnabled = false;
    auto dev = createDevice("cpu");
    dev->setScene(scene);
    RenderSession session(*dev);
    SessionConfig sc;
    sc.mode = RenderMode::Final;
    sc.targetSpp = 4;
    OrbitCamera orbit;
    readCamera(data.camera, orbit);
    session.begin(std::shared_ptr<const Camera>(makeCamera(cameraParamsFor(orbit), 64.0f / 48.0f)), rs, sc);
    while (session.advance()) {
    }
    const Image img = session.resolve();
    std::vector<float> px;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x) {
            const Color3f c = img.getPixel(x, y);
            px.insert(px.end(), {c.r, c.g, c.b});
        }
    return px;
}

void setUserDir(const fs::path& p) {
#ifdef _WIN32
    _wputenv_s(L"PHOTON_USER_DIR", p.wstring().c_str());
#else
    if (p.empty()) unsetenv("PHOTON_USER_DIR");
    else setenv("PHOTON_USER_DIR", p.c_str(), 1);
#endif
}

/// Sıkışmayan rastgele doku (@p size² PNG).
void writeNoise(const fs::path& p, int size, uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> u(0.0f, 1.0f);
    Image img(size, size);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) img.setPixel(x, y, Color3f(u(rng), u(rng), u(rng)));
    ASSERT_TRUE(saveImagePNG(img, p.string()));
}

bool inside(const std::string& path, const fs::path& dir) {
    const auto rel = fs::weakly_canonical(fs::path(path)).lexically_relative(fs::weakly_canonical(dir));
    return !rel.empty() && *rel.begin() != "..";
}

} // namespace

TEST(Zip, Crc32MatchesTheStandard) {
    const std::string check = "123456789"; // CRC-32/ISO-HDLC denetim değeri
    EXPECT_EQ(crc32(check.data(), check.size()), 0xCBF43926u);
    EXPECT_EQ(crc32(nullptr, 0), 0u);
    std::vector<uint8_t> data(1000);
    std::mt19937 rng(3);
    for (auto& b : data) b = static_cast<uint8_t>(rng());
    uint32_t bytewise = 0;
    for (const uint8_t& b : data) bytewise = crc32(&b, 1, bytewise);
    for (const size_t cut : {size_t(0), size_t(1), size_t(7), size_t(8), size_t(13), size_t(999), size_t(1000)})
        EXPECT_EQ(crc32(data.data() + cut, data.size() - cut, crc32(data.data(), cut)), bytewise) << cut;
}

TEST(Zip, StoreAndDeflateRoundTrip) {
    const fs::path dir = freshDir("photon_zip_rt");
    std::string text;
    for (int i = 0; i < 2000; ++i) text += "PhotonEngine paket testi satırı " + std::to_string(i % 7) + "\n";
    std::vector<uint8_t> noise(100000);
    std::mt19937 rng(7);
    for (auto& b : noise) b = static_cast<uint8_t>(rng());
    ZipWriter w;
    ASSERT_TRUE(w.open(dir / "a.zip"));
    ASSERT_TRUE(w.add("metin/notlar.txt", text.data(), text.size(), true));
    ASSERT_TRUE(w.add("ikili/gurultu.bin", noise.data(), noise.size(), true)); // sıkışmaz → saklanır
    ASSERT_TRUE(w.add("bos.dat", nullptr, 0, true));
    ASSERT_TRUE(w.close());

    ZipReader r;
    std::string err;
    ASSERT_TRUE(r.open(dir / "a.zip", &err)) << err;
    ASSERT_EQ(r.entries().size(), 3u);
    const auto* t = r.find("metin/notlar.txt");
    ASSERT_NE(t, nullptr);
    EXPECT_EQ(t->method, 8);
    EXPECT_LT(t->compressed, t->uncompressed / 5);
    std::vector<uint8_t> out;
    ASSERT_TRUE(r.read(*t, out, &err)) << err;
    EXPECT_EQ(std::string(out.begin(), out.end()), text);
    ASSERT_TRUE(r.read(*r.find("ikili/gurultu.bin"), out, &err)) << err;
    EXPECT_EQ(out, noise);
    ASSERT_TRUE(r.read(*r.find("bos.dat"), out, &err)) << err;
    EXPECT_TRUE(out.empty());
}

TEST(Zip, RejectsUnsafeNamesAndCorruptData) {
    for (const char* bad : {"../x", "a/../../x", "/etc/passwd", "C:/x", "a\\b", "a//b", "./a", "a/", ""})
        EXPECT_FALSE(isSafeZipEntryName(bad)) << bad;
    for (const char* good : {"project.photon", "assets/3_ahşap doku.png", "geometry/12.mesh"})
        EXPECT_TRUE(isSafeZipEntryName(good)) << good;

    const fs::path dir = freshDir("photon_zip_bad");
    ZipWriter w;
    ASSERT_TRUE(w.open(dir / "w.zip"));
    std::string err;
    EXPECT_FALSE(w.add("../kacak.txt", "x", 1, false, &err));
    const std::string payload = "zararsiz gorunen icerik";
    ASSERT_TRUE(w.add("abcdefghij/x.txt", payload.data(), payload.size(), false));
    ASSERT_TRUE(w.close());

    // Elle "zip slip": başlıklardaki adı aynı uzunlukta bir kaçış yoluyla değiştir.
    std::vector<uint8_t> bytes = readAll(dir / "w.zip");
    const std::string from = "abcdefghij/x.txt", to = "../../../evil.tx";
    ASSERT_EQ(from.size(), to.size());
    int patched = 0;
    for (size_t i = 0; i + from.size() <= bytes.size(); ++i)
        if (std::equal(from.begin(), from.end(), bytes.begin() + static_cast<long>(i))) {
            std::copy(to.begin(), to.end(), bytes.begin() + static_cast<long>(i));
            ++patched;
        }
    ASSERT_EQ(patched, 2); // yerel + merkezi başlık
    writeAll(dir / "slip.zip", bytes);
    ZipReader r;
    EXPECT_FALSE(r.open(dir / "slip.zip", &err));
    EXPECT_NE(err.find("Güvensiz"), std::string::npos) << err;
    EXPECT_FALSE(fs::exists(dir.parent_path().parent_path() / "evil.tx"));

    // Veri bozulması: CRC yakalar.
    std::vector<uint8_t> good = readAll(dir / "w.zip");
    for (size_t i = 0; i + payload.size() <= good.size(); ++i)
        if (std::equal(payload.begin(), payload.end(), good.begin() + static_cast<long>(i))) {
            good[i] ^= 0x20;
            break;
        }
    writeAll(dir / "crc.zip", good);
    ZipReader r2;
    ASSERT_TRUE(r2.open(dir / "crc.zip", &err)) << err;
    std::vector<uint8_t> out;
    EXPECT_FALSE(r2.read(r2.entries().front(), out, &err));
    EXPECT_NE(err.find("CRC"), std::string::npos) << err;
}

TEST(Zip, StreamedFileEqualsInMemoryEntry) {
    // Saklanan dosya parça parça kopyalanır; arşiv, veri bellekten verilmiş gibi bayt bayt aynıdır.
    const fs::path dir = freshDir("photon_zip_stream");
    std::vector<uint8_t> noise((3u << 20) + 17u);
    std::mt19937 rng(3);
    for (auto& b : noise) b = static_cast<uint8_t>(rng());
    writeAll(dir / "kaynak.bin", noise);
    std::string err;
    ZipWriter a, b;
    ASSERT_TRUE(a.open(dir / "a.zip") && a.add("x/kaynak.bin", noise.data(), noise.size(), false) && a.add("son.txt", "s", 1, false) &&
                a.close());
    ASSERT_TRUE(b.open(dir / "b.zip") && b.addFile("x/kaynak.bin", dir / "kaynak.bin", false, &err) && b.add("son.txt", "s", 1, false) &&
                b.close())
        << err;
    EXPECT_EQ(readAll(dir / "a.zip"), readAll(dir / "b.zip"));

    ZipReader r;
    ASSERT_TRUE(r.open(dir / "b.zip", &err)) << err;
    ASSERT_TRUE(r.extractAll(dir / "acik", &err)) << err;
    EXPECT_EQ(readAll(dir / "acik" / "x" / "kaynak.bin"), noise);

    // Bozuk saklanan veri çıkarılırken de yakalanır, yarım dosya kalmaz.
    std::vector<uint8_t> bytes = readAll(dir / "b.zip");
    bytes[2u << 20] ^= 1;
    writeAll(dir / "bozuk.zip", bytes);
    ZipReader r2;
    ASSERT_TRUE(r2.open(dir / "bozuk.zip", &err)) << err;
    EXPECT_FALSE(r2.extractAll(dir / "acik2", &err));
    EXPECT_NE(err.find("CRC"), std::string::npos) << err;
    EXPECT_FALSE(fs::exists(dir / "acik2" / "x" / "kaynak.bin"));
}

TEST(Zip, SmallArchivesHaveNoZip64Records) {
    const fs::path dir = freshDir("photon_zip_plain");
    ZipWriter w;
    ASSERT_TRUE(w.open(dir / "a.zip") && w.add("a.txt", "abc", 3, false) && w.close());
    const std::vector<uint8_t> bytes = readAll(dir / "a.zip");
    EXPECT_EQ(bytes.size(), 30u + 5u + 3u + 46u + 5u + 22u);
    EXPECT_FALSE(contains(bytes, "PK\6\6"));
    EXPECT_FALSE(contains(bytes, "PK\6\7"));
    EXPECT_EQ(get(bytes, 4, 2), 20u); // açmak için gereken sürüm 2.0
}

TEST(Zip, MoreThan65535Entries) {
    const fs::path dir = freshDir("photon_zip_many");
    constexpr int n = 70000;
    std::string err;
    ZipWriter w;
    ASSERT_TRUE(w.open(dir / "cok.zip"));
    for (int i = 0; i < n; ++i) {
        const std::string s = std::to_string(i);
        ASSERT_TRUE(w.add("g/" + s, s.data(), s.size(), false, &err)) << err;
    }
    ASSERT_TRUE(w.close(&err)) << err;
    const std::vector<uint8_t> bytes = readAll(dir / "cok.zip");
    EXPECT_TRUE(contains(bytes, "PK\6\6"));
    EXPECT_TRUE(contains(bytes, "PK\6\7"));

    ZipReader r;
    ASSERT_TRUE(r.open(dir / "cok.zip", &err)) << err;
    ASSERT_EQ(r.entries().size(), static_cast<size_t>(n));
    std::vector<uint8_t> out;
    for (const int i : {0, 65534, 65535, 65536, n - 1}) {
        const ZipEntry& e = r.entries()[static_cast<size_t>(i)];
        EXPECT_EQ(e.name, "g/" + std::to_string(i));
        ASSERT_TRUE(r.read(e, out, &err)) << err;
        EXPECT_EQ(std::string(out.begin(), out.end()), std::to_string(i));
    }
}

TEST(Zip, Zip64FieldsRoundTrip) {
    // 4 GB'lık dosya yazmadan: kayıtlar kodlanır ve okuyucunun çözücüsüyle geri okunur.
    const uint64_t big = 6ull << 30, edge = 0xFFFFFFFFull;
    std::vector<ZipEntry> entries;
    for (const uint64_t u : {uint64_t{10}, edge - 1, edge, big})
        for (const uint64_t c : {uint64_t{7}, edge - 1, edge, big + 1})
            for (const uint64_t o : {uint64_t{0}, edge, big * 9}) {
                ZipEntry e;
                e.name = "assets/" + std::to_string(entries.size()) + "_duman.vdb";
                e.method = 8;
                e.crc = 0x1234ABCDu;
                e.uncompressed = u;
                e.compressed = c;
                e.localOffset = o;
                entries.push_back(e);
            }
    std::vector<uint8_t> cd;
    for (const ZipEntry& e : entries) {
        const std::vector<uint8_t> h = ziprecord::centralHeader(e);
        const bool z64 = e.uncompressed >= edge || e.compressed >= edge || e.localOffset >= edge;
        EXPECT_EQ(get(h, 6, 2), z64 ? 45u : 20u);
        EXPECT_EQ(h.size() == 46 + e.name.size(), !z64);
        cd.insert(cd.end(), h.begin(), h.end());

        const std::vector<uint8_t> local = ziprecord::localHeader(e);
        const size_t extra = 30 + e.name.size();
        if (e.uncompressed >= edge || e.compressed >= edge) { // iki boyut birlikte, 32 bitlik alanlar dolu
            ASSERT_EQ(local.size(), extra + 20);
            EXPECT_EQ(get(local, 18, 4), edge);
            EXPECT_EQ(get(local, 22, 4), edge);
            EXPECT_EQ(get(local, extra, 2), 1u);
            EXPECT_EQ(get(local, extra + 4, 8), e.uncompressed);
            EXPECT_EQ(get(local, extra + 12, 8), e.compressed);
        } else {
            EXPECT_EQ(local.size(), extra);
        }
    }
    size_t p = 0;
    for (const ZipEntry& e : entries) {
        ZipEntry back;
        uint16_t flags = 0;
        ASSERT_TRUE(ziprecord::parseCentral(cd, p, back, flags)) << e.name;
        EXPECT_EQ(back.name, e.name);
        EXPECT_EQ(back.method, e.method);
        EXPECT_EQ(back.crc, e.crc);
        EXPECT_EQ(back.uncompressed, e.uncompressed);
        EXPECT_EQ(back.compressed, e.compressed);
        EXPECT_EQ(back.localOffset, e.localOffset);
    }
    EXPECT_EQ(p, cd.size());

    // Dizin sonu: kayıt + yer gösterici yalnız taşınca; yer gösterici kaydın yerini verir.
    EXPECT_EQ(ziprecord::endRecords(65534, edge - 1, edge - 1).size(), 22u);
    EXPECT_EQ(ziprecord::endRecords(65535, 10, 10).size(), 98u);
    const std::vector<uint8_t> end = ziprecord::endRecords(3, 200, big);
    ASSERT_EQ(end.size(), 98u);
    EXPECT_EQ(get(end, 32, 8), 3u);
    EXPECT_EQ(get(end, 40, 8), 200u);
    EXPECT_EQ(get(end, 48, 8), big);
    EXPECT_EQ(get(end, 56 + 8, 8), big + 200);
    EXPECT_EQ(get(end, 76 + 10, 2), 3u);
    EXPECT_EQ(get(end, 76 + 16, 4), edge);
}

TEST(Zip, RejectsMalformedZip64) {
    const fs::path dir = freshDir("photon_zip64_bad");
    ZipWriter w;
    ASSERT_TRUE(w.open(dir / "kucuk.zip") && w.add("a.txt", "birinci", 7, false) && w.add("b.txt", "ikinci", 6, false) && w.close());
    const std::vector<uint8_t> plain = readAll(dir / "kucuk.zip");
    const size_t endAt = plain.size() - 22;
    const uint64_t cdSize = get(plain, endAt + 12, 4), cdOffset = get(plain, endAt + 16, 4);

    // Aynı arşivin Zip64 dizin sonlu hâli (başka programlar küçük arşivde de böyle yazabilir): geçerlidir.
    const size_t rec = endAt, loc = rec + 56, end = loc + 20;
    std::vector<uint8_t> good(plain.begin(), plain.begin() + static_cast<long>(endAt));
    good.resize(end, 0);
    good.insert(good.end(), plain.begin() + static_cast<long>(endAt), plain.end());
    put(good, rec, 0x06064b50u, 4);
    put(good, rec + 4, 44, 8);
    put(good, rec + 12, 45, 2);
    put(good, rec + 14, 45, 2);
    put(good, rec + 24, 2, 8);
    put(good, rec + 32, 2, 8);
    put(good, rec + 40, cdSize, 8);
    put(good, rec + 48, cdOffset, 8);
    put(good, loc, 0x07064b50u, 4);
    put(good, loc + 8, rec, 8);
    put(good, loc + 16, 1, 4);
    put(good, end + 8, 0xFFFF, 2);
    put(good, end + 10, 0xFFFF, 2);
    put(good, end + 12, 0xFFFFFFFFu, 4);
    put(good, end + 16, 0xFFFFFFFFu, 4);
    std::string err;
    writeAll(dir / "iyi.zip", good);
    EXPECT_TRUE(readsFully(dir / "iyi.zip", &err)) << err;

    struct Patch {
        const char* what;
        size_t at;
        uint64_t value;
        int bytes;
    };
    const uint64_t huge = ~0ull;
    for (const Patch& p : {Patch{"yer gösterici imzası", loc, 0, 4}, Patch{"kayıt imzası", rec, 0, 4},
                           Patch{"kayıt dosya dışında", loc + 8, huge, 8}, Patch{"kayıt yer göstericinin üstünde", loc + 8, loc - 8, 8},
                           Patch{"kayıt yanlış yerde", loc + 8, rec - 1, 8}, Patch{"çok diskli", loc + 16, 2, 4},
                           Patch{"kayıt boyu küçük", rec + 4, 8, 8}, Patch{"kayıt boyu taşıyor", rec + 4, huge, 8},
                           Patch{"girdi sayısı tutarsız", rec + 24, 1, 8}, Patch{"girdi sayısı fazla", rec + 32, huge, 8},
                           Patch{"dizin boyu taşıyor", rec + 40, huge, 8}, Patch{"dizin boyu kısa", rec + 40, cdSize - 1, 8},
                           Patch{"dizin dosya dışında", rec + 48, huge - 4, 8}, Patch{"dizin yanlış yerde", rec + 48, 1, 8},
                           Patch{"32 bitlik boy uyuşmuyor", end + 12, cdSize + 1, 4},
                           Patch{"32 bitlik yer uyuşmuyor", end + 16, cdOffset + 1, 4}, Patch{"32 bitlik sayı uyuşmuyor", end + 10, 1, 2}}) {
        std::vector<uint8_t> bad = good;
        put(bad, p.at, p.value, p.bytes);
        writeAll(dir / "bozuk.zip", bad);
        EXPECT_FALSE(readsFully(dir / "bozuk.zip")) << p.what;
    }
    // Kaydın iki sayısı birlikte büyütülünce: dizin o kadar girdi taşımıyor.
    std::vector<uint8_t> counts = good;
    put(counts, rec + 24, 1u << 19, 8);
    put(counts, rec + 32, 1u << 19, 8);
    writeAll(dir / "bozuk.zip", counts);
    EXPECT_FALSE(readsFully(dir / "bozuk.zip"));

    // Girdinin Zip64 ek alanı eksik, kısa ya da dosyayı aşan bir boyut bildiriyor.
    ZipEntry e;
    e.name = "a.txt";
    e.uncompressed = e.compressed = 5ull << 30;
    const std::vector<uint8_t> h = ziprecord::centralHeader(e);
    const auto parses = [](const std::vector<uint8_t>& cd) {
        ZipEntry out;
        uint16_t flags = 0;
        size_t at = 0;
        return ziprecord::parseCentral(cd, at, out, flags);
    };
    EXPECT_TRUE(parses(h));
    for (size_t n = 0; n < h.size(); ++n) EXPECT_FALSE(parses({h.begin(), h.begin() + static_cast<long>(n)})) << n;
    for (const auto& [at, value] : {std::pair<size_t, uint64_t>{51, 7}, {53, 8}, {53, 17}, {30, 0}}) { // kimlik, iki boy, ek alan boyu
        std::vector<uint8_t> bad = h;
        put(bad, at, value, 2);
        EXPECT_FALSE(parses(bad)) << at << " " << value;
    }
    std::vector<uint8_t> big(plain.begin(), plain.begin() + 30 + 5 + 7); // yalnız ilk yerel girdi
    const size_t cdAt = big.size();
    big.insert(big.end(), h.begin(), h.end());
    const std::vector<uint8_t> tail = ziprecord::endRecords(1, h.size(), cdAt);
    big.insert(big.end(), tail.begin(), tail.end());
    writeAll(dir / "buyuk.zip", big);
    EXPECT_FALSE(readsFully(dir / "buyuk.zip", &err));
    EXPECT_NE(err.find("Bozuk"), std::string::npos) << err;

    // DEFLATE "bombası": 12 baytlık veri gigabaytlarca açılacağını söylüyor → bellek ayrılmadan reddedilir.
    ZipEntry bomb;
    bomb.name = "a.txt";
    bomb.method = 8;
    bomb.compressed = 7;
    bomb.uncompressed = 3ull << 30;
    std::vector<uint8_t> b(plain.begin(), plain.begin() + 30 + 5 + 7);
    const std::vector<uint8_t> bh = ziprecord::centralHeader(bomb), bt = ziprecord::endRecords(1, bh.size(), b.size());
    b.insert(b.end(), bh.begin(), bh.end());
    b.insert(b.end(), bt.begin(), bt.end());
    writeAll(dir / "bomba.zip", b);
    ZipReader r;
    EXPECT_FALSE(r.open(dir / "bomba.zip", &err));

    // Rastgele bozulmuş dizin: çökmez; açılıyorsa da içerik CRC ile doğrulanmıştır.
    std::mt19937 rng(42);
    for (int i = 0; i < 120; ++i) {
        std::vector<uint8_t> bad = i % 2 ? good : plain;
        const size_t from = static_cast<size_t>(cdOffset);
        for (int k = 0; k < 1 + i % 3; ++k) bad[from + rng() % (bad.size() - from)] = static_cast<uint8_t>(rng());
        writeAll(dir / "rastgele.zip", bad);
        readsFully(dir / "rastgele.zip");
    }
}

// 4 GB'ı gerçekten aşan arşiv: ~10 GB disk yazar, elle çalıştırılır (--gtest_also_run_disabled_tests).
TEST(Zip, DISABLED_RealArchiveOver4GB) {
    const fs::path dir = freshDir("photon_zip_4gb");
    const uint64_t size = (4ull << 30) + 12345;
    {
        std::ofstream f(dir / "buyuk.vdb", std::ios::binary);
        f.seekp(static_cast<std::streamoff>(size - 3));
        f << "son";
    }
    std::string err;
    ZipWriter w;
    ASSERT_TRUE(w.open(dir / "a.zip") && w.addFile("assets/buyuk.vdb", dir / "buyuk.vdb", false, &err) &&
                w.add("sonra.txt", "4 GB'tan sonra", 14, true) && w.close(&err))
        << err;
    fs::remove(dir / "buyuk.vdb");
    ZipReader r;
    ASSERT_TRUE(r.open(dir / "a.zip", &err)) << err;
    ASSERT_NE(r.find("assets/buyuk.vdb"), nullptr);
    EXPECT_EQ(r.find("assets/buyuk.vdb")->uncompressed, size);
    EXPECT_GT(r.find("sonra.txt")->localOffset, 0xFFFFFFFFull);
    ASSERT_TRUE(r.extractAll(dir / "acik", &err)) << err;
    EXPECT_EQ(fs::file_size(dir / "acik" / "assets" / "buyuk.vdb"), size);
    EXPECT_EQ(readAll(dir / "acik" / "sonra.txt").size(), 14u);
}

TEST(MeshBinary, RoundTripAndValidation) {
    auto cube = makePrimitiveMesh(PrimitiveKind::Cube);
    const std::vector<uint8_t> bytes = encodeMeshBinary(*cube);
    std::string err;
    auto back = decodeMeshBinary(bytes.data(), bytes.size(), nullptr, &err);
    ASSERT_NE(back, nullptr) << err;
    EXPECT_EQ(back->positions().size(), cube->positions().size());
    EXPECT_EQ(back->indices(), cube->indices());
    EXPECT_EQ(back->uvs().size(), cube->uvs().size());
    for (size_t i = 0; i < cube->positions().size(); ++i)
        EXPECT_EQ((back->positions()[i] - cube->positions()[i]).length(), 0.0f);

    std::vector<uint8_t> shortened(bytes.begin(), bytes.end() - 4);
    EXPECT_EQ(decodeMeshBinary(shortened.data(), shortened.size(), nullptr, &err), nullptr);
    std::vector<uint8_t> badIndex = bytes;
    const uint32_t huge = 0x7FFFFFFFu;
    std::memcpy(badIndex.data() + badIndex.size() - 4, &huge, 4);
    EXPECT_EQ(decodeMeshBinary(badIndex.data(), badIndex.size(), nullptr, &err), nullptr);
    EXPECT_NE(err.find("indeks"), std::string::npos);
}

TEST(Package, IsSelfContained) {
    const fs::path src = freshDir("photon_pack_src");
    const fs::path out = freshDir("photon_pack_out");
    // Kaynak dosyalar: doku (PNG) ve IES; paketledikten sonra silinecekler.
    Image tex(8, 8);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) tex.setPixel(x, y, ((x + y) & 1) ? Color3f(0.9f, 0.2f, 0.1f) : Color3f(0.1f));
    const fs::path texPath = src / "dama doku.png";
    ASSERT_TRUE(saveImagePNG(tex, texPath.string()));
    const fs::path iesPath = src / "spot.ies";
    fs::copy_file(fs::path(PHOTON_ASSETS_DIR) / "ies" / "dar_spot.ies", iesPath);

    SceneGraph graph;
    auto mat = std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, 0.5f, 0.5f);
    mat->setAlbedoMap(texPath.string());
    auto mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    auto group = std::make_unique<SceneNode>("Vitrin", SceneNodeType::Group);
    for (int i = 0; i < 2; ++i) { // aynı geometri iki kez (örnekleme): pakette bir kez
        auto n = std::make_unique<SceneNode>("Kutu " + std::to_string(i), SceneNodeType::Mesh);
        n->mesh = mesh;
        n->material = mat;
        n->localTransform = Transform::translate(Vec3f(2.0f * static_cast<float>(i), 0, 0));
        group->addChild(std::move(n));
    }
    graph.root()->addChild(std::move(group));
    std::string err;
    auto fbx = importModelFile(std::string(PHOTON_TEST_DATA) + "/fbx/dcc_camera_lights_7400_ascii.fbx", &err);
    ASSERT_NE(fbx, nullptr) << err;
    ASSERT_FALSE(fbx->sourcePath.empty());
    graph.root()->addChild(std::move(fbx));

    ProjectData data;
    data.environment.hdrPath = (fs::path(PHOTON_ASSETS_DIR) / "environments" / "studio_small_09_1k.hdr").string();
    LightDesc spot;
    spot.type = LightDesc::Type::Spot;
    spot.iesPath = iesPath.string();
    data.lights.push_back(spot);
    CameraTrack track;
    track.setKey(CameraKey{});
    CameraKey k2;
    k2.time = 2.0f;
    k2.eye = Vec3f(3, 1, 3);
    track.setKey(k2);
    data.cameraTracks.push_back(track);

    const fs::path pack = out / "sahne.photonpack";
    std::vector<std::string> warnings;
    ASSERT_TRUE(savePackage(pack.string(), graph, data, &err, &warnings)) << err;
    EXPECT_TRUE(warnings.empty());
    ASSERT_TRUE(isPackageFile(pack.string()));

    // Paket içeriği: proje, 2 geometri (paylaşılan kutu bir kez + FBX küpü), 3 dosya.
    {
        ZipReader r;
        ASSERT_TRUE(r.open(pack, &err)) << err;
        int geometry = 0, assets = 0;
        for (const auto& e : r.entries()) {
            geometry += e.name.rfind("geometry/", 0) == 0;
            assets += e.name.rfind("assets/", 0) == 0;
        }
        EXPECT_EQ(geometry, 2);
        EXPECT_EQ(assets, 3);
        EXPECT_NE(r.find("project.photon"), nullptr);
    }

    // Özgün dosyalar silinir: paket yine de açılır.
    fs::remove(texPath);
    fs::remove(iesPath);
    SceneGraph g2;
    ProjectData d2;
    const fs::path extract = out / "acilan";
    ASSERT_TRUE(loadPackage(pack.string(), g2, d2, &err, extract.string())) << err;
    EXPECT_EQ(countNodes(*g2.root()), countNodes(*graph.root()));
    std::vector<const SceneNode*> before, after;
    collectMeshes(*graph.root(), before);
    collectMeshes(*g2.root(), after);
    ASSERT_EQ(after.size(), before.size());
    for (size_t i = 0; i < after.size(); ++i) {
        ASSERT_TRUE(after[i]->mesh);
        EXPECT_EQ(after[i]->mesh->positions().size(), before[i]->mesh->positions().size());
        EXPECT_TRUE(after[i]->sourcePath.empty()); // kaynak dosyaya bağlı değil
    }
    const auto* dm = dynamic_cast<const DisneyMaterial*>(after[0]->material.get());
    ASSERT_NE(dm, nullptr);
    EXPECT_TRUE(fs::is_regular_file(dm->albedoMap()));
    EXPECT_TRUE(inside(dm->albedoMap(), extract));
    ASSERT_EQ(d2.lights.size(), 1u);
    EXPECT_TRUE(fs::is_regular_file(d2.lights[0].iesPath));
    EXPECT_TRUE(inside(d2.lights[0].iesPath, extract));
    EXPECT_TRUE(fs::is_regular_file(d2.environment.hdrPath));
    ASSERT_EQ(d2.cameraTracks.size(), 1u);
    EXPECT_EQ(d2.cameraTracks[0].keys.size(), 2u);
}

// Projenin dosya tutan her yerine ayrı bir dosya konur: hepsi pakette olmalı, özgünleri silinince hiçbiri kaybolmamalı.
TEST(Package, HoldsEveryKindOfFile) {
    const fs::path src = freshDir("photon_pack_every_src"), out = freshDir("photon_pack_every_out");
    std::set<std::string> files;
    const auto texture = [&](const std::string& name) {
        writeNoise(src / (name + ".png"), 8, static_cast<uint32_t>(files.size()));
        files.insert(name + ".png");
        return (src / (name + ".png")).string();
    };
    const auto copy = [&](const fs::path& from, const std::string& name) {
        fs::copy_file(from, src / name);
        files.insert(name);
        return (src / name).string();
    };
    const fs::path assets = PHOTON_ASSETS_DIR;

    SceneGraph graph;
    const auto addPart = [&](const char* name, std::shared_ptr<Material> m) {
        auto n = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
        n->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
        n->material = std::move(m);
        SceneNode* raw = n.get();
        graph.root()->addChild(std::move(n));
        return raw;
    };
    MaterialPreset preset;
    for (auto& [key, map] : presetMapSlots(preset)) *map = texture("yuva_" + key);
    auto slots = MaterialLibrary::createMaterial(preset);
    Label label;
    ASSERT_TRUE(label.loadImage(texture("etiket")));
    slots->labels().push_back(label);
    const SceneNode* part = addPart("Yuvalar", slots);

    auto g = emptyMaterialGraph();
    const int image = g->add("image");
    g->find(image)->file = texture("dugum");
    ASSERT_TRUE(g->connect(image, "color", g->output(), "albedo"));
    auto nodes = std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, 0.5f, 0.5f);
    nodes->setGraph(g);
    ensureGraphMaps(*nodes);
    addPart("Dugumler", nodes);

    auto volume = std::make_unique<SceneNode>("Duman", SceneNodeType::Volume); // içeriği okunmaz, yalnız taşınır
    writeAll(src / "duman.vdb", {1, 2, 3, 4});
    files.insert("duman.vdb");
    volume->volumePath = (src / "duman.vdb").string();
    graph.root()->addChild(std::move(volume));

    ProjectData data;
    data.environment.hdrPath = copy(assets / "environments" / "studio_small_09_1k.hdr", "ortam.hdr");
    LightDesc spot;
    spot.type = LightDesc::Type::Spot;
    spot.iesPath = copy(assets / "ies" / "dar_spot.ies", "spot.ies");
    data.lights.push_back(spot);
    // O an seçili olmayan varyasyonun dosyaları da.
    Look look;
    look.name = "Gece";
    look.parts = Look::Materials | Look::Environment;
    auto other = std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, 0.5f, 0.5f);
    other->setAlbedoMap(texture("varyasyon"));
    look.materials.emplace_back(part->uid, other);
    look.environment.hdrPath = copy(assets / "environments" / "studio_small_09_1k.hdr", "gece.hdr");
    LightDesc night = spot;
    night.iesPath = copy(assets / "ies" / "dar_spot.ies", "gece.ies");
    look.lights.push_back(night);
    data.looks.push_back(look);

    const fs::path pack = out / "hepsi.photonpack";
    std::string err;
    std::vector<std::string> warnings;
    ASSERT_TRUE(savePackage(pack.string(), graph, data, &err, &warnings)) << err;
    EXPECT_TRUE(warnings.empty()) << warnings.front();
    fs::remove_all(src);

    ZipReader zip;
    ASSERT_TRUE(zip.open(pack, &err)) << err;
    std::set<std::string> packed;
    for (const ZipEntry& e : zip.entries())
        if (e.name.rfind("assets/", 0) == 0) packed.insert(e.name.substr(e.name.find('_') + 1)); // "assets/12_ad.png"
    EXPECT_EQ(packed, files);
    // Proje metni bu bilgisayarın hiçbir klasörünü göstermez.
    std::vector<uint8_t> text;
    ASSERT_TRUE(zip.read(*zip.find("project.photon"), text, &err)) << err;
    EXPECT_EQ(std::string(text.begin(), text.end()).find("photon_pack_every"), std::string::npos);

    SceneGraph g2;
    ProjectData d2;
    const fs::path extract = out / "acik";
    ASSERT_TRUE(loadPackage(pack.string(), g2, d2, &err, extract.string())) << err;
    const auto held = [&](const std::string& p) { return fs::is_regular_file(pathFromUtf8(p)) && inside(p, extract); };
    const auto& parts = g2.root()->children;
    ASSERT_EQ(parts.size(), 3u);
    const MaterialPreset back = MaterialLibrary::presetFromMaterial(*parts[0]->material, "");
    for (const auto& [key, map] : presetMapSlots(back)) EXPECT_TRUE(held(map)) << key << ": " << map;
    ASSERT_EQ(parts[0]->material->labels().size(), 1u);
    EXPECT_TRUE(parts[0]->material->labels()[0].pixels);
    const auto* graphed = dynamic_cast<const DisneyMaterial*>(parts[1]->material.get());
    ASSERT_TRUE(graphed && graphed->graph());
    EXPECT_TRUE(held(graphed->graph()->find(image)->file));
    EXPECT_TRUE(held(graphed->albedoMap()));
    EXPECT_TRUE(held(parts[2]->volumePath));
    EXPECT_TRUE(held(d2.environment.hdrPath));
    ASSERT_EQ(d2.looks.size(), 1u);
    EXPECT_TRUE(held(d2.looks[0].environment.hdrPath));
    ASSERT_EQ(d2.looks[0].lights.size(), 1u);
    EXPECT_TRUE(held(d2.looks[0].lights[0].iesPath));
    ASSERT_EQ(d2.looks[0].materials.size(), 1u);
    EXPECT_TRUE(held(dynamic_cast<const DisneyMaterial&>(*d2.looks[0].materials[0].second).albedoMap()));
}

// Programla gelen örnekler (bench/gallery/ornekler.py) eksik dosya ve uyarı olmadan açılır ve derlenir.
TEST(Package, ShippedSamplesOpenCleanly) {
    int count = 0;
    for (const auto& e : fs::directory_iterator(fs::path(PHOTON_ASSETS_DIR) / "scenes")) {
        const std::string name = pathToUtf8(e.path().filename());
        SCOPED_TRACE(name);
        ASSERT_TRUE(isPackageFile(name));
        EXPECT_LT(e.file_size(), 50u << 20) << "GitHub 50 MB'tan büyük dosyayı istemez";
        EXPECT_TRUE(fs::is_regular_file(fs::path(PHOTON_ASSETS_DIR) / "branding" / ("demo_" + pathToUtf8(e.path().stem()) + ".jpg")));
        SceneGraph graph;
        ProjectData data;
        std::string err;
        const fs::path out = freshDir("photon_pack_samples");
        ASSERT_TRUE(loadPackage(pathToUtf8(e.path()), graph, data, &err, pathToUtf8(out))) << err;
        EXPECT_TRUE(err.empty()) << err;
        EnvironmentCache cache;
        const auto scene = buildRenderScene(graph, data.lights, data.environment, cache, false);
        for (const auto& w : scene->warnings()) ADD_FAILURE() << w;
        ++count;
    }
    EXPECT_GE(count, 5);
}

// Varsayılan kayıt pakettir: her kaydet-aç turunda gigabaytlık dokular önbellekte çoğalmasın.
TEST(Package, SavingAgainDoesNotDuplicateTheCache) {
    const fs::path dir = freshDir("photon_pack_shared");
    setUserDir(dir / "kullanici");
    writeNoise(dir / "ayni.png", 256, 1);
    writeNoise(dir / "degisen.png", 256, 2);
    SceneGraph graph;
    auto mat = std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, 0.5f, 0.5f);
    mat->setAlbedoMap((dir / "ayni.png").string());
    mat->setRoughnessMap((dir / "degisen.png").string());
    auto n = std::make_unique<SceneNode>("Kutu", SceneNodeType::Mesh);
    n->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    n->material = mat;
    graph.root()->addChild(std::move(n));
    const std::string pack = (dir / "sahne.photonpack").string();
    std::string err;
    ASSERT_TRUE(savePackage(pack, graph, ProjectData{}, &err)) << err;

    const auto open = [&](SceneGraph& g) {
        ProjectData d;
        EXPECT_TRUE(loadPackage(pack, g, d, &err)) << err;
        return std::dynamic_pointer_cast<DisneyMaterial>(g.root()->children.at(0)->material);
    };
    SceneGraph first, second;
    const auto a = open(first);
    ASSERT_TRUE(a);
    const std::vector<uint8_t> before = readAll(a->roughnessMap());
    // Açılan sahnede bir doku değişir ve aynı dosyanın üzerine kaydedilir.
    writeNoise(dir / "yeni.png", 300, 3);
    const std::string oldAlbedo = a->albedoMap(), oldRoughness = a->roughnessMap();
    a->setRoughnessMap((dir / "yeni.png").string());
    ASSERT_TRUE(savePackage(pack, first, ProjectData{}, &err)) << err;
    const auto b = open(second);
    ASSERT_TRUE(b);
    EXPECT_NE(b->albedoMap(), oldAlbedo) << "yeni sürüm kendi klasöründe";
    EXPECT_TRUE(fs::equivalent(b->albedoMap(), oldAlbedo)) << "değişmeyen doku diskte bir kez";
    EXPECT_FALSE(fs::equivalent(b->roughnessMap(), oldRoughness));
    EXPECT_EQ(readAll(b->albedoMap()), readAll(dir / "ayni.png"));
    EXPECT_EQ(readAll(b->roughnessMap()), readAll(dir / "yeni.png"));
    EXPECT_EQ(readAll(oldRoughness), before) << "açık kalan eski sürüm bozulmaz";
    setUserDir({});
}

// Başkasından gelen paket bu bilgisayarın ya da ağın dosyalarını açtıramaz.
TEST(Package, CannotReachOutsideFiles) {
    const fs::path out = freshDir("photon_pack_confined");
    const fs::path secret = out / "gizli.png";
    Image tex(4, 4);
    tex.setPixel(0, 0, Color3f(0.5f));
    ASSERT_TRUE(saveImagePNG(tex, secret.string()));
    const auto path = [](const fs::path& p) { return nlohmann::json(p.generic_string()).dump(); };
    const std::string project = R"({"format":"photon-project","version":2,"materials":[{"type":"disney","maps":{"albedo":)" +
                                path(secret) + R"(,"normal":"../gizli.png"}}],"nodes":[],"environment":{"hdr":)" + path(secret) +
                                R"(},"render":{"ocio":{"config":)" + path(secret) + R"(}},"lights":[{"type":"spot","ies":"//sunucu/pay/a.ies"}]})";
    const fs::path pack = out / "kotu.photonpack";
    ZipWriter zip;
    std::string err;
    ASSERT_TRUE(zip.open(pack, &err)) << err;
    ASSERT_TRUE(zip.add("project.photon", project.data(), project.size(), true));
    ASSERT_TRUE(zip.close(&err)) << err;
    SceneGraph g;
    ProjectData d;
    const fs::path extract = out / "acilan";
    ASSERT_TRUE(loadPackage(pack.string(), g, d, &err, extract.string())) << err;
    EXPECT_TRUE(inside(d.environment.hdrPath, extract)) << d.environment.hdrPath;
    ASSERT_EQ(d.lights.size(), 1u);
    EXPECT_TRUE(inside(d.lights[0].iesPath, extract)) << d.lights[0].iesPath;
    EXPECT_FALSE(d.render["ocio"].contains("config"));
}

// Kaynak modele bağ: geometri pakette olduğundan savePackage hiç yazmaz. Yazılmış olsa da açılmaz (bir .ma ya da
// .max dosyası Maya'yı, 3ds Max'i çalıştırırdı).
TEST(Package, IgnoresLinkedSourceModels) {
    const fs::path out = freshDir("photon_pack_source");
    const std::string obj = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    const std::string project = R"({"format":"photon-project","version":2,"nodes":[{"name":"Bağlı","source":"assets/a.obj","children":[]}]})";
    const fs::path pack = out / "bagli.photonpack";
    ZipWriter zip;
    std::string err;
    ASSERT_TRUE(zip.open(pack, &err)) << err;
    ASSERT_TRUE(zip.add("project.photon", project.data(), project.size(), true));
    ASSERT_TRUE(zip.add("assets/a.obj", obj.data(), obj.size(), true));
    ASSERT_TRUE(zip.close(&err)) << err;
    SceneGraph g;
    ProjectData d;
    const fs::path extract = out / "acilan";
    ASSERT_TRUE(loadPackage(pack.string(), g, d, &err, extract.string())) << err;
    EXPECT_NE(err.find("Bağlı"), std::string::npos) << err;
    EXPECT_TRUE(g.root()->children.empty());
    // Aynı proje paketten değil diskten açılırsa bağ çalışır.
    SceneGraph local;
    ASSERT_TRUE(loadProject((extract / "project.photon").string(), local, d, &err)) << err;
    EXPECT_EQ(local.root()->children.size(), 1u);
}

// Yanlış türde alanlar ve aşırı iç içe geçme istisnayla ya da yığın taşmasıyla programı kapatmaz.
TEST(Package, BrokenProjectsAreRefused) {
    SceneGraph g;
    ProjectData d;
    std::string err;
    for (const char* text : {R"({"version":"2"})", R"({"version":null})", R"({"version":2,"lights":5})", R"({"version":2,"nodes":[{"name":3}]})"}) {
        err.clear();
        EXPECT_FALSE(loadProjectJson(text, "", g, d, &err)) << text;
        EXPECT_FALSE(err.empty()) << text;
    }
    const auto nested = [](int levels) {
        std::string s = R"({"version":2,"nodes":[)", tail = "]}";
        for (int i = 0; i < levels; ++i) s += R"({"type":"group","children":[)", tail = "]}" + tail;
        return s + tail;
    };
    EXPECT_TRUE(loadProjectJson(nested(500), "", g, d, &err)) << err;
    EXPECT_FALSE(loadProjectJson(nested(100000), "", g, d, &err));

    // Bozuk varyasyon kamerası: proje açılır, varyasyon kamerasız kalır.
    err.clear();
    ASSERT_TRUE(loadProjectJson(R"({"version":2,"looks":[{"name":"Mavi","parts":5,"camera":{"radius":"x"}}]})", "", g, d, &err)) << err;
    EXPECT_NE(err.find("Mavi"), std::string::npos) << err;
    ASSERT_EQ(d.looks.size(), 1u);
    EXPECT_FALSE(d.looks[0].has(Look::Camera));
    EXPECT_TRUE(d.looks[0].has(Look::Materials));
}

TEST(Package, RendersIdenticallyAfterMoving) {
    const fs::path src = freshDir("photon_pack_move_src");
    const fs::path other = freshDir("photon_pack_move_dst");
    Image tex(8, 8);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) tex.setPixel(x, y, ((x + y) & 1) ? Color3f(0.9f, 0.2f, 0.1f) : Color3f(0.1f));
    ASSERT_TRUE(saveImagePNG(tex, (src / "doku.png").string()));
    fs::copy_file(fs::path(PHOTON_ASSETS_DIR) / "environments" / "studio_small_09_1k.hdr", src / "ortam.hdr");
    fs::copy_file(fs::path(PHOTON_ASSETS_DIR) / "ies" / "dar_spot.ies", src / "spot.ies");

    SceneGraph graph;
    auto mat = std::make_shared<DisneyMaterial>(Color3f(1.0f), 0.0f, 0.4f, 0.5f);
    mat->setAlbedoMap((src / "doku.png").string());
    auto n = std::make_unique<SceneNode>("Kutu", SceneNodeType::Mesh);
    n->mesh = makePrimitiveMesh(PrimitiveKind::Cube);
    n->material = mat;
    graph.root()->addChild(std::move(n));
    ProjectData data;
    data.camera = {{"target", {0.0, 0.5, 0.0}}, {"radius", 4.0}, {"theta", 1.1}, {"phi", 0.7}, {"fov", 35.0}};
    data.environment.hdrPath = (src / "ortam.hdr").string();
    LightDesc spot;
    spot.type = LightDesc::Type::Spot;
    spot.position = Vec3f(1.0f, 3.0f, 1.0f);
    spot.iesPath = (src / "spot.ies").string();
    data.lights.push_back(spot);
    const std::vector<float> original = renderPixels(graph, data);
    ASSERT_GT(*std::max_element(original.begin(), original.end()), 0.0f);

    std::string err;
    ASSERT_TRUE(savePackage((src / "sahne.photonpack").string(), graph, data, &err)) << err;
    fs::rename(src / "sahne.photonpack", other / "tasinan.photonpack");
    fs::remove_all(src); // özgün dosyaların hiçbiri yok
    SceneGraph moved;
    ProjectData movedData;
    ASSERT_TRUE(loadPackage((other / "tasinan.photonpack").string(), moved, movedData, &err, (other / "acik").string())) << err;
    EXPECT_TRUE(err.empty()) << err;
    EXPECT_EQ(movedData.writer.rfind("PhotonEngine ", 0), 0u) << movedData.writer;
    EXPECT_EQ(renderPixels(moved, movedData), original);
}
