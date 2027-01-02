// texture_slots.cpp — Yuva ↔ malzeme alanı eşlemesi ve harita atarken yapılan otomatik ayarlar.
#include "scene/texture_slots.h"

#include "core/image/udim.h"
#include "core/platform/path.h"
#include "scene/material_graph.h"
#include "scene/texture_set.h"

#include <algorithm>
#include <filesystem>

namespace photon {

namespace {

/// PbrMaps içindeki tek değerli harita; yuva başka yerde duruyorsa nullptr.
ScalarMap* scalarMap(PbrMaps& m, TextureSlot slot) {
    switch (slot) {
        case TextureSlot::Specular: return &m.specular;
        case TextureSlot::Transmission: return &m.transmission;
        case TextureSlot::Bump: return &m.bump;
        case TextureSlot::Ao: return &m.ao;
        case TextureSlot::Coat: return &m.coat;
        case TextureSlot::CoatRoughness: return &m.coatRoughness;
        case TextureSlot::Anisotropy: return &m.anisotropy;
        case TextureSlot::Subsurface: return &m.subsurface;
        case TextureSlot::DirtMask: return &m.dirtMask;
        default: return nullptr;
    }
}
const ScalarMap* scalarMap(const PbrMaps& m, TextureSlot slot) { return scalarMap(const_cast<PbrMaps&>(m), slot); }

/// Paketli dokuda (ORM, RMA, MaskMap...) yuvanın kanalı.
MapChannel packedChannel(TextureRole role, TextureSlot slot) {
    using R = TextureRole;
    using C = MapChannel;
    const bool rough = slot == TextureSlot::Roughness, metal = slot == TextureSlot::Metalness, ao = slot == TextureSlot::Ao;
    switch (role) {
        case R::RMA: return rough ? C::R : metal ? C::G : ao ? C::B : C::Auto;
        case R::MRA: return rough ? C::G : metal ? C::R : ao ? C::B : C::Auto;
        case R::MetallicSmoothness: return rough ? C::A : metal ? C::R : C::Auto;
        case R::MaskMap: return rough ? C::A : metal ? C::R : ao ? C::G : C::Auto;
        case R::SpecularSmoothness: return rough ? C::A : C::Auto;
        default: return C::Auto;
    }
}

bool loaded(const DisneyMaterial& d, TextureSlot slot) { return textureSlotImage(d, slot) != nullptr; }

} // namespace

const char* textureSlotName(TextureSlot slot) {
    static const char* const kNames[static_cast<int>(TextureSlot::Count)] = {
        "Taban rengi", "Metalik", "Pürüzlülük", "Yansıma", "Yansıma rengi", "Geçirgenlik", "Opaklık", "Normal", "Kabartma", "AO (ortam gölgesi)",
        "Yer değiştirme", "Kaplama", "Kaplama pürüzlülüğü", "Anizotropi", "Kumaş rengi", "Yüzey altı", "Işıma", "Kir maskesi"};
    return kNames[static_cast<int>(slot)];
}

bool textureSlotIsScalar(TextureSlot slot) {
    return slot == TextureSlot::Metalness || slot == TextureSlot::Roughness || slot == TextureSlot::Opacity || scalarMap(PbrMaps{}, slot) != nullptr;
}

std::string textureSlotPath(const DisneyMaterial& d, TextureSlot slot) {
    if (const ScalarMap* s = scalarMap(d.pbrMaps(), slot)) return s->path;
    switch (slot) {
        case TextureSlot::Albedo: return d.albedoMap();
        case TextureSlot::Metalness: return d.metalnessMap();
        case TextureSlot::Roughness: return d.roughnessMap();
        case TextureSlot::SpecularColor: return d.pbrMaps().specularColorMap;
        case TextureSlot::Opacity: return d.opacityMap();
        case TextureSlot::Normal: return d.normalMap();
        case TextureSlot::Displacement: return d.displacementMap();
        case TextureSlot::SheenColor: return d.pbrMaps().sheenColorMap;
        case TextureSlot::Emission: return d.emissionMap();
        default: return {};
    }
}

std::shared_ptr<const Image> textureSlotImage(const DisneyMaterial& d, TextureSlot slot) {
    const PbrImages& p = d.pbrImages();
    switch (slot) {
        case TextureSlot::Albedo: return d.albedoImage();
        case TextureSlot::Metalness: return d.metalnessImage();
        case TextureSlot::Roughness: return d.roughnessImage();
        case TextureSlot::Specular: return p.specular;
        case TextureSlot::SpecularColor: return p.specularColor;
        case TextureSlot::Transmission: return p.transmission;
        case TextureSlot::Opacity: return d.opacityImage();
        case TextureSlot::Normal: return d.normalImage();
        case TextureSlot::Bump: return p.bumpNormal;
        case TextureSlot::Ao: return p.ao;
        case TextureSlot::Displacement: return d.displacementImage();
        case TextureSlot::Coat: return p.coat;
        case TextureSlot::CoatRoughness: return p.coatRoughness;
        case TextureSlot::Anisotropy: return p.anisotropy;
        case TextureSlot::SheenColor: return p.sheenColor;
        case TextureSlot::Subsurface: return p.subsurface;
        case TextureSlot::DirtMask: return p.dirtMask;
        case TextureSlot::Emission: return d.emissionImage();
        case TextureSlot::Count: break;
    }
    return nullptr;
}

bool textureSlotUsed(const DisneyMaterial& d, TextureSlot slot) { return !textureSlotPath(d, slot).empty() || loaded(d, slot); }

bool setTextureSlot(DisneyMaterial& d, TextureSlot slot, const std::string& path) {
    PbrMaps m = d.pbrMaps();
    bool nameDirectX = false, nameOpenGL = false;
    const TextureRole role = path.empty() ? TextureRole::Unknown : textureRoleFromName(path, nullptr, &nameDirectX, &nameOpenGL);
    const MapChannel channel = packedChannel(role, slot);
    if (ScalarMap* s = scalarMap(m, slot)) {
        *s = path.empty() ? ScalarMap{} : ScalarMap{path, channel, false};
        if (slot == TextureSlot::Bump && !path.empty() && m.bumpStrength == 0.0f) m.bumpStrength = 1.0f;
        if (slot == TextureSlot::Ao && !path.empty() && m.aoStrength == 0.0f) m.aoStrength = 1.0f;
        if (slot == TextureSlot::DirtMask && !path.empty() && m.dirt.amount == 0.0f) m.dirt.amount = 1.0f, m.dirt.radius = 0.0f;
        if (slot == TextureSlot::DirtMask && path.empty() && m.dirt.radius == 0.0f) m.dirt.amount = 0.0f; // maskesiz kir her yeri kaplardı
        d.setPbrMaps(m);
    } else {
        switch (slot) {
            case TextureSlot::Albedo:
                d.setAlbedoMap(path);
                break;
            case TextureSlot::Metalness:
                m.metalnessChannel = channel;
                if (m.metalnessMin == m.metalnessMax) m.metalnessMin = 0.0f, m.metalnessMax = 1.0f;
                d.setPbrMaps(m);
                d.setMetalnessMap(path);
                break;
            case TextureSlot::Roughness: {
                using R = TextureRole;
                const bool gloss = role == R::Glossiness || role == R::MetallicSmoothness || role == R::MaskMap || role == R::SpecularSmoothness ||
                                   (m.specGloss && role == R::Unknown);
                const bool rough = role == R::Roughness || role == R::ORM || role == R::RMA || role == R::MRA;
                m.roughnessChannel = channel;
                if (path.empty() || m.roughnessMin == m.roughnessMax) m.roughnessMin = 0.0f, m.roughnessMax = 1.0f;
                if ((gloss && m.roughnessMin < m.roughnessMax) || (rough && m.roughnessMin > m.roughnessMax)) std::swap(m.roughnessMin, m.roughnessMax);
                d.setPbrMaps(m);
                d.setRoughnessMap(path);
                break;
            }
            case TextureSlot::SpecularColor:
                m.specularColorMap = path;
                if (!path.empty()) {
                    m.specGloss = true;
                    m.specularFactor = Color3f(1.0f);
                }
                d.setPbrMaps(m);
                break;
            case TextureSlot::Opacity:
                m.opacityChannel = MapChannel::Auto;
                d.setPbrMaps(m);
                d.setOpacityMap(path);
                break;
            case TextureSlot::Normal:
                d.setNormalMap(path);
                if (!path.empty()) {
                    m.normalDirectX = nameDirectX || (!nameOpenGL && d.normalImage() && detectDirectXNormal(*d.normalImage()));
                    if (m.normalStrength == 0.0f) m.normalStrength = 1.0f;
                    d.setPbrMaps(m);
                }
                break;
            case TextureSlot::Displacement:
                d.setDisplacementMap(path);
                if (d.displacementImage() && d.displacementScale() == 0.0f) d.setDisplacementScale(0.05f);
                break;
            case TextureSlot::SheenColor:
                m.sheenColorMap = path;
                d.setPbrMaps(m);
                break;
            case TextureSlot::Emission:
                d.setEmissionMap(path);
                if (d.emissionImage() && d.emission().isBlack()) d.setEmission(Color3f(1.0f));
                break;
            default: return false;
        }
    }
    if (path.empty()) return true;
    if (!loaded(d, slot)) return false;
    // Harita kaydırıcıyla çarpılır: sıfırda duran katman dokuyu yutardı.
    switch (slot) {
        case TextureSlot::Specular: if (d.specular() <= 0.0f) d.setSpecular(0.5f); break;
        case TextureSlot::Transmission: if (d.specularTransmission() <= 0.0f) d.setSpecularTransmission(1.0f); break;
        case TextureSlot::Coat: if (d.clearCoat() <= 0.0f) d.setClearCoat(1.0f); break;
        case TextureSlot::CoatRoughness:
            if (d.clearCoat() <= 0.0f) d.setClearCoat(1.0f);
            d.setClearCoatRoughness(1.0f);
            break;
        case TextureSlot::Anisotropy: if (d.anisotropy() <= 0.0f) d.setAnisotropy(1.0f); break;
        case TextureSlot::SheenColor: if (d.sheen() <= 0.0f) d.setSheen(1.0f); break;
        case TextureSlot::Subsurface: if (d.subsurface() <= 0.0f) d.setSubsurface(1.0f); break;
        case TextureSlot::Opacity: if (d.baseOpacity() <= 0.0f) d.setOpacity(1.0f); break;
        default: break;
    }
    return true;
}

namespace {

void assignSlotFile(DisneyMaterial& d, TextureSlot slot, const std::string& path, MapChannel channel) {
    PbrMaps m = d.pbrMaps();
    if (ScalarMap* s = scalarMap(m, slot)) {
        *s = ScalarMap{path, channel, false};
        d.setPbrMaps(m);
        return;
    }
    switch (slot) {
        case TextureSlot::Albedo: d.setAlbedoMap(path); break;
        case TextureSlot::Metalness:
            m.metalnessChannel = channel;
            d.setPbrMaps(m);
            d.setMetalnessMap(path);
            break;
        case TextureSlot::Roughness:
            m.roughnessChannel = channel;
            d.setPbrMaps(m);
            d.setRoughnessMap(path);
            break;
        case TextureSlot::Opacity:
            m.opacityChannel = channel;
            d.setPbrMaps(m);
            d.setOpacityMap(path);
            break;
        case TextureSlot::SpecularColor:
            m.specularColorMap = path;
            d.setPbrMaps(m);
            break;
        case TextureSlot::SheenColor:
            m.sheenColorMap = path;
            d.setPbrMaps(m);
            break;
        case TextureSlot::Normal: d.setNormalMap(path); break;
        case TextureSlot::Displacement: d.setDisplacementMap(path); break;
        case TextureSlot::Emission: d.setEmissionMap(path); break;
        default: break;
    }
}

} // namespace

void setTextureSlotFile(DisneyMaterial& d, TextureSlot slot, const std::string& path, MapChannel channel) {
    setTextureSlotImage(d, slot, nullptr); // dosyasız görüntü de gitsin, aynı yol yeniden okunsun
    if (!path.empty()) assignSlotFile(d, slot, path, channel);
}

void setTextureSlotImage(DisneyMaterial& d, TextureSlot slot, std::shared_ptr<Image> image) {
    assignSlotFile(d, slot, {}, MapChannel::Auto);
    PbrImages p = d.pbrImages();
    switch (slot) {
        case TextureSlot::Albedo: d.setAlbedoImage(std::move(image)); return;
        case TextureSlot::Metalness: d.setMetalnessImage(std::move(image)); return;
        case TextureSlot::Roughness: d.setRoughnessImage(std::move(image)); return;
        case TextureSlot::Opacity: d.setOpacityImage(std::move(image)); return;
        case TextureSlot::Normal: d.setNormalImage(std::move(image)); return;
        case TextureSlot::Displacement: d.setDisplacementImage(std::move(image)); return;
        case TextureSlot::Emission: d.setEmissionImage(std::move(image)); return;
        case TextureSlot::Specular: p.specular = std::move(image); break;
        case TextureSlot::SpecularColor: p.specularColor = std::move(image); break;
        case TextureSlot::Transmission: p.transmission = std::move(image); break;
        case TextureSlot::Bump: p.bumpNormal = std::move(image); break;
        case TextureSlot::Ao: p.ao = std::move(image); break;
        case TextureSlot::Coat: p.coat = std::move(image); break;
        case TextureSlot::CoatRoughness: p.coatRoughness = std::move(image); break;
        case TextureSlot::Anisotropy: p.anisotropy = std::move(image); break;
        case TextureSlot::SheenColor: p.sheenColor = std::move(image); break;
        case TextureSlot::Subsurface: p.subsurface = std::move(image); break;
        case TextureSlot::DirtMask: p.dirtMask = std::move(image); break;
        case TextureSlot::Count: return;
    }
    d.setPbrImages(std::move(p));
}

MapChannel textureSlotChannel(const DisneyMaterial& d, TextureSlot slot) {
    const PbrMaps& m = d.pbrMaps();
    if (const ScalarMap* s = scalarMap(m, slot)) return s->channel;
    return slot == TextureSlot::Roughness ? m.roughnessChannel : slot == TextureSlot::Metalness ? m.metalnessChannel : slot == TextureSlot::Opacity ? m.opacityChannel : MapChannel::Auto;
}

void setTextureSlotChannel(DisneyMaterial& d, TextureSlot slot, MapChannel channel) {
    PbrMaps m = d.pbrMaps();
    if (ScalarMap* s = scalarMap(m, slot)) s->channel = channel;
    else if (slot == TextureSlot::Roughness) m.roughnessChannel = channel;
    else if (slot == TextureSlot::Metalness) m.metalnessChannel = channel;
    else if (slot == TextureSlot::Opacity) m.opacityChannel = channel;
    else return;
    d.setPbrMaps(m);
}

bool textureSlotInverted(const DisneyMaterial& d, TextureSlot slot) {
    const PbrMaps& m = d.pbrMaps();
    if (const ScalarMap* s = scalarMap(m, slot)) return s->invert;
    return slot == TextureSlot::Roughness ? m.roughnessMin > m.roughnessMax : slot == TextureSlot::Metalness && m.metalnessMin > m.metalnessMax;
}

void setTextureSlotInverted(DisneyMaterial& d, TextureSlot slot, bool invert) {
    if (textureSlotInverted(d, slot) == invert) return;
    PbrMaps m = d.pbrMaps();
    if (ScalarMap* s = scalarMap(m, slot)) s->invert = invert;
    else if (slot == TextureSlot::Roughness) std::swap(m.roughnessMin, m.roughnessMax);
    else if (slot == TextureSlot::Metalness) std::swap(m.metalnessMin, m.metalnessMax);
    else return;
    d.setPbrMaps(m);
}

void setSpecGlossWorkflow(DisneyMaterial& d, bool specGloss) {
    PbrMaps m = d.pbrMaps();
    if (m.specGloss == specGloss) return;
    m.specGloss = specGloss;
    // Dokulu metal: rengi taşıyan harita iki iş akışında başka yuvadadır (metalde taban rengi, S/G'de yansıma rengi).
    if (specGloss && !d.albedoMap().empty() && d.metalnessMap().empty() && d.metallic() > 0.5f) {
        m.specularColorMap = d.albedoMap();
        m.specularFactor = m.tint;
        m.tint = Color3f(1.0f);
        d.setAlbedoMap("");
        d.setBaseColor(Color3f(0.0f));
        d.setPbrMaps(m);
        return;
    }
    const Color3f diffuse = d.baseColor();
    if (!specGloss && !m.specularColorMap.empty() && d.albedoMap().empty() && std::max({diffuse.r, diffuse.g, diffuse.b}) < 0.02f) {
        d.setAlbedoMap(m.specularColorMap);
        d.setBaseColor(Color3f(1.0f));
        d.setMetallic(1.0f);
        m.tint = m.specularFactor;
        m.specularColorMap.clear();
        d.setPbrMaps(m);
        return;
    }
    // Dokulu taban renginin çarpanı tint'tir, dokusuzunki taban rengi.
    const bool textured = !d.albedoMap().empty();
    const Color3f color = textured ? m.tint : d.baseColor();
    Color3f out;
    if (specGloss) {
        const float metal = d.metalnessMap().empty() ? d.metallic() : 0.0f;
        m.specularFactor = m.specularColorMap.empty() ? Color3f(0.04f) * (1.0f - metal) + color * metal : Color3f(1.0f);
        out = color * (1.0f - metal);
    } else {
        float metal = 0.0f;
        specGlossToMetalRough(color, m.specularColorMap.empty() ? m.specularFactor : Color3f(0.04f), out, metal);
        d.setMetallic(metal);
        d.setSpecular(0.5f);
    }
    if (textured) {
        if (!specGloss) m.tint = out;
    } else {
        d.setBaseColor(out);
    }
    d.setPbrMaps(m);
}

std::vector<std::string> unusedSiblingTextures(const DisneyMaterial& d, const std::string& path) {
    std::vector<std::string> out;
    if (path.empty()) return out;
    const std::string folder = pathToUtf8(pathFromUtf8(path).parent_path());
    if (folder.empty()) return out;
    auto normalized = [](std::string p) {
        if (std::string set = udimPatternOf(p); !set.empty()) p = std::move(set); // setler karoları desen olarak tutar
        std::error_code ec;
        const auto canon = std::filesystem::weakly_canonical(pathFromUtf8(p), ec);
        return ec ? p : pathToUtf8(canon);
    };
    std::vector<std::string> used;
    for (int i = 0; i < static_cast<int>(TextureSlot::Count); ++i)
        if (const std::string p = textureSlotPath(d, static_cast<TextureSlot>(i)); !p.empty()) used.push_back(normalized(p));
    const std::string own = normalized(path);
    for (const TextureSet& set : recognizeTextureSets(imagesInFolder(folder))) {
        const bool mine = std::any_of(set.files.begin(), set.files.end(), [&](const TextureSetFile& f) { return normalized(f.path) == own; });
        if (!mine) continue;
        for (const TextureSetFile& f : set.files)
            if (f.role != TextureRole::Unknown && std::find(used.begin(), used.end(), normalized(f.path)) == used.end()) out.push_back(f.path);
    }
    return out;
}

MaterialPreset mergeTextureSet(MaterialPreset current, const TextureSet& set) {
    const MaterialPreset from = presetFromTextureSet(set);
    const auto src = presetMapSlots(from);
    const PbrMaps old = current.pbr;
    // Kanal, aralık, yön ve iş akışı setten; güçler ve doku tonu kullanıcıdan.
    current.pbr = from.pbr;
    current.pbr.tint = old.tint;
    current.pbr.normalStrength = old.normalStrength;
    current.pbr.bumpStrength = old.bumpStrength;
    current.pbr.aoStrength = old.aoStrength;
    const MaterialPreset before = [&] {
        MaterialPreset b = current;
        b.pbr = old;
        return b;
    }();
    const auto had = presetMapSlots(before);
    const auto dst = presetMapSlots(current);
    for (size_t i = 0; i < std::min(src.size(), dst.size()); ++i) *dst[i].second = src[i].second.empty() ? had[i].second : src[i].second;
    if (current.graph) {
        auto g = std::make_shared<MaterialGraph>(*current.graph);
        for (const auto& [key, path] : src)
            if (!path.empty()) g->disconnect(g->output(), key); // yuvanın yeni sahibi set
        current.graph = std::move(g);
    }
    if (from.roughnessMap.empty()) {
        current.pbr.roughnessChannel = old.roughnessChannel;
        current.pbr.roughnessMin = old.roughnessMin;
        current.pbr.roughnessMax = old.roughnessMax;
    }
    if (from.metalnessMap.empty()) {
        current.pbr.metalnessChannel = old.metalnessChannel;
        current.pbr.metalnessMin = old.metalnessMin;
        current.pbr.metalnessMax = old.metalnessMax;
    } else {
        current.metallic = 1.0f;
    }
    if (from.normalMap.empty()) current.pbr.normalDirectX = old.normalDirectX;
    // Kapalı duran katman, dokusu gelince açılır.
    auto open = [](float& v, float on, const std::string& map) {
        if (!map.empty() && v <= 0.0f) v = on;
    };
    open(current.clearCoat, 1.0f, from.pbr.coat.path);
    open(current.clearCoat, 1.0f, from.pbr.coatRoughness.path);
    open(current.specularTransmission, 1.0f, from.pbr.transmission.path);
    open(current.subsurface, 1.0f, from.pbr.subsurface.path);
    open(current.sheen, 1.0f, from.pbr.sheenColorMap);
    open(current.anisotropy, 1.0f, from.pbr.anisotropy.path);
    if (!from.pbr.coatRoughness.path.empty()) current.clearCoatRoughness = 1.0f;
    if (!from.emissionMap.empty() && current.emissive <= 0.0f) {
        current.emissive = 1.0f; // haritanın kendi renkleri
        current.emissionColor = Color3f(1.0f);
        current.hasEmissionColor = true;
    }
    current.kind = MaterialKind::Generic;
    return current;
}

TextureSlot slotForRole(TextureRole role) {
    for (int i = 0; role != TextureRole::Unknown && i < static_cast<int>(TextureSlot::Count); ++i)
        if (const auto s = static_cast<TextureSlot>(i); s != TextureSlot::Specular && textureSlotSuits(s, role)) return s;
    return TextureSlot::Count;
}

bool textureSlotSuits(TextureSlot slot, TextureRole role) {
    using S = TextureSlot;
    using R = TextureRole;
    switch (slot) {
        case S::Albedo: return role == R::BaseColor;
        case S::Metalness: return role == R::Metalness || role == R::ORM || role == R::RMA || role == R::MRA || role == R::MetallicSmoothness || role == R::MaskMap;
        case S::Roughness: return role == R::Roughness || role == R::Glossiness || role == R::ORM || role == R::RMA || role == R::MRA || role == R::MetallicSmoothness || role == R::MaskMap || role == R::SpecularSmoothness;
        case S::Specular:
        case S::SpecularColor: return role == R::SpecularColor || role == R::SpecularSmoothness;
        case S::Transmission: return role == R::Transmission;
        case S::Opacity: return role == R::Opacity;
        case S::Normal: return role == R::Normal;
        case S::Bump:
        case S::Displacement: return role == R::Bump || role == R::Displacement;
        case S::Ao: return role == R::AO || role == R::ORM || role == R::RMA || role == R::MRA || role == R::MaskMap;
        case S::Coat: return role == R::Coat;
        case S::CoatRoughness: return role == R::CoatRoughness;
        case S::Anisotropy: return role == R::Anisotropy;
        case S::SheenColor: return role == R::SheenColor;
        case S::Subsurface: return role == R::Subsurface;
        case S::Emission: return role == R::Emission;
        case S::Count: break;
    }
    return false;
}

} // namespace photon
