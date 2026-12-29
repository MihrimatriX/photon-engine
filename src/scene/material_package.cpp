// material_package.cpp — .photonmat yazma ve okuma.
#include "scene/material_package.h"

#include "core/image/udim.h"
#include "core/io/zip.h"
#include "core/platform/path.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <random>

namespace photon {

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

constexpr const char* kEntry = "material.json";
constexpr uint64_t kMaxJson = 4ull << 20, kMaxTexture = 1ull << 30;

std::string lowerExt(const fs::path& p) {
    std::string e = pathToUtf8(p.extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

bool isImage(const fs::path& p) {
    const std::string e = lowerExt(p);
    for (const char* k : {".png", ".jpg", ".jpeg", ".tga", ".tif", ".tiff", ".psd", ".bmp", ".webp", ".exr", ".hdr"})
        if (e == k) return true;
    return false;
}

} // namespace

bool isMaterialPackage(const std::string& path) { return lowerExt(pathFromUtf8(path)) == ".photonmat"; }

bool exportMaterialPackage(const MaterialPreset& preset, const std::string& path, std::string* error) {
    MaterialPreset p = preset;
    std::vector<std::pair<std::string, std::string>> files;  // kaynak dosya → paketteki ad
    std::vector<std::pair<std::string, std::string>> packed; // malzemedeki yol (UDIM'de desen) → paketteki ad
    for (auto& [key, map] : presetMapSlots(p)) {
        if (map->empty()) continue;
        const auto it = std::find_if(packed.begin(), packed.end(), [&](const auto& f) { return f.first == *map; });
        std::string name;
        if (it != packed.end()) {
            name = it->second;
        } else {
            const std::vector<std::string> sources = textureFiles(*map);
            if (sources.empty()) {
                if (error) *error = "Doku bulunamadı: " + *map;
                return false;
            }
            const std::string prefix = "textures/" + std::to_string(files.size() + 1);
            const bool udim = isUdimPattern(*map);
            // Okunur ad da kalsın; güvensiz karakter varsa yalnız sıra numarası (UDIM'de karo numarasıyla).
            const std::string leaf = "_" + pathToUtf8(pathFromUtf8(udim ? udimTilePath(*map, 1001) : *map).filename());
            const bool nice = isSafeZipEntryName(prefix + leaf);
            if (udim) {
                name = prefix + (nice ? "_" + pathToUtf8(pathFromUtf8(*map).filename()) : std::string("_") + kUdimToken + lowerExt(pathFromUtf8(sources.front())));
                for (const UdimFile& t : udimFiles(*map)) files.emplace_back(t.path, udimTilePath(name, t.number));
            } else {
                name = prefix + (nice ? leaf : lowerExt(pathFromUtf8(*map)));
                files.emplace_back(*map, name);
            }
            packed.emplace_back(*map, name);
        }
        *map = name;
    }
    fs::path tmp = pathFromUtf8(path);
    tmp += ".tmp";
    std::error_code ec;
    bool ok = false;
    {
        ZipWriter zip;
        const std::string text = presetToJson(p).dump(2);
        ok = zip.open(tmp, error) && zip.add(kEntry, text.data(), text.size(), true, error);
        for (const auto& [src, name] : files) ok = ok && zip.addFile(name, pathFromUtf8(src), false, error);
        ok = ok && zip.close(error);
    }
    if (ok) {
        fs::rename(tmp, pathFromUtf8(path), ec);
        if (ec && error) *error = "Dosya yazılamadı: " + path;
        ok = !ec;
    }
    if (!ok) fs::remove(tmp, ec);
    return ok;
}

std::string importMaterialPackage(const std::string& path, MaterialLibrary& library, const std::string& materialsDir, std::string* error) {
    auto fail = [&](const std::string& what) {
        if (error && error->empty()) *error = what;
        return std::string();
    };
    if (error) error->clear();
    ZipReader zip;
    if (!zip.open(pathFromUtf8(path), error)) return fail("Paket açılamadı");
    const ZipReader::Entry* e = zip.find(kEntry);
    std::vector<uint8_t> bytes;
    if (!e || e->uncompressed > kMaxJson || !zip.read(*e, bytes, error)) return fail("Pakette malzeme yok");
    const json j = json::parse(bytes.begin(), bytes.end(), nullptr, false);
    if (!j.is_object()) return fail("Malzeme bilgisi bozuk");

    const fs::path tmp = fs::temp_directory_path() / ("photonmat_" + std::to_string(std::random_device{}()));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } cleanup{tmp};
    MaterialPreset p;
    try {
        p = presetFromJson(j, {});
    } catch (const json::exception&) {
        return fail("Malzeme bilgisi bozuk");
    }
    for (auto& [key, map] : presetMapSlots(p)) {
        if (map->empty()) continue;
        std::string name = *map;
        std::replace(name.begin(), name.end(), '\\', '/');
        std::vector<std::string> entries;
        if (isUdimPattern(name)) {
            for (int n = 1001; n <= 1999; ++n)
                if (std::string tile = udimTilePath(name, n); zip.find(tile)) entries.push_back(std::move(tile));
        } else {
            entries.push_back(name);
        }
        if (entries.empty()) return fail("Paketteki doku eksik: " + name);
        for (const std::string& entry : entries) {
            const ZipReader::Entry* t = zip.find(entry);
            // Paketin dışını gösteren yol (mutlak ya da eksik) kabul edilmez; resim olmayan dosya çıkarılmaz.
            if (!t || t->uncompressed > kMaxTexture || !isImage(pathFromUtf8(entry))) return fail("Paketteki doku eksik: " + entry);
            const fs::path out = tmp / pathFromUtf8(entry).filename();
            std::error_code ec;
            if (fs::exists(out, ec)) continue;
            if (!zip.read(*t, bytes, error)) return fail("Paketteki doku okunamadı: " + entry);
            fs::create_directories(tmp, ec);
            std::ofstream f(out, std::ios::binary);
            f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!f) return fail("Doku yazılamadı");
        }
        *map = pathToUtf8(tmp / pathFromUtf8(name).filename());
    }
    p.user = false; // yeni kimlik alsın
    p.file.clear();
    if (p.name.empty()) p.name = pathToUtf8(pathFromUtf8(path).stem());
    if (!library.saveUserPreset(p, materialsDir, error)) return fail("Malzeme kaydedilemedi");
    return p.id;
}

} // namespace photon
