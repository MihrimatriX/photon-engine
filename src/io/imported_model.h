// imported_model.h — Dış biçimlerden (FBX, Alembic, ...) içe aktarılan sahnenin ortak, motordan
// bağımsız gösterimi ve yükleyicilerin paylaştığı yardımcılar.
//
// Hiyerarşi korunur: her düğümün adı ve ebeveynine göre yerel dönüşümü vardır, mesh'ler düğümün
// YEREL uzayındadır (dünya uzayına gömülmez). Aynı mesh'i kullanan düğümler (örnekleme/instancing)
// aynı TriangleMesh'i paylaşır. meshes[i]'nin sırası dosyadaki kararlı gezinme sırasıdır; proje
// dosyası parçaları bu sırayla (sourceIndex) eşler.
#pragma once

#include "core/math/transform.h"
#include "geometry/mesh.h"
#include "core/image/image.h"
#include "materials/material.h"

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace photon {

struct ImportedMesh {
    std::shared_ptr<TriangleMesh> mesh;
    std::shared_ptr<Material> material; ///< nullptr → çağıran varsayılan malzemeyi verir
    std::string name;                   ///< parça adı (düğüm adı, malzeme dilimi varsa "düğüm · malzeme")
    std::string materialName;           ///< kaynak dosyadaki malzeme adı (yoksa boş); şablonlar eşler
    /// glTF KHR_materials_variants: (varyant indeksi → alternatif malzeme).
    std::vector<std::pair<int, std::shared_ptr<Material>>> variantMaterials;
};

struct ImportedNode {
    std::string name;
    Transform local;          ///< ebeveyne göre
    std::vector<int> meshes;  ///< ImportedModel::meshes sırası
    std::vector<ImportedNode> children;
    std::vector<int> volumes; ///< ImportedModel::volumes sırası (düğümün yerel uzayında)
    bool visible = true;      ///< dosyada gizli (CAD: gizlenmiş parça ya da katman)
};

/// Hacim (USD: UsdVolVolume + UsdVolOpenVDBAsset alanları). Izgaralar burada okunmaz: sahne
/// tarafı (model_import) dosyayı paylaşımlı önbellekten yükler.
struct ImportedVolume {
    std::string name;
    std::string vdbPath; ///< yerel .vdb dosyası (USDZ içindeyse önbelleğe çıkarılmış)
    /// Alan adı (USD ilişkisinin adı: density, temperature, flame...) → dosyadaki ızgara adı.
    std::vector<std::pair<std::string, std::string>> fields;
};

/// DCC kamerasının bir anahtarı. Konumlar dosyanın dünya uzayında (kök düğümün ebeveyni).
struct ImportedCameraKey {
    float time = 0.0f;   ///< saniye, animasyonun başından
    Vec3f eye{0.0f};
    Vec3f target{0.0f, 0.0f, -1.0f};
    float fovDeg = 35.0f; ///< dikey
    float focusDistance = 0.0f; ///< 0 = göz–hedef uzaklığı
    float fStop = 0.0f;         ///< 0 = alan derinliği kapalı
};

/// DCC kamerası (FBX, glTF). Tek anahtar = sabit kamera; birden çok = her karede örneklenmiş animasyon.
struct ImportedCamera {
    std::string name;
    bool orthographic = false;
    float orthoHeight = 2.0f;
    float fps = 24.0f;
    std::vector<ImportedCameraKey> keys;
};

/// Düğüm dönüşüm animasyonu (glTF/FBX): yerel TRS anahtarları (F7.20).
struct ImportedNodeAnimKey {
    float time = 0.0f;
    Vec3f translation{0.0f};
    Vec4f rotation{0.0f, 0.0f, 0.0f, 1.0f}; ///< xyzw kuaterniyon
    Vec3f scale{1.0f};
};

struct ImportedNodeAnimation {
    std::string clipName;
    std::string nodeName;
    std::vector<ImportedNodeAnimKey> keys;
};

/// Kesme düzlemi (Rhino ON_ClippingPlaneSurface, F4.20): n·p + d = 0.
struct ImportedClippingPlane {
    std::string name;
    Vec3f normal{0.0f, 1.0f, 0.0f};
    float d = 0.0f;
    bool enabled = true;
};

/// DCC ışığı (FBX, USD, Rhino, glTF), motor birimlerine dönüştürülmüş şiddetle. Konum/yön dosyanın dünya uzayında.
struct ImportedLight {
    enum class Type { Point, Spot, Directional, Area };
    Type type = Type::Point;
    std::string name;
    Vec3f position{0.0f};
    Vec3f direction{0.0f, -1.0f, 0.0f}; ///< ışığın ilerlediği yön (spot, yönlü, alan)
    float aimDistance = 1.0f;           ///< spot/alan: hedef noktaya uzaklık
    Color3f color{1.0f};
    float intensity = 1.0f;
    float coneAngleDeg = 45.0f;         ///< spot: tam koni açısı
    float coneBlend = 0.15f;
    float width = 1.0f, height = 1.0f;  ///< alan: dörtgen/disk boyutu (çaplar); tüpte boy ve çap
    /// Alan ışığının yüzeyi: tüpün ekseni ışığın ilerlediği yön (direction) boyuncadır.
    enum class AreaShape { Rectangle, Disk, Tube };
    AreaShape areaShape = AreaShape::Rectangle;
    bool twoSided = true;               ///< alan (dikdörtgen, disk): iki yüzden ışır mı
    float radius = 0.0f;                ///< nokta: > 0 ise küre ışık yarıçapı
};

/// Dosyanın ortam ışığı (USD DomeLight): motorun eşdikdörtgen kuralına çevrilmiş HDRI dosyası ve
/// Y ekseni etrafındaki dönüşü (EnvironmentDesc::rotationDeg anlamında).
struct ImportedEnvironment {
    std::string hdrPath;
    float intensity = 1.0f;
    float rotationDeg = 0.0f;
};

struct ImportedModel {
    std::vector<ImportedMesh> meshes;
    ImportedNode root;
    std::vector<ImportedCamera> cameras;
    std::vector<ImportedLight> lights;
    std::vector<ImportedEnvironment> environments; ///< ilki kullanılır
    std::vector<ImportedVolume> volumes;
    std::vector<std::string> materialVariants;     ///< glTF KHR_materials_variants adları
    std::vector<ImportedNodeAnimation> nodeAnimations; ///< glTF düğüm TRS animasyon izleri
    std::vector<ImportedClippingPlane> clippingPlanes; ///< Rhino kesme düzlemleri (F4.20)
    std::vector<std::string> warnings;
    bool empty() const {
        return meshes.empty() && cameras.empty() && lights.empty() && environments.empty() && volumes.empty();
    }
};

/// Üçgen köşelerini (konum, normal, UV) toplar; aynı köşeleri birleştirerek indeksli bir mesh kurar.
/// Yükleyiciler köşe başına öznitelikleri (face-varying) okur; birleştirme olmadan her üçgen köşesi
/// ayrı bir vertex olurdu (bellek 3–6 kat).
class MeshBuilder {
public:
    void addCorner(const Vec3f& p, const Vec3f& n, const Vec2f& uv);
    size_t triangleCount() const { return m_indices.size() / 3; }
    /// Normaller yoksa (hepsi sıfır) TriangleMesh kendi ortalama normallerini hesaplar.
    std::shared_ptr<TriangleMesh> build(const Material* material);

private:
    struct Key {
        uint32_t v[8];
        bool operator==(const Key& o) const;
    };
    struct KeyHash {
        size_t operator()(const Key& k) const;
    };
    std::vector<Vec3f> m_p, m_n;
    std::vector<Vec2f> m_uv;
    std::vector<uint32_t> m_indices;
    std::unordered_map<Key, uint32_t, KeyHash> m_lookup;
    bool m_hasNormals = false;
};

/// Dosyadaki normaller üçgenlerin sarma yönüyle (sağ el kuralı) çelişiyorsa — çoğu üçgenin
/// geometrik normali köşe normallerinin tersine bakıyorsa — tüm üçgenlerin sırasını çevirir.
/// Cam giriş/çıkışı geometrik normale dayandığı için sarma yönü önemlidir. Biçimlerin kuralları
/// farklıdır (Alembic saat yönünde, FBX/glTF saat yönü tersine) ve dışa aktarıcılar her zaman uymaz.
/// @return çevrildiyse true.
bool orientWindingToNormals(const std::vector<Vec3f>& positions, const std::vector<Vec3f>& normals,
                            std::vector<uint32_t>& indices);

/// Model dosyasına gömülü doku verisini (png/jpg/... baytları) kullanıcı veri klasöründeki doku
/// önbelleğine içerik karmasıyla yazar ve yolunu döner (zaten varsa yeniden yazmaz). Doku böylece
/// bir dosya yolu olur: malzeme paneli, proje dosyası ve yeniden açma onu normal doku gibi görür.
/// Tanınmayan biçim ya da yazma hatasında boş döner.
std::string cacheEmbeddedTexture(const void* data, size_t size);
/// Aynısı, biçimi bilinen herhangi bir gömülü dosya için (ör. USDZ içindeki .vdb): @p ext noktalı uzantı.
std::string cacheEmbeddedFile(const void* data, size_t size, const char* ext);

/// Gömülü doku önbelleğinin klasörü (testler başka yere yönlendirebilir; boş = varsayılan).
void setEmbeddedTextureCacheDir(const std::string& dir);

/// İçe aktarmada türetilen bir görüntüyü (ör. aynalanmış HDRI) doku önbelleğine EXR olarak yazar;
/// @p key aynı kaldıkça (kaynak yol, boyut, değişiklik zamanı, parametreler) yeniden yazmaz.
/// Hata durumunda boş döner.
std::string cacheDerivedImage(const Image& image, const std::string& key);

/// Türetilmiş doku için önbellek dosya yolu (klasörü oluşturur); @p ext ".png" gibi. Dosyayı çağıran
/// yazar (varsa yeniden yazmaz). Klasör oluşturulamazsa boş döner.
std::string derivedTexturePath(const std::string& key, const char* ext);

} // namespace photon
