// usd_exporter.cpp — Yerel ASCII USD (.usda) sahne dışa aktarıcı uygulaması (F7.15).
// Sütun-vektör Mat4f dönüşümleri USD satır-vektör matrix4d kuralına devrik (transpose) yazılır.
#include "scene/usd_exporter.h"

#include "core/math/constants.h"
#include "core/platform/path.h"
#include "materials/dielectric.h"
#include "materials/disney.h"
#include "materials/labeled_material.h"
#include "materials/lambertian.h"
#include "materials/mirror.h"
#include "scene/light_mix.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <unordered_map>

namespace photon {
namespace {

std::string sanitizeUsdId(const std::string& raw, const std::string& fallback) {
    std::string out;
    out.reserve(raw.size() + 2);
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_') out.push_back(static_cast<char>(c));
        else if (c == ' ' || c == '-' || c == '.' || c == '/') out.push_back('_');
    }
    if (out.empty()) out = fallback;
    if (std::isdigit(static_cast<unsigned char>(out[0]))) out.insert(out.begin(), '_');
    return out;
}

std::string uniqueUsdName(const std::string& raw, const std::string& fallback, std::set<std::string>& used) {
    std::string base = sanitizeUsdId(raw, fallback);
    if (used.insert(base).second) return base;
    for (int i = 2;; ++i) {
        std::string cand = base + "_" + std::to_string(i);
        if (used.insert(cand).second) return cand;
    }
}

std::string fmtFloat(float v) {
    if (!std::isfinite(v)) v = 0.0f;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6g", static_cast<double>(v));
    return std::string(buf);
}

std::string fmtVec3(const Vec3f& v) {
    return "(" + fmtFloat(v.x) + ", " + fmtFloat(v.y) + ", " + fmtFloat(v.z) + ")";
}

std::string fmtColor3(const Color3f& c) {
    return "(" + fmtFloat(c.r) + ", " + fmtFloat(c.g) + ", " + fmtFloat(c.b) + ")";
}

// Photon Mat4f sütun-vektördür (p' = M * p); USD matrix4d satır-vektördür (p' = p * M_usd).
std::string fmtUsdMatrix4d(const Mat4f& m) {
    std::ostringstream oss;
    oss << "( ";
    for (int col = 0; col < 4; ++col) {
        oss << "(" << fmtFloat(m.data[0][col]) << ", " << fmtFloat(m.data[1][col]) << ", "
            << fmtFloat(m.data[2][col]) << ", " << fmtFloat(m.data[3][col]) << ")";
        if (col < 3) oss << ", ";
    }
    oss << " )";
    return oss.str();
}

Mat4f makeLookAtWorldMatrix(const Vec3f& pos, const Vec3f& target, const Vec3f& upHint = Vec3f(0, 1, 0)) {
    Vec3f fwd = target - pos;
    if (fwd.lengthSquared() < 1e-12f) fwd = Vec3f(0.0f, 0.0f, -1.0f);
    else fwd = fwd.normalized();
    // USD kamera ve ışık yerel ileri ekseni -Z'dir (+Z arkaya bakar).
    Vec3f zAxis = -fwd;
    Vec3f up = std::abs(zAxis.dot(upHint)) > 0.99f ? Vec3f(0.0f, 0.0f, 1.0f) : upHint;
    Vec3f xAxis = up.cross(zAxis).normalized();
    Vec3f yAxis = zAxis.cross(xAxis).normalized();
    Mat4f m = Mat4f::identity();
    m.data[0][0] = xAxis.x; m.data[1][0] = xAxis.y; m.data[2][0] = xAxis.z;
    m.data[0][1] = yAxis.x; m.data[1][1] = yAxis.y; m.data[2][1] = yAxis.z;
    m.data[0][2] = zAxis.x; m.data[1][2] = zAxis.y; m.data[2][2] = zAxis.z;
    m.data[0][3] = pos.x;   m.data[1][3] = pos.y;   m.data[2][3] = pos.z;
    return m;
}

std::string escapeUsdString(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '\\') out += '/';
        else if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    return out;
}

struct MaterialRegistry {
    std::unordered_map<const Material*, std::string> pathByPtr;
    std::vector<std::pair<const Material*, std::string>> ordered;
    std::set<std::string> usedNames;

    std::string registerMat(const Material* mat, const std::string& hint) {
        if (!mat) return {};
        if (const auto* lm = dynamic_cast<const LabeledMaterial*>(mat)) mat = &lm->base();
        if (auto it = pathByPtr.find(mat); it != pathByPtr.end()) return it->second;
        const std::string name = uniqueUsdName(hint, "Material", usedNames);
        const std::string path = "/World/Materials/" + name;
        pathByPtr[mat] = path;
        ordered.emplace_back(mat, name);
        return path;
    }
};

void collectTimeBounds(const SceneNode& node, float fps, float& maxFrame) {
    if (!node.transformTrack.empty()) {
        maxFrame = std::max(maxFrame, node.transformTrack.duration() * fps);
    }
    for (const auto& ch : node.children) {
        if (ch) collectTimeBounds(*ch, fps, maxFrame);
    }
}

void writeIndent(std::ostringstream& oss, int depth) {
    for (int i = 0; i < depth; ++i) oss << "    ";
}

void writeMaterialPrim(std::ostringstream& oss, const Material* mat, const std::string& name) {
    writeIndent(oss, 2);
    oss << "def Material \"" << name << "\"\n";
    writeIndent(oss, 2);
    oss << "{\n";
    writeIndent(oss, 3);
    oss << "token outputs:surface.connect = </World/Materials/" << name << "/PreviewSurface.outputs:surface>\n";

    Color3f baseColor(0.75f);
    float metallic = 0.0f;
    float roughness = 0.5f;
    float ior = 1.5f;
    float opacity = 1.0f;
    float clearcoat = 0.0f;
    float clearcoatRough = 0.03f;
    Color3f emission(0.0f);
    std::string albedoTex;

    if (const auto* d = dynamic_cast<const DisneyMaterial*>(mat)) {
        baseColor = d->baseColor();
        metallic = d->metallic();
        roughness = d->roughness();
        ior = d->ior();
        opacity = d->baseOpacity();
        clearcoat = d->clearCoat();
        clearcoatRough = d->clearCoatRoughness();
        emission = d->emission();
        albedoTex = d->albedoMap();
    } else if (const auto* g = dynamic_cast<const Dielectric*>(mat)) {
        baseColor = g->tint();
        roughness = g->roughness();
        ior = g->ior();
        opacity = 0.1f;
    } else if (const auto* m = dynamic_cast<const Mirror*>(mat)) {
        baseColor = m->reflectance();
        metallic = 1.0f;
        roughness = 0.0f;
    } else if (const auto* l = dynamic_cast<const Lambertian*>(mat)) {
        baseColor = l->albedo();
        roughness = 1.0f;
        SurfaceInteraction dummy{};
        emission = l->emitted(dummy);
    }

    if (!albedoTex.empty()) {
        writeIndent(oss, 3);
        oss << "def Shader \"StReader\"\n";
        writeIndent(oss, 3);
        oss << "{\n";
        writeIndent(oss, 4);
        oss << "uniform token info:id = \"UsdPrimvarReader_float2\"\n";
        writeIndent(oss, 4);
        oss << "token inputs:varname = \"st\"\n";
        writeIndent(oss, 4);
        oss << "float2 outputs:result\n";
        writeIndent(oss, 3);
        oss << "}\n";

        writeIndent(oss, 3);
        oss << "def Shader \"DiffuseTexture\"\n";
        writeIndent(oss, 3);
        oss << "{\n";
        writeIndent(oss, 4);
        oss << "uniform token info:id = \"UsdUVTexture\"\n";
        writeIndent(oss, 4);
        oss << "asset inputs:file = @" << escapeUsdString(albedoTex) << "@\n";
        writeIndent(oss, 4);
        oss << "float2 inputs:st.connect = </World/Materials/" << name << "/StReader.outputs:result>\n";
        writeIndent(oss, 4);
        oss << "token inputs:sourceColorSpace = \"sRGB\"\n";
        writeIndent(oss, 4);
        oss << "float3 outputs:rgb\n";
        writeIndent(oss, 3);
        oss << "}\n";
    }

    writeIndent(oss, 3);
    oss << "def Shader \"PreviewSurface\"\n";
    writeIndent(oss, 3);
    oss << "{\n";
    writeIndent(oss, 4);
    oss << "uniform token info:id = \"UsdPreviewSurface\"\n";
    writeIndent(oss, 4);
    if (!albedoTex.empty()) {
        oss << "color3f inputs:diffuseColor.connect = </World/Materials/" << name << "/DiffuseTexture.outputs:rgb>\n";
    } else {
        oss << "color3f inputs:diffuseColor = " << fmtColor3(baseColor) << "\n";
    }
    writeIndent(oss, 4);
    oss << "float inputs:metallic = " << fmtFloat(metallic) << "\n";
    writeIndent(oss, 4);
    oss << "float inputs:roughness = " << fmtFloat(roughness) << "\n";
    writeIndent(oss, 4);
    oss << "float inputs:ior = " << fmtFloat(ior) << "\n";
    writeIndent(oss, 4);
    oss << "float inputs:opacity = " << fmtFloat(opacity) << "\n";
    if (clearcoat > 0.0f) {
        writeIndent(oss, 4);
        oss << "float inputs:clearcoat = " << fmtFloat(clearcoat) << "\n";
        writeIndent(oss, 4);
        oss << "float inputs:clearcoatRoughness = " << fmtFloat(clearcoatRough) << "\n";
    }
    if (!emission.isBlack()) {
        writeIndent(oss, 4);
        oss << "color3f inputs:emissiveColor = " << fmtColor3(emission) << "\n";
    }
    writeIndent(oss, 4);
    oss << "token outputs:surface\n";
    writeIndent(oss, 3);
    oss << "}\n";

    writeIndent(oss, 2);
    oss << "}\n";
}

void writeNodePrim(std::ostringstream& oss, const SceneNode& node, int depth,
                   const UsdExportOptions& opts, MaterialRegistry& matReg,
                   std::set<std::string>& siblingNames) {
    if (!node.visible && !opts.exportHidden) return;
    const std::string usdName = uniqueUsdName(node.name, "Node", siblingNames);

    std::string primType = "Xform";
    if (node.type == SceneNodeType::Mesh && node.mesh) primType = "Mesh";
    else if (node.type == SceneNodeType::Sphere) primType = "Sphere";

    std::string matPath;
    if (opts.exportMaterials && node.material && (primType == "Mesh" || primType == "Sphere")) {
        matPath = matReg.registerMat(node.material.get(),
                                     node.sourceMaterial.empty() ? (node.name + "_Mat") : node.sourceMaterial);
    }

    writeIndent(oss, depth);
    oss << "def " << primType << " \"" << usdName << "\"";
    if (!matPath.empty()) oss << " (prepend apiSchemas = [\"MaterialBindingAPI\"])";
    oss << "\n";
    writeIndent(oss, depth);
    oss << "{\n";

    if (!node.visible) {
        writeIndent(oss, depth + 1);
        oss << "token visibility = \"invisible\"\n";
    }

    // Dönüşüm: animasyon anahtarı varsa timeSamples, yoksa sabit matrix4d
    if (!node.transformTrack.empty()) {
        writeIndent(oss, depth + 1);
        oss << "matrix4d xformOp:transform.timeSamples = {\n";
        for (const auto& k : node.transformTrack.keys) {
            const float frame = k.time * opts.fps;
            const Transform tr = node.transformTrack.evaluate(k.time);
            writeIndent(oss, depth + 2);
            oss << fmtFloat(frame) << ": " << fmtUsdMatrix4d(tr.matrix()) << ",\n";
        }
        writeIndent(oss, depth + 1);
        oss << "}\n";
        writeIndent(oss, depth + 1);
        oss << "uniform token[] xformOpOrder = [\"xformOp:transform\"]\n";
    } else {
        writeIndent(oss, depth + 1);
        oss << "matrix4d xformOp:transform = " << fmtUsdMatrix4d(node.localTransform.matrix()) << "\n";
        writeIndent(oss, depth + 1);
        oss << "uniform token[] xformOpOrder = [\"xformOp:transform\"]\n";
    }

    if (!matPath.empty()) {
        writeIndent(oss, depth + 1);
        oss << "rel material:binding = <" << matPath << ">\n";
    }

    if (primType == "Mesh" && node.mesh) {
        const auto& verts = node.mesh->positions();
        const auto& norms = node.mesh->normals();
        const auto& uvs = node.mesh->uvs();
        const auto& idx = node.mesh->indices();
        const size_t nTri = node.mesh->numTriangles();

        writeIndent(oss, depth + 1);
        oss << "int[] faceVertexCounts = [";
        for (size_t i = 0; i < nTri; ++i) {
            if (i > 0) oss << ", ";
            oss << "3";
        }
        oss << "]\n";

        writeIndent(oss, depth + 1);
        oss << "int[] faceVertexIndices = [";
        for (size_t i = 0; i < idx.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << idx[i];
        }
        oss << "]\n";

        writeIndent(oss, depth + 1);
        oss << "point3f[] points = [";
        for (size_t i = 0; i < verts.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << fmtVec3(verts[i]);
        }
        oss << "]\n";

        if (norms.size() == verts.size() && !norms.empty()) {
            writeIndent(oss, depth + 1);
            oss << "normal3f[] normals = [";
            for (size_t i = 0; i < norms.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << fmtVec3(norms[i]);
            }
            oss << "] (interpolation = \"vertex\")\n";
        }

        if (uvs.size() == verts.size() && !uvs.empty()) {
            writeIndent(oss, depth + 1);
            oss << "texCoord2f[] primvars:st = [";
            for (size_t i = 0; i < uvs.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << "(" << fmtFloat(uvs[i].x) << ", " << fmtFloat(uvs[i].y) << ")";
            }
            oss << "] (interpolation = \"vertex\")\n";
        }
    } else if (primType == "Sphere") {
        writeIndent(oss, depth + 1);
        oss << "double radius = " << fmtFloat(std::max(1e-5f, node.sphereRadius)) << "\n";
    }

    std::set<std::string> childNames;
    for (const auto& ch : node.children) {
        if (ch) writeNodePrim(oss, *ch, depth + 1, opts, matReg, childNames);
    }

    writeIndent(oss, depth);
    oss << "}\n";
}

void writeLights(std::ostringstream& oss, const ProjectData& data) {
    std::set<std::string> used;
    for (const LightDesc& l : data.lights) {
        if (!l.enabled) continue;
        const std::string name = uniqueUsdName(l.name, "Light", used);
        const Color3f col = l.color;

        if (l.type == LightDesc::Type::Directional) {
            const Vec3f travel = directionalTravelDir(l);
            const Mat4f m = makeLookAtWorldMatrix(Vec3f(0.0f), travel);
            writeIndent(oss, 2);
            oss << "def DistantLight \"" << name << "\"\n";
            writeIndent(oss, 2);
            oss << "{\n";
            writeIndent(oss, 3);
            oss << "matrix4d xformOp:transform = " << fmtUsdMatrix4d(m) << "\n";
            writeIndent(oss, 3);
            oss << "uniform token[] xformOpOrder = [\"xformOp:transform\"]\n";
            writeIndent(oss, 3);
            oss << "color3f inputs:color = " << fmtColor3(col) << "\n";
            writeIndent(oss, 3);
            oss << "float inputs:intensity = " << fmtFloat(l.intensity) << "\n";
            writeIndent(oss, 2);
            oss << "}\n";
        } else if (l.type == LightDesc::Type::Area) {
            const char* usdType = "RectLight";
            if (l.areaShape == LightDesc::AreaShape::Disk) usdType = "DiskLight";
            else if (l.areaShape == LightDesc::AreaShape::Tube) usdType = "CylinderLight";
            const Mat4f m = makeLookAtWorldMatrix(l.position, l.target);
            writeIndent(oss, 2);
            oss << "def " << usdType << " \"" << name << "\"\n";
            writeIndent(oss, 2);
            oss << "{\n";
            writeIndent(oss, 3);
            oss << "matrix4d xformOp:transform = " << fmtUsdMatrix4d(m) << "\n";
            writeIndent(oss, 3);
            oss << "uniform token[] xformOpOrder = [\"xformOp:transform\"]\n";
            writeIndent(oss, 3);
            oss << "color3f inputs:color = " << fmtColor3(col) << "\n";
            writeIndent(oss, 3);
            oss << "float inputs:intensity = " << fmtFloat(l.intensity) << "\n";
            if (l.areaShape == LightDesc::AreaShape::Rectangle) {
                writeIndent(oss, 3);
                oss << "float inputs:width = " << fmtFloat(l.width) << "\n";
                writeIndent(oss, 3);
                oss << "float inputs:height = " << fmtFloat(l.height) << "\n";
            } else if (l.areaShape == LightDesc::AreaShape::Disk) {
                writeIndent(oss, 3);
                oss << "float inputs:radius = " << fmtFloat(0.5f * std::max(l.width, l.height)) << "\n";
            } else {
                writeIndent(oss, 3);
                oss << "float inputs:length = " << fmtFloat(l.width) << "\n";
                writeIndent(oss, 3);
                oss << "float inputs:radius = " << fmtFloat(0.5f * l.height) << "\n";
            }
            writeIndent(oss, 2);
            oss << "}\n";
        } else {
            // Point or Spot -> SphereLight (+ ShapingAPI for Spot)
            const bool isSpot = (l.type == LightDesc::Type::Spot);
            const Mat4f m = isSpot ? makeLookAtWorldMatrix(l.position, l.target)
                                   : Transform::translate(l.position).matrix();
            writeIndent(oss, 2);
            oss << "def SphereLight \"" << name << "\"";
            if (isSpot) oss << " (prepend apiSchemas = [\"ShapingAPI\"])";
            oss << "\n";
            writeIndent(oss, 2);
            oss << "{\n";
            writeIndent(oss, 3);
            oss << "matrix4d xformOp:transform = " << fmtUsdMatrix4d(m) << "\n";
            writeIndent(oss, 3);
            oss << "uniform token[] xformOpOrder = [\"xformOp:transform\"]\n";
            writeIndent(oss, 3);
            oss << "color3f inputs:color = " << fmtColor3(col) << "\n";
            writeIndent(oss, 3);
            oss << "float inputs:intensity = " << fmtFloat(l.intensity) << "\n";
            writeIndent(oss, 3);
            oss << "float inputs:radius = " << fmtFloat(std::max(0.01f, l.radius)) << "\n";
            if (isSpot) {
                writeIndent(oss, 3);
                oss << "float inputs:shaping:cone:angle = " << fmtFloat(0.5f * l.coneAngleDeg) << "\n";
                writeIndent(oss, 3);
                oss << "float inputs:shaping:cone:softness = " << fmtFloat(l.coneBlend) << "\n";
            }
            writeIndent(oss, 2);
            oss << "}\n";
        }
    }

    // Ortam ışığı → DomeLight
    if (data.environment.intensity > 0.0f) {
        const std::string domeName = uniqueUsdName("Environment", "DomeLight", used);
        writeIndent(oss, 2);
        oss << "def DomeLight \"" << domeName << "\"\n";
        writeIndent(oss, 2);
        oss << "{\n";
        writeIndent(oss, 3);
        oss << "float inputs:intensity = " << fmtFloat(data.environment.intensity) << "\n";
        if (!data.environment.hdrPath.empty()) {
            writeIndent(oss, 3);
            oss << "asset inputs:texture:file = @" << escapeUsdString(data.environment.hdrPath) << "@\n";
            writeIndent(oss, 3);
            oss << "token inputs:texture:format = \"latlong\"\n";
        }
        // USD kubbesinin sıfırı motorunkinden 90° kaymıştır (usd_loader'daki dönüşümün tersi); aynalı
        // ortam x'te −1 ölçekle yazılır.
        writeIndent(oss, 3);
        oss << "float xformOp:rotateY = " << fmtFloat(90.0f - data.environment.rotationDeg) << "\n";
        if (data.environment.mirrored) {
            writeIndent(oss, 3);
            oss << "float3 xformOp:scale = (-1, 1, 1)\n";
        }
        writeIndent(oss, 3);
        oss << "uniform token[] xformOpOrder = [\"xformOp:rotateY\"" << (data.environment.mirrored ? ", \"xformOp:scale\"" : "")
            << "]\n";
        writeIndent(oss, 2);
        oss << "}\n";
    }
}

void writeCamera(std::ostringstream& oss, const ProjectData& data, float fps) {
    const bool hasTrack = !data.cameraTracks.empty() && !data.cameraTracks[0].empty();
    const bool hasJsonCam = data.camera.is_object() && !data.camera.empty();
    if (!hasTrack && !hasJsonCam) return;

    writeIndent(oss, 1);
    oss << "def Camera \"MainCamera\"\n";
    writeIndent(oss, 1);
    oss << "{\n";
    writeIndent(oss, 2);
    oss << "float verticalAperture = 24\n";
    writeIndent(oss, 2);
    oss << "float horizontalAperture = 36\n";

    auto focalFromFov = [](float fovDeg) {
        const float t = std::tan(std::clamp(fovDeg, 1.0f, 170.0f) * DEG_TO_RAD * 0.5f);
        return 12.0f / std::max(t, 1e-4f);
    };

    if (hasTrack) {
        const CameraTrack& tr = data.cameraTracks[0];
        const float trFps = tr.fps > 0.0f ? tr.fps : fps;
        writeIndent(oss, 2);
        oss << "float focalLength.timeSamples = {\n";
        for (const CameraKey& k : tr.keys) {
            writeIndent(oss, 3);
            oss << fmtFloat(k.time * trFps) << ": " << fmtFloat(focalFromFov(k.fovDeg)) << ",\n";
        }
        writeIndent(oss, 2);
        oss << "}\n";
        writeIndent(oss, 2);
        oss << "matrix4d xformOp:transform.timeSamples = {\n";
        for (const CameraKey& k : tr.keys) {
            writeIndent(oss, 3);
            oss << fmtFloat(k.time * trFps) << ": " << fmtUsdMatrix4d(makeLookAtWorldMatrix(k.eye, k.target)) << ",\n";
        }
        writeIndent(oss, 2);
        oss << "}\n";
        writeIndent(oss, 2);
        oss << "uniform token[] xformOpOrder = [\"xformOp:transform\"]\n";
    } else {
        Vec3f target(0.0f, 0.5f, 0.0f);
        if (auto it = data.camera.find("target"); it != data.camera.end() && it->is_array() && it->size() == 3) {
            target = Vec3f((*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>());
        }
        const float r = data.camera.value("radius", 5.0f);
        const float th = data.camera.value("theta", 1.15f);
        const float ph = data.camera.value("phi", 0.45f);
        const float fov = data.camera.value("fov", 35.0f);
        const Vec3f eye = target + Vec3f(std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph)) * r;
        writeIndent(oss, 2);
        oss << "float focalLength = " << fmtFloat(focalFromFov(fov)) << "\n";
        writeIndent(oss, 2);
        oss << "matrix4d xformOp:transform = " << fmtUsdMatrix4d(makeLookAtWorldMatrix(eye, target)) << "\n";
        writeIndent(oss, 2);
        oss << "uniform token[] xformOpOrder = [\"xformOp:transform\"]\n";
    }

    writeIndent(oss, 1);
    oss << "}\n";
}

} // namespace

std::string exportSceneToUsdaText(const SceneGraph& graph, const ProjectData& data,
                                  const UsdExportOptions& options) {
    if (lightMixActive(data.lights, data.environment)) {
        // USD'de ışık karışımı kavramı yok: kazançlar ışıkların şiddetine ve rengine yazılır.
        ProjectData baked = data;
        bakeLightMix(baked.lights, baked.environment);
        return exportSceneToUsdaText(graph, baked, options);
    }
    float maxFrame = 0.0f;
    if (graph.root()) collectTimeBounds(*graph.root(), options.fps, maxFrame);
    for (const CameraTrack& ct : data.cameraTracks) {
        if (!ct.empty()) {
            const float f = ct.fps > 0.0f ? ct.fps : options.fps;
            maxFrame = std::max(maxFrame, ct.duration() * f);
        }
    }

    MaterialRegistry matReg;
    std::ostringstream geomBody;
    if (graph.root()) {
        std::set<std::string> topNames;
        for (const auto& ch : graph.root()->children) {
            if (ch) writeNodePrim(geomBody, *ch, 1, options, matReg, topNames);
        }
    }

    std::ostringstream oss;
    oss << "#usda 1.0\n";
    oss << "(\n";
    oss << "    defaultPrim = \"World\"\n";
    oss << "    metersPerUnit = " << fmtFloat(options.metersPerUnit) << "\n";
    oss << "    upAxis = \"Y\"\n";
    if (maxFrame > 0.0f) {
        oss << "    startTimeCode = 0\n";
        oss << "    endTimeCode = " << fmtFloat(std::ceil(maxFrame)) << "\n";
        oss << "    timeCodesPerSecond = " << fmtFloat(options.fps) << "\n";
    }
    oss << "    doc = \"Exported by PhotonEngine\"\n";
    oss << ")\n\n";

    oss << "def Xform \"World\"\n{\n";
    oss << geomBody.str();

    if (options.exportMaterials && !matReg.ordered.empty()) {
        oss << "    def Scope \"Materials\"\n    {\n";
        for (const auto& [ptr, name] : matReg.ordered) {
            writeMaterialPrim(oss, ptr, name);
        }
        oss << "    }\n";
    }

    if (options.exportLights && (!data.lights.empty() || data.environment.intensity > 0.0f)) {
        oss << "    def Scope \"Lights\"\n    {\n";
        writeLights(oss, data);
        oss << "    }\n";
    }

    if (options.exportCamera) {
        writeCamera(oss, data, options.fps);
    }

    oss << "}\n";
    return oss.str();
}

bool exportSceneToUsda(const std::string& path, const SceneGraph& graph, const ProjectData& data,
                       const UsdExportOptions& options, std::string* error) {
    const std::string text = exportSceneToUsdaText(graph, data, options);
    std::ofstream out(pathFromUtf8(path), std::ios::binary);
    if (!out) {
        if (error) *error = "USDA dosyası açılamadı: " + path;
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) {
        if (error) *error = "USDA dosyası yazılamadı: " + path;
        return false;
    }
    return true;
}

} // namespace photon
