// material_library.cpp — Preset JSON okuma/yazma ve preset → Material dönüşümü.
#include "scene/material_library.h"

#include "scene/material_graph.h"
#include "scene/material_template.h"
#include "materials/dielectric.h"
#include "materials/hair_bsdf.h"
#include "materials/lambertian.h"
#include "materials/mirror.h"
#include "core/image/udim.h"
#include "core/platform/path.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace photon {
namespace {

using json = nlohmann::json;

Color3f readColor(const json& j, const char* key, const Color3f& def) {
    auto it = j.find(key);
    if (it == j.end() || !it->is_array() || it->size() < 3) return def;
    return Color3f((*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>());
}

std::string slug(const std::string& name) {
    std::string out;
    for (unsigned char c : name) {
        if (std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
        else if (!out.empty() && out.back() != '_') out.push_back('_');
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "malzeme" : out;
}

} // namespace

MaterialPreset presetFromJson(const json& j, const std::string& textureDir) {
    MaterialPreset p;
    p.id = j.value("id", std::string());
    p.name = j.value("name", std::string());
    p.category = j.value("category", std::string());
    if (p.category.empty()) p.category = "Genel";
    if (p.id.empty()) p.id = slug(p.name);
    p.kind = j.value("type", std::string("generic")) == "glass" ? MaterialKind::Glass : MaterialKind::Generic;
    if (auto t = j.find("tags"); t != j.end() && t->is_array())
        for (const auto& tag : *t)
            if (tag.is_string()) p.tags.push_back(tag.get<std::string>());
    p.baseColor = readColor(j, "baseColor", Color3f(0.8f));
    p.metallic = j.value("metallic", 0.0f);
    p.roughness = j.value("roughness", 0.5f);
    p.specular = j.value("specular", 0.5f);
    p.clearCoat = j.value("clearCoat", 0.0f);
    p.clearCoatRoughness = j.value("clearCoatRoughness", 0.03f);
    p.anisotropy = j.value("anisotropy", 0.0f);
    p.sheen = j.value("sheen", 0.0f);
    p.diffuseTransmission = j.value("diffuseTransmission", 0.0f);
    p.emissive = j.value("emissive", 0.0f);
    p.ior = j.value("ior", 1.5f);
    const std::filesystem::path texDir = pathFromUtf8(textureDir);
    auto mapPath = [&](const std::string& key) -> std::string {
        auto it = j.find("maps");
        if (it == j.end() || !it->is_object() || !it->contains(key)) return {};
        const std::filesystem::path file = pathFromUtf8((*it)[key].get<std::string>());
        return pathToUtf8(file.is_absolute() ? file : texDir / file);
    };
    p.boxMapping = j.value("mapping", std::string("uv")) == "box";
    p.texScale = j.value("texScale", 1.0f);
    presetAdvancedFromJson(j, p);
    for (auto& [key, map] : presetMapSlots(p)) *map = mapPath(key); // grafikten sonra: düğümlerin dosyaları da listede
    return p;
}

json presetToJson(const MaterialPreset& p) {
    json j;
    j["id"] = p.id;
    j["name"] = p.name;
    j["category"] = p.category;
    if (!p.tags.empty()) j["tags"] = p.tags;
    j["type"] = p.kind == MaterialKind::Glass ? "glass" : "generic";
    j["baseColor"] = {p.baseColor.r, p.baseColor.g, p.baseColor.b};
    j["roughness"] = p.roughness;
    if (p.kind == MaterialKind::Glass) {
        j["ior"] = p.ior;
    } else {
        j["metallic"] = p.metallic;
        j["specular"] = p.specular;
        j["clearCoat"] = p.clearCoat;
        j["clearCoatRoughness"] = p.clearCoatRoughness;
        j["anisotropy"] = p.anisotropy;
        j["sheen"] = p.sheen;
        j["diffuseTransmission"] = p.diffuseTransmission;
        j["emissive"] = p.emissive;
    }
    json maps = json::object();
    for (const auto& [key, map] : presetMapSlots(p))
        if (!map.empty()) maps[key] = map;
    if (!maps.empty()) {
        j["maps"] = maps;
        j["mapping"] = p.boxMapping ? "box" : "uv";
        j["texScale"] = p.texScale;
    }
    presetAdvancedToJson(p, j);
    return j;
}

bool MaterialLibrary::loadFile(const std::string& path) {
    std::ifstream in(pathFromUtf8(path));
    if (!in) return false;
    json j = json::parse(in, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        std::cerr << "Material preset: invalid JSON: " << path << std::endl;
        return false;
    }
    try {
        // Doku yolları preset klasörünün yanındaki textures/ klasörüne göredir.
        MaterialPreset p = presetFromJson(j, pathToUtf8(pathFromUtf8(path).parent_path().parent_path() / "textures"));
        p.file = path;
        if (p.name.empty()) {
            p.name = pathToUtf8(pathFromUtf8(path).stem());
            if (!j.contains("id")) p.id = slug(p.name);
        }
        m_presets.push_back(std::move(p));
    } catch (const json::exception& e) { // yanlış türde alan: yalnız bu dosya atlanır
        std::cerr << "Material preset: " << path << ": " << e.what() << std::endl;
        return false;
    }
    return true;
}

bool MaterialLibrary::loadFromDirectory(const std::string& path) {
    m_presets.clear();
    namespace fs = std::filesystem;
    const fs::path dir = pathFromUtf8(path);
    std::error_code ec;
    if (!fs::exists(dir, ec)) return false;
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.path().extension() == ".json") files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& f : files) loadFile(pathToUtf8(f));
    return !m_presets.empty();
}

void MaterialLibrary::addOrReplace(MaterialPreset p) {
    for (auto& q : m_presets)
        if (q.id == p.id) {
            q = std::move(p);
            return;
        }
    m_presets.push_back(std::move(p));
}

const MaterialPreset* MaterialLibrary::findById(const std::string& id) const {
    for (const auto& p : m_presets) {
        if (p.id == id) return &p;
    }
    return nullptr;
}

std::vector<std::string> MaterialLibrary::categories() const {
    std::vector<std::string> cats;
    for (const auto& p : m_presets) {
        if (std::find(cats.begin(), cats.end(), p.category) == cats.end())
            cats.push_back(p.category);
    }
    return cats; // dosya sırasıyla (öneklerle düzenlenir: 10_plastik_..., 20_metal_...)
}

std::vector<const MaterialPreset*> MaterialLibrary::byCategory(const std::string& cat) const {
    std::vector<const MaterialPreset*> out;
    for (const auto& p : m_presets) {
        if (p.category == cat) out.push_back(&p);
    }
    return out;
}

std::shared_ptr<Material> MaterialLibrary::createMaterial(const MaterialPreset& p) {
    if (p.kind == MaterialKind::Glass) {
        // Pürüzlülük ~0 ise kusursuz (delta) cam, aksi hâlde GGX buzlu cam.
        const float r = p.roughness <= 0.02f ? 0.0f : p.roughness;
        auto g = std::make_shared<Dielectric>(p.ior, p.baseColor, r);
        applyAdvanced(p, *g);
        return g;
    }
    auto m = std::make_shared<DisneyMaterial>(p.baseColor, p.metallic, p.roughness, p.specular);
    m->setClearCoat(p.clearCoat);
    m->setClearCoatRoughness(p.clearCoatRoughness);
    m->setAnisotropy(p.anisotropy);
    m->setSheen(p.sheen);
    m->setDiffuseTransmission(p.diffuseTransmission);
    m->setPbrMaps(p.pbr); // haritalardan önce: kanal seçimi yüklemede uygulanır
    if (p.emissive > 0.0f) m->setEmission(p.emission());
    if (!p.albedoMap.empty()) m->setAlbedoMap(p.albedoMap);
    if (!p.normalMap.empty()) m->setNormalMap(p.normalMap);
    if (!p.roughnessMap.empty()) m->setRoughnessMap(p.roughnessMap);
    if (!p.metalnessMap.empty()) m->setMetalnessMap(p.metalnessMap);
    if (!p.opacityMap.empty()) m->setOpacityMap(p.opacityMap);
    if (!p.emissionMap.empty()) {
        m->setEmissionMap(p.emissionMap);
        if (m->emission().isBlack()) m->setEmission(Color3f(1.0f));
    }
    if (!p.displacementMap.empty()) m->setDisplacementMap(p.displacementMap);
    m->setTextureMapping(p.boxMapping ? DisneyMaterial::TextureMapping::Box : DisneyMaterial::TextureMapping::UV);
    m->setTextureScale(p.texScale);
    m->setTexturePlacement(p.texPlacement);
    applyAdvanced(p, *m);
    return m;
}

void MaterialLibrary::applyAdvanced(const MaterialPreset& p, Material& mat) {
    mat.setRoundEdgeRadius(p.roundEdges);
    if (auto* g = dynamic_cast<Dielectric*>(&mat)) {
        g->setThinWalled(p.thinWalled);
        g->setThinFilm(p.thinWalled ? p.thinFilmThickness : 0.0f);
        g->setAbsorption(p.absorbColor, p.absorbDistance);
        g->setScattering(p.scatterDensity, p.scatterColor, p.scatterAnisotropy);
        g->setAbbe(p.abbe);
    } else if (auto* d = dynamic_cast<DisneyMaterial*>(&mat)) {
        d->setOpacity(p.opacity);
        d->setIor(p.ior);
        d->setSpecularTransmission(p.specularTransmission);
        d->setCoatIor(p.coatIor);
        d->setCoatTint(p.coatTint);
        if (p.hasCustomSheenColor) d->setSheenColor(p.sheenColor);
        else d->clearCustomSheenColor();
        d->setDiffuseRoughness(p.diffuseRoughness);
        d->setSheenRoughness(p.sheenRoughness);
        d->setSubsurface(p.subsurface);
        d->setSubsurfaceRadius(p.subsurfaceRadius);
        d->setSubsurfaceScale(p.subsurfaceScale);
        d->setSubsurfaceAnisotropy(p.subsurfaceAnisotropy);
        d->setEdgeTint(p.edgeTint);
        d->setThinFilm(p.thinFilmThickness, p.thinFilmIor);
        d->setFlakes(p.flakeDensity, p.flakeSize, p.flakeRoughness, p.flakeColor);
        d->setDisplacementScale(p.displacementScale);
        d->setDisplacementMidlevel(p.displacementMidlevel);
        d->setDisplacementSubdivLevel(p.displacementSubdivLevel);
        d->setDisplacementVector(p.displacementVector);
        d->setPbrMaps(p.pbr);
        d->setGraph(p.graph);
    }
}

namespace {

json colJson(const Color3f& c) { return json::array({c.r, c.g, c.b}); }

// Tek değerli ek haritaların JSON anahtarları ("maps" ile "pbr" aynı adı kullanır).
constexpr std::pair<const char*, ScalarMap PbrMaps::*> kScalarMaps[] = {
    {"bump", &PbrMaps::bump}, {"ao", &PbrMaps::ao}, {"coat", &PbrMaps::coat}, {"coatRoughness", &PbrMaps::coatRoughness},
    {"transmission", &PbrMaps::transmission}, {"specular", &PbrMaps::specular}, {"subsurface", &PbrMaps::subsurface},
    {"anisotropy", &PbrMaps::anisotropy}, {"dirtMask", &PbrMaps::dirtMask}};

/// PbrMaps'in yollar dışındaki alanları; yalnız varsayılandan farklı olanlar.
json pbrToJson(const PbrMaps& m) {
    const PbrMaps def;
    json j = json::object();
    if (m.tint != def.tint) j["tint"] = colJson(m.tint);
    auto range = [&](const char* key, MapChannel ch, float lo, float hi) {
        json r = json::object();
        if (ch != MapChannel::Auto) r["channel"] = mapChannelKey(ch);
        if (lo != 0.0f || hi != 1.0f) r["range"] = {lo, hi};
        if (!r.empty()) j[key] = r;
    };
    range("roughness", m.roughnessChannel, m.roughnessMin, m.roughnessMax);
    range("metalness", m.metalnessChannel, m.metalnessMin, m.metalnessMax);
    range("opacity", m.opacityChannel, 0.0f, 1.0f);
    if (m.normalStrength != 1.0f || m.normalDirectX) j["normal"] = {{"strength", m.normalStrength}, {"directx", m.normalDirectX}};
    if (m.specGloss) j["specGloss"] = {{"factor", colJson(m.specularFactor)}};
    if (m.bumpStrength != 1.0f) j["bumpStrength"] = m.bumpStrength;
    if (m.aoStrength != 1.0f) j["aoStrength"] = m.aoStrength;
    if (const SurfaceDirt& d = m.dirt; !(d == def.dirt))
        j["dirt"] = {{"color", colJson(d.color)}, {"amount", d.amount}, {"roughness", d.roughness}, {"radius", d.radius}, {"settle", d.settle},
                     {"wearColor", colJson(d.wearColor)}, {"wearAmount", d.wearAmount}, {"wearRoughness", d.wearRoughness},
                     {"wearRadius", d.wearRadius}, {"wearMetallic", d.wearMetallic}};
    for (const auto& [key, slot] : kScalarMaps) {
        const ScalarMap& s = m.*slot;
        if (s.channel != MapChannel::Auto || s.invert) j[key] = {{"channel", mapChannelKey(s.channel)}, {"invert", s.invert}};
    }
    return j;
}

void pbrFromJson(const json& j, PbrMaps& m) {
    m.tint = readColor(j, "tint", m.tint);
    auto range = [&](const char* key, MapChannel& ch, float& lo, float& hi) {
        auto it = j.find(key);
        if (it == j.end() || !it->is_object()) return;
        ch = mapChannelFromKey(it->value("channel", std::string("auto")));
        if (auto r = it->find("range"); r != it->end() && r->is_array() && r->size() == 2) {
            lo = (*r)[0].get<float>();
            hi = (*r)[1].get<float>();
        }
    };
    float unused0 = 0.0f, unused1 = 1.0f;
    range("roughness", m.roughnessChannel, m.roughnessMin, m.roughnessMax);
    range("metalness", m.metalnessChannel, m.metalnessMin, m.metalnessMax);
    range("opacity", m.opacityChannel, unused0, unused1);
    if (auto n = j.find("normal"); n != j.end() && n->is_object()) {
        m.normalStrength = n->value("strength", 1.0f);
        m.normalDirectX = n->value("directx", false);
    }
    if (auto s = j.find("specGloss"); s != j.end() && s->is_object()) {
        m.specGloss = true;
        m.specularFactor = readColor(*s, "factor", m.specularFactor);
    }
    m.bumpStrength = j.value("bumpStrength", m.bumpStrength);
    m.aoStrength = j.value("aoStrength", m.aoStrength);
    if (auto it = j.find("dirt"); it != j.end() && it->is_object()) {
        SurfaceDirt& d = m.dirt;
        d.color = readColor(*it, "color", d.color);
        d.wearColor = readColor(*it, "wearColor", d.wearColor);
        const auto unit = [&](const char* key, float def) { return std::clamp(it->value(key, def), 0.0f, 1.0f); };
        d.amount = unit("amount", d.amount);
        d.roughness = unit("roughness", d.roughness);
        d.radius = std::max(0.0f, it->value("radius", d.radius));
        d.settle = unit("settle", d.settle);
        d.wearAmount = unit("wearAmount", d.wearAmount);
        d.wearRoughness = unit("wearRoughness", d.wearRoughness);
        d.wearRadius = std::max(0.0f, it->value("wearRadius", d.wearRadius));
        d.wearMetallic = unit("wearMetallic", d.wearMetallic);
    }
    for (const auto& [key, slot] : kScalarMaps)
        if (auto it = j.find(key); it != j.end() && it->is_object()) {
            (m.*slot).channel = mapChannelFromKey(it->value("channel", std::string("auto")));
            (m.*slot).invert = it->value("invert", false);
        }
}

} // namespace

std::vector<std::pair<std::string, std::string*>> presetMapSlots(MaterialPreset& p) {
    std::vector<std::pair<std::string, std::string*>> out = {
        {"albedo", &p.albedoMap}, {"normal", &p.normalMap}, {"roughness", &p.roughnessMap}, {"metalness", &p.metalnessMap},
        {"opacity", &p.opacityMap}, {"emission", &p.emissionMap}, {"displacement", &p.displacementMap},
        {"specularColor", &p.pbr.specularColorMap}, {"sheenColor", &p.pbr.sheenColorMap}};
    for (const auto& [key, slot] : kScalarMaps) out.emplace_back(key, &(p.pbr.*slot).path);
    if (p.graph && std::any_of(p.graph->nodes.begin(), p.graph->nodes.end(), [](const GraphNode& n) { return n.type == "image"; })) {
        auto own = std::make_shared<MaterialGraph>(*p.graph);
        for (GraphNode& n : own->nodes)
            if (n.type == "image") out.emplace_back(graphFileKey(n.id), &n.file);
        p.graph = std::move(own);
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> presetMapSlots(const MaterialPreset& p) {
    MaterialPreset copy = p;
    std::vector<std::pair<std::string, std::string>> out;
    for (const auto& [key, path] : presetMapSlots(copy)) out.emplace_back(key, *path);
    return out;
}

void presetAdvancedToJson(const MaterialPreset& p, json& j) {
    const MaterialPreset def;
    if (p.roundEdges > 0.0f) j["roundEdges"] = p.roundEdges;
    if (p.opacity < 1.0f) j["opacity"] = p.opacity;
    if (p.kind == MaterialKind::Glass) {
        if (p.thinWalled) {
            j["thinWalled"] = true;
            if (p.thinFilmThickness > 0.0f) j["thinFilm"] = {{"thickness", p.thinFilmThickness}};
        }
        if (p.absorbColor != def.absorbColor)
            j["absorption"] = {{"color", colJson(p.absorbColor)}, {"distance", p.absorbDistance}};
        if (p.scatterDensity > 0.0f)
            j["scattering"] = {{"density", p.scatterDensity}, {"color", colJson(p.scatterColor)},
                               {"anisotropy", p.scatterAnisotropy}};
        if (p.abbe > 0.0f) j["abbe"] = p.abbe;
        return;
    }
    if (!p.texPlacement.isIdentity())
        j["texPlacement"] = {{"offset", {p.texPlacement.offset.x, p.texPlacement.offset.y}},
                             {"rotation", p.texPlacement.rotation}, {"stretch", p.texPlacement.stretch}};
    if (json m = pbrToJson(p.pbr); !m.empty()) j["pbr"] = std::move(m);
    if (p.graph) j["graph"] = materialGraphToJson(*p.graph);
    if (p.ior != def.ior) j["ior"] = p.ior;
    if (p.specularTransmission > 0.0f) j["specularTransmission"] = p.specularTransmission;
    if (p.coatIor != def.coatIor) j["coatIor"] = p.coatIor;
    if (p.coatTint != def.coatTint) j["coatTint"] = colJson(p.coatTint);
    if (p.hasCustomSheenColor) j["sheenColor"] = colJson(p.sheenColor);
    if (p.hasEmissionColor && p.emissive > 0.0f) j["emissionColor"] = colJson(p.emissionColor);
    if (p.diffuseRoughness > 0.0f) j["diffuseRoughness"] = p.diffuseRoughness;
    if (p.sheenRoughness != def.sheenRoughness) j["sheenRoughness"] = p.sheenRoughness;
    if (p.subsurface > 0.0f)
        j["subsurface"] = {{"weight", p.subsurface}, {"radius", colJson(p.subsurfaceRadius)},
                           {"scale", p.subsurfaceScale}, {"anisotropy", p.subsurfaceAnisotropy}};
    if (p.edgeTint != def.edgeTint) j["edgeTint"] = colJson(p.edgeTint);
    if (p.thinFilmThickness > 0.0f) j["thinFilm"] = {{"thickness", p.thinFilmThickness}, {"ior", p.thinFilmIor}};
    if (p.flakeDensity > 0.0f)
        j["flakes"] = {{"density", p.flakeDensity}, {"size", p.flakeSize}, {"roughness", p.flakeRoughness},
                       {"color", colJson(p.flakeColor)}};
    if (std::abs(p.displacementScale) > 1e-8f || !p.displacementMap.empty()) {
        j["displacement"] = {{"scale", p.displacementScale},
                             {"midlevel", p.displacementMidlevel},
                             {"subdivLevel", p.displacementSubdivLevel},
                             {"vector", p.displacementVector}};
    }
}

void presetAdvancedFromJson(const json& j, MaterialPreset& p) {
    p.opacity = j.value("opacity", p.opacity);
    p.ior = j.value("ior", p.ior);
    p.specularTransmission = j.value("specularTransmission", p.specularTransmission);
    p.coatIor = j.value("coatIor", p.coatIor);
    p.coatTint = readColor(j, "coatTint", p.coatTint);
    if (j.contains("sheenColor")) {
        p.sheenColor = readColor(j, "sheenColor", p.sheenColor);
        p.hasCustomSheenColor = true;
    }
    if (j.contains("emissionColor")) {
        p.emissionColor = readColor(j, "emissionColor", p.emissionColor);
        p.hasEmissionColor = true;
    }
    if (auto a = j.find("absorption"); a != j.end() && a->is_object()) {
        p.absorbColor = readColor(*a, "color", p.absorbColor);
        p.absorbDistance = a->value("distance", p.absorbDistance);
    }
    if (auto s = j.find("scattering"); s != j.end() && s->is_object()) {
        p.scatterDensity = s->value("density", p.scatterDensity);
        p.scatterColor = readColor(*s, "color", p.scatterColor);
        p.scatterAnisotropy = s->value("anisotropy", p.scatterAnisotropy);
    }
    p.abbe = j.value("abbe", p.abbe);
    if (auto s = j.find("subsurface"); s != j.end() && s->is_object()) {
        p.subsurface = s->value("weight", p.subsurface);
        p.subsurfaceRadius = readColor(*s, "radius", p.subsurfaceRadius);
        p.subsurfaceScale = s->value("scale", p.subsurfaceScale);
        p.subsurfaceAnisotropy = s->value("anisotropy", p.subsurfaceAnisotropy);
    }
    p.edgeTint = readColor(j, "edgeTint", p.edgeTint);
    p.diffuseRoughness = j.value("diffuseRoughness", p.diffuseRoughness);
    p.sheenRoughness = j.value("sheenRoughness", p.sheenRoughness);
    p.roundEdges = j.value("roundEdges", p.roundEdges);
    p.thinWalled = j.value("thinWalled", p.thinWalled);
    if (auto t = j.find("thinFilm"); t != j.end() && t->is_object()) {
        p.thinFilmThickness = t->value("thickness", p.thinFilmThickness);
        p.thinFilmIor = t->value("ior", p.thinFilmIor);
    }
    if (auto f = j.find("flakes"); f != j.end() && f->is_object()) {
        p.flakeDensity = f->value("density", p.flakeDensity);
        p.flakeSize = f->value("size", p.flakeSize);
        p.flakeRoughness = f->value("roughness", p.flakeRoughness);
        p.flakeColor = readColor(*f, "color", p.flakeColor);
    }
    if (auto m = j.find("pbr"); m != j.end() && m->is_object()) pbrFromJson(*m, p.pbr);
    if (auto g = j.find("graph"); g != j.end()) p.graph = materialGraphFromJson(*g);
    if (auto t = j.find("texPlacement"); t != j.end() && t->is_object()) {
        if (auto o = t->find("offset"); o != t->end() && o->is_array() && o->size() == 2)
            p.texPlacement.offset = Vec2f((*o)[0].get<float>(), (*o)[1].get<float>());
        p.texPlacement.rotation = t->value("rotation", 0.0f);
        p.texPlacement.stretch = t->value("stretch", 1.0f);
    }
    if (auto dp = j.find("displacement"); dp != j.end() && dp->is_object()) {
        p.displacementScale = dp->value("scale", p.displacementScale);
        p.displacementMidlevel = dp->value("midlevel", p.displacementMidlevel);
        p.displacementSubdivLevel = dp->value("subdivLevel", p.displacementSubdivLevel);
        p.displacementVector = dp->value("vector", p.displacementVector);
    }
}

bool presetMatchesSearch(const MaterialPreset& p, const std::string& query) {
    const std::string q = foldName(query);
    if (q.empty()) return true;
    std::string hay = p.name + ' ' + p.category + ' ' + p.id;
    for (const std::string& t : p.tags) hay += ' ' + t;
    hay = foldName(hay);
    size_t start = 0;
    while (start < q.size()) {
        size_t end = q.find(' ', start);
        if (end == std::string::npos) end = q.size();
        if (end > start && hay.find(q.substr(start, end - start)) == std::string::npos) return false;
        start = end + 1;
    }
    return true;
}

MaterialPreset libraryThumbnailPreset(const MaterialPreset& p) {
    MaterialPreset t = p;
    const bool tinted = p.absorbColor.r < 1.0f || p.absorbColor.g < 1.0f || p.absorbColor.b < 1.0f;
    if (p.kind == MaterialKind::Glass && tinted) t.absorbDistance = kThumbnailSphereDiameter;
    return t;
}

std::string presetSignature(const MaterialPreset& p) {
    json j;
    j["k"] = static_cast<int>(p.kind);
    j["c"] = colJson(p.baseColor);
    j["v"] = {p.metallic, p.roughness, p.specular, p.clearCoat, p.clearCoatRoughness, p.anisotropy,
              p.sheen, p.diffuseTransmission, p.emissive, p.ior, p.texScale};
    j["m"] = {p.albedoMap, p.normalMap, p.roughnessMap, p.opacityMap, p.metalnessMap, p.emissionMap, p.displacementMap};
    j["b"] = p.boxMapping;
    const auto slots = presetMapSlots(p);
    for (size_t i = 7; i < slots.size(); ++i) // ilk yedisi "m" içinde
        if (!slots[i].second.empty()) j["pm"][slots[i].first] = slots[i].second;
    presetAdvancedToJson(p, j);
    return j.dump();
}

MaterialPreset MaterialLibrary::presetFromMaterial(const Material& mat, const std::string& name) {
    MaterialPreset p;
    p.name = name;
    p.id = slug(name);
    p.category = "Benim";
    p.roundEdges = mat.roundEdgeRadius();
    if (const auto* d = dynamic_cast<const DisneyMaterial*>(&mat)) {
        p.baseColor = d->baseColor();
        p.metallic = d->metallic();
        p.roughness = d->roughness();
        p.specular = d->specular();
        p.clearCoat = d->clearCoat();
        p.clearCoatRoughness = d->clearCoatRoughness();
        p.ior = d->ior();
        p.specularTransmission = d->specularTransmission();
        p.coatIor = d->coatIor();
        p.coatTint = d->coatTint();
        p.sheenColor = d->sheenColor();
        p.hasCustomSheenColor = d->hasCustomSheenColor();
        p.anisotropy = d->anisotropy();
        p.sheen = d->sheen();
        p.diffuseTransmission = d->diffuseTransmission();
        const Color3f e = d->emission();
        const float m = std::max(e.r, std::max(e.g, e.b));
        if (m > 0.0f) {
            p.emissive = m;
            p.emissionColor = e / m;
            p.hasEmissionColor = true;
        }
        p.diffuseRoughness = d->diffuseRoughness();
        p.sheenRoughness = d->sheenRoughness();
        p.subsurface = d->subsurface();
        p.subsurfaceRadius = d->subsurfaceRadius();
        p.subsurfaceScale = d->subsurfaceScale();
        p.subsurfaceAnisotropy = d->subsurfaceAnisotropy();
        p.edgeTint = d->edgeTint();
        p.thinFilmThickness = d->thinFilmThickness();
        p.thinFilmIor = d->thinFilmIor();
        p.flakeDensity = d->flakeDensity();
        p.flakeSize = d->flakeSize();
        p.flakeRoughness = d->flakeRoughness();
        p.flakeColor = d->flakeColor();
        p.displacementScale = d->displacementScale();
        p.displacementMidlevel = d->displacementMidlevel();
        p.displacementSubdivLevel = d->displacementSubdivLevel();
        p.displacementVector = d->displacementVector();
        p.albedoMap = d->albedoMap();
        p.normalMap = d->normalMap();
        p.roughnessMap = d->roughnessMap();
        p.metalnessMap = d->metalnessMap();
        p.opacityMap = d->opacityMap();
        p.emissionMap = d->emissionMap();
        p.displacementMap = d->displacementMap();
        p.pbr = d->pbrMaps();
        p.graph = d->graph();
        p.opacity = d->baseOpacity();
        p.boxMapping = d->textureMapping() == DisneyMaterial::TextureMapping::Box;
        p.texScale = d->textureScale();
        p.texPlacement = d->texturePlacement();
    } else if (const auto* g = dynamic_cast<const Dielectric*>(&mat)) {
        p.kind = MaterialKind::Glass;
        p.baseColor = g->tint();
        p.roughness = g->roughness();
        p.ior = g->ior();
        p.absorbColor = g->absorptionColor();
        p.absorbDistance = g->absorptionDistance();
        p.scatterDensity = g->scatterDensity();
        p.scatterColor = g->scatterColor();
        p.scatterAnisotropy = g->scatterAnisotropy();
        p.abbe = g->abbe();
        p.thinWalled = g->thinWalled();
        p.thinFilmThickness = g->thinFilmThickness();
    }
    return p;
}

/// Aynı içerik mi? (Boyu değişmeyen TGA/BMP düzenlemesi de fark edilir.)
static bool sameContent(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ec;
    if (std::filesystem::file_size(a, ec) != std::filesystem::file_size(b, ec) || ec) return false;
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    std::vector<char> ba(1 << 16), bb(1 << 16);
    while (fa && fb) {
        fa.read(ba.data(), static_cast<std::streamsize>(ba.size()));
        fb.read(bb.data(), static_cast<std::streamsize>(bb.size()));
        if (fa.gcount() != fb.gcount() || !std::equal(ba.begin(), ba.begin() + fa.gcount(), bb.begin())) return false;
        if (fa.gcount() == 0) break;
    }
    return true;
}

bool MaterialLibrary::saveUserPreset(MaterialPreset& p, const std::string& dir, std::string* error) {
    namespace fs = std::filesystem;
    auto fail = [&](const std::string& what) {
        if (error) *error = what;
        return false;
    };
    const fs::path materials = pathFromUtf8(dir);
    std::error_code ec;
    fs::create_directories(materials, ec);
    fs::path file = pathFromUtf8(p.file);
    if (!p.user || p.id.empty() || p.file.empty()) {
        const std::string base = "benim_" + slug(foldName(p.name)); // "Kırmızı Deri" → benim_kirmizi_deri
        p.id = base;
        for (int n = 2; findById(p.id) || fs::exists(materials / pathFromUtf8("90_" + p.id + ".json"), ec); ++n) p.id = base + "_" + std::to_string(n);
        file = materials / pathFromUtf8("90_" + p.id + ".json");
    }
    // Dokular: aynı dosya birkaç yuvada olabilir (ORM), bir kez kopyalanır.
    const fs::path textures = materials.parent_path() / "textures", own = textures / pathFromUtf8(p.id);
    std::vector<std::pair<std::string, fs::path>> copied;
    MaterialPreset stored = p;
    const auto slots = presetMapSlots(p);
    const auto storedSlots = presetMapSlots(stored);
    for (size_t i = 0; i < slots.size(); ++i) {
        std::string& map = *slots[i].second;
        if (map.empty()) continue;
        const fs::path src = pathFromUtf8(map);
        auto done = std::find_if(copied.begin(), copied.end(), [&](const auto& c) { return c.first == map; });
        fs::path name;
        if (done != copied.end()) {
            name = done->second;
        } else if (fs::equivalent(src.parent_path(), own, ec) && !ec) {
            name = src.filename();
            copied.emplace_back(map, name);
        } else if (isUdimPattern(map)) {
            const std::vector<UdimFile> tiles = udimFiles(map);
            if (tiles.empty()) return fail("Doku bulunamadı: " + map);
            fs::create_directories(own, ec);
            // Karolardan biri başka bir setinkiyle çakışıyorsa bütün set yeni ad alır.
            const std::string leaf = pathToUtf8(src.filename());
            std::string target = leaf;
            auto clash = [&] {
                return std::any_of(tiles.begin(), tiles.end(), [&](const UdimFile& t) {
                    const fs::path to = own / pathFromUtf8(udimTilePath(target, t.number));
                    return fs::exists(to, ec) && !sameContent(to, pathFromUtf8(t.path));
                });
            };
            for (int n = 2; clash(); ++n) target = std::to_string(n) + "_" + leaf;
            for (const UdimFile& t : tiles) {
                const fs::path to = own / pathFromUtf8(udimTilePath(target, t.number));
                if (fs::exists(to, ec)) continue;
                fs::copy_file(pathFromUtf8(t.path), to, ec);
                if (ec) return fail("Doku kopyalanamadı: " + t.path);
            }
            name = pathFromUtf8(target);
            copied.emplace_back(map, name);
        } else {
            if (!fs::is_regular_file(src, ec)) return fail("Doku bulunamadı: " + map);
            fs::create_directories(own, ec);
            name = src.filename();
            for (int n = 2; fs::exists(own / name, ec) && !sameContent(own / name, src); ++n) { // aynı adlı başka dosya
                name = src.stem();
                name += "_" + std::to_string(n);
                name += src.extension();
            }
            if (!fs::exists(own / name, ec)) {
                fs::copy_file(src, own / name, ec);
                if (ec) return fail("Doku kopyalanamadı: " + map);
            }
            copied.emplace_back(map, name);
        }
        *storedSlots[i].second = pathToUtf8(pathFromUtf8(p.id)) + "/" + pathToUtf8(name);
        map = pathToUtf8(own / name);
    }
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream out(tmp);
        if (out) out << presetToJson(stored).dump(2);
        if (!out) return fail("Dosya yazılamadı: " + pathToUtf8(file));
    }
    fs::rename(tmp, file, ec);
    if (ec) return fail("Dosya yazılamadı: " + pathToUtf8(file));
    p.file = pathToUtf8(file);
    p.user = true;
    addOrReplace(p);
    return true;
}

bool MaterialLibrary::removeUserPreset(const std::string& id) {
    const auto it = std::find_if(m_presets.begin(), m_presets.end(), [&](const MaterialPreset& p) { return p.id == id; });
    if (it == m_presets.end() || !it->user) return false;
    std::error_code ec;
    if (!it->file.empty()) std::filesystem::remove(pathFromUtf8(it->file), ec);
    if (ec) return false;
    m_presets.erase(it);
    return true;
}

std::shared_ptr<Material> cloneMaterial(const Material& m) {
    if (const auto* d = dynamic_cast<const DisneyMaterial*>(&m)) return std::make_shared<DisneyMaterial>(*d);
    if (const auto* g = dynamic_cast<const Dielectric*>(&m)) return std::make_shared<Dielectric>(*g);
    if (const auto* h = dynamic_cast<const HairMaterial*>(&m)) return std::make_shared<HairMaterial>(*h);
    if (const auto* l = dynamic_cast<const Lambertian*>(&m)) return std::make_shared<Lambertian>(*l);
    if (const auto* r = dynamic_cast<const Mirror*>(&m)) return std::make_shared<Mirror>(*r);
    return nullptr;
}

} // namespace photon
