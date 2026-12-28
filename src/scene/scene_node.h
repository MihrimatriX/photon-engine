// scene_node.h — Sahne ağacının tek bir düğümü (grup, mesh, küre ya da hacim).
//
// Her düğümün hiç tekrar kullanılmayan bir kimliği (uid) vardır: seçim, geri al
// ve viewport'ta tıklayarak seçme bu kimlikle çalışır; ham işaretçiler silinen
// düğümlerde sarkık (dangling) kalacağı için saklanmaz.
#pragma once

#include "core/math/ray.h"
#include "core/math/transform.h"
#include "geometry/hair_curves.h"
#include "geometry/mesh.h"
#include "geometry/uv_projection.h"
#include "materials/material.h"
#include "scene/transform_animation.h"
#include "volumes/grid_volume.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace photon {

enum class SceneNodeType { Group, Mesh, Sphere, Light, Volume, Hair };

/// Patlatılmış görünüm ayarları (montaj grubunda; bkz. scene/explode.h). amount 0 = birleşik.
struct ExplodeSettings {
    enum class Direction : uint8_t { Radial, AxisX, AxisY, AxisZ };
    enum class Level : uint8_t { Children, Parts, Hierarchical };
    float amount = 0.0f;  ///< 0 = birleşik, 1 = tam patlatılmış
    float spread = 1.0f;  ///< tam patlatmada parçanın merkeze uzaklığına eklenen kat (1 = iki katı)
    Direction direction = Direction::Radial;
    Level level = Level::Children;
    bool anchorLargest = true; ///< en büyük parça (gövde) yerinde kalır, patlatma onun merkezinden
    bool keepGround = true;    ///< montajın en alt noktası aynı yükseklikte kalır (zemin ve kadraj oynamaz)
};

/// Uygulama ömrü boyunca artan kimlik sayacı (0 = geçersiz).
inline uint64_t allocateNodeUid() {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

struct SceneNode {
    std::string name;
    SceneNodeType type = SceneNodeType::Group;
    Transform localTransform;
    std::vector<std::unique_ptr<SceneNode>> children;
    std::shared_ptr<TriangleMesh> mesh;      ///< Değişmez geometri; kopyalar paylaşır
    /// Üretilmiş UV: açıkken mesh, uvSourceMesh'in (dosyadan gelen geometri) UV'si değiştirilmiş hâlidir.
    UvProjection uvProjection;
    std::shared_ptr<TriangleMesh> uvSourceMesh;
    std::shared_ptr<HairCurves> hair;        ///< Saç / kürk eğri topluluğu
    std::shared_ptr<Material> material;
    float sphereRadius = 0.0f;
    std::shared_ptr<const VolumeAsset> volume; ///< Hacim düğümü: .vdb ızgaraları (kopyalar paylaşır; dosya yoksa boş)
    std::string volumePath;                    ///< .vdb dosyası (proje kaydı; volume boşken de korunur)
    VolumeParams volumeParams;                 ///< yoğunluk, renk, emisyon, kara cisim
    bool visible = true;
    uint8_t visibilityMask = VisAll;         ///< Işın türü görünürlük maskesi (Kamera/Difüz/Parlak/Geçirgen/Gölge)
    TransformTrack transformTrack;           ///< Nesne hareket bulanıklığı ve dönüşüm animasyonu anahtarları
    uint32_t pickId = 0;                     ///< Eski GL seçim geçişi için
    uint64_t uid = allocateNodeUid();
    std::string sourcePath;                  ///< İçe aktarılan dosya (.obj/.gltf), grup düğümünde
    int sourceIndex = -1;                    ///< Kaynak dosyadaki mesh sırası (proje yeniden yüklemede)
    bool legacyFlatImport = false;           ///< glTF eski düz biçimde açıldı (eski proje; bkz. ModelImportOptions)
    int cadQuality = -1;                     ///< STEP/IGES üçgenleme kalitesi (CadQuality); -1 = CAD değil
    std::string sourceMaterial;              ///< Kaynak dosyadaki malzeme adı (malzeme şablonları eşler)
    ExplodeSettings explode;                 ///< Grup: patlatılmış görünüm (amount > 0 ise bu düğüm patlatma köküdür)
    Vec3f explodeOffset{0.0f, 0.0f, 0.0f};   ///< localTransform'a eklenmiş patlatma ötelemesi (ebeveyn uzayında)
    int explodeStep = 0;                     ///< Parça başına patlatma adım sırası (0 = eşzamanlı; >0 = kademeli açılış, F4.29)
    /// Özel pivot (düğümün YEREL uzayında; nesneyle birlikte taşınır): tutamaç buradan döndürür ve
    /// ölçekler (menteşe, kapak, tekerlek ekseni). hasPivot kapalıyken pivot kipi geçerlidir.
    bool hasPivot = false;
    Vec3f pivot{0.0f, 0.0f, 0.0f};

    SceneNode* parent = nullptr;

    explicit SceneNode(std::string n, SceneNodeType t = SceneNodeType::Group)
        : name(std::move(n)), type(t) {}

    SceneNode* addChild(std::unique_ptr<SceneNode> child) {
        child->parent = this;
        children.push_back(std::move(child));
        return children.back().get();
    }

    const std::shared_ptr<TriangleMesh>& sourceMesh() const { return uvSourceMesh ? uvSourceMesh : mesh; }
    /// UV'leri yeniden üretir (Original: dosyadakine döner). mesh ya da sourceMesh yoksa ayar saklanır.
    void setUvProjection(const UvProjection& p) {
        uvProjection = p;
        const std::shared_ptr<TriangleMesh> src = sourceMesh();
        if (!src) return;
        auto projected = projectUvsShared(src, p);
        uvSourceMesh = projected ? src : nullptr;
        mesh = projected ? projected : src;
    }

    Transform worldTransform() const {
        Transform t = localTransform;
        for (const SceneNode* p = parent; p; p = p->parent) {
            t = p->localTransform * t;
        }
        return t;
    }
};

} // namespace photon
