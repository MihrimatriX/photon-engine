// usd_convert.h — İçe aktarıcının (usd_loader.cpp) UsdShade, UsdLux ve mesh çeviricileri, sahne
// dosyası dışından gelen veriler için: Hydra render delegesi (src/hydra) aynı kuralları kullanır,
// böylece bir sahne içe aktarıldığında da Hydra'dan geldiğinde de aynı malzeme, ışık ve üçgenleri verir.
//
// Yalnız PHOTON_HAS_USD derlemesinde vardır ve pxr başlıklarını içerir (usd_loader.h'nin aksine).
// Uzay: ışıklar sahnenin dünya uzayında döner, birim metre ve Y yukarı sayılır (Hydra'nın kuralı;
// içe aktarıcı kendi birim/eksen düzeltmesini ayrıca uygular).
#pragma once

#include "io/imported_model.h"
#include "io/mtlx_graph.h"

#include <pxr/pxr.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdShade/material.h>

#include <memory>
#include <string>
#include <vector>

namespace photon::usdconv {

/// Çevrilmiş malzeme: motor malzemesi, dokuların okuduğu UV değişkeni (primvar) ve dokuların UV
/// dönüşümü (mesh UV'lerine üçgenleme sırasında uygulanır).
struct ConvertedMaterial {
    std::shared_ptr<Material> material; ///< nullptr: gölgelendirici tanınmadı (çağıran varsayılanı verir)
    std::string primvar = "st";
    Affine2 uv;
    std::string name;
};

/// Düzleştirilmiş (indeksleri açılmış) bir primvar ve kapsamı (UsdGeomTokens: vertex, varying,
/// faceVarying, uniform, constant).
template <typename T>
struct PrimvarData {
    pxr::VtArray<T> values;
    pxr::TfToken interp;
    bool valid() const { return !values.empty(); }
    /// Köşenin değeri: kapsamına göre nokta, yüz-köşe, yüz ya da sabit indeksi.
    const T* at(size_t point, size_t corner, size_t face) const {
        if (values.empty()) return nullptr;
        size_t i = point;
        if (interp == pxr::UsdGeomTokens->faceVarying) i = corner;
        else if (interp == pxr::UsdGeomTokens->uniform) i = face;
        else if (interp == pxr::UsdGeomTokens->constant) i = 0;
        return i < values.size() ? &values[i] : nullptr;
    }
};

/// Çokgen mesh (UsdGeomMesh'in alanları). Mesh kendi yerel uzayındadır.
struct MeshInput {
    pxr::VtArray<pxr::GfVec3f> points;
    pxr::VtArray<int> counts, indices, holes;
    bool leftHanded = false;
    bool subdiv = false; ///< alt bölme şeması none değil: kafes okunur, normaller yumuşatılır
    PrimvarData<pxr::GfVec3f> normals;
    PrimvarData<pxr::GfVec2f> uvs; ///< malzemenin istediği UV değişkeni (bkz. ConvertedMaterial::primvar)
    std::shared_ptr<Material> fallback; ///< malzemesiz parçalar (displayColor); boşsa nullptr kalır
};

/// Mesh'in malzeme dilimi. Son parça "kalan yüzler"dir (faces yok sayılır); öncekiler alt kümeler.
struct MeshPart {
    std::string name;
    const ConvertedMaterial* mat = nullptr;
    std::vector<int> faces;
};

/// USD eklentilerini (çalıştırılabilirin yanındaki usd/ ve plugin/usd/) bir kez kaydeder.
void registerPlugins();

/// displayColor yedek malzemesi (malzemesi bağlanmamış geometri; içe aktarıcıyla aynı).
std::shared_ptr<Material> displayColorMaterial(const pxr::GfVec3f& color);

/// Çözülmüş yol paket içindeyse (USDZ: "a.usdz[b.vdb]") önbelleğe çıkarılmış yerel dosya, değilse kendisi;
/// çıkarılamazsa boş.
std::string localAssetFile(const std::string& resolved, const std::string& ext);

/// Bir çeviri oturumu: doku önbelleği, MaterialX standart kütüphanesi ve uyarı sayaçları. Tek iş
/// parçacığından kullanılır (Hydra delegesi bir kilitle korur).
class Converter {
public:
    Converter();
    ~Converter();
    Converter(const Converter&) = delete;
    Converter& operator=(const Converter&) = delete;

    /// UsdShadeMaterial (mtlx, sonra evrensel bağlam). Aynı yol yeniden çevrilir (önbelleğe bakılmaz).
    ConvertedMaterial material(const pxr::UsdShadeMaterial& mat);
    /// UsdLux ışığı (Rect, Disk, Sphere, Cylinder, Distant) @p lights'a, kubbe (Dome) @p environments'a
    /// eklenir. Tanınmayan tür false.
    bool light(const pxr::UsdPrim& prim, std::vector<ImportedLight>& lights,
               std::vector<ImportedEnvironment>& environments);
    /// Çokgenleri üçgenler (delikler, içbükey yüzler, sol el sarması, yüz/köşe/nokta normalleri ve UV'leri):
    /// parça başına bir mesh; boş parçalar atlanır.
    std::vector<ImportedMesh> mesh(const MeshInput& in, const std::vector<MeshPart>& parts);
    /// Örtük yüzey (UsdGeom Sphere, Cube, Cylinder, Cone, Capsule, Plane) içe aktarıcının çözünürlüğüyle;
    /// tek parça ya da tanınmadıysa boş. Malzemesizse @p fallback.
    std::vector<ImportedMesh> shape(const pxr::UsdPrim& prim, const MeshPart& part, std::shared_ptr<Material> fallback);
    /// Biriken uyarılar (içe aktarıcıyla aynı metinler); sayaçlar sıfırlanır.
    std::vector<std::string> takeWarnings();

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace photon::usdconv
