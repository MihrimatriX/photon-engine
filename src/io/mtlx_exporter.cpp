// mtlx_exporter.cpp — Yerel MaterialX 1.39 (.mtlx) XML dışa aktarıcı uygulaması (F7.17).
//
// Malzemenin PBR ayarları (kanal, aralık, ters, renk çarpanı, tekrar ve döndürme, AO, DirectX normal,
// Specular/Glossiness) standart kütüphane düğümleriyle yazılır; dokuya dokunulmaz, hesap alıcı programda
// yapılır. Karşılığı olmayan özellikler MtlxExport::notes'ta sayılır, sessizce düşmez.
#include "io/mtlx_exporter.h"

#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/labeled_material.h"
#include "materials/lambertian.h"
#include "materials/mirror.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <set>
#include <sstream>

namespace photon {
namespace {

std::string xmlEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (c == '\\') out += '/';
        else out.push_back(c);
    }
    return out;
}

std::string safeMtlxId(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '_') out.push_back(static_cast<char>(c));
        else out.push_back('_');
    }
    if (out.empty()) out = "Material";
    if (std::isdigit(static_cast<unsigned char>(out[0]))) out.insert(out.begin(), '_');
    return out;
}

std::string fmtF(float v) {
    if (!std::isfinite(v)) v = 0.0f;
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.6g", static_cast<double>(v));
    return std::string(buf);
}

std::string fmtC3(const Color3f& c) { return fmtF(c.r) + ", " + fmtF(c.g) + ", " + fmtF(c.b); }

/// Bir girişin kaynağı: sabit değer ya da grafikteki bir düğüm.
struct Value {
    std::string type, text;
    bool node = false;
};
Value constant(float v) { return {"float", fmtF(v)}; }
Value constant(const Color3f& c) { return {"color3", fmtC3(c)}; }
Value constant(float x, float y) { return {"vector2", fmtF(x) + ", " + fmtF(y)}; }
Value constant(float x, float y, float z) { return {"vector3", fmtF(x) + ", " + fmtF(y) + ", " + fmtF(z)}; }

struct Input {
    const char* name;
    Value value;
};

/// Doku düğümleri tek bir nodegraph'ta toplanır; aynı dosyanın aynı okunuşu bir kez yazılır (paketli ORM).
class Graph {
public:
    Graph(const TextureMatrix& m, const std::function<std::string(const std::string&)>& mapPath) : m_matrix(m), m_mapPath(mapPath) {}

    Value add(const std::string& prefix, const char* category, const char* type, std::initializer_list<Input> inputs) {
        const std::string name = prefix + (m_count[prefix]++ ? "_" + std::to_string(m_count[prefix]) : "");
        m_body << "    <" << category << " name=\"" << name << "\" type=\"" << type << "\">\n";
        for (const Input& in : inputs)
            m_body << "      <input name=\"" << in.name << "\" type=\"" << in.value.type << "\" " << (in.value.node ? "nodename" : "value") << "=\""
                   << in.value.text << "\" />\n";
        m_body << "    </" << category << ">\n";
        return {type, name, true};
    }

    Value image(const std::string& prefix, const char* type, const std::string& path, bool srgb) {
        Value& v = m_images[path + "|" + type + (srgb ? "|s" : "|r")];
        if (v.node) return v;
        const std::string name = prefix + "_tex" + (m_count[prefix + "_tex"]++ ? "_" + std::to_string(m_count[prefix + "_tex"]) : "");
        const Value uv = texcoord();
        m_body << "    <image name=\"" << name << "\" type=\"" << type << "\">\n      <input name=\"file\" type=\"filename\" value=\""
               << xmlEscape(m_mapPath ? m_mapPath(path) : path) << "\" colorspace=\"" << (srgb ? "srgb_texture" : "none") << "\" />\n";
        if (uv.node) m_body << "      <input name=\"texcoord\" type=\"vector2\" nodename=\"" << uv.text << "\" />\n";
        m_body << "    </image>\n";
        return v = {type, name, true};
    }

    /// Dokunun tek kanalı (0..1).
    Value channel(const std::string& prefix, const std::string& path, MapChannel c, MapChannel natural) {
        if (c == MapChannel::Auto) c = natural;
        if (c == MapChannel::Gray)
            return add(prefix + "_gray", "dotproduct", "float", {{"in1", image(prefix, "vector3", path, false)}, {"in2", constant(1.0f / 3.0f, 1.0f / 3.0f, 1.0f / 3.0f)}});
        const bool alpha = c == MapChannel::A;
        const int index = alpha ? 3 : c == MapChannel::G ? 1 : c == MapChannel::B ? 2 : 0;
        return add(prefix + "_channel", "extract", "float", {{"in", image(prefix, alpha ? "color4" : "color3", path, false)}, {"index", {"integer", std::to_string(index)}}});
    }
    /// 0..1'i [low, high] aralığına taşır (low > high: ters).
    Value range(const std::string& prefix, const Value& v, float low, float high) {
        if (low == 0.0f && high == 1.0f) return v;
        return add(prefix + "_range", "remap", "float",
                   {{"in", v}, {"inlow", constant(0.0f)}, {"inhigh", constant(1.0f)}, {"outlow", constant(low)}, {"outhigh", constant(high)}});
    }
    /// Kaydırıcıyla çarpılan tek değerli harita.
    Value scalar(const std::string& prefix, const ScalarMap& m, float factor) {
        const Value v = channel(prefix, m.path, m.channel, MapChannel::R);
        return m.invert ? range(prefix, v, factor, 0.0f) : range(prefix, v, 0.0f, factor);
    }
    Value times(const std::string& prefix, const Value& a, const Value& b) { return add(prefix, "multiply", a.type.c_str(), {{"in1", a}, {"in2", b}}); }

    /// Shader girişine bağlanacak çıkış adı.
    std::string output(const char* name, const Value& v) {
        m_outputs << "    <output name=\"out_" << name << "\" type=\"" << v.type << "\" nodename=\"" << v.text << "\" />\n";
        return std::string("out_") + name;
    }
    bool empty() const { return m_images.empty(); }
    std::string text() const { return m_body.str() + m_outputs.str(); }
    const TextureMatrix& matrix() const { return m_matrix; }

private:
    /// tex = M · uv + t (motorla aynı matris); özdeşse düğüm yok, varsayılan UV okunur.
    /// Motorun v'si üstten aşağı, MaterialX'inki alttan yukarı sayar: dönüş yönü ve kayma buna çevrilir.
    /// Dokular yinelendiği için kaymanın tam sayı kısmı atılır.
    static TextureMatrix upward(TextureMatrix m) {
        auto wrap = [](float x) { x -= std::round(x); return std::abs(x) < 1e-5f ? 0.0f : x; };
        m.tx = wrap(m.tx + m.m01);
        m.ty = wrap(1.0f - m.m11 - m.ty);
        m.m01 = m.m01 == 0.0f ? 0.0f : -m.m01;
        m.m10 = m.m10 == 0.0f ? 0.0f : -m.m10;
        return m;
    }

    Value texcoord() {
        const TextureMatrix m = upward(m_matrix);
        if (m_uv.node || (m.m00 == 1.0f && m.m11 == 1.0f && m.m01 == 0.0f && m.m10 == 0.0f && m.tx == 0.0f && m.ty == 0.0f)) return m_uv;
        const Value uv = add("uv", "texcoord", "vector2", {});
        Value scaled;
        if (m.m01 == 0.0f && m.m10 == 0.0f) {
            scaled = add("uv_scale", "multiply", "vector2", {{"in1", uv}, {"in2", constant(m.m00, m.m11)}});
        } else {
            const Value u = add("uv_u", "dotproduct", "float", {{"in1", uv}, {"in2", constant(m.m00, m.m01)}});
            const Value v = add("uv_v", "dotproduct", "float", {{"in1", uv}, {"in2", constant(m.m10, m.m11)}});
            scaled = add("uv_rotate", "combine2", "vector2", {{"in1", u}, {"in2", v}});
        }
        m_uv = m.tx == 0.0f && m.ty == 0.0f ? scaled : add("uv_offset", "add", "vector2", {{"in1", scaled}, {"in2", constant(m.tx, m.ty)}});
        return m_uv;
    }

    TextureMatrix m_matrix;
    std::function<std::string(const std::string&)> m_mapPath;
    std::ostringstream m_body, m_outputs;
    std::map<std::string, int> m_count;
    std::map<std::string, Value> m_images;
    Value m_uv;
};

/// pbr_maps.h specGlossToMetalRough'un düğüm karşılığı (glTF'nin resmî dönüşümü).
void specGlossNodes(Graph& g, const Value& diffuse, const Value& specular, Value& base, Value& metallic) {
    constexpr float kD = 0.04f;
    const Color3f luma(0.299f, 0.587f, 0.114f);
    auto num = [&](const char* category, const Value& a, const Value& b) { return g.add("sg", category, "float", {{"in1", a}, {"in2", b}}); };
    auto col = [&](const char* category, const Value& a, const Value& b) { return g.add("sg", category, "color3", {{"in1", a}, {"in2", b}}); };
    auto part = [&](const Value& c, int i) { return g.add("sg", "extract", "float", {{"in", c}, {"index", {"integer", std::to_string(i)}}}); };
    auto perceived = [&](const Value& c) {
        const Value w = col("multiply", col("multiply", c, c), constant(luma));
        return g.add("sg", "sqrt", "float", {{"in", num("add", num("add", part(w, 0), part(w, 1)), part(w, 2))}});
    };
    const Value keep = num("subtract", constant(1.0f), num("max", num("max", part(specular, 0), part(specular, 1)), part(specular, 2)));
    const Value d = perceived(diffuse), s = perceived(specular);
    // a·m² + b·m + c = 0; s < 0.04 yalıtkandır, orada kök kullanılmaz (motorla aynı).
    const Value b = num("add", num("multiply", num("multiply", d, keep), constant(1.0f / (1.0f - kD))), num("subtract", s, constant(2.0f * kD)));
    const Value c = num("subtract", constant(kD), num("max", s, constant(kD)));
    const Value disc = num("max", num("subtract", num("multiply", b, b), num("multiply", c, constant(4.0f * kD))), constant(0.0f));
    const Value root = num("multiply", num("subtract", g.add("sg", "sqrt", "float", {{"in", disc}}), b), constant(1.0f / (2.0f * kD)));
    const Value solved = g.add("sg", "clamp", "float", {{"in", root}, {"low", constant(0.0f)}, {"high", constant(1.0f)}});
    metallic = g.add("metalness", "ifgreatereq", "float", {{"value1", s}, {"value2", constant(kD)}, {"in1", solved}, {"in2", constant(0.0f)}});
    const Value rest = num("subtract", constant(1.0f), metallic);
    const Value fromDiffuse = col("multiply", diffuse, num("divide", num("multiply", keep, constant(1.0f / (1.0f - kD))), num("max", rest, constant(1e-4f))));
    const Value fromSpecular = col("divide", col("subtract", specular, num("multiply", rest, constant(kD))), num("max", metallic, constant(1e-4f)));
    const Value mixed = g.add("sg", "mix", "color3", {{"fg", fromSpecular}, {"bg", fromDiffuse}, {"mix", num("multiply", metallic, metallic)}});
    base = g.add("base_color", "clamp", "color3", {{"in", mixed}, {"low", constant(0.0f)}, {"high", constant(1.0f)}});
}

/// XML öznitelik değeri. Denetim karakterleri XML 1.0'da yazılamaz, atılır.
std::string xmlText(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (static_cast<unsigned char>(c) >= 0x20) out += c;
    }
    return out;
}

/// Teğet uzayı normali: şiddet, DirectX yeşili ve dokuyla birlikte dönen eksenler.
Value normalNodes(Graph& g, const std::string& path, const PbrMaps& maps) {
    const Value img = g.image("normal", "vector3", path, false);
    const TextureMatrix& m = g.matrix();
    const float flip = maps.normalDirectX ? -1.0f : 1.0f, s = maps.normalStrength;
    if (m.m01 == 0.0f && m.m00 > 0.0f) {
        const Value scale = maps.normalDirectX ? constant(s, -s) : constant(s);
        return g.add("normal", "normalmap", "vector3", {{"in", img}, {"scale", scale}});
    }
    // x' = c·x − s·y, y' = s·x + c·y; [0,1] kodlamasında: r' = c·r − s·g + ½(1 − c + s).
    const float len = std::sqrt(m.m00 * m.m00 + m.m01 * m.m01);
    const float cs = len > 0.0f ? m.m00 / len : 1.0f, sn = len > 0.0f ? -m.m01 / len : 0.0f;
    auto row = [&](float a, float b) {
        const Value d = g.add("normal_rot", "dotproduct", "float", {{"in1", img}, {"in2", constant(a, b, 0.0f)}});
        return g.add("normal_rot", "add", "float", {{"in1", d}, {"in2", constant(0.5f * (1.0f - a - b))}});
    };
    const Value x = row(cs, -sn * flip), y = row(sn, cs * flip);
    const Value z = g.add("normal_rot", "dotproduct", "float", {{"in1", img}, {"in2", constant(0.0f, 0.0f, 1.0f)}});
    const Value turned = g.add("normal_rot", "combine3", "vector3", {{"in1", x}, {"in2", y}, {"in3", z}});
    return g.add("normal", "normalmap", "vector3", {{"in", turned}, {"scale", constant(s)}});
}

/// Maskenin okunacak kanalı: dosyanın alfası kullanılıyorsa o, değilse gri (loadOpacityImage ile aynı kural).
MapChannel opacityChannel(const std::string& path) {
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    for (const std::string& file : textureFiles(path))
        if (loadRGBA8(file, px, w, h))
            for (size_t i = 3; i < px.size(); i += 4)
                if (px[i] != 255) return MapChannel::A;
    return MapChannel::Gray;
}

/// Shader'ın bir girişi: grafikten geliyorsa çıkış adıyla, değilse değeriyle yazılır.
struct Param {
    const char *openPbr, *standard; ///< boş: bu modelde yok
    Value value;
};

} // namespace

MtlxExport buildMtlx(const Material& matIn, const std::string& name, MtlxSurfaceModel model,
                     const std::function<std::string(const std::string&)>& mapPath) {
    MtlxExport result;
    auto note = [&](const char* text) { result.notes.emplace_back(text); };
    const Material* mat = &matIn;
    if (const auto* lm = dynamic_cast<const LabeledMaterial*>(mat)) {
        mat = &lm->base();
        note("Etiketler");
    }
    if (mat->roundEdgeRadius() > 0.0f) note("Yuvarlatılmış kenar");
    if (mat->surfaceDirt()) note("Kir ve kenar aşınması");

    const std::string id = safeMtlxId(name);
    const bool openPbr = model == MtlxSurfaceModel::OpenPBR;
    const auto* d = dynamic_cast<const DisneyMaterial*>(mat);
    Graph g(d ? d->textureTransform() : TextureMatrix{}, mapPath);
    std::vector<Param> params;
    std::string normalOut;

    const Value one = constant(1.0f);
    if (d) {
        const PbrMaps& maps = d->pbrMaps();
        const bool textured = !d->albedoMap().empty();
        Value base = constant(d->baseColor()), metal = constant(d->metallic()), rough = constant(d->roughness());
        if (textured) {
            base = g.image("base_color", "color3", d->albedoMap(), true);
            if (maps.tint != Color3f(1.0f)) base = g.times("base_color_tint", base, constant(maps.tint));
        }
        if (!d->metalnessMap().empty() && !maps.specGloss)
            metal = g.range("metalness", g.channel("metalness", d->metalnessMap(), maps.metalnessChannel, MapChannel::B), maps.metalnessMin, maps.metalnessMax);
        if (!d->roughnessMap().empty())
            rough = g.range("roughness", g.channel("roughness", d->roughnessMap(), maps.roughnessChannel, MapChannel::G), maps.roughnessMin, maps.roughnessMax);
        if (maps.specGloss) {
            Value spec = constant(maps.specularFactor);
            if (!maps.specularColorMap.empty()) {
                spec = g.image("specular_color", "color3", maps.specularColorMap, true);
                if (maps.specularFactor != Color3f(1.0f)) spec = g.times("specular_color_tint", spec, constant(maps.specularFactor));
            }
            if (base.node || spec.node) {
                specGlossNodes(g, base, spec, base, metal);
            } else {
                Color3f b;
                float m = 0.0f;
                specGlossToMetalRough(d->baseColor(), maps.specularFactor, b, m);
                base = constant(b), metal = constant(m);
            }
        }
        if (!maps.ao.path.empty() && maps.aoStrength > 0.0f) {
            const Value ao = g.channel("occlusion", maps.ao.path, maps.ao.channel, MapChannel::R);
            const float low = 1.0f - maps.aoStrength;
            const Value shade = maps.ao.invert ? g.range("occlusion", ao, 1.0f, low) : g.range("occlusion", ao, low, 1.0f);
            base = g.times("base_color_occlusion", base, shade);
        }
        auto layer = [&](const char* prefix, const ScalarMap& m, float v) { return m.path.empty() ? constant(v) : g.scalar(prefix, m, v); };

        // specular > 0.5 dik yansımayı ior'un verdiğinin üstüne çıkarır: karşılığı daha yüksek ior'dur.
        const float specular = maps.specGloss ? 0.5f : d->specular();
        float ior = d->ior();
        if (specular > 0.5f && d->specularTransmission() <= 0.0f) {
            const float r = (ior - 1.0f) / (ior + 1.0f), root = std::sqrt(std::clamp(r * r * 2.0f * specular, 0.0f, 0.98f));
            ior = (1.0f + root) / (1.0f - root);
        }
        params = {{"base_weight", "base", one}, {"base_color", "base_color", base}, {"base_metalness", "metalness", metal}};
        params.push_back({"specular_weight", "specular", maps.specGloss ? one : layer("specular", maps.specular, std::clamp(specular * 2.0f, 0.0f, 1.0f))});
        params.push_back({"specular_roughness", "specular_roughness", rough});
        params.push_back({"specular_ior", "specular_IOR", constant(ior)});
        if (d->diffuseRoughness() > 0.0f) params.push_back({"base_diffuse_roughness", "diffuse_roughness", constant(d->diffuseRoughness())});
        if (d->edgeTint() != Color3f(1.0f)) params.push_back({"specular_color", "specular_color", constant(d->edgeTint())});
        if (d->anisotropy() > 0.0f) params.push_back({"specular_roughness_anisotropy", "specular_anisotropy", layer("anisotropy", maps.anisotropy, d->anisotropy())});
        if (d->specularTransmission() > 0.0f) {
            params.push_back({"transmission_weight", "transmission", layer("transmission", maps.transmission, d->specularTransmission())});
            params.push_back({"transmission_color", "transmission_color", base});
        }
        if (d->clearCoat() > 0.0f) {
            params.push_back({"coat_weight", "coat", layer("coat", maps.coat, d->clearCoat())});
            params.push_back({"coat_roughness", "coat_roughness", layer("coat_roughness", maps.coatRoughness, d->clearCoatRoughness())});
            params.push_back({"coat_ior", "coat_IOR", constant(d->coatIor())});
            if (d->coatTint() != Color3f(1.0f)) params.push_back({"coat_color", "coat_color", constant(d->coatTint())});
        }
        if (d->sheen() > 0.0f) {
            Value color = constant(d->sheenColor());
            if (!maps.sheenColorMap.empty()) {
                color = g.image("sheen_color", "color3", maps.sheenColorMap, true);
                if (d->hasCustomSheenColor() && d->sheenColor() != Color3f(1.0f)) color = g.times("sheen_color_tint", color, constant(d->sheenColor()));
            }
            params.push_back({"fuzz_weight", "sheen", constant(d->sheen())});
            params.push_back({"fuzz_color", "sheen_color", color});
            params.push_back({"fuzz_roughness", "sheen_roughness", constant(d->sheenRoughness())});
        }
        if (d->thinFilmThickness() > 0.0f) {
            params.push_back({"thin_film_weight", nullptr, one});
            params.push_back({"thin_film_thickness", "thin_film_thickness", constant(d->thinFilmThickness() * (openPbr ? 0.001f : 1.0f))}); // OpenPBR: µm
            params.push_back({"thin_film_ior", "thin_film_IOR", constant(d->thinFilmIor())});
        }
        if (d->subsurface() > 0.0f) {
            params.push_back({"subsurface_weight", "subsurface", layer("subsurface", maps.subsurface, d->subsurface())});
            params.push_back({"subsurface_color", "subsurface_color", base});
            params.push_back({"subsurface_radius", "subsurface_scale", constant(d->subsurfaceScale())});
            params.push_back({"subsurface_radius_scale", "subsurface_radius", constant(d->subsurfaceRadius())});
            params.push_back({"subsurface_scatter_anisotropy", "subsurface_anisotropy", constant(d->subsurfaceAnisotropy())});
        }
        if (!d->emission().isBlack()) {
            const float lum = std::max({d->emission().r, d->emission().g, d->emission().b, 1e-4f});
            Value color = constant(d->emission() / lum);
            if (!d->emissionMap().empty()) color = g.times("emission_tint", g.image("emission", "color3", d->emissionMap(), true), color);
            params.push_back({"emission_luminance", "emission", constant(lum)});
            params.push_back({"emission_color", "emission_color", color});
        }
        if (d->baseOpacity() < 1.0f || !d->opacityMap().empty()) {
            Value o = constant(d->baseOpacity());
            if (!d->opacityMap().empty()) o = g.range("opacity", g.channel("opacity", d->opacityMap(), maps.opacityChannel, opacityChannel(d->opacityMap())), 0.0f, d->baseOpacity());
            if (!openPbr) o = o.node ? g.add("opacity_rgb", "combine3", "color3", {{"in1", o}, {"in2", o}, {"in3", o}}) : constant(Color3f(d->baseOpacity()));
            params.push_back({"geometry_opacity", "opacity", o});
        }
        Value normal;
        if (!d->normalMap().empty()) normal = normalNodes(g, d->normalMap(), maps);
        if (!maps.bump.path.empty()) {
            const Value height = g.scalar("bump", maps.bump, 1.0f);
            normal = normal.node ? g.add("bump", "bump", "vector3", {{"height", height}, {"scale", constant(maps.bumpStrength)}, {"normal", normal}})
                                 : g.add("bump", "bump", "vector3", {{"height", height}, {"scale", constant(maps.bumpStrength)}});
            note("Kabartma şiddeti (birimi programa göre değişir)");
        }
        if (normal.node) params.push_back({"geometry_normal", "normal", normal});

        if (d->textureMapping() != DisneyMaterial::TextureMapping::UV && !g.empty()) note("Kutu eşleme (modelin UV'si okunur)");
        if (d->displacementImage()) note("Yer değiştirme");
        if (d->flakeDensity() > 0.0f) note("Metalik pullar");
        if (d->diffuseTransmission() > 0.0f) note("Difüz geçirgenlik");
        const bool embedded = (d->albedoImage() && d->albedoMap().empty()) || (d->normalImage() && d->normalMap().empty()) ||
                              (d->roughnessImage() && d->roughnessMap().empty()) || (d->metalnessImage() && d->metalnessMap().empty()) ||
                              (d->emissionImage() && d->emissionMap().empty()) || (d->opacityImage() && d->opacityMap().empty());
        if (embedded) note("Model dosyasına gömülü dokular");
    } else if (const auto* gl = dynamic_cast<const Dielectric*>(mat)) {
        const bool absorbs = gl->absorptionColor() != Color3f(1.0f);
        params = {{"base_color", "base_color", constant(gl->tint())}, {"specular_roughness", "specular_roughness", constant(gl->roughness())},
                  {"specular_ior", "specular_IOR", constant(gl->ior())}, {"transmission_weight", "transmission", one},
                  {"transmission_color", "transmission_color", constant(absorbs ? gl->absorptionColor() : gl->tint())}};
        const bool scatters = gl->scatterDensity() > 0.0f;
        if (absorbs || scatters) {
            // MaterialX hacmi derinlikle tanımlar: soğurma = −ln(renk) / derinlik, saçılma = transmission_scatter / derinlik.
            const float depth = absorbs ? gl->absorptionDistance() : 1.0f;
            params[4].value = constant(gl->absorptionColor());
            params.push_back({"transmission_depth", "transmission_depth", constant(depth)});
            if (scatters) {
                params.push_back({"transmission_scatter", "transmission_scatter", constant(gl->scatterColor() * (gl->scatterDensity() * depth))});
                params.push_back({"transmission_scatter_anisotropy", "transmission_scatter_anisotropy", constant(gl->scatterAnisotropy())});
            }
            if (gl->tint() != Color3f(1.0f)) note("Camın yüzey rengi (hacim rengi yazıldı)");
        }
        if (gl->abbe() > 0.0f) {
            params.push_back({"transmission_dispersion_scale", nullptr, one});
            params.push_back({"transmission_dispersion_abbe_number", "transmission_dispersion", constant(gl->abbe())});
        }
        if (gl->thinFilmThickness() > 0.0f) {
            params.push_back({"thin_film_weight", nullptr, one});
            params.push_back({"thin_film_thickness", "thin_film_thickness", constant(gl->thinFilmThickness() * (openPbr ? 0.001f : 1.0f))});
            params.push_back({"thin_film_ior", "thin_film_IOR", constant(gl->ior())});
        }
        if (gl->thinWalled()) params.push_back({"geometry_thin_walled", "thin_walled", {"boolean", "true"}});
    } else if (const auto* m = dynamic_cast<const Mirror*>(mat)) {
        params = {{"base_color", "base_color", constant(m->reflectance())}, {"base_metalness", "metalness", one}, {"specular_roughness", "specular_roughness", constant(0.0f)}};
    } else if (const auto* l = dynamic_cast<const Lambertian*>(mat)) {
        params = {{"base_color", "base_color", constant(l->albedo())}, {"specular_weight", "specular", constant(0.0f)}, {"specular_roughness", "specular_roughness", one}};
        const SurfaceInteraction dummy{};
        if (const Color3f e = l->emitted(dummy); !e.isBlack()) {
            const float lum = std::max({e.r, e.g, e.b, 1e-4f});
            params.push_back({"emission_luminance", "emission", constant(lum)});
            params.push_back({"emission_color", "emission_color", constant(e / lum)});
        }
    }

    std::ostringstream shader;
    const char* category = openPbr ? "open_pbr_surface" : "standard_surface";
    shader << "  <" << category << " name=\"SR_" << id << "\" type=\"surfaceshader\">\n";
    for (const Param& p : params) {
        const char* param = openPbr ? p.openPbr : p.standard;
        if (!param) continue;
        shader << "    <input name=\"" << param << "\" type=\"" << p.value.type << "\" ";
        if (p.value.node) shader << "nodegraph=\"NG_" << id << "\" output=\"" << g.output(param, p.value) << "\" />\n";
        else shader << "value=\"" << p.value.text << "\" />\n";
    }
    shader << "  </" << category << ">\n";

    std::ostringstream oss;
    oss << "<?xml version=\"1.0\"?>\n<materialx version=\"1.39\" colorspace=\"lin_rec709\">\n";
    if (!g.empty()) oss << "  <nodegraph name=\"NG_" << id << "\">\n" << g.text() << "  </nodegraph>\n";
    oss << shader.str();
    // Düğüm adları ASCII'dir; malzemenin kendi adı uiname'de durur.
    oss << "  <surfacematerial name=\"M_" << id << "\" type=\"material\" uiname=\"" << xmlText(name) << "\">\n";
    oss << "    <input name=\"surfaceshader\" type=\"surfaceshader\" nodename=\"SR_" << id << "\" />\n";
    oss << "  </surfacematerial>\n</materialx>\n";
    result.xml = oss.str();
    return result;
}

std::string exportMaterialToMtlxText(const Material& mat, const std::string& name, MtlxSurfaceModel model) {
    return buildMtlx(mat, name, model).xml;
}

bool exportMaterialToMtlx(const std::string& path, const Material& mat, const std::string& name, MtlxSurfaceModel model,
                          std::string* error, std::vector<std::string>* notes) {
    namespace fs = std::filesystem;
    // Dokular belgenin yanındaki klasöre kopyalanır ve göreli yazılır: klasörle birlikte taşınabilir.
    const fs::path file = pathFromUtf8(path);
    const fs::path folder = pathFromUtf8(pathToUtf8(file.stem()) + "_dokular");
    std::map<std::string, std::string> done;
    std::set<std::string> taken;
    std::vector<std::string> missing;
    const MtlxExport doc = buildMtlx(mat, name, model, [&](const std::string& src) {
        if (const auto it = done.find(src); it != done.end()) return it->second;
        const fs::path from = pathFromUtf8(src);
        std::string leaf = pathToUtf8(from.filename());
        for (int i = 2; !taken.insert(leaf).second; ++i) leaf = pathToUtf8(from.stem()) + "_" + std::to_string(i) + pathToUtf8(from.extension());
        const fs::path to = file.parent_path() / folder / pathFromUtf8(leaf);
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        if (isUdimPattern(src)) { // MaterialX de aynı "<UDIM>" desenini kullanır
            const std::vector<UdimFile> tiles = udimFiles(src);
            for (const UdimFile& t : tiles)
                if (!ec) fs::copy_file(pathFromUtf8(t.path), to.parent_path() / pathFromUtf8(udimTilePath(leaf, t.number)), fs::copy_options::overwrite_existing, ec);
            if (tiles.empty()) ec = std::make_error_code(std::errc::no_such_file_or_directory);
        } else {
            fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
        }
        if (ec) missing.push_back(leaf);
        return done[src] = ec ? src : pathToUtf8(folder) + "/" + leaf;
    });
    if (notes) {
        *notes = doc.notes;
        for (const std::string& m : missing) notes->push_back("Kopyalanamayan doku: " + m);
    }
    std::ofstream out(file, std::ios::binary);
    if (!out) {
        if (error) *error = "MaterialX dosyası açılamadı: " + path;
        return false;
    }
    out.write(doc.xml.data(), static_cast<std::streamsize>(doc.xml.size()));
    if (!out) {
        if (error) *error = "MaterialX dosyası yazılamadı: " + path;
        return false;
    }
    return true;
}

} // namespace photon
