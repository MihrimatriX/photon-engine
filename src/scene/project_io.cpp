// project_io.cpp — Proje dosyasının JSON şeması ve okuma/yazma kodu.
//
// Şema (sürüm 2), kısaca:
//   { "format": "photon-project", "version": 2,
//     "camera": {...}, "render": {...},            // uygulamanın kendi alanları
//     "environment": { "hdr", "rotation", "intensity", "background", "ground", ... },
//     "lights": [ { "type", "color", "intensity", "position", ... } ],
//     "animation": { "cameraTracks": [ { "name", "fps", "smooth", "keys": [...] } ] },
//     "looks": [ { "name", "parts", "materials": [[uid, i]], "visibility": [[uid, bool]], ... } ],
//     "materials": [ { "type": "disney"|"glass"|"lambert"|"mirror", ... } ],
//     "nodes": [ { "name", "type", "visible", "xf": [16], "material": i,
//                  "source": "model.obj", "sourceIndex": k, "geometry": {...},
//                  "children": [...] } ] }
// Aynı malzemeyi paylaşan düğümler "materials" tablosunda tek kayda işaret eder.
#include "scene/project_io.h"
#include "volumes/vdb_file.h"
#include "scene/camera_animation.h"
#include "scene/mesh_binary.h"
#include "scene/model_import.h"
#include "scene/project_camera.h"
#include "scene/material_graph.h"
#include "scene/material_library.h"
#include "materials/disney.h"
#include "materials/dielectric.h"
#include "materials/hair_bsdf.h"
#include "materials/lambertian.h"
#include "materials/mirror.h"
#include "geometry/hair_curves.h"
#include "geometry/mesh.h"
#include "core/platform/path.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace photon {

namespace {

using json = nlohmann::json;
namespace fs = std::filesystem;

// ponytail: 512 MB üstü proje reddedilir (yerinde geometri gömülen dev projeler için sınır).
constexpr uintmax_t kMaxProjectBytes = 512ull * 1024ull * 1024ull;

// İç içe geçme sınırı: yükleme özyinelemelidir, sınırsız derinlik yığını taşırıp programı kapatırdı.
constexpr int kMaxJsonDepth = 1024;

bool tooDeep(const std::string& text) {
    int depth = 0;
    bool quoted = false;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '\\') ++i;
            else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == '{' || c == '[') {
            if (++depth > kMaxJsonDepth) return true;
        } else if (c == '}' || c == ']') --depth;
    }
    return false;
}

json vec3(const Vec3f& v) { return json::array({v.x, v.y, v.z}); }
json col3(const Color3f& c) { return json::array({c.r, c.g, c.b}); }

Vec3f readVec3(const json& j, const char* key, const Vec3f& def) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_array() || it->size() < 3) return def;
    return Vec3f((*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>());
}

Color3f readCol3(const json& j, const char* key, const Color3f& def) {
    Vec3f v = readVec3(j, key, Vec3f(def.r, def.g, def.b));
    return Color3f(v.x, v.y, v.z);
}

// Yol, proje klasörüne göre göreli yazılabiliyorsa göreli; değilse mutlak.
std::string relPath(const std::string& p, const fs::path& base) {
    if (p.empty()) return p;
    std::error_code ec;
    const fs::path abs = fs::absolute(pathFromUtf8(p), ec);
    const fs::path rel = fs::relative(abs, base, ec); // farklı sürücüde boş döner
    const fs::path& chosen = (ec || rel.empty()) ? abs : rel;
    const std::u8string s = chosen.generic_u8string(); // '/' ayırıcı: dosya taşınabilir
    return std::string(s.begin(), s.end());
}

/// Yazarken bir dosya yolunun nasıl kaydedileceği: proje klasörüne göreli (normal) ya da paket
/// içi ad (paketlemede dosya pakete alınır).
struct PathMap {
    fs::path base;
    const ProjectWriteHooks* hooks = nullptr;
    std::string operator()(const std::string& p) const {
        if (p.empty()) return p;
        if (hooks && hooks->mapAsset) return hooks->mapAsset(p);
        return relPath(p, base);
    }
};

/// Paket okunurken doğru: başkasından gelen dosya bu bilgisayarın ya da ağın dosyalarını açtıramasın.
thread_local bool t_confined = false;

std::string resolvePath(const std::string& p, const fs::path& base) {
    if (p.empty()) return p;
    fs::path fp = pathFromUtf8(p);
    if (t_confined) {
        const fs::path rel = fp.lexically_normal();
        // Klasörün dışını gösteren yol eksik dosya sayılır; adı uyarıda görünür.
        if (rel.has_root_path() || *rel.begin() == "..") return pathToUtf8(base / "eksik" / rel.filename());
    }
    if (fp.is_absolute()) return p;
    return pathToUtf8((base / fp).lexically_normal());
}

json transformJson(const Transform& xf) {
    json a = json::array();
    const Mat4f& m = xf.matrix();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) a.push_back(m(r, c));
    return a;
}

float clampScaleComponent(float s) {
    if (!std::isfinite(s)) return 1.0f;
    if (std::abs(s) < 1e-6f) return s < 0.0f ? -1e-6f : 1e-6f;
    return s;
}

Transform readTransform(const json& j) {
    auto it = j.find("xf");
    if (it == j.end() || !it->is_array() || it->size() != 16) return Transform{};
    Mat4f m = Mat4f::identity();
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float v = (*it)[static_cast<size_t>(r * 4 + c)].get<float>();
            if (!std::isfinite(v)) return Transform{};
            m(r, c) = v;
        }
    }
    // Dejenere sıfır/tekil ölçek sütunlarını kenetle (F1.41: terslenebilir dönüşüm garantisi).
    for (int c = 0; c < 3; ++c) {
        const float lenSq = m(0, c) * m(0, c) + m(1, c) * m(1, c) + m(2, c) * m(2, c);
        if (lenSq < 1e-12f) {
            m(0, c) = (c == 0) ? 1e-6f : 0.0f;
            m(1, c) = (c == 1) ? 1e-6f : 0.0f;
            m(2, c) = (c == 2) ? 1e-6f : 0.0f;
        }
    }
    return Transform(m);
}

// ── Malzemeler ───────────────────────────────────────────────────────────

json labelJson(const Label& l, const PathMap& paths) {
    const char* projStr = l.projection == Label::Projection::Cylindrical ? "cylindrical"
                        : l.projection == Label::Projection::Spherical   ? "spherical"
                                                                         : "planar";
    return {{"image", paths(l.image)},   {"projection", projStr},      {"center", vec3(l.center)},
            {"normal", vec3(l.normal)},  {"up", vec3(l.up)},           {"width", l.width},
            {"rotation", l.rotation},    {"depth", l.depth},           {"flip", l.flip},
            {"twoSided", l.twoSided},    {"opacity", l.opacity},       {"roughness", l.roughness},
            {"metallic", l.metallic},    {"specular", l.specular}};
}

Label labelFromJson(const json& j, const fs::path& base) {
    Label l;
    const std::string proj = j.value("projection", std::string("planar"));
    if (proj == "cylindrical") l.projection = Label::Projection::Cylindrical;
    else if (proj == "spherical") l.projection = Label::Projection::Spherical;
    else l.projection = Label::Projection::Planar;
    l.center = readVec3(j, "center", l.center);
    l.normal = readVec3(j, "normal", l.normal);
    l.up = readVec3(j, "up", l.up);
    l.width = j.value("width", l.width);
    l.rotation = j.value("rotation", l.rotation);
    l.depth = j.value("depth", l.depth);
    l.flip = j.value("flip", l.flip);
    l.twoSided = j.value("twoSided", l.twoSided);
    l.opacity = j.value("opacity", l.opacity);
    l.roughness = j.value("roughness", l.roughness);
    l.metallic = j.value("metallic", l.metallic);
    l.specular = j.value("specular", l.specular);
    l.loadImage(resolvePath(j.value("image", std::string()), base)); // kayıp dosya: etiket kalır, görünmez
    return l;
}

json materialJsonBody(const Material& mat, const PathMap& paths);

/// Tür alanları + etiketler (her malzeme türünde; varsa).
json materialJson(const Material& mat, const PathMap& paths) {
    json j = materialJsonBody(mat, paths);
    if (mat.hasLabels()) {
        json arr = json::array();
        for (const Label& l : mat.labels()) arr.push_back(labelJson(l, paths));
        j["labels"] = std::move(arr);
    }
    return j;
}

json materialJsonBody(const Material& mat, const PathMap& paths) {
    json j;
    SurfaceInteraction si;
    if (const auto* d = dynamic_cast<const DisneyMaterial*>(&mat)) {
        j["type"] = "disney";
        j["baseColor"] = col3(d->baseColor());
        j["metallic"] = d->metallic();
        j["roughness"] = d->roughness();
        j["specular"] = d->specular();
        j["clearCoat"] = d->clearCoat();
        j["clearCoatRoughness"] = d->clearCoatRoughness();
        j["anisotropy"] = d->anisotropy();
        j["sheen"] = d->sheen();
        j["diffuseTransmission"] = d->diffuseTransmission();
        j["emission"] = col3(d->emission());
        json maps = json::object();
        const MaterialPreset preset = MaterialLibrary::presetFromMaterial(mat, "");
        for (const auto& [key, map] : presetMapSlots(preset))
            if (!map.empty()) maps[key] = paths(map);
        if (!maps.empty()) j["maps"] = maps;
        j["mapping"] = d->textureMapping() == DisneyMaterial::TextureMapping::Box ? "box" : "uv";
        j["texScale"] = d->textureScale();
        presetAdvancedToJson(preset, j);
    } else if (const auto* g = dynamic_cast<const Dielectric*>(&mat)) {
        j["type"] = "glass";
        j["ior"] = g->ior();
        j["tint"] = col3(g->tint());
        j["roughness"] = g->roughness();
        presetAdvancedToJson(MaterialLibrary::presetFromMaterial(mat, ""), j);
    } else if (const auto* h = dynamic_cast<const HairMaterial*>(&mat)) {
        j["type"] = "hair";
        j["sigmaA"] = col3(h->sigmaA());
        j["betaM"] = h->betaM();
        j["betaN"] = h->betaN();
        j["alphaDeg"] = h->alphaDeg();
        j["ior"] = h->ior();
    } else if (const auto* l = dynamic_cast<const Lambertian*>(&mat)) {
        j["type"] = "lambert";
        j["albedo"] = col3(l->albedo());
        j["emission"] = col3(l->emitted(si));
    } else if (const auto* m = dynamic_cast<const Mirror*>(&mat)) {
        j["type"] = "mirror";
        j["color"] = col3(m->reflectance());
    } else {
        j["type"] = "unknown";
    }
    return j;
}

std::shared_ptr<Material> materialFromJsonBody(const json& j, const fs::path& base);

std::shared_ptr<Material> materialFromJson(const json& j, const fs::path& base) {
    std::shared_ptr<Material> m = materialFromJsonBody(j, base);
    if (auto it = j.find("labels"); m && it != j.end() && it->is_array())
        for (const json& lj : *it)
            if (lj.is_object()) m->labels().push_back(labelFromJson(lj, base));
    return m;
}

std::shared_ptr<Material> materialFromJsonBody(const json& j, const fs::path& base) {
    const std::string type = j.value("type", std::string("disney"));
    // Gelişmiş alanlar (SSS, cam hacmi, dispersiyon, ince film, pullar) preset ile aynı anahtarlar.
    auto applyAdvanced = [&j](Material& m) {
        MaterialPreset p = MaterialLibrary::presetFromMaterial(m, "");
        presetAdvancedFromJson(j, p);
        MaterialLibrary::applyAdvanced(p, m);
    };
    if (type == "glass") {
        auto g = std::make_shared<Dielectric>(j.value("ior", 1.5f), readCol3(j, "tint", Color3f(1.0f)),
                                              j.value("roughness", 0.0f));
        applyAdvanced(*g);
        return g;
    }
    if (type == "hair") {
        return std::make_shared<HairMaterial>(readCol3(j, "sigmaA", Color3f(0.2f, 0.35f, 0.7f)),
                                              j.value("betaM", 0.3f), j.value("betaN", 0.3f),
                                              j.value("alphaDeg", 2.0f), j.value("ior", 1.55f));
    }
    if (type == "lambert") {
        return std::make_shared<Lambertian>(readCol3(j, "albedo", Color3f(0.8f)),
                                            readCol3(j, "emission", Color3f::black()));
    }
    if (type == "mirror") {
        return std::make_shared<Mirror>(readCol3(j, "color", Color3f(0.95f)));
    }
    auto d = std::make_shared<DisneyMaterial>(readCol3(j, "baseColor", Color3f(0.8f)), j.value("metallic", 0.0f),
                                              j.value("roughness", 0.5f), j.value("specular", 0.5f));
    d->setClearCoat(j.value("clearCoat", 0.0f));
    d->setClearCoatRoughness(j.value("clearCoatRoughness", 0.03f));
    d->setAnisotropy(j.value("anisotropy", 0.0f));
    d->setSheen(j.value("sheen", 0.0f));
    d->setDiffuseTransmission(j.value("diffuseTransmission", 0.0f));
    d->setEmission(readCol3(j, "emission", Color3f::black()));
    d->setTextureMapping(j.value("mapping", std::string("uv")) == "box" ? DisneyMaterial::TextureMapping::Box
                                                                         : DisneyMaterial::TextureMapping::UV);
    d->setTextureScale(j.value("texScale", 1.0f));
    MaterialPreset files;
    presetAdvancedFromJson(j, files); // önce: grafiğin dosyaları da "maps" listesindedir
    if (auto maps = j.find("maps"); maps != j.end() && maps->is_object())
        for (auto& [key, map] : presetMapSlots(files))
            if (auto it = maps->find(key); it != maps->end() && it->is_string()) *map = resolvePath(it->get<std::string>(), base);
            else *map = resolvePath(*map, base);
    d->setPbrMaps(files.pbr); // haritalardan önce: kanal seçimi yüklemede uygulanır
    if (!files.albedoMap.empty()) d->setAlbedoMap(files.albedoMap);
    if (!files.normalMap.empty()) d->setNormalMap(files.normalMap);
    if (!files.roughnessMap.empty()) d->setRoughnessMap(files.roughnessMap);
    if (!files.metalnessMap.empty()) d->setMetalnessMap(files.metalnessMap);
    if (!files.opacityMap.empty()) d->setOpacityMap(files.opacityMap);
    if (!files.emissionMap.empty()) d->setEmissionMap(files.emissionMap);
    if (!files.displacementMap.empty()) d->setDisplacementMap(files.displacementMap);
    applyAdvanced(*d);
    d->setGraph(files.graph);
    ensureGraphMaps(*d); // pişen dokuların önbelleği silinmişse ya da proje başka bilgisayardan geldiyse
    return d;
}

// ── Düğümler ─────────────────────────────────────────────────────────────

struct SaveCtx {
    PathMap paths;
    std::unordered_map<const Material*, int> materialIndex;
    std::unordered_set<uint64_t> linkedUids;
    json materials = json::array();

    int materialId(const std::shared_ptr<Material>& m) {
        if (!m) return -1;
        auto it = materialIndex.find(m.get());
        if (it != materialIndex.end()) return it->second;
        const int id = static_cast<int>(materials.size());
        materials.push_back(materialJson(*m, paths));
        materialIndex[m.get()] = id;
        return id;
    }
};

json volumeParamsJson(const VolumeParams& p) {
    json j;
    j["densityGrid"] = p.densityGrid;
    j["temperatureGrid"] = p.temperatureGrid;
    j["emissionGrid"] = p.emissionGrid;
    j["density"] = p.density;
    j["albedo"] = col3(p.albedo);
    j["anisotropy"] = p.anisotropy;
    j["emissionStrength"] = p.emissionStrength;
    j["emissionColor"] = col3(p.emissionColor);
    j["blackbody"] = p.blackbodyIntensity;
    j["blackbodyTint"] = col3(p.blackbodyTint);
    j["temperatureScale"] = p.temperatureScale;
    j["temperatureOffset"] = p.temperatureOffset;
    return j;
}

VolumeParams volumeParamsFromJson(const json& j) {
    VolumeParams p;
    p.densityGrid = j.value("densityGrid", p.densityGrid);
    p.temperatureGrid = j.value("temperatureGrid", p.temperatureGrid);
    p.emissionGrid = j.value("emissionGrid", p.emissionGrid);
    p.density = j.value("density", p.density);
    p.albedo = readCol3(j, "albedo", p.albedo);
    p.anisotropy = j.value("anisotropy", p.anisotropy);
    p.emissionStrength = j.value("emissionStrength", p.emissionStrength);
    p.emissionColor = readCol3(j, "emissionColor", p.emissionColor);
    p.blackbodyIntensity = j.value("blackbody", p.blackbodyIntensity);
    p.blackbodyTint = readCol3(j, "blackbodyTint", p.blackbodyTint);
    p.temperatureScale = j.value("temperatureScale", p.temperatureScale);
    p.temperatureOffset = j.value("temperatureOffset", p.temperatureOffset);
    return p;
}

constexpr const char* kUvModes[] = {"original", "box", "planar", "cylindrical", "spherical"};

json nodeJson(const SceneNode& n, SaveCtx& ctx, bool insideSource) {
    json j;
    j["name"] = n.name;
    j["visible"] = n.visible;
    if (n.visibilityMask != VisAll) j["visibility"] = static_cast<int>(n.visibilityMask);
    if (ctx.linkedUids.count(n.uid) > 0) j["linkUid"] = n.uid;
    j["xf"] = transformJson(n.localTransform);
    if (!n.transformTrack.empty()) {
        json keys = json::array();
        for (const TransformKey& k : n.transformTrack.keys) {
            keys.push_back({{"t", k.time}, {"p", vec3(k.pos)}, {"r", vec3(k.rotEulerDeg)}, {"s", vec3(k.scale)}});
        }
        j["transformKeys"] = std::move(keys);
        if (!n.transformTrack.smooth) j["transformSmooth"] = false;
    }
    switch (n.type) {
        case SceneNodeType::Group: j["type"] = "group"; break;
        case SceneNodeType::Mesh: j["type"] = "mesh"; break;
        case SceneNodeType::Sphere: j["type"] = "sphere"; break;
        case SceneNodeType::Light: j["type"] = "light"; break;
        case SceneNodeType::Volume: j["type"] = "volume"; break;
        case SceneNodeType::Hair: j["type"] = "hair"; break;
    }
    if (n.material) j["material"] = ctx.materialId(n.material);
    // Paketleme: her mesh ikili saklanır, kaynak dosya bağı yazılmaz (paket kendi kendine yeter).
    const bool packaging = ctx.paths.hooks && ctx.paths.hooks->storeMesh;
    if (!packaging && !n.sourcePath.empty()) {
        j["source"] = relPath(n.sourcePath, ctx.paths.base);
        // 2: içe aktarma dosyanın düğüm ağacıyla (glTF 2026-11'den önce düz liste kaydediliyordu).
        if (!n.legacyFlatImport) j["layout"] = 2;
        if (n.cadQuality >= 0) j["tessellation"] = n.cadQuality;
    }
    if (!packaging && n.sourceIndex >= 0) j["sourceIndex"] = n.sourceIndex;
    if (!n.sourceMaterial.empty()) j["srcMaterial"] = n.sourceMaterial; // şablonlar için (paketlemede kaynak yok)
    // Patlatılmış görünüm: "xf" ötelemeyi içerir; öteleme ayrıca yazılır ki birleşik konum geri alınabilsin.
    if (n.explodeOffset.x != 0.0f || n.explodeOffset.y != 0.0f || n.explodeOffset.z != 0.0f)
        j["explodeOffset"] = vec3(n.explodeOffset);
    if (n.explodeStep > 0) j["explodeStep"] = n.explodeStep;
    if (n.hasPivot) j["pivot"] = vec3(n.pivot); // özel pivot, düğümün yerel uzayında
    // Üretilmiş UV: geometri asıl UV'leriyle yazılır, açılışta yeniden üretilir.
    if (const UvProjection& u = n.uvProjection; u.active())
        j["uvProjection"] = {{"mode", kUvModes[static_cast<int>(u.mode)]}, {"axis", u.axis}, {"tile", u.tile}, {"scale", vec3(u.scale)}};
    if (const ExplodeSettings& e = n.explode; e.amount > 0.0f) {
        static const char* kDir[] = {"radial", "x", "y", "z"};
        static const char* kLevel[] = {"children", "parts", "tree"};
        j["explode"] = {{"amount", e.amount},
                        {"spread", e.spread},
                        {"direction", kDir[static_cast<int>(e.direction)]},
                        {"level", kLevel[static_cast<int>(e.level)]},
                        {"anchorLargest", e.anchorLargest},
                        {"keepGround", e.keepGround}};
    }
    if (n.type == SceneNodeType::Sphere) j["radius"] = n.sphereRadius;
    if (n.type == SceneNodeType::Hair && n.hair && n.hair->segmentCount() > 0) {
        json strands = json::array();
        const auto& pts = n.hair->points();
        const auto& segs = n.hair->segmentStarts();
        const auto& sids = n.hair->strandIds();
        size_t s = 0;
        while (s < segs.size()) {
            const uint32_t sid = sids[s];
            json st = json::array();
            const Vec4f& pFirst = pts[segs[s]];
            st.push_back(pFirst.x); st.push_back(pFirst.y); st.push_back(pFirst.z); st.push_back(pFirst.w);
            while (s < segs.size() && sids[s] == sid) {
                const Vec4f& pNext = pts[segs[s] + 1];
                st.push_back(pNext.x); st.push_back(pNext.y); st.push_back(pNext.z); st.push_back(pNext.w);
                ++s;
            }
            strands.push_back(std::move(st));
        }
        j["hair"] = {{"strands", std::move(strands)}};
    }
    if (n.type == SceneNodeType::Volume) {
        // .vdb yolu proje klasörüne göreli (paketlemede dosya pakete alınır).
        if (!n.volumePath.empty()) j["vdb"] = ctx.paths(n.volumePath);
        j["volume"] = volumeParamsJson(n.volumeParams);
    }
    if (packaging && n.type == SceneNodeType::Mesh && n.mesh) {
        j["geometry"] = {{"bin", ctx.paths.hooks->storeMesh(*n.sourceMesh())}};
    } else if (n.type == SceneNodeType::Mesh && n.mesh && !(insideSource && n.sourceIndex >= 0)) {
        // Kaynak dosyadan gelmeyen mesh'lerin geometrisi projeye gömülür (ör. Cornell kutusu).
        json g;
        json p = json::array(), nn = json::array(), uv = json::array(), idx = json::array();
        const TriangleMesh& mesh = *n.sourceMesh();
        for (const auto& v : mesh.positions()) { p.push_back(v.x); p.push_back(v.y); p.push_back(v.z); }
        for (const auto& v : mesh.normals()) { nn.push_back(v.x); nn.push_back(v.y); nn.push_back(v.z); }
        for (const auto& v : mesh.uvs()) { uv.push_back(v.x); uv.push_back(v.y); }
        for (uint32_t i : mesh.indices()) idx.push_back(i);
        g["p"] = std::move(p);
        g["n"] = std::move(nn);
        g["uv"] = std::move(uv);
        g["i"] = std::move(idx);
        j["geometry"] = std::move(g);
    }
    const bool source = !packaging && (insideSource || !n.sourcePath.empty());
    json children = json::array();
    for (const auto& c : n.children) children.push_back(nodeJson(*c, ctx, source));
    if (!children.empty()) j["children"] = std::move(children);
    return j;
}

struct LoadCtx {
    fs::path base;
    std::vector<std::shared_ptr<Material>> materials;
    std::unordered_map<uint64_t, uint64_t> uidRemap;
    std::vector<std::string> warnings;
};

void applyCommon(SceneNode& n, const json& j, LoadCtx& ctx) {
    n.name = j.value("name", n.name);
    n.visible = j.value("visible", true);
    n.visibilityMask = static_cast<uint8_t>(j.value("visibility", static_cast<int>(VisAll)) & VisAll);
    if (auto lu = j.find("linkUid"); lu != j.end() && lu->is_number_unsigned()) {
        ctx.uidRemap[lu->get<uint64_t>()] = n.uid;
    }
    n.localTransform = readTransform(j);
    n.sourceMaterial = j.value("srcMaterial", n.sourceMaterial);
    n.explodeOffset = readVec3(j, "explodeOffset", Vec3f(0.0f));
    n.explodeStep = std::max(0, j.value("explodeStep", 0));
    n.hasPivot = j.contains("pivot");
    n.pivot = readVec3(j, "pivot", Vec3f(0.0f));
    if (auto uj = j.find("uvProjection"); uj != j.end() && uj->is_object()) {
        UvProjection u;
        const std::string mode = uj->value("mode", std::string("original"));
        for (int i = 0; i < 5; ++i)
            if (mode == kUvModes[i]) u.mode = static_cast<UvProjection::Mode>(i);
        u.axis = std::clamp(uj->value("axis", 1), 0, 2);
        u.tile = std::max(0.0f, uj->value("tile", 0.0f));
        u.scale = readVec3(*uj, "scale", Vec3f(1.0f));
        n.setUvProjection(u); // gömülü geometri henüz okunmadıysa yalnız ayar saklanır
    }
    n.explode = ExplodeSettings{};
    if (auto ej = j.find("explode"); ej != j.end() && ej->is_object()) {
        ExplodeSettings& e = n.explode;
        e.amount = std::clamp(ej->value("amount", 0.0f), 0.0f, 1.0f);
        e.spread = std::clamp(ej->value("spread", e.spread), 0.0f, 10.0f);
        const std::string dir = ej->value("direction", std::string("radial"));
        e.direction = dir == "x"   ? ExplodeSettings::Direction::AxisX
                      : dir == "y" ? ExplodeSettings::Direction::AxisY
                      : dir == "z" ? ExplodeSettings::Direction::AxisZ
                                   : ExplodeSettings::Direction::Radial;
        const std::string level = ej->value("level", std::string("children"));
        e.level = level == "parts"  ? ExplodeSettings::Level::Parts
                  : level == "tree" ? ExplodeSettings::Level::Hierarchical
                                    : ExplodeSettings::Level::Children;
        e.anchorLargest = ej->value("anchorLargest", e.anchorLargest);
        e.keepGround = ej->value("keepGround", e.keepGround);
    }
    n.transformTrack = TransformTrack{};
    if (auto tk = j.find("transformKeys"); tk != j.end() && tk->is_array()) {
        n.transformTrack.smooth = j.value("transformSmooth", true);
        for (const auto& kj : *tk) {
            if (!kj.is_object()) continue;
            TransformKey k;
            k.time = kj.value("t", 0.0f);
            k.pos = readVec3(kj, "p", Vec3f(0.0f));
            k.rotEulerDeg = readVec3(kj, "r", Vec3f(0.0f));
            const Vec3f rawS = readVec3(kj, "s", Vec3f(1.0f));
            k.scale = Vec3f(clampScaleComponent(rawS.x),
                            clampScaleComponent(rawS.y),
                            clampScaleComponent(rawS.z));
            n.transformTrack.setKey(k);
        }
    }
    const int mi = j.value("material", -1);
    if (mi >= 0 && mi < static_cast<int>(ctx.materials.size())) n.material = ctx.materials[static_cast<size_t>(mi)];
}

std::shared_ptr<TriangleMesh> meshFromJson(const json& g, const Material* mat, LoadCtx& ctx) {
    if (auto bin = g.find("bin"); bin != g.end() && bin->is_string()) {
        // Paket: ikili mesh dosyası (proje klasörüne göreli).
        std::string err;
        auto mesh = readMeshBinaryFile(resolvePath(bin->get<std::string>(), ctx.base), mat, &err);
        if (!mesh) ctx.warnings.push_back(err + ": " + bin->get<std::string>());
        return mesh;
    }
    std::vector<Vec3f> p, n;
    std::vector<Vec2f> uv;
    std::vector<uint32_t> idx;
    const auto& P = g.value("p", json::array());
    const auto& N = g.value("n", json::array());
    const auto& U = g.value("uv", json::array());
    const auto& I = g.value("i", json::array());
    for (size_t i = 0; i + 2 < P.size(); i += 3) p.emplace_back(P[i].get<float>(), P[i + 1].get<float>(), P[i + 2].get<float>());
    for (size_t i = 0; i + 2 < N.size(); i += 3) n.emplace_back(N[i].get<float>(), N[i + 1].get<float>(), N[i + 2].get<float>());
    for (size_t i = 0; i + 1 < U.size(); i += 2) uv.emplace_back(U[i].get<float>(), U[i + 1].get<float>());
    for (const auto& v : I) {
        const uint32_t k = v.get<uint32_t>();
        if (k >= p.size()) return nullptr; // bozuk dosya: sınır dışı indeks
        idx.push_back(k);
    }
    if (p.empty() || idx.size() % 3 != 0) return nullptr;
    if (n.size() != p.size()) n.clear();
    if (uv.size() != p.size()) uv.clear();
    return std::make_shared<TriangleMesh>(p, n, uv, idx, mat);
}

std::unique_ptr<SceneNode> nodeFromJson(const json& j, LoadCtx& ctx);

// İçe aktarılmış model grubu: dosya yeniden okunur ve kayıttaki ağaç yeniden kurulur. Dosyadan
// gelen mesh düğümleri (sourceIndex) taze içe aktarmadan alınır, ayarları (ad, dönüşüm, malzeme)
// kayıttan uygulanır; ara gruplar (FBX/Alembic hiyerarşisi ya da kullanıcının kurduğu gruplar)
// kayıttan oluşturulur. Kayıtta olmayan parçalar (kullanıcının sildikleri) atılır. Eski projeler
// (düz liste) de aynı yoldan açılır.
void collectSourceMeshes(std::unique_ptr<SceneNode>& node, std::unordered_map<int, std::unique_ptr<SceneNode>>& pool) {
    std::vector<std::unique_ptr<SceneNode>> kids = std::move(node->children);
    node->children.clear();
    for (auto& c : kids) {
        if (c->sourceIndex >= 0 && c->type == SceneNodeType::Mesh) {
            const int k = c->sourceIndex;
            collectSourceMeshes(c, pool); // (mesh yaprağıdır; yine de altını boşalt)
            c->parent = nullptr;
            pool[k] = std::move(c);
        } else {
            collectSourceMeshes(c, pool);
        }
    }
}

void rebuildSourceChildren(const json& children, SceneNode& parent,
                           std::unordered_map<int, std::unique_ptr<SceneNode>>& pool, LoadCtx& ctx) {
    for (const auto& cj : children) {
        const int k = cj.value("sourceIndex", -1);
        if (k >= 0) {
            auto it = pool.find(k);
            if (it == pool.end() || !it->second) {
                // Kaynak dosya değişti: parça artık yok. Gömülü geometrisi varsa (kopya) onu kullan.
                if (auto extra = nodeFromJson(cj, ctx)) parent.addChild(std::move(extra));
                continue;
            }
            std::unique_ptr<SceneNode> node = std::move(it->second);
            pool.erase(it);
            applyCommon(*node, cj, ctx);
            SceneNode* added = parent.addChild(std::move(node));
            rebuildSourceChildren(cj.value("children", json::array()), *added, pool, ctx);
            continue;
        }
        if (!cj.contains("source") && cj.value("type", std::string("group")) == "group") {
            auto g = std::make_unique<SceneNode>("Grup", SceneNodeType::Group);
            applyCommon(*g, cj, ctx);
            SceneNode* added = parent.addChild(std::move(g));
            rebuildSourceChildren(cj.value("children", json::array()), *added, pool, ctx);
            continue;
        }
        if (auto extra = nodeFromJson(cj, ctx)) parent.addChild(std::move(extra));
    }
}

std::unique_ptr<SceneNode> sourceGroupFromJson(const json& j, LoadCtx& ctx) {
    // savePackage kaynak model yazmaz, geometri paketin içindedir. Bağlı model bir Maya ya da 3ds Max dosyası
    // olabilir; onu açmak o programı, dosyadaki betiklerle birlikte, başkasının isteğiyle çalıştırmak olurdu.
    if (t_confined) {
        ctx.warnings.push_back("Paketteki kaynak model bağlantısı açılmadı: " + j.value("name", std::string("adsız")));
        return nullptr;
    }
    const std::string src = resolvePath(j.value("source", std::string()), ctx.base);
    std::string err;
    ModelImportOptions options;
    std::string ext = pathToUtf8(pathFromUtf8(src).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    options.legacyFlatGltf = (ext == ".gltf" || ext == ".glb") && j.value("layout", 1) < 2;
    // CAD: aynı kalitede yeniden üçgenlenir (parça sırası kaliteden bağımsız, sourceIndex eşleşir).
    options.cadQuality = static_cast<CadQuality>(std::clamp(j.value("tessellation", 1), 0, 3));
    std::unique_ptr<SceneNode> group = importModelFile(src, &err, options);
    if (!group) {
        ctx.warnings.push_back(err);
        return nullptr;
    }
    applyCommon(*group, j, ctx);
    std::unordered_map<int, std::unique_ptr<SceneNode>> pool;
    collectSourceMeshes(group, pool);
    rebuildSourceChildren(j.value("children", json::array()), *group, pool, ctx);
    return group;
}

std::unique_ptr<SceneNode> nodeFromJson(const json& j, LoadCtx& ctx) {
    if (j.contains("source")) return sourceGroupFromJson(j, ctx);
    const std::string type = j.value("type", std::string("group"));
    std::unique_ptr<SceneNode> n;
    if (type == "mesh") {
        n = std::make_unique<SceneNode>("Mesh", SceneNodeType::Mesh);
        applyCommon(*n, j, ctx);
        if (j.contains("geometry")) n->mesh = meshFromJson(j["geometry"], n->material.get(), ctx);
        if (!n->mesh) return nullptr;
        if (n->uvProjection.active()) n->setUvProjection(n->uvProjection);
    } else if (type == "sphere") {
        n = std::make_unique<SceneNode>("Küre", SceneNodeType::Sphere);
        applyCommon(*n, j, ctx);
        n->sphereRadius = j.value("radius", 1.0f);
    } else if (type == "hair") {
        n = std::make_unique<SceneNode>("Saç", SceneNodeType::Hair);
        applyCommon(*n, j, ctx);
        auto hair = std::make_shared<HairCurves>(n->material.get());
        if (auto hj = j.find("hair"); hj != j.end() && hj->is_object()) {
            if (auto sj = hj->find("strands"); sj != hj->end() && sj->is_array()) {
                for (const auto& st : *sj) {
                    if (!st.is_array() || st.size() < 8) continue;
                    std::vector<Vec3f> pos;
                    std::vector<float> rad;
                    for (size_t i = 0; i + 3 < st.size(); i += 4) {
                        pos.emplace_back(st[i].get<float>(), st[i + 1].get<float>(), st[i + 2].get<float>());
                        rad.push_back(st[i + 3].get<float>());
                    }
                    if (pos.size() >= 2) hair->addStrand(pos, rad);
                }
            }
        }
        hair->build();
        n->hair = std::move(hair);
    } else if (type == "volume") {
        // Dosya bulunamazsa düğüm (yolu ve ayarlarıyla) yine kurulur: yeniden kayıt onu kaybetmez.
        n = std::make_unique<SceneNode>("Hacim", SceneNodeType::Volume);
        applyCommon(*n, j, ctx);
        n->volumePath = resolvePath(j.value("vdb", std::string()), ctx.base);
        if (auto vp = j.find("volume"); vp != j.end() && vp->is_object()) n->volumeParams = volumeParamsFromJson(*vp);
        if (!n->volumePath.empty()) {
            std::string err;
            n->volume = loadVdbShared(n->volumePath, &err);
            if (!n->volume) ctx.warnings.push_back(err);
        }
    } else {
        n = std::make_unique<SceneNode>("Grup", SceneNodeType::Group);
        applyCommon(*n, j, ctx);
    }
    for (const auto& c : j.value("children", json::array())) {
        if (auto child = nodeFromJson(c, ctx)) n->addChild(std::move(child));
    }
    return n;
}

// ── Işık ve ortam ────────────────────────────────────────────────────────

const char* lightTypeName(LightDesc::Type t) {
    switch (t) {
        case LightDesc::Type::Directional: return "directional";
        case LightDesc::Type::Point: return "point";
        case LightDesc::Type::Spot: return "spot";
        case LightDesc::Type::Area: break;
    }
    return "area";
}

const char* linkModeName(LightLinkSet::Mode m) {
    switch (m) {
        case LightLinkSet::Mode::Include: return "include";
        case LightLinkSet::Mode::Exclude: return "exclude";
        case LightLinkSet::Mode::All: break;
    }
    return "all";
}

LightLinkSet::Mode linkModeFromName(const std::string& s) {
    if (s == "include") return LightLinkSet::Mode::Include;
    if (s == "exclude") return LightLinkSet::Mode::Exclude;
    return LightLinkSet::Mode::All;
}

json lightJson(const LightDesc& d, const PathMap& paths) {
    json j;
    j["type"] = lightTypeName(d.type);
    j["name"] = d.name;
    j["enabled"] = d.enabled;
    j["color"] = col3(d.color);
    if (d.temperatureK > 0.0f) j["temperature"] = d.temperatureK;
    j["intensity"] = d.intensity;
    j["position"] = vec3(d.position);
    j["target"] = vec3(d.target);
    j["width"] = d.width;
    j["height"] = d.height;
    if (d.type == LightDesc::Type::Area) {
        j["shape"] = d.areaShape == LightDesc::AreaShape::Disk ? "disk"
                   : d.areaShape == LightDesc::AreaShape::Tube ? "tube"
                                                               : "rectangle";
        j["twoSided"] = d.twoSided;
    }
    if (d.type == LightDesc::Type::Point && d.radius > 0.0f) j["radius"] = d.radius;
    j["azimuth"] = d.azimuthDeg;
    j["elevation"] = d.elevationDeg;
    j["visibleToCamera"] = d.visibleToCamera;
    if (d.type == LightDesc::Type::Spot) {
        j["coneAngle"] = d.coneAngleDeg;
        j["coneBlend"] = d.coneBlend;
        if (!d.iesPath.empty()) j["ies"] = paths(d.iesPath);
    }
    if (!d.lightGroup.empty()) j["lightGroup"] = d.lightGroup;
    if (d.mixGain != 1.0f) j["mixGain"] = d.mixGain;
    if (d.mixTint.r != 1.0f || d.mixTint.g != 1.0f || d.mixTint.b != 1.0f) j["mixTint"] = col3(d.mixTint);
    if (!d.lightLink.isDefault()) {
        json ll;
        if (d.lightLink.mode != LightLinkSet::Mode::All) {
            ll["mode"] = linkModeName(d.lightLink.mode);
            ll["nodes"] = d.lightLink.nodeUids;
        }
        if (d.lightLink.shadowMode != LightLinkSet::Mode::All) {
            ll["shadowMode"] = linkModeName(d.lightLink.shadowMode);
            ll["shadowNodes"] = d.lightLink.shadowNodeUids;
        }
        j["lightLink"] = std::move(ll);
    }
    return j;
}

LightDesc lightFromJson(const json& j, const fs::path& base, const std::unordered_map<uint64_t, uint64_t>& uidRemap) {
    LightDesc d;
    const std::string t = j.value("type", std::string("area"));
    d.type = t == "directional" ? LightDesc::Type::Directional
           : t == "point"       ? LightDesc::Type::Point
           : t == "spot"        ? LightDesc::Type::Spot
                                : LightDesc::Type::Area;
    d.name = j.value("name", d.name);
    d.enabled = j.value("enabled", true);
    d.color = readCol3(j, "color", d.color);
    d.temperatureK = std::clamp(j.value("temperature", 0.0f), 0.0f, 25000.0f);
    d.intensity = j.value("intensity", d.intensity);
    d.position = readVec3(j, "position", d.position);
    d.target = readVec3(j, "target", d.target);
    d.width = j.value("width", d.width);
    d.height = j.value("height", d.height);
    const std::string shape = j.value("shape", std::string("rectangle"));
    d.areaShape = shape == "disk" ? LightDesc::AreaShape::Disk
                : shape == "tube" ? LightDesc::AreaShape::Tube
                                  : LightDesc::AreaShape::Rectangle;
    // 0.5 ve öncesinde alan ışıkları hep iki yüzlüydü; anahtar yoksa öyle kalır.
    d.twoSided = j.value("twoSided", true);
    d.radius = std::max(0.0f, j.value("radius", 0.0f));
    d.azimuthDeg = j.value("azimuth", d.azimuthDeg);
    d.elevationDeg = j.value("elevation", d.elevationDeg);
    // 0.2 öncesi projelerde alan ışıkları kameraya hep görünürdü; anahtar yoksa öyle kalır.
    d.visibleToCamera = j.value("visibleToCamera", true);
    d.coneAngleDeg = j.value("coneAngle", d.coneAngleDeg);
    d.coneBlend = j.value("coneBlend", d.coneBlend);
    d.iesPath = resolvePath(j.value("ies", std::string()), base);
    d.lightGroup = j.value("lightGroup", std::string());
    d.mixGain = std::max(0.0f, j.value("mixGain", 1.0f));
    d.mixTint = readCol3(j, "mixTint", d.mixTint);
    if (auto ll = j.find("lightLink"); ll != j.end() && ll->is_object()) {
        auto remapList = [&](const char* key) {
            std::vector<uint64_t> out;
            if (auto it = ll->find(key); it != ll->end() && it->is_array()) {
                for (const auto& v : *it) {
                    if (!v.is_number_unsigned()) continue;
                    const uint64_t raw = v.get<uint64_t>();
                    auto r = uidRemap.find(raw);
                    out.push_back(r != uidRemap.end() ? r->second : raw);
                }
            }
            return out;
        };
        d.lightLink.mode = linkModeFromName(ll->value("mode", std::string("all")));
        d.lightLink.nodeUids = remapList("nodes");
        d.lightLink.shadowMode = linkModeFromName(ll->value("shadowMode", std::string("all")));
        d.lightLink.shadowNodeUids = remapList("shadowNodes");
    }
    return d;
}

json environmentJson(const EnvironmentDesc& e, const PathMap& paths) {
    json j;
    j["hdr"] = paths(e.hdrPath);
    j["zenith"] = col3(e.zenith);
    j["horizon"] = col3(e.horizon);
    j["rotation"] = e.rotationDeg;
    j["mirrored"] = e.mirrored;
    j["intensity"] = e.intensity;
    if (e.mixGain != 1.0f) j["mixGain"] = e.mixGain;
    const char* mode = e.background.mode == Background::Mode::Color ? "color"
                     : e.background.mode == Background::Mode::Transparent ? "transparent" : "environment";
    j["background"] = {{"mode", mode}, {"color", col3(e.background.color)}};
    j["ground"] = {{"enabled", e.groundEnabled}, {"color", col3(e.groundColor)}, {"roughness", e.groundRoughness},
                   {"shadowCatcher", e.groundShadowOnly}};
    if (e.kind == EnvironmentDesc::Kind::Sky) {
        j["kind"] = "sky";
        j["sky"] = {{"elevation", e.sky.sunElevationDeg}, {"azimuth", e.sky.sunAzimuthDeg},
                    {"turbidity", e.sky.turbidity}, {"ozone", e.sky.ozone}, {"groundAlbedo", e.sky.groundAlbedo},
                    {"sunSize", e.sky.sunSizeDeg}, {"sunStrength", e.sky.sunStrength},
                    {"fromLocation", e.skyFromLocation}, {"latitude", e.latitude}, {"longitude", e.longitude},
                    {"dayOfYear", e.dayOfYear}, {"hour", e.hour}, {"utcOffset", e.utcOffset},
                    {"northOffset", e.northOffsetDeg}};
    }
    return j;
}

EnvironmentDesc environmentFromJson(const json& j, const fs::path& base) {
    EnvironmentDesc e;
    e.hdrPath = resolvePath(j.value("hdr", std::string()), base);
    e.zenith = readCol3(j, "zenith", e.zenith);
    e.horizon = readCol3(j, "horizon", e.horizon);
    e.rotationDeg = j.value("rotation", 0.0f);
    e.mirrored = j.value("mirrored", true); // alan yoksa eski proje: bugünkü görünümü korunur
    e.intensity = j.value("intensity", 1.0f);
    e.mixGain = std::max(0.0f, j.value("mixGain", 1.0f));
    if (auto b = j.find("background"); b != j.end() && b->is_object()) {
        const std::string m = b->value("mode", std::string("environment"));
        e.background.mode = m == "color" ? Background::Mode::Color
                          : m == "transparent" ? Background::Mode::Transparent : Background::Mode::Environment;
        e.background.color = readCol3(*b, "color", e.background.color);
    }
    if (auto g = j.find("ground"); g != j.end() && g->is_object()) {
        e.groundEnabled = g->value("enabled", true);
        e.groundColor = readCol3(*g, "color", e.groundColor);
        e.groundRoughness = g->value("roughness", e.groundRoughness);
        e.groundShadowOnly = g->value("shadowCatcher", false);
    }
    if (j.value("kind", std::string("image")) == "sky") {
        e.kind = EnvironmentDesc::Kind::Sky;
        const json sk = j.value("sky", json::object());
        e.sky.sunElevationDeg = sk.value("elevation", e.sky.sunElevationDeg);
        e.sky.sunAzimuthDeg = sk.value("azimuth", e.sky.sunAzimuthDeg);
        e.sky.turbidity = sk.value("turbidity", e.sky.turbidity);
        e.sky.ozone = sk.value("ozone", e.sky.ozone);
        e.sky.groundAlbedo = sk.value("groundAlbedo", e.sky.groundAlbedo);
        e.sky.sunSizeDeg = sk.value("sunSize", e.sky.sunSizeDeg);
        e.sky.sunStrength = sk.value("sunStrength", e.sky.sunStrength);
        e.skyFromLocation = sk.value("fromLocation", e.skyFromLocation);
        e.latitude = sk.value("latitude", e.latitude);
        e.longitude = sk.value("longitude", e.longitude);
        e.dayOfYear = sk.value("dayOfYear", e.dayOfYear);
        e.hour = sk.value("hour", e.hour);
        e.utcOffset = sk.value("utcOffset", e.utcOffset);
        e.northOffsetDeg = sk.value("northOffset", e.northOffsetDeg);
    }
    return e;
}

} // namespace

std::string projectJsonText(const SceneGraph& graph, const ProjectData& data, const std::string& baseDir,
                            const ProjectWriteHooks* hooks) {
    SaveCtx ctx;
    ctx.paths.base = pathFromUtf8(baseDir);
    ctx.paths.hooks = hooks;
    auto linkLights = [&](const std::vector<LightDesc>& lights) {
        for (const auto& l : lights) {
            ctx.linkedUids.insert(l.lightLink.nodeUids.begin(), l.lightLink.nodeUids.end());
            ctx.linkedUids.insert(l.lightLink.shadowNodeUids.begin(), l.lightLink.shadowNodeUids.end());
        }
    };
    linkLights(data.lights);
    // Varyasyonlar düğümlere kimlikle bağlıdır: o düğümler de yüklemede eşlenebilsin diye kimliğini yazar.
    for (const Look& lk : data.looks) {
        for (const auto& e : lk.materials) ctx.linkedUids.insert(e.first);
        for (const auto& e : lk.visibility) ctx.linkedUids.insert(e.first);
        linkLights(lk.lights);
    }
    json root;
    root["format"] = "photon-project";
    root["version"] = 2;
    root["writer"] = "PhotonEngine " PHOTON_VERSION; // bilgi için (photon_render --info); biçim sürümü "version"
    root["camera"] = data.camera;
    root["render"] = data.render;
    root["environment"] = environmentJson(data.environment, ctx.paths);
    json lights = json::array();
    for (const auto& l : data.lights) lights.push_back(lightJson(l, ctx.paths));
    root["lights"] = std::move(lights);
    if (!data.cameraTracks.empty()) {
        json tracks = json::array();
        for (const CameraTrack& t : data.cameraTracks) tracks.push_back(cameraTrackToJson(t));
        root["animation"] = {{"cameraTracks", std::move(tracks)}};
    }
    json nodes = json::array();
    for (const auto& c : graph.root()->children) nodes.push_back(nodeJson(*c, ctx, false));
    if (!data.looks.empty()) {
        // Malzemeler ortak tabloya girer (varyasyonlar arasında ve sahneyle aynı nesne tek kayıt).
        json looks = json::array();
        for (const Look& lk : data.looks) {
            json j;
            j["name"] = lk.name;
            j["parts"] = lk.parts;
            json mats = json::array(), vis = json::array();
            for (const auto& [uid, m] : lk.materials) mats.push_back(json::array({uid, ctx.materialId(m)}));
            for (const auto& [uid, v] : lk.visibility) vis.push_back(json::array({uid, v}));
            j["materials"] = std::move(mats);
            j["visibility"] = std::move(vis);
            if (lk.has(Look::Camera)) j["camera"] = lk.camera;
            if (lk.has(Look::Environment)) {
                j["environment"] = environmentJson(lk.environment, ctx.paths);
                json ls = json::array();
                for (const auto& l : lk.lights) ls.push_back(lightJson(l, ctx.paths));
                j["lights"] = std::move(ls);
            }
            if (lk.renderOverride.enabled) {
                j["renderOverride"] = {{"enabled", true},
                                       {"width", lk.renderOverride.width},
                                       {"height", lk.renderOverride.height},
                                       {"spp", lk.renderOverride.spp}};
            }
            if (!lk.thumbnailKey.empty()) j["thumbnailKey"] = lk.thumbnailKey;
            looks.push_back(std::move(j));
        }
        root["looks"] = std::move(looks);
    }
    root["materials"] = std::move(ctx.materials);
    root["nodes"] = std::move(nodes);
    return root.dump(1);
}

bool saveProject(const std::string& path, const SceneGraph& graph, const ProjectData& data, std::string* error) {
    const fs::path file = pathFromUtf8(path);
    std::error_code ec;
    const std::string text = projectJsonText(graph, data, pathToUtf8(fs::absolute(file, ec).parent_path()));

    // Atomik yazım: geçici dosya → yeniden adlandır. Yazma yarıda kesilirse eski proje sağlam kalır.
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary);
        if (!out) {
            if (error) *error = "Dosya yazılamadı: " + path;
            return false;
        }
        out << text;
        if (!out) {
            if (error) *error = "Yazma hatası: " + path;
            return false;
        }
    }
    fs::rename(tmp, file, ec);
    if (ec) {
        fs::remove(file, ec);
        fs::rename(tmp, file, ec);
    }
    if (ec) {
        if (error) *error = "Dosya taşınamadı: " + ec.message();
        return false;
    }
    return true;
}

bool loadProjectJson(const std::string& text, const std::string& baseDir, SceneGraph& graph,
                     ProjectData& data, std::string* error) {
    json root = tooDeep(text) ? json(json::value_t::discarded) : json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        if (error) *error = "Geçersiz proje dosyası (JSON okunamadı)";
        return false;
    }
    if (const auto v = root.find("version"); v == root.end() || !v->is_number() || v->get<double>() < 2.0) {
        if (error) *error = "Eski proje biçimi (sürüm 1) desteklenmiyor";
        return false;
    }
    LoadCtx ctx;
    ctx.base = pathFromUtf8(baseDir);
    try {
        for (const auto& m : root.value("materials", json::array())) ctx.materials.push_back(materialFromJson(m, ctx.base));
        graph.clear();
        for (const auto& n : root.value("nodes", json::array())) {
            if (auto node = nodeFromJson(n, ctx)) graph.root()->addChild(std::move(node));
        }
        data = ProjectData{};
        data.camera = root.value("camera", json::object());
        data.render = root.value("render", json::object());
        if (auto w = root.find("writer"); w != root.end() && w->is_string()) data.writer = w->get<std::string>().substr(0, 100);
        if (root.contains("environment")) data.environment = environmentFromJson(root["environment"], ctx.base);
        for (const auto& l : root.value("lights", json::array())) data.lights.push_back(lightFromJson(l, ctx.base, ctx.uidRemap));
        data.cameraTracks.clear();
        if (auto an = root.find("animation"); an != root.end() && an->is_object())
            for (const auto& t : an->value("cameraTracks", json::array()))
                if (CameraTrack tr = cameraTrackFromJson(t); !tr.empty()) data.cameraTracks.push_back(std::move(tr));
        for (const auto& lj : root.value("looks", json::array())) {
            if (!lj.is_object()) continue;
            Look lk;
            lk.name = lj.value("name", std::string("Varyasyon"));
            lk.parts = static_cast<uint8_t>(lj.value("parts", Look::Materials | Look::Visibility) & Look::AllParts);
            // Kayıttaki kimlik bu yüklemede oluşan düğüme çevrilir; artık olmayan düğüm atlanır.
            auto node = [&](const json& e, uint64_t& uid) {
                if (!e.is_array() || e.size() != 2 || !e[0].is_number_unsigned()) return false;
                auto it = ctx.uidRemap.find(e[0].get<uint64_t>());
                if (it == ctx.uidRemap.end()) return false;
                uid = it->second;
                return true;
            };
            for (const auto& e : lj.value("materials", json::array())) {
                uint64_t uid = 0;
                if (!node(e, uid) || !e[1].is_number_integer()) continue;
                const int mi = e[1].get<int>();
                if (mi >= 0 && mi < static_cast<int>(ctx.materials.size()))
                    lk.materials.emplace_back(uid, ctx.materials[static_cast<size_t>(mi)]);
            }
            for (const auto& e : lj.value("visibility", json::array())) {
                uint64_t uid = 0;
                if (node(e, uid) && e[1].is_boolean()) lk.visibility.emplace_back(uid, e[1].get<bool>());
            }
            lk.camera = lj.value("camera", json::object());
            try {
                OrbitCamera probe;
                readCamera(lk.camera, probe);
            } catch (const json::exception&) { // varyasyon uygulanırken değil burada yakalanır
                lk.camera = json::object();
                lk.parts = static_cast<uint8_t>(lk.parts & ~Look::Camera);
                ctx.warnings.push_back("Varyasyonun kamerası okunamadı: " + lk.name);
            }
            if (auto ej = lj.find("environment"); ej != lj.end() && ej->is_object())
                lk.environment = environmentFromJson(*ej, ctx.base);
            for (const auto& l : lj.value("lights", json::array())) lk.lights.push_back(lightFromJson(l, ctx.base, ctx.uidRemap));
            if (auto ro = lj.find("renderOverride"); ro != lj.end() && ro->is_object()) {
                lk.renderOverride.enabled = ro->value("enabled", false);
                lk.renderOverride.width = std::max(0, ro->value("width", 0));
                lk.renderOverride.height = std::max(0, ro->value("height", 0));
                lk.renderOverride.spp = std::max(0, ro->value("spp", 0));
            }
            lk.thumbnailKey = lj.value("thumbnailKey", std::string());
            if (lk.thumbnailKey.empty()) lk.thumbnailKey = computeLookThumbnailKey(lk);
            data.looks.push_back(std::move(lk));
        }
    } catch (const std::exception& e) {
        if (error) *error = std::string("Proje okunamadı: ") + e.what();
        return false;
    }
    if (error && !ctx.warnings.empty()) {
        std::ostringstream ss;
        for (const auto& w : ctx.warnings) ss << w << "\n";
        *error = ss.str();
    }
    return true;
}

bool loadProject(const std::string& path, SceneGraph& graph, ProjectData& data, std::string* error, bool confined) {
    struct Confine {
        explicit Confine(bool on) { t_confined = on; }
        ~Confine() { t_confined = false; }
    } confine(confined);
    const fs::path file = pathFromUtf8(path);
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    if (ec || size == 0 || size > kMaxProjectBytes) {
        if (error) *error = "Proje dosyası boş, eksik ya da çok büyük: " + path;
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return loadProjectJson(ss.str(), pathToUtf8(fs::absolute(file, ec).parent_path()), graph, data, error);
}

nlohmann::json ocioViewToJson(const OcioView& view) {
    nlohmann::json j = nlohmann::json::object();
    if (!view.config.empty()) j["config"] = view.config;
    if (!view.display.empty()) j["display"] = view.display;
    if (!view.view.empty()) j["view"] = view.view;
    if (!view.look.empty()) j["look"] = view.look;
    return j;
}

OcioView ocioViewFromJson(const nlohmann::json& j) {
    OcioView v;
    if (!j.is_object()) return v;
    auto str = [&](const char* key) {
        const auto it = j.find(key);
        return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    v.config = str("config");
    v.display = str("display");
    v.view = str("view");
    v.look = str("look");
    return v;
}

} // namespace photon
