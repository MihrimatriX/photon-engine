// scene.cpp — Render sahnesine şekil/ışık ekleme, ışık bağlama/gruplama tabloları ve kesişim sorguları.
#include "engine/scene.h"
#include "core/profiling/profiler.h"
#include "geometry/cylinder.h"
#include "geometry/disk.h"
#include "geometry/hair_curves.h"
#include "geometry/mesh.h"
#include "geometry/mesh_instance.h"
#include "geometry/sphere.h"
#include "geometry/triangle.h"
#include "lights/area_light.h"
#include "lights/emitter_overlap.h"
#include "lights/point_light.h"
#include "lights/shape_lights.h"
#include "lights/spot_light.h"
#include "materials/lambertian.h"
#include "materials/labeled_material.h"
#include <atomic>
#include <unordered_map>

namespace photon {

namespace {
const std::string kEmptyName;
constexpr int kMaxSceneLightGroups = 16;

const Material* shapeMaterial(const Shape& s) {
    if (const auto* p = dynamic_cast<const MeshInstance*>(&s)) return p->material();
    if (const auto* p = dynamic_cast<const TriangleMesh*>(&s)) return p->material();
    if (const auto* p = dynamic_cast<const Sphere*>(&s)) return p->material();
    if (const auto* p = dynamic_cast<const Triangle*>(&s)) return p->material();
    if (const auto* p = dynamic_cast<const Disk*>(&s)) return p->material();
    if (const auto* p = dynamic_cast<const Cylinder*>(&s)) return p->material();
    return nullptr;
}

} // namespace

void Scene::addShape(std::shared_ptr<Shape> shape) {
    if (!shape) return;

    auto inst = std::dynamic_pointer_cast<MeshInstance>(shape);
    auto mesh = std::dynamic_pointer_cast<TriangleMesh>(shape);
    if (std::dynamic_pointer_cast<HairCurves>(shape)) m_hasHair = true;
    m_shapes.push_back(std::move(shape));

    if (inst) {
        const Material* mat = inst->material();
        if (!mat || !inst->mesh()) return;
        if (mat->transmitsShadows()) m_shadowTransmitters = true;
        if (!mat->hasEmission()) return;
        const Color3f avgEmit = mat->averageEmission();
        if (avgEmit.isBlack()) return;
        const bool textured = mat->hasTexturedEmission();
        m_meshEmitterBase[inst.get()] = static_cast<int>(m_lightPtrs.size());
        const Transform& xf = inst->transform0();
        const TriangleMesh& m = *inst->mesh();
        for (size_t i = 0; i < m.numTriangles(); ++i) {
            Vec3f p0, p1, p2;
            m.triangleVertices(i, p0, p1, p2);
            std::shared_ptr<TriangleLight> light;
            if (textured) {
                Vec2f uv0, uv1, uv2;
                m.triangleUVs(i, uv0, uv1, uv2);
                light = std::make_shared<TriangleLight>(xf.transformPoint(p0), xf.transformPoint(p1),
                                                        xf.transformPoint(p2), avgEmit, uv0, uv1, uv2, mat);
            } else {
                light = std::make_shared<TriangleLight>(xf.transformPoint(p0), xf.transformPoint(p1),
                                                        xf.transformPoint(p2), avgEmit);
            }
            m_lights.push_back(light);
            m_lightPtrs.push_back(light.get());
        }
        return;
    }

    if (!mesh || !mesh->material()) return;
    if (mesh->material()->transmitsShadows()) m_shadowTransmitters = true;

    // Emisyonlu mesh (ör. LED panel malzemesi) → her üçgeni bir ışık; ışık BVH'si yakın ve bize
    // bakan üçgenleri seçer. Alan ışığı dörtgenleri mesh değil Triangle olduğu için iki kez
    // kaydedilmez. Sıfır alanlı üçgenler de yer tutar ki sıra = base + primIndex kalsın.
    const Material* mat = mesh->material();
    if (!mat->hasEmission()) return;
    const Color3f avgEmit = mat->averageEmission();
    if (avgEmit.isBlack()) return;
    const bool textured = mat->hasTexturedEmission();
    m_meshEmitterBase[mesh.get()] = static_cast<int>(m_lightPtrs.size());
    for (size_t i = 0; i < mesh->numTriangles(); ++i) {
        Vec3f p0, p1, p2;
        mesh->triangleVertices(i, p0, p1, p2);
        std::shared_ptr<TriangleLight> light;
        if (textured) {
            Vec2f uv0, uv1, uv2;
            mesh->triangleUVs(i, uv0, uv1, uv2);
            light = std::make_shared<TriangleLight>(p0, p1, p2, avgEmit, uv0, uv1, uv2, mat);
        } else {
            light = std::make_shared<TriangleLight>(p0, p1, p2, avgEmit);
        }
        m_lights.push_back(light);
        m_lightPtrs.push_back(light.get());
    }
}

void Scene::addLight(std::shared_ptr<Light> light) {
    if (!light) return;
    const int index = static_cast<int>(m_lightPtrs.size());
    m_lights.push_back(light);
    m_lightPtrs.push_back(light.get());

    // Alan ışıkları başka türlü kesişilemez: BSDF ile örneklenen bir ışın ışığa
    // çarpınca emisyonunu göremez ve NEE'nin MIS ağırlığı o enerjiyi atar.
    // Aynı yüzeyi BVH'ye yalnız ışık yayan siyah bir Lambertian olarak asarız: dörtgen için iki
    // üçgen, disk/küre/tüp için analitik şekil (örnekleme ile birebir aynı alan).
    auto emitter = [&](const Color3f& radiance, bool oneSided) {
        auto mat = std::make_shared<Lambertian>(Color3f::black(), radiance);
        mat->setOneSidedEmission(oneSided);
        m_emissiveMaterials.push_back(mat);
        return mat.get();
    };
    auto attach = [&](const std::shared_ptr<Shape>& shape, bool visibleToCamera) {
        m_emitterOfShape[shape.get()] = index;
        if (!visibleToCamera) {
            m_cameraInvisible.insert(shape.get());
            shape->setVisibilityMask(static_cast<uint8_t>(VisAll & ~VisCamera));
        }
        addShape(shape);
    };

    if (auto area = std::dynamic_pointer_cast<AreaLight>(light)) {
        const Material* m = emitter(area->radiance(), !area->twoSided());
        const Vec3f p0 = area->position();
        const Vec3f p1 = p0 + area->u();
        const Vec3f p2 = p1 + area->v();
        const Vec3f p3 = p0 + area->v();
        const Vec3f n = area->normal();
        const Vec2f uv0(0.0f, 0.0f);
        const Vec2f uv1(1.0f, 0.0f);
        const Vec2f uv2(1.0f, 1.0f);
        const Vec2f uv3(0.0f, 1.0f);
        attach(std::make_shared<Triangle>(p0, p1, p2, n, n, n, uv0, uv1, uv2, m), area->visibleToCamera());
        attach(std::make_shared<Triangle>(p0, p2, p3, n, n, n, uv0, uv2, uv3, m), area->visibleToCamera());
    } else if (auto disk = std::dynamic_pointer_cast<DiskLight>(light)) {
        const Material* m = emitter(disk->radiance(), !disk->twoSided());
        attach(std::make_shared<Disk>(disk->center(), disk->ex(), disk->ey(), m), disk->visibleToCamera());
    } else if (auto sphere = std::dynamic_pointer_cast<SphereLight>(light)) {
        const Material* m = emitter(sphere->radiance(), true);
        attach(std::make_shared<Sphere>(sphere->center(), sphere->radius(), m), sphere->visibleToCamera());
    } else if (auto tube = std::dynamic_pointer_cast<CylinderLight>(light)) {
        const Material* m = emitter(tube->radiance(), true);
        attach(std::make_shared<Cylinder>(tube->center(), tube->axis() * tube->halfLength(), tube->radius(), m),
               tube->visibleToCamera());
    }
}

void Scene::setEnvironment(std::shared_ptr<EnvironmentLight> envLight) {
    m_environment = std::move(envLight);
    if (m_built) refreshLightsAndMaterials();
}

void Scene::updateEnvironment(std::shared_ptr<EnvironmentLight> envLight) {
    m_environment = std::move(envLight);
    if (m_built) refreshLightsAndMaterials();
}

const char* Scene::cpuOnlyFeature() const {
    if (m_hasHair) return "Saç/kürk eğrileri";
    // Cam içi ortam GPU'da izlenir; iki birleşim dışında: ızgara hacmiyle aynı sahnede olması ve saçan
    // ortamın içinde nokta/spot ışık bulunması (GPU içeride ışık örneklemez, o ışık hiç bulunamazdı).
    bool media = false;
    for (const auto& s : m_shapes) {
        const Material* mat = s ? shapeMaterial(*s) : nullptr;
        const Medium* med = mat ? mat->interiorMedium() : nullptr;
        if (!med) continue;
        media = true;
        if (!med->scatters()) continue;
        const AABB box = s->bounds();
        for (const Light* l : m_lightPtrs) {
            const auto* spot = dynamic_cast<const SpotLight*>(l);
            const auto* point = dynamic_cast<const PointLight*>(l);
            if (!spot && !point) continue;
            const Vec3f p = spot ? spot->position() : point->position();
            if (p.x >= box.pMin.x && p.y >= box.pMin.y && p.z >= box.pMin.z && p.x <= box.pMax.x && p.y <= box.pMax.y && p.z <= box.pMax.z)
                return "Bulanık camın içindeki lamba";
        }
    }
    if (media && hasVolumes()) return "Renkli cam ile duman/bulutun birlikte kullanımı";
    return nullptr;
}

void Scene::retainMaterial(std::shared_ptr<const Material> material) {
    if (!material) return;
    if (material->transmitsShadows()) m_shadowTransmitters = true;
    if (dynamic_cast<const LabeledMaterial*>(material.get())) m_hasLabels = true;
    m_materials.push_back(std::move(material));
}

namespace {
std::atomic<bool> gPreferOwnBvh{false};
}

void Scene::setPreferOwnBvh(bool own) {
    gPreferOwnBvh = own;
}

void Scene::refreshLightsAndMaterials() {
    m_shadowTransmitters = false;
    m_hasLabels = false;
    for (const auto& mat : m_materials) {
        if (!mat) continue;
        if (mat->transmitsShadows()) m_shadowTransmitters = true;
        if (dynamic_cast<const LabeledMaterial*>(mat.get())) m_hasLabels = true;
    }
    for (const auto& s : m_shapes) {
        if (const auto* inst = dynamic_cast<const MeshInstance*>(s.get())) {
            if (inst->material() && inst->material()->transmitsShadows()) m_shadowTransmitters = true;
        } else if (const auto* mesh = dynamic_cast<const TriangleMesh*>(s.get())) {
            if (mesh->material() && mesh->material()->transmitsShadows()) m_shadowTransmitters = true;
        }
    }

    m_lightSampler.build(m_lightPtrs, m_environment.get());

    // ── Uyarılar ──
    m_warnings.clear();
    if (!m_degenerateNodes.empty()) {
        std::string names;
        for (size_t i = 0; i < m_degenerateNodes.size() && i < 3; ++i)
            names += (i ? ", " : "") + m_degenerateNodes[i];
        if (m_degenerateNodes.size() > 3) names += ", …";
        m_warnings.push_back(std::to_string(m_degenerateNodes.size()) +
                             " nesne sıfır ölçekli olduğu için render edilmedi (" + names +
                             "). Ölçeğini Nesne sekmesinden düzeltin.");
    }
    if (const size_t pairs = countOverlappingEmitters(m_lightPtrs); pairs > 0) {
        m_warnings.push_back(std::to_string(pairs) +
                             " yayıcı yüzey çifti aynı düzlemde üst üste biniyor (ör. üst üste kopyalanmış "
                             "LED'ler ya da ışıklar): bu bölgelerde ışık eksik hesaplanır. Çakışan kopyaları "
                             "silin ya da aralarında boşluk bırakın.");
    }
    // Disk ışıkları yukarıdaki sayımın dışındadır: onları içeren eş düzlemli çiftler ayrıca bildirilir.
    for (std::string& w : detectOverlappingLights(true)) m_warnings.push_back(std::move(w));

    // ── Light Linking & Shadow Linking tabloları ──
    m_lightLinks.clear();
    m_lightLinks.resize(m_lightPtrs.size());
    m_hasLightLinks = false;
    m_hasShadowLinks = false;
    for (size_t i = 0; i < m_lightPtrs.size(); ++i) {
        const LightLinkSet& ls = m_lightPtrs[i]->lightLink();
        CompiledLightLink cl;
        cl.mode = ls.mode;
        if (ls.mode != LightLinkSet::Mode::All) {
            m_hasLightLinks = true;
            cl.uids.insert(ls.nodeUids.begin(), ls.nodeUids.end());
        }
        cl.shadowMode = ls.shadowMode;
        if (ls.shadowMode != LightLinkSet::Mode::All) {
            m_hasShadowLinks = true;
            cl.shadowUids.insert(ls.shadowNodeUids.begin(), ls.shadowNodeUids.end());
        }
        m_lightLinks[i] = std::move(cl);
    }

    // ── Light Groups (LG_*) tabloları ──
    m_lightGroupNames.clear();
    m_lightToGroup.assign(m_lightPtrs.size(), -1);
    m_envLightGroupIndex = -1;
    bool anyExplicitGroup = !m_reservedLightGroups.empty() || (m_environment && !m_environment->lightGroup().empty());
    for (const Light* l : m_lightPtrs) {
        if (!l->lightGroup().empty()) {
            anyExplicitGroup = true;
            break;
        }
    }
    if (anyExplicitGroup) {
        std::unordered_map<std::string, int> groupIdx;
        auto getGroup = [&](const std::string& name) -> int {
            auto it = groupIdx.find(name);
            if (it != groupIdx.end()) return it->second;
            if (static_cast<int>(m_lightGroupNames.size()) >= kMaxSceneLightGroups) return 0;
            const int id = static_cast<int>(m_lightGroupNames.size());
            m_lightGroupNames.push_back(name);
            groupIdx[name] = id;
            return id;
        };
        for (const std::string& name : m_reservedLightGroups) getGroup(name);
        for (size_t i = 0; i < m_lightPtrs.size(); ++i) {
            const std::string& g = m_lightPtrs[i]->lightGroup();
            m_lightToGroup[i] = getGroup(g.empty() ? std::string("Default") : g);
        }
        if (m_environment) {
            const std::string& eg = m_environment->lightGroup();
            m_envLightGroupIndex = getGroup(eg.empty() ? std::string("Env") : eg);
        }
    }
}

std::vector<std::string> Scene::detectOverlappingLights(bool disksOnly) const {
    struct PlanarEmitter {
        size_t index = 0;
        Vec3f center{0.0f};
        Vec3f normal{0.0f, 1.0f, 0.0f};
        float radius = 0.0f;
        bool disk = false;
    };
    std::vector<PlanarEmitter> emitters;
    for (size_t i = 0; i < m_lightPtrs.size(); ++i) {
        if (const auto* area = dynamic_cast<const AreaLight*>(m_lightPtrs[i])) {
            const Vec3f c = area->position() + (area->u() + area->v()) * 0.5f;
            const float r = 0.5f * (area->u() + area->v()).length();
            emitters.push_back(PlanarEmitter{i, c, area->normal(), r, false});
        } else if (const auto* disk = dynamic_cast<const DiskLight*>(m_lightPtrs[i])) {
            const float r = std::max(disk->ex().length(), disk->ey().length());
            emitters.push_back(PlanarEmitter{i, disk->center(), disk->normal(), r, true});
        }
    }
    std::vector<std::string> out;
    for (size_t a = 0; a < emitters.size(); ++a) {
        for (size_t b = a + 1; b < emitters.size(); ++b) {
            const PlanarEmitter& ea = emitters[a];
            const PlanarEmitter& eb = emitters[b];
            if (disksOnly && !ea.disk && !eb.disk) continue;
            // Paralel/antiparalel normaller
            if (std::abs(ea.normal.dot(eb.normal)) < 0.995f) continue;
            const Vec3f diff = eb.center - ea.center;
            const float planeDist = std::abs(diff.dot(ea.normal));
            const float minR = std::min(ea.radius, eb.radius);
            const float planeEps = std::max(1e-3f, 1e-3f * minR);
            if (planeDist > planeEps) continue;
            const Vec3f inPlane = diff - ea.normal * diff.dot(ea.normal);
            if (inPlane.length() < (ea.radius + eb.radius) * 0.99f) {
                out.push_back("Eşdüzlemli çakışan alan ışıkları algılandı (#" +
                              std::to_string(ea.index) + " ve #" + std::to_string(eb.index) +
                              "): z-fighting veya aşırı MIS varyansı oluşabilir");
            }
        }
    }
    return out;
}

void Scene::buildAccelerator() {
    PHOTON_PROFILE_SCOPE("Scene::buildAccelerator");
    refreshLightsAndMaterials(); // ışık örnekleyici, bağlantı tabloları ve sahne uyarıları

    m_built = true;
    m_embree.reset();
    if (!gPreferOwnBvh && EmbreeAccel::available()) {
        m_embree = std::make_unique<EmbreeAccel>();
        m_embree->build(m_shapes);
        m_bvh = BVH{};
        return;
    }
    m_bvh.build(m_shapes);
}

void Scene::reset() {
    m_lights.clear();
    m_lightPtrs.clear();
    m_shapes.clear();
    m_environment.reset();
    m_volumes.clear();
    m_bvh = BVH{};
    m_embree.reset();
    m_emissiveMaterials.clear();
    m_materials.clear();
    m_shapeOwner.clear();
    m_shapeNames.clear();
    m_warnings.clear();
    m_degenerateNodes.clear();
    m_materialNames.clear();
    m_emitterOfShape.clear();
    m_meshEmitterBase.clear();
    m_lightSampler = LightSampler{};
    m_built = false;
    m_cameraInvisible.clear();
    m_shadowCatcher = nullptr;
    m_shadowTransmitters = false;
    m_hasLabels = false;
    m_hasHair = false;
    m_background = Background{};
    m_lightLinks.clear();
    m_hasLightLinks = false;
    m_hasShadowLinks = false;
    m_reservedLightGroups.clear();
    m_lightGroupNames.clear();
    m_lightToGroup.clear();
    m_envLightGroupIndex = -1;
}

bool Scene::intersect(Ray& ray, SurfaceInteraction& isect) const {
    const bool hit = m_embree ? m_embree->intersect(ray, isect) : m_bvh.intersect(ray, isect);
    // Etiketli malzemede nokta etikete ya da alttaki malzemeye atanır (labeled_material.h).
    if (hit && m_hasLabels && isect.material) isect.material = isect.material->resolveAt(isect);
    return hit;
}

int Scene::intersect8(Ray rays[8], SurfaceInteraction isects[8], bool hits[8], int count) const {
    const int n = count < 0 ? 0 : (count > 8 ? 8 : count);
    if (n == 0) return 0;
    int hitCount = 0;
    if (m_embree) {
        hitCount = m_embree->intersect8(rays, isects, hits, n);
        if (m_hasLabels && hitCount > 0) {
            for (int i = 0; i < n; ++i) {
                if (hits[i] && isects[i].material)
                    isects[i].material = isects[i].material->resolveAt(isects[i]);
            }
        }
        return hitCount;
    }
    for (int i = 0; i < n; ++i) {
        hits[i] = m_bvh.intersect(rays[i], isects[i]);
        if (hits[i]) {
            if (m_hasLabels && isects[i].material)
                isects[i].material = isects[i].material->resolveAt(isects[i]);
            ++hitCount;
        }
    }
    return hitCount;
}

bool Scene::intersectAny(const Ray& ray) const {
    return m_embree ? m_embree->intersectAny(ray) : m_bvh.intersectAny(ray);
}

AABB Scene::bounds() const {
    AABB b = m_embree ? m_embree->bounds() : m_bvh.bounds();
    if (!m_volumes.empty()) b.merge(m_volumes.bounds());
    return b;
}

const std::string& Scene::shapeNameOf(const SurfaceInteraction& isect) const {
    auto it = m_shapeNames.find(isect.hitObject);
    return it == m_shapeNames.end() ? kEmptyName : it->second;
}

const std::string& Scene::materialNameOf(const Material* mat) const {
    auto it = m_materialNames.find(mat);
    return it == m_materialNames.end() ? kEmptyName : it->second;
}

bool Scene::hasShadowLinkFor(int lightIdx) const {
    if (!m_hasShadowLinks || lightIdx < 0 || static_cast<size_t>(lightIdx) >= m_lightLinks.size()) return false;
    return m_lightLinks[static_cast<size_t>(lightIdx)].shadowMode != LightLinkSet::Mode::All;
}

bool Scene::isLightLinked(int lightIdx, uint64_t receiverUid) const {
    if (!m_hasLightLinks || lightIdx < 0 || static_cast<size_t>(lightIdx) >= m_lightLinks.size()) return true;
    const CompiledLightLink& cl = m_lightLinks[static_cast<size_t>(lightIdx)];
    if (cl.mode == LightLinkSet::Mode::All) return true;
    const bool found = cl.uids.count(receiverUid) > 0;
    return cl.mode == LightLinkSet::Mode::Include ? found : !found;
}

bool Scene::isShadowLinked(int lightIdx, uint64_t blockerUid) const {
    if (!m_hasShadowLinks || lightIdx < 0 || static_cast<size_t>(lightIdx) >= m_lightLinks.size()) return true;
    const CompiledLightLink& cl = m_lightLinks[static_cast<size_t>(lightIdx)];
    if (cl.shadowMode == LightLinkSet::Mode::All) return true;
    const bool found = cl.shadowUids.count(blockerUid) > 0;
    return cl.shadowMode == LightLinkSet::Mode::Include ? found : !found;
}

int Scene::lightGroupIndex(int lightIdx) const {
    if (lightIdx < 0 || static_cast<size_t>(lightIdx) >= m_lightToGroup.size()) return -1;
    return m_lightToGroup[static_cast<size_t>(lightIdx)];
}

} // namespace photon
