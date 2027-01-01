// model_import.cpp — OBJ (tinyobjloader), glTF (cgltf), FBX (ufbx), Alembic, OpenUSD ve CAD
// (STEP/IGES, Open CASCADE) yükleyicilerini sahne ağacına bağlar.
#include "scene/model_import.h"
#include "volumes/vdb_file.h"
#include "scene/dcc_convert.h"
#include "io/alembic_loader.h"
#include "io/fbx_loader.h"
#include "io/gltf_loader.h"
#include "io/mtlx_loader.h"
#include "io/obj_loader.h"
#include "io/rhino_loader.h"
#include "io/usd_loader.h"
#include "materials/disney.h"
#include "core/math/constants.h"
#include "core/platform/path.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>

namespace photon {

namespace {

std::string lowerExtension(const std::string& path) {
    std::string e = pathToUtf8(pathFromUtf8(path).extension());
    std::transform(e.begin(), e.end(), e.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return e;
}

bool alembicAvailable() {
#ifdef PHOTON_HAS_ALEMBIC
    return true;
#else
    return false;
#endif
}

bool usdAvailable() {
#ifdef PHOTON_HAS_USD
    return true;
#else
    return false;
#endif
}

bool cadAvailable() {
#ifdef PHOTON_HAS_OCCT
    return true;
#else
    return false;
#endif
}

bool rhinoAvailable() {
#ifdef PHOTON_HAS_OPENNURBS
    return true;
#else
    return false;
#endif
}

bool isUsdExtension(const std::string& e) { return e == ".usd" || e == ".usda" || e == ".usdc" || e == ".usdz"; }

/// USD hacmi → hacim düğümü. Ayarlar alan adlarından (density, temperature, flame...) seçilir ve
/// dosyadaki ızgara adlarına çevrilir. Dosya okunamazsa nullptr ve uyarı.
std::unique_ptr<SceneNode> volumeNode(const ImportedVolume& iv, const Transform& local,
                                      std::vector<std::string>* warnings) {
    std::string err;
    auto asset = loadVdbShared(iv.vdbPath, &err, warnings);
    if (!asset) {
        if (warnings) warnings->push_back(iv.name + ": " + err);
        return nullptr;
    }
    std::vector<std::string> fieldNames;
    for (const auto& f : iv.fields) fieldNames.push_back(f.first);
    VolumeParams p = defaultVolumeParams(fieldNames);
    auto gridOf = [&](std::string& name) {
        if (name.empty()) return;
        for (const auto& f : iv.fields)
            if (f.first == name) {
                name = f.second;
                break;
            }
        if (!asset->find(name)) {
            if (warnings) warnings->push_back(iv.name + ": ızgara yok: " + name);
            name.clear();
        }
    };
    gridOf(p.densityGrid);
    gridOf(p.temperatureGrid);
    gridOf(p.emissionGrid);
    auto node = std::make_unique<SceneNode>(iv.name, SceneNodeType::Volume);
    node->volume = std::move(asset);
    node->volumePath = iv.vdbPath;
    node->volumeParams = p;
    node->localTransform = local;
    return node;
}

/// Hiyerarşik içe aktarma sonucunu sahne düğümlerine çevirir. Tek mesh'li (ya da tek hacimli) ve
/// çocuksuz düğüm tek bir düğüme katlanır (sahne panelinde "Gövde › Gövde" yerine yalnız "Gövde").
std::unique_ptr<SceneNode> toSceneNode(const ImportedNode& in, const ImportedModel& model,
                                       const std::shared_ptr<Material>& fallback, std::vector<std::string>* warnings) {
    auto meshNode = [&](int k, const std::string& name, const Transform& local) {
        const ImportedMesh& im = model.meshes[static_cast<size_t>(k)];
        auto node = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
        node->mesh = im.mesh;
        node->material = im.material ? im.material : fallback;
        node->sourceIndex = k;
        node->sourceMaterial = im.materialName;
        node->localTransform = local;
        return node;
    };
    if (in.meshes.size() == 1 && in.children.empty() && in.volumes.empty()) {
        auto node = meshNode(in.meshes[0], model.meshes[static_cast<size_t>(in.meshes[0])].name, in.local);
        node->visible = in.visible;
        return node;
    }
    if (in.volumes.size() == 1 && in.children.empty() && in.meshes.empty()) {
        auto node = volumeNode(model.volumes[static_cast<size_t>(in.volumes[0])], in.local, warnings);
        if (node) node->visible = in.visible;
        return node;
    }
    auto group = std::make_unique<SceneNode>(in.name, SceneNodeType::Group);
    group->localTransform = in.local;
    group->visible = in.visible;
    for (int k : in.meshes) group->addChild(meshNode(k, model.meshes[static_cast<size_t>(k)].name, Transform()));
    for (int k : in.volumes)
        if (auto v = volumeNode(model.volumes[static_cast<size_t>(k)], Transform(), warnings)) group->addChild(std::move(v));
    for (const ImportedNode& c : in.children)
        if (auto n = toSceneNode(c, model, fallback, warnings)) group->addChild(std::move(n));
    return group;
}

} // namespace

bool isSupportedModelFile(const std::string& path) {
    const std::string e = lowerExtension(path);
    return e == ".obj" || e == ".gltf" || e == ".glb" || e == ".fbx" || (e == ".abc" && alembicAvailable()) ||
           (isUsdExtension(e) && usdAvailable()) || (CadLoader::isCadExtension(e) && cadAvailable()) ||
           (RhinoLoader::isRhinoExtension(e) && rhinoAvailable()) ||
           isDccNativeFile(path) || isSupportedVolumeFile(path);
}

bool isSupportedVolumeFile(const std::string& path) { return vdbSupported() && lowerExtension(path) == ".vdb"; }

std::unique_ptr<SceneNode> importVolumeFile(const std::string& path, std::string* error,
                                            std::vector<std::string>* warnings) {
    auto asset = loadVdbShared(path, error, warnings);
    if (!asset) return nullptr;
    auto node = std::make_unique<SceneNode>(pathToUtf8(pathFromUtf8(path).stem()), SceneNodeType::Volume);
    node->volume = asset;
    node->volumePath = path;
    node->volumeParams = defaultVolumeParams(*asset);
    return node;
}

bool materialFileImportAvailable() {
#ifdef PHOTON_HAS_MATERIALX
    return true;
#else
    return false;
#endif
}

bool isSupportedMaterialFile(const std::string& path) {
    return materialFileImportAvailable() && lowerExtension(path) == ".mtlx";
}

std::vector<NamedMaterial> importMaterialFile(const std::string& path, std::string* error,
                                              std::vector<std::string>* warnings) {
    std::vector<NamedMaterial> out;
#ifdef PHOTON_HAS_MATERIALX
    for (MtlxMaterial& m : loadMtlxMaterials(path, error, warnings)) out.push_back({std::move(m.name), std::move(m.material)});
#else
    (void)warnings;
    if (error) *error = "Bu derlemede MaterialX desteği yok: " + path;
#endif
    return out;
}

std::string supportedModelPatterns() {
    std::string p = "*.fbx;*.obj;*.gltf;*.glb";
    if (usdAvailable()) p += ";*.usd;*.usda;*.usdc;*.usdz";
    if (alembicAvailable()) p += ";*.abc";
    if (cadAvailable()) p += ";*.stp;*.step;*.igs;*.iges";
    if (rhinoAvailable()) p += ";*.3dm";
    if (vdbSupported()) p += ";*.vdb";
    return p + ";*.max;*.ma;*.mb;*.blend";
}

namespace {

/// Dosyanın dünya uzayındaki (kök düğümün ebeveyni) kamera ve ışıkları grubun yerel uzayına alır.
void collectExtras(const ImportedModel& model, ImportExtras& out) {
    const Transform toLocal = model.root.local.inverse();
    // Kökün dönüşümü birim ölçeği taşıyabilir (USD: metersPerUnit): boyutlar ve uzaklıklar da yerel
    // birime çevrilir ki transformImportExtras geri çevirdiğinde metre çıksın.
    const float s = (toLocal.transformVector(Vec3f(1, 0, 0)).length() + toLocal.transformVector(Vec3f(0, 1, 0)).length() +
                     toLocal.transformVector(Vec3f(0, 0, 1)).length()) / 3.0f;
    for (const ImportedCamera& c : model.cameras) {
        CameraTrack t;
        t.name = c.name;
        t.fps = std::clamp(c.fps, 1.0f, 240.0f);
        t.smooth = true; // her kare örneklendi: Hermite eğrisi örnekleri birebir izler
        for (const ImportedCameraKey& k : c.keys) {
            CameraKey key;
            key.time = k.time;
            key.eye = toLocal.transformPoint(k.eye);
            key.target = toLocal.transformPoint(k.target);
            key.fovDeg = k.fovDeg;
            key.focusDistance = k.focusDistance * s;
            key.fStop = k.fStop;
            t.keys.push_back(key);
        }
        if (!t.empty()) out.cameras.push_back(std::move(t));
    }
    for (const ImportedLight& l : model.lights) {
        LightDesc d;
        d.name = l.name;
        d.color = l.color;
        d.intensity = l.intensity;
        // Nokta/spot yoğunluğu metre uzayında; transformImportExtras ölçeğin karesiyle çarpar, burada tersi.
        if (l.type == ImportedLight::Type::Point || l.type == ImportedLight::Type::Spot) d.intensity *= s * s;
        d.visibleToCamera = false;
        const Vec3f pos = toLocal.transformPoint(l.position);
        const Vec3f aim = toLocal.transformPoint(l.position + l.direction * l.aimDistance);
        switch (l.type) {
            case ImportedLight::Type::Point:
                d.type = LightDesc::Type::Point;
                d.position = pos;
                d.radius = l.radius * s;
                break;
            case ImportedLight::Type::Spot:
                d.type = LightDesc::Type::Spot;
                d.position = pos;
                d.target = aim;
                d.coneAngleDeg = l.coneAngleDeg;
                d.coneBlend = l.coneBlend;
                break;
            case ImportedLight::Type::Area:
                d.type = LightDesc::Type::Area;
                d.areaShape = l.areaShape == ImportedLight::AreaShape::Disk ? LightDesc::AreaShape::Disk
                            : l.areaShape == ImportedLight::AreaShape::Tube ? LightDesc::AreaShape::Tube
                                                                            : LightDesc::AreaShape::Rectangle;
                d.twoSided = l.twoSided;
                d.position = pos;
                d.target = aim;
                d.width = l.width * s;
                d.height = l.height * s;
                break;
            case ImportedLight::Type::Directional: {
                d.type = LightDesc::Type::Directional;
                const Vec3f from = -toLocal.transformVector(l.direction).normalized();
                d.elevationDeg = std::asin(std::clamp(from.y, -1.0f, 1.0f)) * RAD_TO_DEG;
                d.azimuthDeg = std::atan2(from.z, from.x) * RAD_TO_DEG;
                d.position = pos;
                break;
            }
        }
        out.lights.push_back(std::move(d));
    }
    if (!model.environments.empty()) {
        const ImportedEnvironment& e = model.environments.front();
        EnvironmentDesc env;
        env.kind = EnvironmentDesc::Kind::Image;
        env.hdrPath = e.hdrPath;
        env.mirrored = true; // içe aktarıcı görüntüyü motorun eşlemesine zaten çevirdi
        env.intensity = e.intensity;
        // Ortam dönüşü kökün ebeveyni uzayında; grubun yerel uzayına taşınır (bkz. transformImportExtras).
        const Vec3f z = toLocal.transformVector(Vec3f(0, 0, 1));
        env.rotationDeg = e.rotationDeg - std::atan2(z.x, z.z) * RAD_TO_DEG;
        out.environment = env;
    }
}

} // namespace

ImportExtras importExtrasFromWorld(const std::vector<ImportedLight>& lights,
                                   const std::vector<ImportedEnvironment>& environments) {
    ImportedModel model;
    model.lights = lights;
    model.environments = environments;
    ImportExtras out;
    collectExtras(model, out);
    return out;
}

std::unique_ptr<SceneNode> importedVolumeNode(const ImportedVolume& volume, const Transform& local,
                                              std::vector<std::string>* warnings) {
    return volumeNode(volume, local, warnings);
}

std::shared_ptr<Material> defaultImportMaterial() {
    return std::make_shared<DisneyMaterial>(Color3f(0.72f), 0.0f, 0.4f, 0.5f);
}

void transformImportExtras(ImportExtras& extras, const Transform& toWorld) {
    // Ortalama ölçek: birim dönüşümü ve kullanıcı ölçeği tekdüzedir.
    const float s = (toWorld.transformVector(Vec3f(1, 0, 0)).length() + toWorld.transformVector(Vec3f(0, 1, 0)).length() +
                     toWorld.transformVector(Vec3f(0, 0, 1)).length()) / 3.0f;
    for (CameraTrack& t : extras.cameras)
        for (CameraKey& k : t.keys) {
            k.eye = toWorld.transformPoint(k.eye);
            k.target = toWorld.transformPoint(k.target);
            k.focusDistance *= s;
        }
    if (extras.environment) {
        // Grup Y ekseni etrafında α kadar dönünce ortam da döner. Motorun eşdikdörtgen eşlemesinde
        // (u = (atan2(−z, x) + π + dönüş)/2π) dünyada α dönüş, dönüş parametresinde −α demektir.
        const Vec3f z = toWorld.transformVector(Vec3f(0, 0, 1));
        extras.environment->rotationDeg -= std::atan2(z.x, z.z) * RAD_TO_DEG;
    }
    for (LightDesc& d : extras.lights) {
        const Vec3f from = sphericalDirection(d.azimuthDeg, d.elevationDeg);
        d.position = toWorld.transformPoint(d.position);
        d.target = toWorld.transformPoint(d.target);
        d.width *= s;
        d.height *= s;
        d.radius *= s;
        if (d.type == LightDesc::Type::Point || d.type == LightDesc::Type::Spot) d.intensity *= s * s;
        if (d.type == LightDesc::Type::Directional) {
            const Vec3f f = toWorld.transformVector(from).normalized();
            d.elevationDeg = std::asin(std::clamp(f.y, -1.0f, 1.0f)) * RAD_TO_DEG;
            d.azimuthDeg = std::atan2(f.z, f.x) * RAD_TO_DEG;
        }
    }
}

std::unique_ptr<SceneNode> importModelFile(const std::string& path, std::string* error,
                                           const ModelImportOptions& options, std::vector<std::string>* warnings,
                                           ImportExtras* extras) {
    if (isDccNativeFile(path)) {
        // 3ds Max / Maya / Blender dosyası: kurulu DCC arka planda FBX'e çevirir (önbellekli).
        // Kaynak yol özgün dosya kalır: proje yeniden açılınca önbellekten, kaynak değiştiyse yeniden çevrilir.
        std::string err;
        const std::string fbx = convertDccToFbx(path, &err);
        if (fbx.empty()) {
            if (error) *error = err;
            return nullptr;
        }
        auto group = importModelFile(fbx, error, options, warnings, extras);
        if (group) {
            group->sourcePath = path;
            group->name = pathToUtf8(pathFromUtf8(path).stem());
        }
        return group;
    }
    const std::string ext = lowerExtension(path);
    std::error_code ec;
    if (!std::filesystem::exists(pathFromUtf8(path), ec)) {
        if (error) *error = "Dosya bulunamadı: " + path;
        return nullptr;
    }
    if (ext == ".vdb") {
        // Hacim: tek düğüm. .vdb birimsizdir (Houdini ve Blender metre yazar); birim ve Z yukarı
        // düzeltmesi düğümün dönüşümüne biner, ızgaralar dokunulmadan paylaşılır.
        auto vol = importVolumeFile(path, error, warnings);
        if (!vol) return nullptr;
        Transform fix;
        if (options.zUp) fix = Transform::rotateX(-0.5f * PI);
        float s = options.scale > 0.0f ? options.scale : 1.0f;
        if (options.unitMeters > 0.0f) s *= options.unitMeters;
        if (s != 1.0f) fix = Transform::scale(Vec3f(s)) * fix;
        vol->localTransform = fix;
        return vol;
    }
    auto defaultMat = defaultImportMaterial();
    const std::filesystem::path p = pathFromUtf8(path);

    std::unique_ptr<SceneNode> group;
    const bool gltf = ext == ".gltf" || ext == ".glb";
    const bool cad = CadLoader::isCadExtension(ext);
    const bool rhino = RhinoLoader::isRhinoExtension(ext);
    if (ext == ".fbx" || ext == ".abc" || isUsdExtension(ext) || cad || rhino || (gltf && !options.legacyFlatGltf)) {
        ImportedModel model;
        std::string err;
        if (ext == ".fbx") {
            model = FbxLoader::load(path, &err);
        } else if (gltf) {
            model = GltfLoader::loadModel(path, &err);
        } else if (isUsdExtension(ext)) {
#ifdef PHOTON_HAS_USD
            model = UsdLoader::load(path, &err, options.unitMeters);
#else
            err = "Bu sürüm OpenUSD desteği olmadan derlendi (" + ext + ").";
#endif
        } else if (cad) {
#ifdef PHOTON_HAS_OCCT
            model = CadLoader::load(path, &err, options.cadQuality);
#else
            err = "Bu sürüm CAD (STEP/IGES) desteği olmadan derlendi (" + ext + ").";
#endif
        } else if (rhino) {
#ifdef PHOTON_HAS_OPENNURBS
            model = RhinoLoader::load(path, &err, options.cadQuality, options.unitMeters);
#else
            err = "Bu sürüm Rhino (.3dm) desteği olmadan derlendi.";
#endif
        } else {
#ifdef PHOTON_HAS_ALEMBIC
            model = AlembicLoader::load(path, &err, options.alembicTime, options.unitMeters);
#else
            err = "Bu sürüm Alembic desteği olmadan derlendi (.abc).";
#endif
        }
        if (model.empty()) {
            if (error) *error = err.empty() ? "Dosyada üçgen bulunamadı: " + path : err;
            return nullptr;
        }
        if (warnings) warnings->insert(warnings->end(), model.warnings.begin(), model.warnings.end());
        if (extras) collectExtras(model, *extras);
        // Kök her zaman grup: proje dosyası sourcePath'i ondan okur.
        group = std::make_unique<SceneNode>(pathToUtf8(p.stem()), SceneNodeType::Group);
        group->localTransform = model.root.local;
        if (cad || rhino) group->cadQuality = static_cast<int>(options.cadQuality);
        for (int k : model.root.meshes)
            group->addChild(toSceneNode(ImportedNode{model.meshes[static_cast<size_t>(k)].name, Transform(), {k}, {}, {}},
                                        model, defaultMat, warnings));
        for (int k : model.root.volumes)
            if (auto v = volumeNode(model.volumes[static_cast<size_t>(k)], Transform(), warnings)) group->addChild(std::move(v));
        for (const ImportedNode& c : model.root.children)
            if (auto n = toSceneNode(c, model, defaultMat, warnings)) group->addChild(std::move(n));
    } else {
        std::vector<std::shared_ptr<TriangleMesh>> meshes;
        std::vector<std::shared_ptr<Material>> materials;
        std::vector<std::string> names, materialNames;
        if (ext == ".obj") {
            auto r = ObjLoader::load(path, defaultMat.get());
            meshes = std::move(r.meshes);
            materials = std::move(r.materials);
            names = std::move(r.names);
            materialNames = std::move(r.materialNames);
        } else if (gltf) {
            // Hiyerarşiden önce kaydedilmiş proje: parçalar dünya uzayına gömülü, aynı sırada.
            auto r = GltfLoader::load(path, defaultMat.get());
            meshes = std::move(r.meshes);
            materials = std::move(r.materials);
            if (warnings) warnings->insert(warnings->end(), r.warnings.begin(), r.warnings.end());
        } else {
            if (error) *error = "Desteklenmeyen biçim (" + ext + "). FBX, OBJ, glTF" +
                                std::string(alembicAvailable() ? " veya Alembic" : " ") + " kullanın.";
            return nullptr;
        }
        if (meshes.empty()) {
            if (error) *error = "Dosyada üçgen bulunamadı: " + path;
            return nullptr;
        }
        group = std::make_unique<SceneNode>(pathToUtf8(p.stem()), SceneNodeType::Group);
        group->legacyFlatImport = gltf;
        for (size_t i = 0; i < meshes.size(); ++i) {
            // OBJ nesne/grup adı varsa o; yoksa sırayla "Parça N".
            const std::string name = i < names.size() && !names[i].empty() ? names[i] : "Parça " + std::to_string(i + 1);
            auto node = std::make_unique<SceneNode>(name, SceneNodeType::Mesh);
            if (i < materialNames.size()) node->sourceMaterial = materialNames[i];
            node->mesh = meshes[i];
            node->material = (i < materials.size() && materials[i]) ? materials[i] : defaultMat;
            node->sourceIndex = static_cast<int>(i);
            group->addChild(std::move(node));
        }
    }
    group->sourcePath = path;
    Transform fix;
    // Rhino her zaman Z yukarıdır ve yükleyici bunu kök dönüşümünde çevirir: ayar ikinci kez döndürmesin.
    if (options.zUp && !rhino) fix = Transform::rotateX(-0.5f * PI);
    float s = options.scale > 0.0f ? options.scale : 1.0f;
    if (ext == ".obj" && options.unitMeters > 0.0f) s *= options.unitMeters;
    if (s != 1.0f) fix = Transform::scale(Vec3f(s)) * fix;
    // Kamera ve ışıklar grubun yerel uzayında: düzeltme (Z yukarı, ölçek) grubun dönüşümünde,
    // uygulama onları grubun dünya dönüşümüyle birlikte alır.
    group->localTransform = fix * group->localTransform;
    return group;
}

} // namespace photon
