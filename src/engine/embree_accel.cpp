// embree_accel.cpp — Sahne şekillerini Embree 4 geometrilerine çevirme (BLAS/TLAS instancing,
// ışın görünürlük maskesi, çok adımlı nesne hareket bulanıklığı) ve ışın sorguları.
#include "engine/embree_accel.h"
#include "geometry/hair_curves.h"
#include "geometry/mesh.h"
#include "geometry/mesh_instance.h"
#include "geometry/triangle.h"
#include "geometry/shape.h"

#include <cstring>
#include <iostream>
#include <limits>
#include <mutex>
#include <unordered_map>

#if defined(PHOTON_HAS_EMBREE)
#include <embree4/rtcore.h>
#endif

namespace photon {

#if defined(PHOTON_HAS_EMBREE)

namespace {

// Uygulama boyunca tek bir Embree cihazı (iş parçacığı havuzu ve ayarlar burada).
RTCDevice sharedDevice() {
    static RTCDevice device = [] {
        RTCDevice d = rtcNewDevice(nullptr);
        if (!d) std::cerr << "Embree: cihaz oluşturulamadı" << std::endl;
        rtcSetDeviceErrorFunction(
            d, [](void*, RTCError code, const char* msg) { std::cerr << "Embree hata " << code << ": " << (msg ? msg : "") << std::endl; },
            nullptr);
        return d;
    }();
    return device;
}

struct GeomInfo {
    const TriangleMesh* mesh = nullptr;       ///< Doğrudan üçgen mesh
    const MeshInstance* instance = nullptr;   ///< TLAS örneği (paylaşılan BLAS + dönüşüm/hareket)
    const Triangle* triangle = nullptr;       ///< Tek üçgen (alan ışığı dörtgenleri)
    const HairCurves* hair = nullptr;         ///< Saç / kürk yuvarlatılmış doğrusal eğrileri
    const Shape* shape = nullptr;             ///< Diğer şekiller (küre): kullanıcı geometrisi
};

void fillRowMajor3x4(const Transform& xf, float out[12]) {
    const Mat4f& m = xf.matrix();
    out[0] = m(0, 0); out[1] = m(0, 1); out[2]  = m(0, 2); out[3]  = m(0, 3);
    out[4] = m(1, 0); out[5] = m(1, 1); out[6]  = m(1, 2); out[7]  = m(1, 3);
    out[8] = m(2, 0); out[9] = m(2, 1); out[10] = m(2, 2); out[11] = m(2, 3);
}

RTCScene buildMeshBlas(RTCDevice dev, const TriangleMesh& mesh) {
    const auto& pos = mesh.positions();
    const auto& idx = mesh.indices();
    if (pos.empty() || idx.size() < 3) return nullptr;
    RTCScene blas = rtcNewScene(dev);
    rtcSetSceneFlags(blas, RTC_SCENE_FLAG_ROBUST);
    rtcSetSceneBuildQuality(blas, RTC_BUILD_QUALITY_MEDIUM);
    RTCGeometry g = rtcNewGeometry(dev, RTC_GEOMETRY_TYPE_TRIANGLE);
    const bool deform = mesh.hasDeformation();
    if (deform) rtcSetGeometryTimeStepCount(g, 2);
    auto* v0 = static_cast<float*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3,
                                                           3 * sizeof(float), pos.size()));
    for (size_t i = 0; i < pos.size(); ++i) {
        v0[i * 3 + 0] = pos[i].x;
        v0[i * 3 + 1] = pos[i].y;
        v0[i * 3 + 2] = pos[i].z;
    }
    if (deform) {
        const auto& pos1 = mesh.positionsT1();
        auto* v1 = static_cast<float*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_VERTEX, 1, RTC_FORMAT_FLOAT3,
                                                               3 * sizeof(float), pos1.size()));
        for (size_t i = 0; i < pos1.size(); ++i) {
            v1[i * 3 + 0] = pos1[i].x;
            v1[i * 3 + 1] = pos1[i].y;
            v1[i * 3 + 2] = pos1[i].z;
        }
    }
    auto* ib = static_cast<uint32_t*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3,
                                                              3 * sizeof(uint32_t), idx.size() / 3));
    std::memcpy(ib, idx.data(), (idx.size() / 3) * 3 * sizeof(uint32_t));
    rtcSetGeometryMask(g, 0xFFFFFFFFu); // maskeleme TLAS örneğinde yapılır
    rtcCommitGeometry(g);
    rtcAttachGeometry(blas, g);
    rtcReleaseGeometry(g);
    rtcCommitScene(blas);
    return blas;
}

// ── Kullanıcı geometrisi (küre vb.) için geri çağrılar ──
// Embree yalnız kutuyu bilir; kesişimi motorun kendi Shape::intersect'i yapar.

void userBounds(const RTCBoundsFunctionArguments* args) {
    const auto* shape = static_cast<const Shape*>(args->geometryUserPtr);
    const AABB b = shape->bounds();
    args->bounds_o->lower_x = b.pMin.x;
    args->bounds_o->lower_y = b.pMin.y;
    args->bounds_o->lower_z = b.pMin.z;
    args->bounds_o->upper_x = b.pMax.x;
    args->bounds_o->upper_y = b.pMax.y;
    args->bounds_o->upper_z = b.pMax.z;
}

void userIntersect(const RTCIntersectFunctionNArguments* args) {
    const auto* shape = static_cast<const Shape*>(args->geometryUserPtr);
    const unsigned int N = args->N;
    RTCRayN* rayN = RTCRayHitN_RayN(args->rayhit, N);
    RTCHitN* hitN = RTCRayHitN_HitN(args->rayhit, N);
    for (unsigned int i = 0; i < N; ++i) {
        if (!args->valid[i]) continue;
        Ray r(Vec3f(RTCRayN_org_x(rayN, N, i), RTCRayN_org_y(rayN, N, i), RTCRayN_org_z(rayN, N, i)),
              Vec3f(RTCRayN_dir_x(rayN, N, i), RTCRayN_dir_y(rayN, N, i), RTCRayN_dir_z(rayN, N, i)),
              RTCRayN_tnear(rayN, N, i), RTCRayN_tfar(rayN, N, i));
        r.time = RTCRayN_time(rayN, N, i);
        r.visibilityMask = static_cast<uint8_t>(RTCRayN_mask(rayN, N, i));
        SurfaceInteraction tmp;
        if (!shape->intersect(r, tmp)) continue;
        RTCRayN_tfar(rayN, N, i) = tmp.t;
        RTCHitN_geomID(hitN, N, i) = args->geomID;
        RTCHitN_primID(hitN, N, i) = args->primID;
        RTCHitN_u(hitN, N, i) = 0.0f;
        RTCHitN_v(hitN, N, i) = 0.0f;
        RTCHitN_Ng_x(hitN, N, i) = tmp.ng.x;
        RTCHitN_Ng_y(hitN, N, i) = tmp.ng.y;
        RTCHitN_Ng_z(hitN, N, i) = tmp.ng.z;
    }
}

void userOccluded(const RTCOccludedFunctionNArguments* args) {
    const auto* shape = static_cast<const Shape*>(args->geometryUserPtr);
    const unsigned int N = args->N;
    RTCRayN* rayN = args->ray;
    for (unsigned int i = 0; i < N; ++i) {
        if (!args->valid[i]) continue;
        Ray r(Vec3f(RTCRayN_org_x(rayN, N, i), RTCRayN_org_y(rayN, N, i), RTCRayN_org_z(rayN, N, i)),
              Vec3f(RTCRayN_dir_x(rayN, N, i), RTCRayN_dir_y(rayN, N, i), RTCRayN_dir_z(rayN, N, i)),
              RTCRayN_tnear(rayN, N, i), RTCRayN_tfar(rayN, N, i));
        r.time = RTCRayN_time(rayN, N, i);
        r.visibilityMask = static_cast<uint8_t>(RTCRayN_mask(rayN, N, i));
        SurfaceInteraction tmp;
        if (shape->intersect(r, tmp)) RTCRayN_tfar(rayN, N, i) = -std::numeric_limits<float>::infinity();
    }
}

} // namespace

struct EmbreeAccel::Impl {
    RTCScene scene = nullptr;
    std::unordered_map<const TriangleMesh*, RTCScene> blasCache;
    std::vector<GeomInfo> geoms;  // TLAS geomID / instID → kaynak

    void clear() {
        if (scene) {
            rtcReleaseScene(scene);
            scene = nullptr;
        }
        for (auto& kv : blasCache) {
            if (kv.second) rtcReleaseScene(kv.second);
        }
        blasCache.clear();
        geoms.clear();
    }

    ~Impl() { clear(); }
};

EmbreeAccel::EmbreeAccel() : m_impl(std::make_unique<Impl>()) {}
EmbreeAccel::~EmbreeAccel() = default;

bool EmbreeAccel::available() {
    return sharedDevice() != nullptr;
}

void EmbreeAccel::build(const std::vector<std::shared_ptr<Shape>>& shapes) {
    RTCDevice dev = sharedDevice();
    m_impl->clear();
    m_bounds = AABB::empty();
    RTCScene scene = rtcNewScene(dev);
    // ROBUST: kenarlarda ve köşelerde "su geçirmez" test; ince boşluklardan ışık sızmaz.
    rtcSetSceneFlags(scene, RTC_SCENE_FLAG_ROBUST);
    rtcSetSceneBuildQuality(scene, RTC_BUILD_QUALITY_MEDIUM);

    auto attach = [&](RTCGeometry g, uint8_t mask, const GeomInfo& info) {
        rtcSetGeometryMask(g, static_cast<unsigned int>(mask));
        rtcCommitGeometry(g);
        const unsigned id = rtcAttachGeometry(scene, g);
        rtcReleaseGeometry(g);
        if (m_impl->geoms.size() <= id) m_impl->geoms.resize(id + 1);
        m_impl->geoms[id] = info;
    };

    for (const auto& s : shapes) {
        if (!s) continue;
        m_bounds.merge(s->bounds());
        const uint8_t mask = s->visibilityMask();

        if (const auto* inst = dynamic_cast<const MeshInstance*>(s.get())) {
            const TriangleMesh* mptr = inst->mesh().get();
            if (!mptr || mptr->positions().empty() || mptr->indices().size() < 3) continue;
            RTCScene blas = nullptr;
            auto it = m_impl->blasCache.find(mptr);
            if (it != m_impl->blasCache.end()) {
                blas = it->second;
            } else {
                blas = buildMeshBlas(dev, *mptr);
                if (blas) m_impl->blasCache[mptr] = blas;
            }
            if (!blas) continue;

            RTCGeometry ig = rtcNewGeometry(dev, RTC_GEOMETRY_TYPE_INSTANCE);
            rtcSetGeometryInstancedScene(ig, blas);
            if (inst->hasMotion()) {
                // 5 SLERP zaman adımı: büyük açılı dönmelerde bile matris daralması olmadan akıcı bulanıklık.
                constexpr unsigned kMotionSteps = 5;
                rtcSetGeometryTimeStepCount(ig, kMotionSteps);
                for (unsigned step = 0; step < kMotionSteps; ++step) {
                    const float alpha = static_cast<float>(step) / static_cast<float>(kMotionSteps - 1);
                    float xf[12];
                    fillRowMajor3x4(inst->transformAt(alpha), xf);
                    rtcSetGeometryTransform(ig, step, RTC_FORMAT_FLOAT3X4_ROW_MAJOR, xf);
                }
            } else {
                rtcSetGeometryTimeStepCount(ig, 1);
                float xf[12];
                fillRowMajor3x4(inst->transform0(), xf);
                rtcSetGeometryTransform(ig, 0, RTC_FORMAT_FLOAT3X4_ROW_MAJOR, xf);
            }
            attach(ig, mask, GeomInfo{nullptr, inst, nullptr, nullptr, nullptr});
        } else if (const auto* mesh = dynamic_cast<const TriangleMesh*>(s.get())) {
            const auto& pos = mesh->positions();
            const auto& idx = mesh->indices();
            if (pos.empty() || idx.size() < 3) continue;
            RTCGeometry g = rtcNewGeometry(dev, RTC_GEOMETRY_TYPE_TRIANGLE);
            const bool deform = mesh->hasDeformation();
            if (deform) rtcSetGeometryTimeStepCount(g, 2);
            // Embree tamponları kendisi ayırır (SSE yükleri için sonda dolgu ister); kopyalanır.
            auto* v = static_cast<float*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3,
                                                                  3 * sizeof(float), pos.size()));
            for (size_t i = 0; i < pos.size(); ++i) {
                v[i * 3 + 0] = pos[i].x;
                v[i * 3 + 1] = pos[i].y;
                v[i * 3 + 2] = pos[i].z;
            }
            if (deform) {
                const auto& pos1 = mesh->positionsT1();
                auto* v1 = static_cast<float*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_VERTEX, 1, RTC_FORMAT_FLOAT3,
                                                                       3 * sizeof(float), pos1.size()));
                for (size_t i = 0; i < pos1.size(); ++i) {
                    v1[i * 3 + 0] = pos1[i].x;
                    v1[i * 3 + 1] = pos1[i].y;
                    v1[i * 3 + 2] = pos1[i].z;
                }
            }
            auto* ib = static_cast<uint32_t*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3,
                                                                      3 * sizeof(uint32_t), idx.size() / 3));
            std::memcpy(ib, idx.data(), (idx.size() / 3) * 3 * sizeof(uint32_t));
            attach(g, mask, GeomInfo{mesh, nullptr, nullptr, nullptr, nullptr});
        } else if (const auto* tri = dynamic_cast<const Triangle*>(s.get())) {
            RTCGeometry g = rtcNewGeometry(dev, RTC_GEOMETRY_TYPE_TRIANGLE);
            auto* v = static_cast<float*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT3,
                                                                  3 * sizeof(float), 3));
            const Vec3f p[3] = {tri->v0(), tri->v1(), tri->v2()};
            for (int i = 0; i < 3; ++i) {
                v[i * 3 + 0] = p[i].x;
                v[i * 3 + 1] = p[i].y;
                v[i * 3 + 2] = p[i].z;
            }
            auto* ib = static_cast<uint32_t*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT3,
                                                                      3 * sizeof(uint32_t), 1));
            ib[0] = 0;
            ib[1] = 1;
            ib[2] = 2;
            attach(g, mask, GeomInfo{nullptr, nullptr, tri, nullptr, nullptr});
        } else if (const auto* hair = dynamic_cast<const HairCurves*>(s.get())) {
            const auto& pts = hair->points();
            const auto& segs = hair->segmentStarts();
            if (pts.size() < 2 || segs.empty()) continue;
            RTCGeometry g = rtcNewGeometry(dev, RTC_GEOMETRY_TYPE_ROUND_LINEAR_CURVE);
            auto* v = static_cast<float*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_VERTEX, 0, RTC_FORMAT_FLOAT4,
                                                                  4 * sizeof(float), pts.size()));
            for (size_t i = 0; i < pts.size(); ++i) {
                v[i * 4 + 0] = pts[i].x;
                v[i * 4 + 1] = pts[i].y;
                v[i * 4 + 2] = pts[i].z;
                v[i * 4 + 3] = pts[i].w;
            }
            auto* ib = static_cast<uint32_t*>(rtcSetNewGeometryBuffer(g, RTC_BUFFER_TYPE_INDEX, 0, RTC_FORMAT_UINT,
                                                                      sizeof(uint32_t), segs.size()));
            std::memcpy(ib, segs.data(), segs.size() * sizeof(uint32_t));
            attach(g, mask, GeomInfo{nullptr, nullptr, nullptr, hair, nullptr});
        } else {
            RTCGeometry g = rtcNewGeometry(dev, RTC_GEOMETRY_TYPE_USER);
            rtcSetGeometryUserPrimitiveCount(g, 1);
            rtcSetGeometryUserData(g, const_cast<Shape*>(s.get()));
            rtcSetGeometryBoundsFunction(g, userBounds, nullptr);
            rtcSetGeometryIntersectFunction(g, userIntersect);
            rtcSetGeometryOccludedFunction(g, userOccluded);
            attach(g, mask, GeomInfo{nullptr, nullptr, nullptr, nullptr, s.get()});
        }
    }
    rtcCommitScene(scene);
    m_impl->scene = scene;
}

bool EmbreeAccel::intersect(Ray& ray, SurfaceInteraction& isect) const {
    if (!m_impl->scene) return false;
    RTCRayHit rh;
    rh.ray.org_x = ray.origin.x;
    rh.ray.org_y = ray.origin.y;
    rh.ray.org_z = ray.origin.z;
    rh.ray.dir_x = ray.direction.x;
    rh.ray.dir_y = ray.direction.y;
    rh.ray.dir_z = ray.direction.z;
    rh.ray.tnear = ray.tMin;
    rh.ray.tfar = ray.tMax;
    rh.ray.time = ray.time;
    rh.ray.mask = static_cast<unsigned int>(ray.visibilityMask);
    rh.ray.id = 0;
    rh.ray.flags = 0;
    rh.hit.geomID = RTC_INVALID_GEOMETRY_ID;
    rh.hit.instID[0] = RTC_INVALID_GEOMETRY_ID;
    rtcIntersect1(m_impl->scene, &rh);
    if (rh.hit.geomID == RTC_INVALID_GEOMETRY_ID) return false;

    const float t = rh.ray.tfar;
    if (rh.hit.instID[0] != RTC_INVALID_GEOMETRY_ID) {
        const GeomInfo& g = m_impl->geoms[rh.hit.instID[0]];
        if (!g.instance) return false;
        g.instance->shadeInstanceHit(rh.hit.primID, ray, t, rh.hit.u, rh.hit.v, isect);
        isect.hitObject = g.instance;
        ray.tMax = t;
        return true;
    }

    const GeomInfo& g = m_impl->geoms[rh.hit.geomID];
    if (g.mesh) {
        g.mesh->shadeTriangle(rh.hit.primID, ray, t, rh.hit.u, rh.hit.v, isect);
        isect.hitObject = g.mesh;
    } else if (g.triangle) {
        g.triangle->fillHit(ray, t, rh.hit.u, rh.hit.v, isect);
        isect.hitObject = g.triangle;
    } else if (g.hair) {
        g.hair->shadeSegment(rh.hit.primID, ray, t, rh.hit.u, Vec3f(rh.hit.Ng_x, rh.hit.Ng_y, rh.hit.Ng_z), isect);
        isect.hitObject = g.hair;
    } else if (g.shape) {
        // Kullanıcı geometrisi: tam yüzey verisi için şeklin kendi testini tekrarla.
        Ray r = ray;
        r.tMax = t * 1.00001f + 1e-6f;
        if (!g.shape->intersect(r, isect)) return false;
        isect.hitObject = g.shape;
    } else {
        return false;
    }
    ray.tMax = t;
    return true;
}

int EmbreeAccel::intersect8(Ray rays[8], SurfaceInteraction isects[8], bool hits[8], int count) const {
    const int n = count < 0 ? 0 : (count > 8 ? 8 : count);
    for (int i = 0; i < n; ++i) hits[i] = false;
    if (!m_impl->scene || n == 0) return 0;

    alignas(32) int valid[8];
    alignas(32) RTCRayHit8 rh;
    for (int i = 0; i < 8; ++i) {
        if (i < n) {
            valid[i] = -1;
            rh.ray.org_x[i] = rays[i].origin.x;
            rh.ray.org_y[i] = rays[i].origin.y;
            rh.ray.org_z[i] = rays[i].origin.z;
            rh.ray.dir_x[i] = rays[i].direction.x;
            rh.ray.dir_y[i] = rays[i].direction.y;
            rh.ray.dir_z[i] = rays[i].direction.z;
            rh.ray.tnear[i] = rays[i].tMin;
            rh.ray.tfar[i] = rays[i].tMax;
            rh.ray.time[i] = rays[i].time;
            rh.ray.mask[i] = static_cast<unsigned int>(rays[i].visibilityMask);
            rh.ray.id[i] = static_cast<unsigned int>(i);
            rh.ray.flags[i] = 0;
        } else {
            valid[i] = 0;
            rh.ray.org_x[i] = rh.ray.org_y[i] = rh.ray.org_z[i] = 0.0f;
            rh.ray.dir_x[i] = 1.0f;
            rh.ray.dir_y[i] = rh.ray.dir_z[i] = 0.0f;
            rh.ray.tnear[i] = 0.0f;
            rh.ray.tfar[i] = 0.0f;
            rh.ray.time[i] = 0.0f;
            rh.ray.mask[i] = 0;
            rh.ray.id[i] = 0;
            rh.ray.flags[i] = 0;
        }
        rh.hit.geomID[i] = RTC_INVALID_GEOMETRY_ID;
        rh.hit.instID[0][i] = RTC_INVALID_GEOMETRY_ID;
        rh.hit.primID[i] = 0;
        rh.hit.u[i] = 0.0f;
        rh.hit.v[i] = 0.0f;
        rh.hit.Ng_x[i] = rh.hit.Ng_y[i] = rh.hit.Ng_z[i] = 0.0f;
    }

    rtcIntersect8(valid, m_impl->scene, &rh);

    int hitCount = 0;
    for (int i = 0; i < n; ++i) {
        if (rh.hit.geomID[i] == RTC_INVALID_GEOMETRY_ID) continue;
        const float t = rh.ray.tfar[i];
        SurfaceInteraction& isect = isects[i];
        if (rh.hit.instID[0][i] != RTC_INVALID_GEOMETRY_ID) {
            const GeomInfo& g = m_impl->geoms[rh.hit.instID[0][i]];
            if (!g.instance) continue;
            g.instance->shadeInstanceHit(rh.hit.primID[i], rays[i], t, rh.hit.u[i], rh.hit.v[i], isect);
            isect.hitObject = g.instance;
            rays[i].tMax = t;
            hits[i] = true;
            ++hitCount;
            continue;
        }
        const GeomInfo& g = m_impl->geoms[rh.hit.geomID[i]];
        if (g.mesh) {
            g.mesh->shadeTriangle(rh.hit.primID[i], rays[i], t, rh.hit.u[i], rh.hit.v[i], isect);
            isect.hitObject = g.mesh;
        } else if (g.triangle) {
            g.triangle->fillHit(rays[i], t, rh.hit.u[i], rh.hit.v[i], isect);
            isect.hitObject = g.triangle;
        } else if (g.hair) {
            g.hair->shadeSegment(rh.hit.primID[i], rays[i], t, rh.hit.u[i],
                                 Vec3f(rh.hit.Ng_x[i], rh.hit.Ng_y[i], rh.hit.Ng_z[i]), isect);
            isect.hitObject = g.hair;
        } else if (g.shape) {
            Ray r = rays[i];
            r.tMax = t * 1.00001f + 1e-6f;
            if (!g.shape->intersect(r, isect)) continue;
            isect.hitObject = g.shape;
        } else {
            continue;
        }
        rays[i].tMax = t;
        hits[i] = true;
        ++hitCount;
    }
    return hitCount;
}

bool EmbreeAccel::intersectAny(const Ray& ray) const {
    if (!m_impl->scene) return false;
    RTCRay r;
    r.org_x = ray.origin.x;
    r.org_y = ray.origin.y;
    r.org_z = ray.origin.z;
    r.dir_x = ray.direction.x;
    r.dir_y = ray.direction.y;
    r.dir_z = ray.direction.z;
    r.tnear = ray.tMin;
    r.tfar = ray.tMax;
    r.time = ray.time;
    r.mask = static_cast<unsigned int>(ray.visibilityMask);
    r.id = 0;
    r.flags = 0;
    rtcOccluded1(m_impl->scene, &r);
    return r.tfar < 0.0f; // Embree engel bulunca tfar = -∞ yazar
}

#else // Embree yok: boş uygulama, Scene kendi BVH'sini kullanır.

struct EmbreeAccel::Impl {};
EmbreeAccel::EmbreeAccel() : m_impl(std::make_unique<Impl>()) {}
EmbreeAccel::~EmbreeAccel() = default;
bool EmbreeAccel::available() { return false; }
void EmbreeAccel::build(const std::vector<std::shared_ptr<Shape>>&) {}
bool EmbreeAccel::intersect(Ray&, SurfaceInteraction&) const { return false; }
int EmbreeAccel::intersect8(Ray[8], SurfaceInteraction[8], bool hits[8], int count) const {
    for (int i = 0; i < count && i < 8; ++i) hits[i] = false;
    return 0;
}
bool EmbreeAccel::intersectAny(const Ray&) const { return false; }

#endif

} // namespace photon
