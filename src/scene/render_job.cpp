// render_job.cpp — Kayıtlı çıktı ayarları, kare aralığı, dosya adları, sahne özeti.
#include "scene/render_job.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "geometry/mesh.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace photon {

namespace {

/// Sayı değilse @p def, sonra [lo, hi] aralığına.
double number(const nlohmann::json& j, const char* key, double def, double lo, double hi) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number()) return def;
    const double v = it->get<double>();
    return std::isfinite(v) ? std::clamp(v, lo, hi) : def;
}
int integer(const nlohmann::json& j, const char* key, int def, int lo, int hi) {
    return static_cast<int>(number(j, key, def, lo, hi));
}
bool boolean(const nlohmann::json& j, const char* key, bool def) {
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : def;
}

/// Yalnız rakamlardan oluşan, int'e sığan sayı.
bool parseIndex(std::string_view s, int& out) {
    if (s.empty() || !std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) return false;
    return std::from_chars(s.data(), s.data() + s.size(), out).ec == std::errc();
}

} // namespace

ProjectOutput projectOutput(const ProjectData& data) {
    ProjectOutput o;
    const nlohmann::json& r = data.render;
    if (!r.is_object()) return o;
    o.maxBounces = integer(r, "maxBounces", o.maxBounces, 1, 256);
    if (boolean(r, "adaptive", false)) o.noise = static_cast<float>(number(r, "noiseThreshold", 0.02, 1e-4, 1.0));
    // Eski projelerde yalnız viewport'un gürültü giderme anahtarı var; yenilerde render penceresininki.
    o.denoise = boolean(r, "denoise", o.denoise);
    const auto it = r.find("output");
    if (it == r.end() || !it->is_object()) return o;
    const nlohmann::json& out = *it;
    o.saved = true;
    o.width = integer(out, "width", o.width, 16, 16384);
    o.height = integer(out, "height", o.height, 16, 16384);
    o.spp = integer(out, "spp", o.spp, 1, 65536);
    o.frameSpp = integer(out, "turntableSpp", o.spp, 1, 65536);
    o.denoise = boolean(out, "denoise", o.denoise);
    o.timeLimit = static_cast<float>(number(out, "maxSeconds", 0.0, 0.0, 7.0 * 86400.0));
    o.format = static_cast<OutputFormat>(integer(out, "format", 0, 0, 2));
    o.passes = o.format == OutputFormat::Exr && boolean(out, "passes", false);
    return o;
}

const CameraTrack* activeTrack(const ProjectData& data) {
    const auto& tracks = data.cameraTracks;
    const auto playable = [](const CameraTrack& t) { return t.keys.size() >= 2; };
    const int i = data.render.is_object() ? integer(data.render, "activeTrack", -1, -1, 1 << 20) : -1;
    if (i >= 0 && i < static_cast<int>(tracks.size()) && playable(tracks[static_cast<size_t>(i)]))
        return &tracks[static_cast<size_t>(i)];
    const auto it = std::find_if(tracks.begin(), tracks.end(), playable);
    return it == tracks.end() ? nullptr : &*it;
}

bool parseFrameRange(const std::string& text, FrameRange& out) {
    FrameRange r;
    if (text == "all") {
        out = r;
        return true;
    }
    std::string_view s = text;
    if (const size_t x = s.find('x'); x != std::string_view::npos) {
        if (!parseIndex(s.substr(x + 1), r.step) || r.step < 1) return false;
        s = s.substr(0, x);
    }
    const size_t dash = s.find('-');
    if (!parseIndex(s.substr(0, dash), r.first)) return false;
    r.last = r.first;
    if (dash != std::string_view::npos && !parseIndex(s.substr(dash + 1), r.last)) return false;
    if (r.last < r.first) return false;
    out = r;
    return true;
}

std::vector<int> framesInRange(const FrameRange& range, int frameCount) {
    std::vector<int> frames;
    const int last = range.last < 0 ? frameCount - 1 : std::min(range.last, frameCount - 1);
    for (int64_t f = range.first; f <= last; f += range.step) frames.push_back(static_cast<int>(f));
    return frames;
}

std::string framePath(const std::string& outPath, int frame) {
    const std::filesystem::path p = pathFromUtf8(outPath);
    char index[24];
    std::snprintf(index, sizeof(index), ".%04d", frame);
    return pathToUtf8(p.parent_path() / pathFromUtf8(pathToUtf8(p.stem()) + index + pathToUtf8(p.extension())));
}

std::string defaultOutputName(const std::string& inputPath, OutputFormat format) {
    const char* ext = format == OutputFormat::Jpeg ? ".jpg" : format == OutputFormat::Exr ? ".exr" : ".png";
    return pathToUtf8(pathFromUtf8(inputPath).stem()) + ext;
}

SceneInfo sceneInfo(const SceneGraph& graph, const ProjectData& data) {
    SceneInfo info;
    std::unordered_set<const TriangleMesh*> geometries;
    const auto visit = [&](const auto& self, const SceneNode& n) -> void {
        for (const auto& c : n.children) {
            ++info.nodes;
            if (c->mesh) {
                ++info.meshes;
                geometries.insert(c->sourceMesh().get());
                info.triangles += c->mesh->indices().size() / 3;
            }
            self(self, *c);
        }
    };
    visit(visit, *graph.root());
    info.geometries = geometries.size();

    // Dosyaların listesi paketleyicininkiyle aynı yoldan: projeyi yazıyormuş gibi dolaş, geometriyi atla.
    std::unordered_set<std::string> files;
    std::unordered_set<std::string> environments = {data.environment.hdrPath};
    for (const Look& l : data.looks) environments.insert(l.environment.hdrPath);
    ProjectWriteHooks hooks;
    hooks.storeMesh = [](const TriangleMesh&) { return std::string(); };
    hooks.mapAsset = [&](const std::string& p) {
        if (files.insert(p).second) {
            std::string ext = pathToUtf8(pathFromUtf8(p).extension());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            ++(environments.count(p) || ext == ".ies" || ext == ".vdb" ? info.otherFiles : info.textures);
            if (textureFiles(p).empty()) info.missing.push_back(p);
        }
        return p;
    };
    projectJsonText(graph, data, std::string(), &hooks);
    return info;
}

} // namespace photon
