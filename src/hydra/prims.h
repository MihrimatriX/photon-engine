// prims.h — hdPhoton'un Hydra prim'leri: Sync() sahne temsilcisinden okur ve SceneState'e kaydeder.
//
// Mesh ve örtük yüzeyler (küre, küp, silindir, koni, kapsül, düzlem) içe aktarıcının üçgenleyicisinden
// geçer (örtük yüzeyler aynı 128 dilimle; Hydra'nın kaba toMesh'i kullanılmaz). Malzeme ve ışıklar
// Hydra'nın düz parametrelerinden bellek içi bir UsdShade/UsdLux prim'ine geri yazılır ve içe
// aktarıcının çeviricisine verilir: tek bir eşleme kuralı kalır.
#pragma once

#include "hydra/scene_state.h"

#include <pxr/pxr.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/tf/hashmap.h>
#include <pxr/imaging/hd/field.h>
#include <pxr/imaging/hd/instancer.h>
#include <pxr/imaging/hd/light.h>
#include <pxr/imaging/hd/material.h>
#include <pxr/imaging/hd/mesh.h>
#include <pxr/imaging/hd/renderBuffer.h>
#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/rprim.h>
#include <pxr/imaging/hd/volume.h>

#include <atomic>
#include <mutex>
#include <vector>

namespace photon {
class Image;
}

namespace photon::hydra {

/// Prim'lerin ortak durumu (HdRenderParam): kayıtlar.
class RenderParam final : public pxr::HdRenderParam {
public:
    explicit RenderParam(SceneState& s) : state(s) {}
    SceneState& state;
};

inline SceneState& stateOf(pxr::HdRenderParam* p) { return static_cast<RenderParam*>(p)->state; }

/// Örnekleyici (PointInstancer ve yerel örnekler): örnek dönüşümleri, iç içe örnekleyicilerle.
class Instancer final : public pxr::HdInstancer {
public:
    Instancer(pxr::HdSceneDelegate* delegate, const pxr::SdfPath& id);
    void Sync(pxr::HdSceneDelegate* delegate, pxr::HdRenderParam* renderParam, pxr::HdDirtyBits* dirtyBits) override;
    /// @p prototypeId'nin örnek dönüşümleri (satır vektörü; prototipin kendi dönüşümünden sonra uygulanır).
    pxr::VtMatrix4dArray ComputeInstanceTransforms(const pxr::SdfPath& prototypeId);

private:
    pxr::TfHashMap<pxr::TfToken, pxr::VtValue, pxr::TfToken::HashFunctor> m_primvars;
    bool m_visible = true;
};

/// Mesh ve örtük yüzeylerin ortak Sync'i: dönüşüm, görünürlük, malzeme, displayColor, örnekler.
class GeometryBase {
protected:
    /// Dönüşüm, görünürlük, malzeme ve örnek dönüşümlerini @p rec'e yazar (örnekleyici güncellendikten sonra).
    static void syncCommon(pxr::HdSceneDelegate* delegate, pxr::HdDirtyBits bits, const pxr::SdfPath& id,
                           const pxr::SdfPath& instancerId, MeshRecord& rec);
    /// displayColor (sabit ya da tek değer) → içe aktarıcının yedek malzemesi.
    static void syncDisplayColor(pxr::HdSceneDelegate* delegate, const pxr::SdfPath& id, MeshRecord& rec);
    /// Kaydı paylaşılan duruma yazar; üçgen önbelleği korunur.
    static void store(pxr::HdRenderParam* param, const pxr::SdfPath& id, const MeshRecord& rec);
    static void remove(pxr::HdRenderParam* param, const pxr::SdfPath& id);
};

class Mesh final : public pxr::HdMesh, GeometryBase {
public:
    explicit Mesh(const pxr::SdfPath& id) : pxr::HdMesh(id) {}
    pxr::HdDirtyBits GetInitialDirtyBitsMask() const override;
    void Sync(pxr::HdSceneDelegate* delegate, pxr::HdRenderParam* renderParam, pxr::HdDirtyBits* dirtyBits,
              const pxr::TfToken& reprToken) override;
    void Finalize(pxr::HdRenderParam* renderParam) override;

protected:
    pxr::HdDirtyBits _PropagateDirtyBits(pxr::HdDirtyBits bits) const override { return bits; }
    void _InitRepr(const pxr::TfToken&, pxr::HdDirtyBits*) override {}

private:
    MeshRecord m_rec;
    usdconv::PrimvarData<pxr::GfVec3f> m_normals; ///< alt bölmeli mesh'te kullanılmaz (içe aktarıcı gibi)
};

/// Örtük yüzey (UsdGeom Sphere, Cube, Cylinder, Cone, Capsule, Plane).
class Shape final : public pxr::HdRprim, GeometryBase {
public:
    Shape(const pxr::TfToken& type, const pxr::SdfPath& id) : pxr::HdRprim(id), m_type(type) {}
    pxr::HdDirtyBits GetInitialDirtyBitsMask() const override;
    void Sync(pxr::HdSceneDelegate* delegate, pxr::HdRenderParam* renderParam, pxr::HdDirtyBits* dirtyBits,
              const pxr::TfToken& reprToken) override;
    void Finalize(pxr::HdRenderParam* renderParam) override;
    const pxr::TfTokenVector& GetBuiltinPrimvarNames() const override;

    static const pxr::TfTokenVector& types();

protected:
    pxr::HdDirtyBits _PropagateDirtyBits(pxr::HdDirtyBits bits) const override { return bits; }
    void _InitRepr(const pxr::TfToken&, pxr::HdDirtyBits*) override {}

private:
    pxr::TfToken m_type;
    MeshRecord m_rec;
};

/// UsdVolVolume: alan adları → alan bprim'leri.
class Volume final : public pxr::HdVolume {
public:
    explicit Volume(const pxr::SdfPath& id) : pxr::HdVolume(id) {}
    pxr::HdDirtyBits GetInitialDirtyBitsMask() const override;
    void Sync(pxr::HdSceneDelegate* delegate, pxr::HdRenderParam* renderParam, pxr::HdDirtyBits* dirtyBits,
              const pxr::TfToken& reprToken) override;
    void Finalize(pxr::HdRenderParam* renderParam) override;
    const pxr::TfTokenVector& GetBuiltinPrimvarNames() const override;

protected:
    pxr::HdDirtyBits _PropagateDirtyBits(pxr::HdDirtyBits bits) const override { return bits; }
    void _InitRepr(const pxr::TfToken&, pxr::HdDirtyBits*) override {}
};

/// OpenVDBAsset alanı.
class Field final : public pxr::HdField {
public:
    explicit Field(const pxr::SdfPath& id) : pxr::HdField(id) {}
    void Sync(pxr::HdSceneDelegate* delegate, pxr::HdRenderParam* renderParam, pxr::HdDirtyBits* dirtyBits) override;
    pxr::HdDirtyBits GetInitialDirtyBitsMask() const override { return AllDirty; }
    void Finalize(pxr::HdRenderParam* renderParam) override;
};

/// Malzeme ağı (mtlx ya da evrensel bağlam) → bellek içi UsdShade → içe aktarıcının çeviricisi.
class MaterialPrim final : public pxr::HdMaterial {
public:
    explicit MaterialPrim(const pxr::SdfPath& id) : pxr::HdMaterial(id) {}
    void Sync(pxr::HdSceneDelegate* delegate, pxr::HdRenderParam* renderParam, pxr::HdDirtyBits* dirtyBits) override;
    pxr::HdDirtyBits GetInitialDirtyBitsMask() const override { return AllDirty; }
    void Finalize(pxr::HdRenderParam* renderParam) override;
};

/// UsdLux ışığı (Rect, Disk, Sphere, Cylinder, Distant, Dome).
class Light final : public pxr::HdLight {
public:
    Light(const pxr::TfToken& type, const pxr::SdfPath& id) : pxr::HdLight(id), m_type(type) {}
    void Sync(pxr::HdSceneDelegate* delegate, pxr::HdRenderParam* renderParam, pxr::HdDirtyBits* dirtyBits) override;
    pxr::HdDirtyBits GetInitialDirtyBitsMask() const override { return AllDirty; }
    void Finalize(pxr::HdRenderParam* renderParam) override;

    static const pxr::TfTokenVector& types();

private:
    pxr::TfToken m_type;
};

/// Render tamponu (renk AOV'si). Render iş parçacığı write() ile yazar; satır 0 alttadır (Hydra kuralı).
class RenderBuffer final : public pxr::HdRenderBuffer {
public:
    explicit RenderBuffer(const pxr::SdfPath& id) : pxr::HdRenderBuffer(id) {}
    bool Allocate(const pxr::GfVec3i& dimensions, pxr::HdFormat format, bool multiSampled) override;
    unsigned int GetWidth() const override { return m_width; }
    unsigned int GetHeight() const override { return m_height; }
    unsigned int GetDepth() const override { return 1; }
    pxr::HdFormat GetFormat() const override { return m_format; }
    bool IsMultiSampled() const override { return false; }
    void* Map() override;
    void Unmap() override;
    bool IsMapped() const override { return m_mappers.load() > 0; }
    bool IsConverged() const override { return m_converged.load(); }
    void Resolve() override {}

    /// Görüntüyü (satır 0 üstte) veri penceresinin sol üst köşesine (@p x0, @p y0; y aşağı) yazar;
    /// tamponun dışında kalan pikseller atlanır.
    void write(const Image& img, int x0, int y0, bool converged);
    /// Temizleme değeri (render başlarken).
    void clear(const pxr::VtValue& value);
    void setConverged(bool c) { m_converged.store(c); }

private:
    void _Deallocate() override;

    std::mutex m_mutex;
    unsigned int m_width = 0, m_height = 0;
    pxr::HdFormat m_format = pxr::HdFormatInvalid;
    std::vector<uint8_t> m_data;
    std::atomic<int> m_mappers{0};
    std::atomic<bool> m_converged{false};
};

} // namespace photon::hydra
