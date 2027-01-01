// package.cpp — .photonpack yazma ve açma.
#include "scene/package.h"
#include "core/image/udim.h"
#include "core/io/zip.h"
#include "core/platform/path.h"
#include "scene/mesh_binary.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>
#include <unordered_map>
#include <utility>

namespace photon {

namespace fs = std::filesystem;

namespace {

constexpr const char* kProjectEntry = "project.photon";

std::string lowerExt(const fs::path& p) {
    std::string e = pathToUtf8(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

/// Görüntüler zaten sıkıştırılmıştır (PNG, JPEG, EXR); yeniden DEFLATE etmek zaman kaybı.
bool worthCompressing(const fs::path& p) {
    const std::string e = lowerExt(p);
    return e == ".ies" || e == ".txt" || e == ".json" || e == ".obj" || e == ".mtl" || e == ".bmp" || e == ".tga";
}

/// Dosya adını paket içi ad olarak güvenli kıl (ayırıcı ve denetim karakterleri '_').
std::string safeFileName(const fs::path& p) {
    std::string n = pathToUtf8(p.filename());
    for (char& c : n) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F || c == '/' || c == '\\' || c == ':') c = '_';
    }
    if (n.empty() || n == "." || n == "..") n = "dosya";
    return n;
}

uint64_t fnv1a(const std::string& s, uint64_t h = 1469598103934665603ull) {
    for (const unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

/// Girdileri bütün çekirdeklerde sıkıştırır. Render havuzundan bağımsız: kaydederken görünüm render ediyor olabilir.
std::vector<ZipBlob> compressAll(std::vector<std::pair<std::string, std::vector<uint8_t>>>& items) {
    std::vector<ZipBlob> out(items.size());
    std::atomic<size_t> next{0};
    const auto work = [&] {
        for (size_t i; (i = next.fetch_add(1)) < items.size();) {
            out[i] = makeZipBlob(items[i].second.data(), items[i].second.size(), true);
            std::vector<uint8_t>().swap(items[i].second); // sıkışan verinin aslı bellekte durmasın
        }
    };
    const size_t n = std::min<size_t>(items.size(), std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
    std::vector<std::thread> threads;
    for (size_t t = 1; t < n; ++t) threads.emplace_back(work);
    work();
    for (auto& t : threads) t.join();
    return out;
}

bool sameContent(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    std::vector<char> ba(1 << 20), bb(1 << 20);
    while (fa && fb) {
        fa.read(ba.data(), static_cast<std::streamsize>(ba.size()));
        fb.read(bb.data(), static_cast<std::streamsize>(bb.size()));
        if (fa.gcount() != fb.gcount() || std::memcmp(ba.data(), bb.data(), static_cast<size_t>(fa.gcount())) != 0) return false;
    }
    return fa.eof() && fb.eof();
}

/// Kaydedilip yeniden açılan paket baştan çıkarılır, ama dosyalarının çoğu değişmemiştir: aynı içerik önbellekte bir
/// kez yer tutar. Bağ kurulamazsa (exFAT, bağ sayısı sınırı) dosyanın kendi kopyası kalır. Hiçbir şey silinmez:
/// açık bir sahne ya da paketten .photon olarak kaydedilmiş bir proje bu dosyaları gösteriyor olabilir.
void shareUnchangedFiles(const fs::path& dir, const std::vector<ZipEntry>& entries) {
    constexpr uint64_t kWorthSharing = 64 * 1024;
    const fs::path store = userDataDir() / "packages" / "ortak";
    std::error_code ec;
    fs::create_directories(store, ec);
    for (const ZipEntry& e : entries) {
        if (e.uncompressed < kWorthSharing || e.name == kProjectEntry) continue;
        char key[40];
        std::snprintf(key, sizeof(key), "%08x-%llx", e.crc, static_cast<unsigned long long>(e.uncompressed));
        const fs::path file = dir / pathFromUtf8(e.name), shared = store / key;
        if (!fs::exists(shared, ec)) {
            fs::create_hard_link(file, shared, ec);
            continue;
        }
        if (!sameContent(file, shared)) continue;
        fs::path link = file;
        link += ".bag";
        fs::create_hard_link(shared, link, ec);
        if (ec) continue;
        fs::rename(link, file, ec);
        if (ec) fs::remove(link, ec);
    }
}

} // namespace

bool isPackageFile(const std::string& path) { return lowerExt(pathFromUtf8(path)) == ".photonpack"; }

bool savePackage(const std::string& path, const SceneGraph& graph, const ProjectData& data, std::string* error,
                 std::vector<std::string>* warnings) {
    struct Asset {
        std::string name;
        fs::path file;
    };
    std::vector<Asset> assets;
    std::unordered_map<std::string, std::string> assetByPath;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> meshes;
    std::unordered_map<const TriangleMesh*, std::string> meshByPtr;

    ProjectWriteHooks hooks;
    hooks.mapAsset = [&](const std::string& p) -> std::string {
        std::error_code ec;
        const fs::path abs = fs::absolute(pathFromUtf8(p), ec).lexically_normal();
        const std::string key = pathToUtf8(abs);
        if (auto it = assetByPath.find(key); it != assetByPath.end()) return it->second;
        if (isUdimPattern(p)) { // karolar aynı sıra numarasıyla, desen olarak
            const std::vector<UdimFile> tiles = udimFiles(p);
            const std::string name = "assets/" + std::to_string(assets.size() + 1) + "_" + safeFileName(pathFromUtf8(p));
            for (const UdimFile& t : tiles) assets.push_back({udimTilePath(name, t.number), fs::absolute(pathFromUtf8(t.path), ec)});
            if (!tiles.empty()) return assetByPath[key] = name;
        }
        if (!fs::is_regular_file(abs, ec)) {
            if (warnings) warnings->push_back("Bulunamayan dosya pakete alınmadı: " + p);
            return p;
        }
        const std::string name = "assets/" + std::to_string(assets.size() + 1) + "_" + safeFileName(abs);
        assets.push_back({name, abs});
        assetByPath[key] = name;
        return name;
    };
    hooks.storeMesh = [&](const TriangleMesh& m) -> std::string {
        if (auto it = meshByPtr.find(&m); it != meshByPtr.end()) return it->second;
        const std::string name = "geometry/" + std::to_string(meshes.size() + 1) + ".mesh";
        meshes.emplace_back(name, encodeMeshBinary(m));
        meshByPtr[&m] = name;
        return name;
    };
    // F7.19: Yerel OCIO yapılandırma dosyasını ve LUT'larını (varsa) paketin ocio/ klasörüne ekle.
    ProjectData packedData = data;
    if (packedData.render.is_object()) packedData.render.erase("recoveryOrigin"); // bu bilgisayarın yolu
    std::vector<Asset> ocioAssets;
    if (packedData.render.is_object() && packedData.render.contains("ocio") &&
        packedData.render["ocio"].is_object()) {
        const std::string cfgStr = ocioViewFromJson(packedData.render["ocio"]).config;
        if (!cfgStr.empty() && cfgStr.rfind("ocio://", 0) != 0) {
            std::error_code oec;
            const fs::path cfgPath = fs::absolute(pathFromUtf8(cfgStr), oec).lexically_normal();
            if (!oec && fs::is_regular_file(cfgPath, oec)) {
                const std::string cfgEntry = "ocio/" + safeFileName(cfgPath);
                ocioAssets.push_back({cfgEntry, cfgPath});
                packedData.render["ocio"]["config"] = cfgEntry;

                // Yapılandırmanın klasörü altındaki LUT dosyalarını (.spi1d/.spi3d/.cube/.clf/.lut/...) paketle
                const fs::path cfgDir = cfgPath.parent_path();
                auto isLutExt = [](const std::string& e) {
                    return e == ".spi1d" || e == ".spi3d" || e == ".spimtx" || e == ".cube" ||
                           e == ".clf" || e == ".ctf" || e == ".lut" || e == ".3dl" || e == ".csp";
                };
                for (auto it = fs::recursive_directory_iterator(cfgDir, oec);
                     !oec && it != fs::recursive_directory_iterator(); it.increment(oec)) {
                    if (!it->is_regular_file(oec)) continue;
                    if (!isLutExt(lowerExt(it->path()))) continue;
                    const fs::path rel = fs::relative(it->path(), cfgDir, oec);
                    if (oec || rel.empty()) continue;
                    std::string relStr = pathToUtf8(rel);
                    std::replace(relStr.begin(), relStr.end(), '\\', '/');
                    ocioAssets.push_back({"ocio/" + relStr, it->path()});
                }
            } else if (warnings) {
                warnings->push_back("Bulunamayan OCIO yapılandırması pakete alınmadı: " + cfgStr);
            }
        }
    }

    const std::string text = projectJsonText(graph, packedData, std::string(), &hooks);

    const fs::path file = pathFromUtf8(path);
    fs::path tmp = file;
    tmp += ".tmp";
    ZipWriter zip;
    if (!zip.open(tmp, error)) return false;
    bool ok = zip.add(kProjectEntry, text.data(), text.size(), true, error);
    const std::vector<ZipBlob> packed = ok ? compressAll(meshes) : std::vector<ZipBlob>();
    for (size_t i = 0; ok && i < packed.size(); ++i) ok = zip.add(meshes[i].first, packed[i], error);
    for (const Asset& a : assets) ok = ok && zip.addFile(a.name, a.file, worthCompressing(a.file), error);
    for (const Asset& a : ocioAssets) ok = ok && zip.addFile(a.name, a.file, true, error);
    ok = zip.close(ok ? error : nullptr) && ok;
    std::error_code ec;
    if (!ok) {
        fs::remove(tmp, ec);
        return false;
    }
    fs::rename(tmp, file, ec);
    if (ec) {
        fs::remove(file, ec);
        fs::rename(tmp, file, ec);
    }
    if (ec) {
        if (error) *error = "Paket taşınamadı: " + ec.message();
        return false;
    }
    return true;
}

std::string packageCacheDir(const std::string& path) {
    std::error_code ec;
    const fs::path abs = fs::absolute(pathFromUtf8(path), ec);
    const auto size = fs::file_size(abs, ec);
    const auto mtime = fs::last_write_time(abs, ec).time_since_epoch().count();
    const uint64_t h = fnv1a(std::to_string(size) + "|" + std::to_string(mtime), fnv1a(pathToUtf8(abs)));
    char hex[17];
    std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(h));
    return pathToUtf8(userDataDir() / "packages" / hex);
}

bool loadPackage(const std::string& path, SceneGraph& graph, ProjectData& data, std::string* error,
                 const std::string& extractDir) {
    std::error_code ec;
    const bool useCache = extractDir.empty();
    const fs::path dir = pathFromUtf8(useCache ? packageCacheDir(path) : extractDir);
    const bool cached = useCache && fs::is_regular_file(dir / kPackageMarker, ec);
    if (!cached) {
        ZipReader zip;
        if (!zip.open(pathFromUtf8(path), error)) return false;
        if (!zip.find(kProjectEntry)) {
            if (error) *error = "Paket bir PhotonEngine projesi içermiyor (project.photon yok)";
            return false;
        }
        // Önbellekte yarım çıkarma kalmasın: önce yan klasöre, bitince yerine. Ad sürece özeldir: aynı paketi
        // aynı anda açan iki photon_render (kare aralığını bölüşen) birbirinin dosyalarını ezmez.
        // ponytail: çıkarma sırasında öldürülen süreç yan klasörünü bırakır; birikirse eskileri burada sil.
        fs::path work = dir;
        if (useCache) work += ".part-" + std::to_string(std::random_device{}());
        if (!zip.extractAll(work, error)) {
            if (useCache) fs::remove_all(work, ec);
            return false;
        }
        if (useCache) shareUnchangedFiles(work, zip.entries());
        std::ofstream(work / kPackageMarker) << "ok\n";
        if (useCache) {
            fs::rename(work, dir, ec);
            if (ec && !fs::is_regular_file(dir / kPackageMarker)) { // yarım kalmış eski klasör
                fs::remove_all(dir, ec);
                fs::rename(work, dir, ec);
                if (ec) {
                    if (error) *error = "Paket önbelleği yazılamadı: " + ec.message();
                    return false;
                }
            }
            fs::remove_all(work, ec); // başka bir süreç önce bitirdiyse onunki kullanılır
        }
    }
    if (!loadProject(pathToUtf8(dir / kProjectEntry), graph, data, error, true)) return false;
    // Paket içi göreli OCIO yapılandırma yolunu çıkarılan klasöre çöz
    if (data.render.is_object() && data.render.contains("ocio") && data.render["ocio"].is_object()) {
        const std::string cfgStr = ocioViewFromJson(data.render["ocio"]).config;
        if (!cfgStr.empty() && cfgStr.rfind("ocio://", 0) != 0) {
            const fs::path rel = pathFromUtf8(cfgStr).lexically_normal(); // klasörün dışındaki dosya açılmaz
            const bool inside = !rel.has_root_path() && *rel.begin() != "..";
            if (inside && fs::is_regular_file(dir / rel, ec)) data.render["ocio"]["config"] = pathToUtf8(dir / rel);
            else data.render["ocio"].erase("config");
        }
    }
    return true;
}

} // namespace photon
