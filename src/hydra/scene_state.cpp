// scene_state.cpp — Hydra kayıtlarından motor sahnesi.
#include "hydra/scene_state.h"

#include "engine/scene.h"
#include "scene/model_import.h"
#include "scene/scene_graph.h"

#include <pxr/base/tf/stringUtils.h>
#include <pxr/usd/usd/stage.h>

namespace photon::hydra {

namespace {

using namespace pxr;

/// USD satır vektörü matrisi → motorun sütun vektörü dönüşümü.
Transform toTransform(const GfMatrix4d& m) {
    auto f = [&](int r, int c) { return static_cast<float>(m[c][r]); };
    return Transform(Mat4f(f(0, 0), f(0, 1), f(0, 2), f(0, 3), f(1, 0), f(1, 1), f(1, 2), f(1, 3), f(2, 0), f(2, 1),
                           f(2, 2), f(2, 3), f(3, 0), f(3, 1), f(3, 2), f(3, 3)));
}

} // namespace

std::shared_ptr<Scene> SceneState::build(const HydraSettings& settings, EnvironmentCache& envCache,
                                         std::vector<std::string>* warnings) {
    std::unique_lock<std::mutex> lock(mutex);
    SceneGraph graph;
    const std::shared_ptr<Material> fallback = defaultImportMaterial();

    auto materialOf = [&](const SdfPath& p) -> const MaterialRecord* {
        if (p.IsEmpty()) return nullptr;
        auto it = materials.find(p);
        return it == materials.end() ? nullptr : &it->second;
    };

    for (auto& [path, m] : meshes) {
        if (!m.visible || (m.instanced && m.instances.empty())) continue;
        std::vector<usdconv::MeshPart> parts;
        std::string key = std::to_string(m.version);
        for (const SubsetRecord& s : m.subsets) {
            const MaterialRecord* r = materialOf(s.material);
            parts.push_back({m.name + " · " + s.name, r ? &r->converted : nullptr, s.faces});
            key += "|" + (r ? std::to_string(r->version) : std::string("-"));
        }
        const MaterialRecord* rest = materialOf(m.material);
        parts.push_back({m.name, rest ? &rest->converted : nullptr, {}});
        key += "|" + (rest ? std::to_string(rest->version) : std::string("-"));

        if (m.partsKey != key && !m.shapeType.IsEmpty()) {
            // Örtük yüzey: içe aktarıcının üçgenleyicisi bir UsdGeom prim'i ister (bellek içi).
            UsdStageRefPtr stage = UsdStage::CreateInMemory();
            const TfToken usdType(TfStringCapitalize(m.shapeType.GetString()));
            UsdPrim prim = stage->DefinePrim(SdfPath("/Shape"), usdType);
            for (const auto& [name, value] : m.shapeParams)
                if (UsdAttribute a = prim.GetAttribute(name)) a.Set(value);
            std::lock_guard<std::mutex> conv(converterMutex);
            m.parts = converter.shape(prim, parts.back(), m.geom.fallback);
            m.partsKey = key;
        } else if (m.partsKey != key) {
            usdconv::MeshInput in = m.geom; // VtArray kopyaları veriyi paylaşır
            // İçe aktarıcıyla aynı UV seçimi: malzemenin istediği küme, yoksa "st", yoksa ilk float2.
            std::string wanted = "st";
            if (rest && rest->converted.material) wanted = rest->converted.primvar;
            else if (!parts.empty() && parts.front().mat && parts.front().mat->material) wanted = parts.front().mat->primvar;
            auto it = m.uvSets.find(wanted);
            if (it == m.uvSets.end()) it = m.uvSets.find("st");
            if (it == m.uvSets.end()) it = m.uvSets.begin();
            if (it != m.uvSets.end()) in.uvs = it->second;
            std::lock_guard<std::mutex> conv(converterMutex);
            m.parts = converter.mesh(in, parts);
            m.partsKey = key;
        }

        auto addInstance = [&](const GfMatrix4d& xf) {
            const Transform t = toTransform(xf);
            for (const ImportedMesh& im : m.parts) {
                auto node = std::make_unique<SceneNode>(im.name, SceneNodeType::Mesh);
                node->mesh = im.mesh;
                node->material = im.material ? im.material : fallback;
                node->localTransform = t;
                graph.root()->addChild(std::move(node));
            }
        };
        if (m.instanced) {
            for (const GfMatrix4d& xf : m.instances) addInstance(m.world * xf);
        } else {
            addInstance(m.world);
        }
    }

    for (const auto& [path, v] : volumes) {
        if (!v.visible) continue;
        ImportedVolume iv;
        iv.name = v.name;
        for (const auto& [fieldName, fieldPath] : v.fields) {
            auto it = fields.find(fieldPath);
            if (it == fields.end() || it->second.filePath.empty()) continue;
            if (!iv.vdbPath.empty() && iv.vdbPath != it->second.filePath) {
                if (warnings) warnings->push_back(v.name + ": " + fieldName + " alanı başka bir .vdb dosyasında, atlandı");
                continue;
            }
            iv.vdbPath = it->second.filePath;
            iv.fields.emplace_back(fieldName, it->second.fieldName.empty() ? fieldName : it->second.fieldName);
        }
        if (iv.vdbPath.empty()) continue;
        if (auto node = importedVolumeNode(iv, toTransform(v.world), warnings)) graph.root()->addChild(std::move(node));
    }

    std::vector<LightDesc> lightDescs;
    std::optional<EnvironmentDesc> dome;
    for (const auto& [path, l] : lights) {
        for (LightDesc d : l.lights) {
            d.visibleToCamera = settings.lightsVisibleToCamera;
            lightDescs.push_back(std::move(d));
        }
        if (l.environment && !dome) dome = l.environment;
    }

    // Hydra'da kubbe yoksa ortam ışığı yoktur (USD'nin kuralı): siyah arka plan, otomatik zemin kapalı.
    EnvironmentDesc env;
    env.groundEnabled = false;
    if (dome) {
        env.kind = EnvironmentDesc::Kind::Image;
        env.hdrPath = dome->hdrPath;
        env.intensity = dome->intensity;
        env.rotationDeg = dome->rotationDeg;
        env.mirrored = dome->mirrored;
        env.background.mode = settings.domeVisibleToCamera ? Background::Mode::Environment : Background::Mode::Color;
        env.background.color = Color3f(0.0f);
    } else {
        env.hdrPath.clear();
        env.zenith = env.horizon = Color3f(0.0f);
        env.intensity = 0.0f;
        env.background.mode = Background::Mode::Color;
        env.background.color = Color3f(0.0f);
    }
    if (warnings) {
        warnings->insert(warnings->end(), syncWarnings.begin(), syncWarnings.end());
        syncWarnings.clear();
        std::lock_guard<std::mutex> conv(converterMutex);
        std::vector<std::string> w = converter.takeWarnings();
        warnings->insert(warnings->end(), w.begin(), w.end());
    }
    // Ağaç kayıtlardan bağımsızdır (mesh ve malzemeler paylaşımlı, değişmez): BVH kilitsiz kurulur.
    lock.unlock();
    return buildRenderScene(graph, lightDescs, env, envCache, false);
}

} // namespace photon::hydra
