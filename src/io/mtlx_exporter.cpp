// mtlx_exporter.cpp — Yerel MaterialX 1.39 (.mtlx) XML dışa aktarıcı uygulaması (F7.17).
#include "io/mtlx_exporter.h"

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
#include <fstream>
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

std::string fmtC3(const Color3f& c) {
    return fmtF(c.r) + ", " + fmtF(c.g) + ", " + fmtF(c.b);
}

} // namespace

std::string exportMaterialToMtlxText(const Material& matIn, const std::string& name, MtlxSurfaceModel model) {
    const Material* mat = &matIn;
    if (const auto* lm = dynamic_cast<const LabeledMaterial*>(mat)) mat = &lm->base();

    const std::string id = safeMtlxId(name);
    const std::string shaderName = "SR_" + id;
    const std::string matName = "M_" + id;
    const std::string ngName = "NG_" + id;

    Color3f baseColor(0.8f);
    float metallic = 0.0f;
    float roughness = 0.5f;
    float specular = 0.5f;
    float ior = 1.5f;
    float specTrans = 0.0f;
    float coat = 0.0f;
    float coatRough = 0.03f;
    float sheen = 0.0f;
    Color3f sheenColor(1.0f);
    float sheenRough = 0.5f;
    float anisotropy = 0.0f;
    float thinFilmThick = 0.0f;
    float thinFilmIor = 1.5f;
    float subsurface = 0.0f;
    Color3f ssRadius(1.0f, 0.2f, 0.1f);
    float ssScale = 0.1f;
    float opacity = 1.0f;
    Color3f emission(0.0f);
    std::string albedoPath, roughPath, metalPath, normalPath, emitPath, opacityPath;

    if (const auto* d = dynamic_cast<const DisneyMaterial*>(mat)) {
        baseColor = d->baseColor();
        metallic = d->metallic();
        roughness = d->roughness();
        specular = d->specular();
        ior = d->ior();
        specTrans = d->specularTransmission();
        coat = d->clearCoat();
        coatRough = d->clearCoatRoughness();
        sheen = d->sheen();
        sheenColor = d->sheenColor();
        sheenRough = d->sheenRoughness();
        anisotropy = d->anisotropy();
        thinFilmThick = d->thinFilmThickness();
        thinFilmIor = d->thinFilmIor();
        subsurface = d->subsurface();
        ssRadius = d->subsurfaceRadius();
        ssScale = d->subsurfaceScale();
        opacity = d->baseOpacity();
        emission = d->emission();
        albedoPath = d->albedoMap();
        roughPath = d->roughnessMap();
        metalPath = d->metalnessMap();
        normalPath = d->normalMap();
        emitPath = d->emissionMap();
        opacityPath = d->opacityMap();
    } else if (const auto* g = dynamic_cast<const Dielectric*>(mat)) {
        baseColor = g->tint();
        roughness = g->roughness();
        ior = g->ior();
        specTrans = 1.0f;
        thinFilmThick = g->thinFilmThickness();
        thinFilmIor = g->ior();
    } else if (const auto* m = dynamic_cast<const Mirror*>(mat)) {
        baseColor = m->reflectance();
        metallic = 1.0f;
        roughness = 0.0f;
    } else if (const auto* l = dynamic_cast<const Lambertian*>(mat)) {
        baseColor = l->albedo();
        roughness = 1.0f;
        specular = 0.0f;
        SurfaceInteraction dummy{};
        emission = l->emitted(dummy);
    }

    const bool hasAnyTex = !albedoPath.empty() || !roughPath.empty() || !metalPath.empty() ||
                           !normalPath.empty() || !emitPath.empty() || !opacityPath.empty();

    std::ostringstream oss;
    oss << "<?xml version=\"1.0\"?>\n";
    oss << "<materialx version=\"1.39\">\n";

    if (hasAnyTex) {
        oss << "  <nodegraph name=\"" << ngName << "\">\n";
        auto addTex = [&](const char* nodeName, const char* type, const std::string& path, const char* cs) {
            oss << "    <image name=\"" << nodeName << "\" type=\"" << type << "\">\n";
            oss << "      <input name=\"file\" type=\"filename\" value=\"" << xmlEscape(path) << "\"";
            if (cs && *cs) oss << " colorspace=\"" << cs << "\"";
            oss << " />\n";
            oss << "    </image>\n";
            oss << "    <output name=\"out_" << nodeName << "\" type=\"" << type << "\" nodename=\"" << nodeName << "\" />\n";
        };
        if (!albedoPath.empty()) addTex("base_color_tex", "color3", albedoPath, "srgb_texture");
        if (!roughPath.empty()) addTex("roughness_tex", "float", roughPath, "raw");
        if (!metalPath.empty()) addTex("metalness_tex", "float", metalPath, "raw");
        if (!normalPath.empty()) addTex("normal_tex", "vector3", normalPath, "raw");
        if (!emitPath.empty()) addTex("emission_tex", "color3", emitPath, "srgb_texture");
        if (!opacityPath.empty()) addTex("opacity_tex", "float", opacityPath, "raw");
        oss << "  </nodegraph>\n";
    }

    const bool isOpenPbr = (model == MtlxSurfaceModel::OpenPBR);
    oss << "  <" << (isOpenPbr ? "open_pbr_surface" : "standard_surface")
        << " name=\"" << shaderName << "\" type=\"surfaceshader\">\n";

    auto writeIn = [&](const char* param, const char* type, const std::string& val, const char* texOut = nullptr) {
        if (texOut) {
            oss << "    <input name=\"" << param << "\" type=\"" << type << "\" nodegraph=\"" << ngName
                << "\" output=\"" << texOut << "\" />\n";
        } else {
            oss << "    <input name=\"" << param << "\" type=\"" << type << "\" value=\"" << val << "\" />\n";
        }
    };

    if (isOpenPbr) {
        writeIn("base_weight", "float", "1");
        writeIn("base_color", "color3", fmtC3(baseColor), albedoPath.empty() ? nullptr : "out_base_color_tex");
        writeIn("base_metalness", "float", fmtF(metallic), metalPath.empty() ? nullptr : "out_metalness_tex");
        writeIn("specular_weight", "float", fmtF(std::clamp(specular * 2.0f, 0.0f, 1.0f)));
        writeIn("specular_roughness", "float", fmtF(roughness), roughPath.empty() ? nullptr : "out_roughness_tex");
        writeIn("specular_ior", "float", fmtF(ior));
        if (anisotropy > 0.0f) writeIn("specular_roughness_anisotropy", "float", fmtF(anisotropy));
        if (specTrans > 0.0f) writeIn("transmission_weight", "float", fmtF(specTrans));
        if (coat > 0.0f) {
            writeIn("coat_weight", "float", fmtF(coat));
            writeIn("coat_roughness", "float", fmtF(coatRough));
        }
        if (sheen > 0.0f) {
            writeIn("fuzz_weight", "float", fmtF(sheen));
            writeIn("fuzz_color", "color3", fmtC3(sheenColor));
            writeIn("fuzz_roughness", "float", fmtF(sheenRough));
        }
        if (thinFilmThick > 0.0f) {
            writeIn("thin_film_weight", "float", "1");
            writeIn("thin_film_thickness", "float", fmtF(thinFilmThick * 0.001f)); // nm → µm
            writeIn("thin_film_ior", "float", fmtF(thinFilmIor));
        }
        if (subsurface > 0.0f) {
            writeIn("subsurface_weight", "float", fmtF(subsurface));
            writeIn("subsurface_color", "color3", fmtC3(baseColor));
            writeIn("subsurface_radius", "float", fmtF(ssScale));
            writeIn("subsurface_radius_scale", "color3", fmtC3(ssRadius));
        }
        if (!emission.isBlack() || !emitPath.empty()) {
            const float lum = std::max({emission.r, emission.g, emission.b, 1e-4f});
            writeIn("emission_luminance", "float", fmtF(lum));
            writeIn("emission_color", "color3", fmtC3(emission / lum),
                    emitPath.empty() ? nullptr : "out_emission_tex");
        }
        if (opacity < 1.0f || !opacityPath.empty()) {
            writeIn("geometry_opacity", "float", fmtF(opacity),
                    opacityPath.empty() ? nullptr : "out_opacity_tex");
        }
        if (!normalPath.empty()) writeIn("geometry_normal", "vector3", "0, 0, 1", "out_normal_tex");
    } else {
        writeIn("base", "float", "1");
        writeIn("base_color", "color3", fmtC3(baseColor), albedoPath.empty() ? nullptr : "out_base_color_tex");
        writeIn("metalness", "float", fmtF(metallic), metalPath.empty() ? nullptr : "out_metalness_tex");
        writeIn("specular", "float", fmtF(std::clamp(specular * 2.0f, 0.0f, 1.0f)));
        writeIn("specular_roughness", "float", fmtF(roughness), roughPath.empty() ? nullptr : "out_roughness_tex");
        writeIn("specular_IOR", "float", fmtF(ior));
        if (anisotropy > 0.0f) writeIn("specular_anisotropy", "float", fmtF(anisotropy));
        if (specTrans > 0.0f) writeIn("transmission", "float", fmtF(specTrans));
        if (coat > 0.0f) {
            writeIn("coat", "float", fmtF(coat));
            writeIn("coat_roughness", "float", fmtF(coatRough));
        }
        if (sheen > 0.0f) {
            writeIn("sheen", "float", fmtF(sheen));
            writeIn("sheen_color", "color3", fmtC3(sheenColor));
            writeIn("sheen_roughness", "float", fmtF(sheenRough));
        }
        if (thinFilmThick > 0.0f) {
            writeIn("thin_film_thickness", "float", fmtF(thinFilmThick));
            writeIn("thin_film_IOR", "float", fmtF(thinFilmIor));
        }
        if (subsurface > 0.0f) {
            writeIn("subsurface", "float", fmtF(subsurface));
            writeIn("subsurface_color", "color3", fmtC3(baseColor));
            writeIn("subsurface_radius", "color3", fmtC3(ssRadius));
            writeIn("subsurface_scale", "float", fmtF(ssScale));
        }
        if (!emission.isBlack() || !emitPath.empty()) {
            const float lum = std::max({emission.r, emission.g, emission.b, 1e-4f});
            writeIn("emission", "float", fmtF(lum));
            writeIn("emission_color", "color3", fmtC3(emission / lum),
                    emitPath.empty() ? nullptr : "out_emission_tex");
        }
        if (opacity < 1.0f || !opacityPath.empty()) {
            writeIn("opacity", "color3", fmtC3(Color3f(opacity)));
        }
    }
    oss << "  </" << (isOpenPbr ? "open_pbr_surface" : "standard_surface") << ">\n";

    oss << "  <surfacematerial name=\"" << matName << "\" type=\"material\">\n";
    oss << "    <input name=\"surfaceshader\" type=\"surfaceshader\" nodename=\"" << shaderName << "\" />\n";
    oss << "  </surfacematerial>\n";
    oss << "</materialx>\n";
    return oss.str();
}

bool exportMaterialToMtlx(const std::string& path, const Material& mat, const std::string& name,
                          MtlxSurfaceModel model, std::string* error) {
    const std::string xml = exportMaterialToMtlxText(mat, name, model);
    std::ofstream out(pathFromUtf8(path), std::ios::binary);
    if (!out) {
        if (error) *error = "MaterialX dosyası açılamadı: " + path;
        return false;
    }
    out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    if (!out) {
        if (error) *error = "MaterialX dosyası yazılamadı: " + path;
        return false;
    }
    return true;
}

} // namespace photon
