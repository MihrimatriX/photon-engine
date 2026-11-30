// prims.cpp — hdPhoton prim'lerinin Sync'leri.
#include "hydra/prims.h"

#include "core/image/image.h"
#include "core/platform/path.h"
#include "scene/model_import.h"

#include <pxr/base/gf/half.h>
#include <pxr/base/gf/quatd.h>
#include <pxr/base/gf/quatf.h>
#include <pxr/base/gf/quath.h>
#include <pxr/base/gf/vec2d.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3h.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/imaging/hd/capsuleSchema.h>
#include <pxr/imaging/hd/coneSchema.h>
#include <pxr/imaging/hd/cubeSchema.h>
#include <pxr/imaging/hd/cylinderSchema.h>
#include <pxr/imaging/hd/planeSchema.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/sceneDelegate.h>
#include <pxr/imaging/hd/sceneIndex.h>
#include <pxr/imaging/hd/sphereSchema.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/pxOsd/tokens.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/sdr/registry.h>
#include <pxr/usd/sdr/shaderNode.h>
#include <pxr/usd/sdr/shaderProperty.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/xformable.h>
#include <pxr/usd/usdLux/shapingAPI.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/shader.h>

#include <algorithm>
#include <cstring>
#include <filesystem>

namespace photon::hydra {

using namespace pxr;

namespace {

TF_DEFINE_PRIVATE_TOKENS(
    _tokens,
    (filePath)(fieldName)(openvdbAsset)(mtlx)
    ((sourceColorSpace, "sourceColorSpace"))
    ((UsdUVTexture, "UsdUVTexture"))
);

TfToken interpToken(HdInterpolation i) {
    switch (i) {
    case HdInterpolationConstant: return UsdGeomTokens->constant;
    case HdInterpolationUniform: return UsdGeomTokens->uniform;
    case HdInterpolationVarying: return UsdGeomTokens->varying;
    case HdInterpolationVertex: return UsdGeomTokens->vertex;
    case HdInterpolationFaceVarying: return UsdGeomTokens->faceVarying;
    default: return {};
    }
}

constexpr HdInterpolation kGeomInterps[] = {HdInterpolationConstant, HdInterpolationUniform, HdInterpolationVarying,
                                            HdInterpolationVertex, HdInterpolationFaceVarying};

/// float2 primvar (VtVec2fArray; VtVec2dArray çevrilir).
bool toVec2f(const VtValue& v, VtVec2fArray& out) {
    if (v.IsHolding<VtVec2fArray>()) {
        out = v.UncheckedGet<VtVec2fArray>();
        return true;
    }
    if (v.IsHolding<VtVec2dArray>()) {
        const VtVec2dArray& d = v.UncheckedGet<VtVec2dArray>();
        out.resize(d.size());
        for (size_t i = 0; i < d.size(); ++i) out[i] = GfVec2f(d[i]);
        return true;
    }
    return false;
}

bool toVec3f(const VtValue& v, VtVec3fArray& out) {
    if (v.IsHolding<VtVec3fArray>()) {
        out = v.UncheckedGet<VtVec3fArray>();
        return true;
    }
    if (v.IsHolding<VtVec3dArray>()) {
        const VtVec3dArray& d = v.UncheckedGet<VtVec3dArray>();
        out.resize(d.size());
        for (size_t i = 0; i < d.size(); ++i) out[i] = GfVec3f(d[i]);
        return true;
    }
    if (v.IsHolding<VtVec3hArray>()) {
        const VtVec3hArray& d = v.UncheckedGet<VtVec3hArray>();
        out.resize(d.size());
        for (size_t i = 0; i < d.size(); ++i) out[i] = GfVec3f(d[i]);
        return true;
    }
    return false;
}

/// Örnekleyici primvar'ının i. elemanı (Hydra türleri değişebilir: float, double, half).
bool sampleVec3(const VtValue& v, int i, GfVec3d& out) {
    if (i < 0) return false;
    const auto idx = static_cast<size_t>(i);
    if (v.IsHolding<VtVec3fArray>()) {
        const auto& a = v.UncheckedGet<VtVec3fArray>();
        if (idx >= a.size()) return false;
        out = GfVec3d(a[idx]);
        return true;
    }
    if (v.IsHolding<VtVec3dArray>()) {
        const auto& a = v.UncheckedGet<VtVec3dArray>();
        if (idx >= a.size()) return false;
        out = a[idx];
        return true;
    }
    if (v.IsHolding<VtVec3hArray>()) {
        const auto& a = v.UncheckedGet<VtVec3hArray>();
        if (idx >= a.size()) return false;
        out = GfVec3d(a[idx]);
        return true;
    }
    return false;
}

bool sampleQuat(const VtValue& v, int i, GfQuatd& out) {
    if (i < 0) return false;
    const auto idx = static_cast<size_t>(i);
    if (v.IsHolding<VtQuathArray>()) {
        const auto& a = v.UncheckedGet<VtQuathArray>();
        if (idx >= a.size()) return false;
        out = GfQuatd(a[idx]);
        return true;
    }
    if (v.IsHolding<VtQuatfArray>()) {
        const auto& a = v.UncheckedGet<VtQuatfArray>();
        if (idx >= a.size()) return false;
        out = GfQuatd(a[idx]);
        return true;
    }
    if (v.IsHolding<VtQuatdArray>()) {
        const auto& a = v.UncheckedGet<VtQuatdArray>();
        if (idx >= a.size()) return false;
        out = a[idx];
        return true;
    }
    if (v.IsHolding<VtVec4fArray>()) { // <gerçek, i, j, k>
        const auto& a = v.UncheckedGet<VtVec4fArray>();
        if (idx >= a.size()) return false;
        out = GfQuatd(a[idx][0], a[idx][1], a[idx][2], a[idx][3]);
        return true;
    }
    return false;
}

bool sampleMatrix(const VtValue& v, int i, GfMatrix4d& out) {
    if (i < 0) return false;
    const auto idx = static_cast<size_t>(i);
    if (v.IsHolding<VtMatrix4dArray>()) {
        const auto& a = v.UncheckedGet<VtMatrix4dArray>();
        if (idx >= a.size()) return false;
        out = a[idx];
        return true;
    }
    if (v.IsHolding<VtMatrix4fArray>()) {
        const auto& a = v.UncheckedGet<VtMatrix4fArray>();
        if (idx >= a.size()) return false;
        out = GfMatrix4d(a[idx]);
        return true;
    }
    return false;
}

void addWarning(HdRenderParam* p, std::string w) {
    SceneState& s = stateOf(p);
    std::lock_guard<std::mutex> lock(s.mutex);
    s.syncWarnings.push_back(std::move(w));
}

/// Değeri özniteliğin türüne çevirip yazar (Hydra float yerine double verebilir).
void setCast(const UsdAttribute& a, const VtValue& v) {
    if (!a || v.IsEmpty()) return;
    const TfType want = a.GetTypeName().GetType();
    if (v.GetType() == want) {
        a.Set(v);
        return;
    }
    VtValue c = VtValue::CastToTypeid(v, want.GetTypeid());
    if (!c.IsEmpty()) a.Set(c);
}

SdfValueTypeName sdrType(const SdrShaderNodeConstPtr& node, const TfToken& name, bool output) {
    if (!node) return {};
    const SdrShaderPropertyConstPtr p = output ? node->GetShaderOutput(name) : node->GetShaderInput(name);
    if (!p) return {};
    return p->GetTypeAsSdfType().GetSdfType();
}

} // namespace

// ─────────────────────────────── Örnekleyici ───────────────────────────────

Instancer::Instancer(HdSceneDelegate* delegate, const SdfPath& id) : HdInstancer(delegate, id) {}

void Instancer::Sync(HdSceneDelegate* delegate, HdRenderParam*, HdDirtyBits* dirtyBits) {
    _UpdateInstancer(delegate, dirtyBits);
    const SdfPath& id = GetId();
    if (*dirtyBits & HdChangeTracker::DirtyVisibility) m_visible = delegate->GetVisible(id);
    if (HdChangeTracker::IsAnyPrimvarDirty(*dirtyBits, id)) {
        for (const HdPrimvarDescriptor& pv : delegate->GetPrimvarDescriptors(id, HdInterpolationInstance)) {
            if (!HdChangeTracker::IsPrimvarDirty(*dirtyBits, id, pv.name)) continue;
            VtValue v = delegate->Get(id, pv.name);
            if (!v.IsEmpty()) m_primvars[pv.name] = v;
        }
    }
}

VtMatrix4dArray Instancer::ComputeInstanceTransforms(const SdfPath& prototypeId) {
    // hdEmbree ile aynı sıra: örnekleyici · çeviri · dönüş · ölçek · dönüşüm (satır vektörü: sağdan sola).
    if (!m_visible) return {};
    HdSceneDelegate* d = GetDelegate();
    const GfMatrix4d instXf = d->GetInstancerTransform(GetId());
    const VtIntArray indices = d->GetInstanceIndices(GetId(), prototypeId);
    VtMatrix4dArray xf(indices.size(), instXf);
    auto find = [&](const TfToken& t) -> const VtValue* {
        auto it = m_primvars.find(t);
        return it == m_primvars.end() ? nullptr : &it->second;
    };
    if (const VtValue* v = find(HdInstancerTokens->instanceTranslations)) {
        for (size_t i = 0; i < indices.size(); ++i) {
            GfVec3d t;
            if (sampleVec3(*v, indices[i], t)) xf[i] = GfMatrix4d(1.0).SetTranslate(t) * xf[i];
        }
    }
    if (const VtValue* v = find(HdInstancerTokens->instanceRotations)) {
        for (size_t i = 0; i < indices.size(); ++i) {
            GfQuatd q;
            if (sampleQuat(*v, indices[i], q)) xf[i] = GfMatrix4d(1.0).SetRotate(q) * xf[i];
        }
    }
    if (const VtValue* v = find(HdInstancerTokens->instanceScales)) {
        for (size_t i = 0; i < indices.size(); ++i) {
            GfVec3d s;
            if (sampleVec3(*v, indices[i], s)) xf[i] = GfMatrix4d(1.0).SetScale(s) * xf[i];
        }
    }
    if (const VtValue* v = find(HdInstancerTokens->instanceTransforms)) {
        for (size_t i = 0; i < indices.size(); ++i) {
            GfMatrix4d m;
            if (sampleMatrix(*v, indices[i], m)) xf[i] = m * xf[i];
        }
    }
    if (GetParentId().IsEmpty()) return xf;
    auto* parent = static_cast<Instancer*>(d->GetRenderIndex().GetInstancer(GetParentId()));
    if (!parent) return xf;
    const VtMatrix4dArray parentXf = parent->ComputeInstanceTransforms(GetId());
    VtMatrix4dArray out(parentXf.size() * xf.size());
    for (size_t i = 0; i < parentXf.size(); ++i)
        for (size_t j = 0; j < xf.size(); ++j) out[i * xf.size() + j] = xf[j] * parentXf[i];
    return out;
}

// ─────────────────────────────── Geometri ortak ───────────────────────────────

void GeometryBase::syncCommon(HdSceneDelegate* d, HdDirtyBits bits, const SdfPath& id, const SdfPath& instancerId,
                              MeshRecord& r) {
    if (r.name.empty()) r.name = id.GetName();
    if (HdChangeTracker::IsTransformDirty(bits, id)) r.world = d->GetTransform(id);
    if (HdChangeTracker::IsVisibilityDirty(bits, id)) r.visible = d->GetVisible(id);
    if (bits & HdChangeTracker::DirtyMaterialId) r.material = d->GetMaterialId(id);
    if (instancerId.IsEmpty()) {
        r.instanced = false;
        r.instances.clear();
        return;
    }
    HdInstancer::_SyncInstancerAndParents(d->GetRenderIndex(), instancerId);
    if (auto* inst = static_cast<Instancer*>(d->GetRenderIndex().GetInstancer(instancerId))) {
        r.instanced = true;
        r.instances = inst->ComputeInstanceTransforms(id);
    }
}

void GeometryBase::syncDisplayColor(HdSceneDelegate* d, const SdfPath& id, MeshRecord& r) {
    r.geom.fallback = nullptr;
    for (HdInterpolation interp : kGeomInterps) {
        for (const HdPrimvarDescriptor& pv : d->GetPrimvarDescriptors(id, interp)) {
            if (pv.name != HdTokens->displayColor) continue;
            const VtValue v = d->Get(id, pv.name);
            VtVec3fArray c;
            if (v.IsHolding<GfVec3f>()) c = VtVec3fArray(1, v.UncheckedGet<GfVec3f>());
            else toVec3f(v, c);
            if (!c.empty() && (interp == HdInterpolationConstant || c.size() == 1))
                r.geom.fallback = usdconv::displayColorMaterial(c[0]);
            return;
        }
    }
}

void GeometryBase::store(HdRenderParam* p, const SdfPath& id, const MeshRecord& rec) {
    SceneState& s = stateOf(p);
    std::lock_guard<std::mutex> lock(s.mutex);
    MeshRecord& r = s.meshes[id];
    std::vector<ImportedMesh> parts = std::move(r.parts);
    std::string key = std::move(r.partsKey);
    r = rec;
    r.parts = std::move(parts);
    r.partsKey = std::move(key);
    s.touch();
}

void GeometryBase::remove(HdRenderParam* p, const SdfPath& id) {
    SceneState& s = stateOf(p);
    std::lock_guard<std::mutex> lock(s.mutex);
    s.meshes.erase(id);
    s.touch();
}

// ─────────────────────────────── Mesh ───────────────────────────────

HdDirtyBits Mesh::GetInitialDirtyBitsMask() const {
    return HdChangeTracker::Clean | HdChangeTracker::InitRepr | HdChangeTracker::DirtyPoints |
           HdChangeTracker::DirtyTopology | HdChangeTracker::DirtyTransform | HdChangeTracker::DirtyVisibility |
           HdChangeTracker::DirtyPrimvar | HdChangeTracker::DirtyNormals | HdChangeTracker::DirtyInstancer |
           HdChangeTracker::DirtyInstanceIndex | HdChangeTracker::DirtyMaterialId | HdChangeTracker::DirtySubdivTags |
           HdChangeTracker::DirtyDisplayStyle | HdChangeTracker::DirtyDoubleSided;
}

void Mesh::Sync(HdSceneDelegate* d, HdRenderParam* p, HdDirtyBits* bits, const TfToken&) {
    const SdfPath& id = GetId();
    SceneState& s = stateOf(p);
    MeshRecord& r = m_rec;
    bool geom = false;
    if (HdChangeTracker::IsPrimvarDirty(*bits, id, HdTokens->points)) {
        if (!toVec3f(GetPoints(d), r.geom.points)) r.geom.points = {};
        geom = true;
    }
    if (HdChangeTracker::IsTopologyDirty(*bits, id)) {
        const HdMeshTopology topo = GetMeshTopology(d);
        r.geom.counts = topo.GetFaceVertexCounts();
        r.geom.indices = topo.GetFaceVertexIndices();
        r.geom.holes = topo.GetHoleIndices();
        r.geom.leftHanded = topo.GetOrientation() == HdTokens->leftHanded;
        r.geom.subdiv = !topo.GetScheme().IsEmpty() && topo.GetScheme() != PxOsdOpenSubdivTokens->none;
        r.subsets.clear();
        for (const HdGeomSubset& gs : topo.GetGeomSubsets()) {
            if (gs.type != HdGeomSubset::TypeFaceSet) continue;
            r.subsets.push_back({gs.id.GetName(), gs.materialId, std::vector<int>(gs.indices.begin(), gs.indices.end())});
        }
        geom = true;
    }
    if (HdChangeTracker::IsAnyPrimvarDirty(*bits, id)) {
        m_normals = {};
        r.uvSets.clear();
        for (HdInterpolation interp : kGeomInterps) {
            for (const HdPrimvarDescriptor& pv : GetPrimvarDescriptors(d, interp)) {
                if (pv.name == HdTokens->points || pv.name == HdTokens->displayColor) continue;
                const VtValue v = GetPrimvar(d, pv.name);
                if (pv.name == HdTokens->normals) {
                    if (toVec3f(v, m_normals.values)) m_normals.interp = interpToken(interp);
                    continue;
                }
                usdconv::PrimvarData<GfVec2f> uv;
                if (toVec2f(v, uv.values)) {
                    uv.interp = interpToken(interp);
                    r.uvSets[pv.name.GetString()] = std::move(uv);
                }
            }
        }
        syncDisplayColor(d, id, r);
        geom = true;
    }
    // İçe aktarıcı gibi: alt bölmeli yüzeyde yazılmış normaller değil kafesin yumuşak normalleri.
    r.geom.normals = r.geom.subdiv ? usdconv::PrimvarData<GfVec3f>{} : m_normals;
    _UpdateInstancer(d, bits);
    syncCommon(d, *bits, id, GetInstancerId(), r);
    if (geom) r.version = s.nextVersion();
    store(p, id, r);
    *bits &= ~HdChangeTracker::AllSceneDirtyBits;
}

void Mesh::Finalize(HdRenderParam* p) { remove(p, GetId()); }

// ─────────────────────────────── Örtük yüzeyler ───────────────────────────────

const TfTokenVector& Shape::types() {
    static const TfTokenVector t = {HdPrimTypeTokens->sphere, HdPrimTypeTokens->cube,    HdPrimTypeTokens->cylinder,
                                    HdPrimTypeTokens->cone,   HdPrimTypeTokens->capsule, HdPrimTypeTokens->plane};
    return t;
}

const TfTokenVector& Shape::GetBuiltinPrimvarNames() const {
    static const TfTokenVector none;
    return none;
}

HdDirtyBits Shape::GetInitialDirtyBitsMask() const {
    return HdChangeTracker::Clean | HdChangeTracker::InitRepr | HdChangeTracker::DirtyPoints |
           HdChangeTracker::DirtyTopology | HdChangeTracker::DirtyTransform | HdChangeTracker::DirtyVisibility |
           HdChangeTracker::DirtyPrimvar | HdChangeTracker::DirtyInstancer | HdChangeTracker::DirtyInstanceIndex |
           HdChangeTracker::DirtyMaterialId | HdChangeTracker::DirtyDoubleSided;
}

void Shape::Sync(HdSceneDelegate* d, HdRenderParam* p, HdDirtyBits* bits, const TfToken&) {
    const SdfPath& id = GetId();
    SceneState& s = stateOf(p);
    MeshRecord& r = m_rec;
    // Parametreler sahne dizininden (eski temsilci API'si düzlemi okumaz).
    std::map<TfToken, VtValue> params;
    const HdSceneIndexPrim prim = d->GetRenderIndex().GetTerminalSceneIndex()->GetPrim(id);
    auto put = [&](const char* name, const auto& ds) {
        if (ds) params[TfToken(name)] = VtValue(ds->GetTypedValue(0.0f));
    };
    if (m_type == HdPrimTypeTokens->sphere) {
        const HdSphereSchema sc = HdSphereSchema::GetFromParent(prim.dataSource);
        put("radius", sc.GetRadius());
    } else if (m_type == HdPrimTypeTokens->cube) {
        const HdCubeSchema sc = HdCubeSchema::GetFromParent(prim.dataSource);
        put("size", sc.GetSize());
    } else if (m_type == HdPrimTypeTokens->cylinder) {
        const HdCylinderSchema sc = HdCylinderSchema::GetFromParent(prim.dataSource);
        put("height", sc.GetHeight());
        put("radius", sc.GetRadius());
        put("axis", sc.GetAxis());
    } else if (m_type == HdPrimTypeTokens->cone) {
        const HdConeSchema sc = HdConeSchema::GetFromParent(prim.dataSource);
        put("height", sc.GetHeight());
        put("radius", sc.GetRadius());
        put("axis", sc.GetAxis());
    } else if (m_type == HdPrimTypeTokens->capsule) {
        const HdCapsuleSchema sc = HdCapsuleSchema::GetFromParent(prim.dataSource);
        put("height", sc.GetHeight());
        put("radius", sc.GetRadius());
        put("axis", sc.GetAxis());
    } else if (m_type == HdPrimTypeTokens->plane) {
        const HdPlaneSchema sc = HdPlaneSchema::GetFromParent(prim.dataSource);
        put("width", sc.GetWidth());
        put("length", sc.GetLength());
        put("axis", sc.GetAxis());
    }
    const bool changed = r.shapeType != m_type || r.shapeParams != params;
    r.shapeType = m_type;
    r.shapeParams = std::move(params);
    if (HdChangeTracker::IsAnyPrimvarDirty(*bits, id)) syncDisplayColor(d, id, r);
    _UpdateInstancer(d, bits);
    syncCommon(d, *bits, id, GetInstancerId(), r);
    if (changed || HdChangeTracker::IsAnyPrimvarDirty(*bits, id)) r.version = s.nextVersion();
    store(p, id, r);
    *bits &= ~HdChangeTracker::AllSceneDirtyBits;
}

void Shape::Finalize(HdRenderParam* p) { remove(p, GetId()); }

// ─────────────────────────────── Hacimler ───────────────────────────────

const TfTokenVector& Volume::GetBuiltinPrimvarNames() const {
    static const TfTokenVector none;
    return none;
}

HdDirtyBits Volume::GetInitialDirtyBitsMask() const {
    return HdChangeTracker::Clean | HdChangeTracker::InitRepr | HdChangeTracker::DirtyTransform |
           HdChangeTracker::DirtyVisibility | HdChangeTracker::DirtyVolumeField | HdChangeTracker::DirtyMaterialId |
           HdChangeTracker::DirtyPrimvar;
}

void Volume::Sync(HdSceneDelegate* d, HdRenderParam* p, HdDirtyBits* bits, const TfToken&) {
    const SdfPath& id = GetId();
    VolumeRecord r;
    r.name = id.GetName();
    r.world = d->GetTransform(id);
    r.visible = d->GetVisible(id);
    for (const HdVolumeFieldDescriptor& f : d->GetVolumeFieldDescriptors(id)) {
        if (f.fieldPrimType != _tokens->openvdbAsset) {
            addWarning(p, r.name + ": " + f.fieldName.GetString() + " alanı OpenVDB değil (" +
                              f.fieldPrimType.GetString() + "), atlandı");
            continue;
        }
        r.fields.emplace_back(f.fieldName.GetString(), f.fieldId);
    }
    SceneState& s = stateOf(p);
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.volumes[id] = std::move(r);
        s.touch();
    }
    *bits &= ~HdChangeTracker::AllSceneDirtyBits;
}

void Volume::Finalize(HdRenderParam* p) {
    SceneState& s = stateOf(p);
    std::lock_guard<std::mutex> lock(s.mutex);
    s.volumes.erase(GetId());
    s.touch();
}

void Field::Sync(HdSceneDelegate* d, HdRenderParam* p, HdDirtyBits* bits) {
    const SdfPath& id = GetId();
    FieldRecord r;
    const VtValue fp = d->Get(id, _tokens->filePath);
    if (fp.IsHolding<SdfAssetPath>()) {
        const SdfAssetPath& a = fp.UncheckedGet<SdfAssetPath>();
        std::string file = a.GetResolvedPath().empty() ? a.GetAssetPath() : a.GetResolvedPath();
        if (!file.empty() && ArIsPackageRelativePath(file)) file = usdconv::localAssetFile(file, ".vdb");
        std::error_code ec;
        if (file.empty() || !std::filesystem::exists(pathFromUtf8(file), ec))
            addWarning(p, id.GetName() + ": .vdb dosyası bulunamadı (" + a.GetAssetPath() + ")");
        else r.filePath = file;
    }
    const VtValue fn = d->Get(id, _tokens->fieldName);
    if (fn.IsHolding<TfToken>()) r.fieldName = fn.UncheckedGet<TfToken>().GetString();
    else if (fn.IsHolding<std::string>()) r.fieldName = fn.UncheckedGet<std::string>();
    SceneState& s = stateOf(p);
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.fields[id] = std::move(r);
        s.touch();
    }
    *bits = Clean;
}

void Field::Finalize(HdRenderParam* p) {
    SceneState& s = stateOf(p);
    std::lock_guard<std::mutex> lock(s.mutex);
    s.fields.erase(GetId());
    s.touch();
}

// ─────────────────────────────── Malzemeler ───────────────────────────────

namespace {

/// Hydra'nın düz ağı → bellek içi sahnede aynı yollarda UsdShade gölgelendiricileri. Ağ çizgeleri
/// Hydra'da düzleştirilmiştir (NodeGraph sınırları ve arayüz girişleri çözülmüş).
UsdShadeMaterial rehydrate(const UsdStageRefPtr& stage, const SdfPath& matPath, const HdMaterialNetwork2& net) {
    UsdShadeMaterial mat = UsdShadeMaterial::Define(stage, matPath);
    SdrRegistry& sdr = SdrRegistry::GetInstance();
    // Sahne indeksi düğüm adlarını malzemeye göreli verir ("Surface"): malzeme yoluna bağlanır.
    auto absolute = [&](const SdfPath& p) { return p.IsAbsolutePath() ? p : p.MakeAbsolutePath(matPath); };
    std::map<SdfPath, std::pair<UsdShadeShader, SdrShaderNodeConstPtr>> shaders;
    for (const auto& [path, node] : net.nodes) {
        if (absolute(path) == matPath || !path.IsPrimPath()) continue;
        UsdShadeShader sh = UsdShadeShader::Define(stage, absolute(path));
        if (!sh) continue;
        sh.SetShaderId(node.nodeTypeId);
        shaders[path] = {sh, sdr.GetShaderNodeByIdentifier(node.nodeTypeId)};
    }
    static const std::string kColorSpace = "colorSpace:", kTypeName = "typeName:";
    for (const auto& [path, node] : net.nodes) {
        auto it = shaders.find(path);
        if (it == shaders.end()) continue;
        UsdShadeShader sh = it->second.first;
        const SdrShaderNodeConstPtr& def = it->second.second;
        const bool uvTexture = node.nodeTypeId == _tokens->UsdUVTexture;
        for (const auto& [name, value] : node.parameters) {
            const std::string& n = name.GetString();
            if (TfStringStartsWith(n, kColorSpace) || TfStringStartsWith(n, kTypeName) || value.IsEmpty()) continue;
            SdfValueTypeName type;
            auto tn = node.parameters.find(TfToken(kTypeName + n));
            if (tn != node.parameters.end() && tn->second.IsHolding<TfToken>())
                type = SdfSchema::GetInstance().FindType(tn->second.UncheckedGet<TfToken>());
            if (!type) type = sdrType(def, name, false);
            if (!type || type.GetType() != value.GetType()) {
                // Rol (color3f) korunarak yalnız C++ türü tutmuyorsa değerin kendi türü.
                const SdfValueTypeName own = SdfGetValueTypeNameForValue(value);
                if (!type || own.GetType() != type.GetType()) type = own;
            }
            if (!type) continue;
            UsdShadeInput in = sh.CreateInput(name, type);
            VtValue v = value;
            if (v.IsHolding<SdfAssetPath>()) {
                // Bellek içi katmanın göreli yolu çözemeyeceği için çözülmüş yol yazılır.
                const SdfAssetPath& a = v.UncheckedGet<SdfAssetPath>();
                v = VtValue(SdfAssetPath(a.GetResolvedPath().empty() ? a.GetAssetPath() : a.GetResolvedPath()));
            }
            in.Set(v);
            auto cs = node.parameters.find(TfToken(kColorSpace + n));
            if (cs == node.parameters.end() || !cs->second.IsHolding<TfToken>()) continue;
            const TfToken space = cs->second.UncheckedGet<TfToken>();
            if (space.IsEmpty()) continue;
            // UsdImaging, UsdUVTexture'ın sourceColorSpace girişini file'ın renk uzayına taşır: geri al.
            if (uvTexture && name == TfToken("file") &&
                (space == TfToken("auto") || space == TfToken("raw") || space == TfToken("sRGB")))
                sh.CreateInput(_tokens->sourceColorSpace, SdfValueTypeNames->Token).Set(space);
            else
                in.GetAttr().SetColorSpace(space);
        }
        for (const auto& [name, conns] : node.inputConnections) {
            if (conns.empty()) continue;
            const HdMaterialConnection2& c = conns.front();
            auto up = shaders.find(c.upstreamNode);
            if (up == shaders.end()) continue;
            SdfValueTypeName inType = sdrType(def, name, false);
            SdfValueTypeName outType = sdrType(up->second.second, c.upstreamOutputName, true);
            if (!inType) inType = outType ? outType : SdfValueTypeNames->Token;
            if (!outType) outType = inType;
            UsdShadeOutput out = up->second.first.CreateOutput(c.upstreamOutputName, outType);
            sh.CreateInput(name, inType).ConnectToSource(out);
        }
    }
    for (const auto& [terminal, c] : net.terminals) {
        auto up = shaders.find(c.upstreamNode);
        if (up == shaders.end()) continue;
        // Sahne indeksi uç bağlantılarında çıkış adı boş gelebilir: düğüm tanımının ilk çıkışı.
        TfToken outName = c.upstreamOutputName;
        if (outName.IsEmpty() && up->second.second && !up->second.second->GetShaderOutputNames().empty())
            outName = up->second.second->GetShaderOutputNames().front();
        if (outName.IsEmpty()) outName = TfToken("out");
        // MaterialX düğüm tanımları (ND_*) mtlx bağlamına, diğerleri (UsdPreviewSurface) evrensel bağlama.
        TfToken shaderId;
        up->second.first.GetShaderId(&shaderId);
        const TfToken ctx =
            TfStringStartsWith(shaderId.GetString(), "ND_") ? _tokens->mtlx : UsdShadeTokens->universalRenderContext;
        UsdShadeOutput src = up->second.first.CreateOutput(outName, SdfValueTypeNames->Token);
        if (terminal == HdMaterialTerminalTokens->surface) mat.CreateSurfaceOutput(ctx).ConnectToSource(src);
        else if (terminal == HdMaterialTerminalTokens->displacement) mat.CreateDisplacementOutput(ctx).ConnectToSource(src);
        else if (terminal == HdMaterialTerminalTokens->volume) mat.CreateVolumeOutput(ctx).ConnectToSource(src);
    }
    return mat;
}

} // namespace

void MaterialPrim::Sync(HdSceneDelegate* d, HdRenderParam* p, HdDirtyBits* bits) {
    const SdfPath& id = GetId();
    SceneState& s = stateOf(p);
    MaterialRecord rec;
    const VtValue res = d->GetMaterialResource(id);
    if (res.IsHolding<HdMaterialNetworkMap>()) {
        const HdMaterialNetwork2 net = HdConvertToHdMaterialNetwork2(res.UncheckedGet<HdMaterialNetworkMap>());
        UsdStageRefPtr stage = UsdStage::CreateInMemory();
        const UsdShadeMaterial mat = rehydrate(stage, id, net);
        std::lock_guard<std::mutex> conv(s.converterMutex);
        rec.converted = s.converter.material(mat);
    }
    rec.version = s.nextVersion();
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.materials[id] = std::move(rec);
        s.touch();
    }
    *bits = Clean;
}

void MaterialPrim::Finalize(HdRenderParam* p) {
    SceneState& s = stateOf(p);
    std::lock_guard<std::mutex> lock(s.mutex);
    s.materials.erase(GetId());
    s.touch();
}

// ─────────────────────────────── Işıklar ───────────────────────────────

const TfTokenVector& Light::types() {
    static const TfTokenVector t = {HdPrimTypeTokens->rectLight,     HdPrimTypeTokens->diskLight,
                                    HdPrimTypeTokens->sphereLight,   HdPrimTypeTokens->cylinderLight,
                                    HdPrimTypeTokens->distantLight,  HdPrimTypeTokens->domeLight};
    return t;
}

void Light::Sync(HdSceneDelegate* d, HdRenderParam* p, HdDirtyBits* bits) {
    const SdfPath& id = GetId();
    SceneState& s = stateOf(p);
    LightRecord rec;
    if (d->GetVisible(id)) {
        // UsdLux şemasının girişleri: Hydra adları "inputs:" öneksizdir (treatAsPoint, poleAxis hariç).
        static const TfToken keys[] = {
            HdLightTokens->intensity, HdLightTokens->exposure, HdLightTokens->color, HdLightTokens->normalize,
            HdLightTokens->enableColorTemperature, HdLightTokens->colorTemperature, HdLightTokens->diffuse,
            HdLightTokens->specular, HdLightTokens->width, HdLightTokens->height, HdLightTokens->radius,
            HdLightTokens->length, HdLightTokens->angle, HdLightTokens->textureFile, HdLightTokens->textureFormat,
            TfToken("treatAsPoint"), TfToken("treatAsLine"), TfToken("poleAxis")};
        static const TfToken shaping[] = {HdLightTokens->shapingConeAngle, HdLightTokens->shapingConeSoftness,
                                          HdLightTokens->shapingFocus, HdLightTokens->shapingFocusTint};
        TfToken usdType;
        if (m_type == HdPrimTypeTokens->rectLight) usdType = TfToken("RectLight");
        else if (m_type == HdPrimTypeTokens->diskLight) usdType = TfToken("DiskLight");
        else if (m_type == HdPrimTypeTokens->sphereLight) usdType = TfToken("SphereLight");
        else if (m_type == HdPrimTypeTokens->cylinderLight) usdType = TfToken("CylinderLight");
        else if (m_type == HdPrimTypeTokens->distantLight) usdType = TfToken("DistantLight");
        else if (m_type == HdPrimTypeTokens->domeLight) {
            const VtValue pole = d->GetLightParamValue(id, TfToken("poleAxis"));
            usdType = pole.IsEmpty() ? TfToken("DomeLight") : TfToken("DomeLight_1");
        }
        UsdStageRefPtr stage = UsdStage::CreateInMemory();
        UsdPrim prim = stage->DefinePrim(SdfPath::AbsoluteRootPath().AppendChild(id.GetNameToken()), usdType);
        UsdGeomXformable(prim).AddTransformOp().Set(d->GetTransform(id));
        auto set = [&](const TfToken& key) {
            const VtValue v = d->GetLightParamValue(id, key);
            if (v.IsEmpty()) return false;
            UsdAttribute a = prim.GetAttribute(TfToken("inputs:" + key.GetString()));
            if (!a) a = prim.GetAttribute(key);
            if (!a) return false;
            if (v.IsHolding<SdfAssetPath>()) {
                const SdfAssetPath& ap = v.UncheckedGet<SdfAssetPath>();
                a.Set(SdfAssetPath(ap.GetResolvedPath().empty() ? ap.GetAssetPath() : ap.GetResolvedPath()));
            } else {
                setCast(a, v);
            }
            return true;
        };
        for (const TfToken& k : keys) set(k);
        bool hasShaping = false;
        for (const TfToken& k : shaping) hasShaping |= !d->GetLightParamValue(id, k).IsEmpty();
        if (hasShaping) {
            UsdLuxShapingAPI::Apply(prim);
            for (const TfToken& k : shaping) set(k);
        }
        std::vector<ImportedLight> lights;
        std::vector<ImportedEnvironment> envs;
        {
            std::lock_guard<std::mutex> conv(s.converterMutex);
            s.converter.light(prim, lights, envs);
        }
        ImportExtras ex = importExtrasFromWorld(lights, envs);
        rec.lights = std::move(ex.lights);
        rec.environment = std::move(ex.environment);
    }
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        s.lights[id] = std::move(rec);
        s.touch();
    }
    *bits = Clean;
}

void Light::Finalize(HdRenderParam* p) {
    SceneState& s = stateOf(p);
    std::lock_guard<std::mutex> lock(s.mutex);
    s.lights.erase(GetId());
    s.touch();
}

// ─────────────────────────────── Render tamponu ───────────────────────────────

bool RenderBuffer::Allocate(const GfVec3i& dims, HdFormat format, bool) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (dims[2] != 1 || dims[0] <= 0 || dims[1] <= 0) return false;
    const HdFormat comp = HdGetComponentFormat(format);
    if (comp != HdFormatFloat32 && comp != HdFormatFloat16 && comp != HdFormatUNorm8) return false;
    m_width = static_cast<unsigned>(dims[0]);
    m_height = static_cast<unsigned>(dims[1]);
    m_format = format;
    m_data.assign(static_cast<size_t>(m_width) * m_height * HdDataSizeOfFormat(format), 0);
    m_converged.store(false);
    return true;
}

void RenderBuffer::_Deallocate() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_width = m_height = 0;
    m_format = HdFormatInvalid;
    m_data.clear();
    m_converged.store(false);
}

void* RenderBuffer::Map() {
    m_mutex.lock();
    m_mappers.fetch_add(1);
    return m_data.data();
}

void RenderBuffer::Unmap() {
    m_mappers.fetch_sub(1);
    m_mutex.unlock();
}

namespace {

void writePixel(HdFormat format, uint8_t* dst, const float* rgba) {
    const HdFormat comp = HdGetComponentFormat(format);
    const size_t n = HdGetComponentCount(format);
    for (size_t c = 0; c < n; ++c) {
        const float v = rgba[std::min<size_t>(c, 3)];
        if (comp == HdFormatFloat32) reinterpret_cast<float*>(dst)[c] = v;
        else if (comp == HdFormatFloat16) reinterpret_cast<GfHalf*>(dst)[c] = GfHalf(v);
        else dst[c] = static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
}

} // namespace

void RenderBuffer::write(const Image& img, int x0, int y0, bool converged) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_data.empty()) return;
    const size_t px = HdDataSizeOfFormat(m_format);
    const int W = static_cast<int>(m_width), H = static_cast<int>(m_height);
    for (int y = 0; y < img.height(); ++y) {
        const int by = y0 + y; // y aşağı
        if (by < 0 || by >= H) continue;
        uint8_t* row = m_data.data() + static_cast<size_t>(H - 1 - by) * m_width * px; // tamponda satır 0 altta
        for (int x = 0; x < img.width(); ++x) {
            const int bx = x0 + x;
            if (bx < 0 || bx >= W) continue;
            const Color3f c = img.getPixel(x, y);
            const float rgba[4] = {c.r, c.g, c.b, 1.0f};
            writePixel(m_format, row + static_cast<size_t>(bx) * px, rgba);
        }
    }
    m_converged.store(converged);
}

void RenderBuffer::clear(const VtValue& value) {
    float rgba[4] = {0, 0, 0, 0};
    if (value.IsHolding<GfVec4f>()) {
        const GfVec4f v = value.UncheckedGet<GfVec4f>();
        std::memcpy(rgba, v.data(), sizeof(rgba));
    } else if (value.IsHolding<GfVec3f>()) {
        const GfVec3f v = value.UncheckedGet<GfVec3f>();
        rgba[0] = v[0], rgba[1] = v[1], rgba[2] = v[2], rgba[3] = 1.0f;
    } else if (value.IsHolding<float>()) {
        rgba[0] = rgba[1] = rgba[2] = rgba[3] = value.UncheckedGet<float>();
    }
    std::lock_guard<std::mutex> lock(m_mutex);
    const size_t px = HdDataSizeOfFormat(m_format);
    for (size_t i = 0; px > 0 && i + px <= m_data.size(); i += px) writePixel(m_format, m_data.data() + i, rgba);
    m_converged.store(false);
}

} // namespace photon::hydra
