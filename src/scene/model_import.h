// model_import.h — Model dosyasını (OBJ, glTF, FBX, Alembic, OpenUSD, STEP/IGES, Rhino) sahne ağacına bir grup
// düğümü olarak yükleme.
#pragma once

#include "io/cad_loader.h"
#include "io/imported_model.h"
#include "scene/camera_animation.h"
#include "scene/document.h"
#include "scene/scene_node.h"
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace photon {

/// İçe aktarma seçenekleri (içe aktarma penceresi; proje yeniden yüklemede varsayılanlar).
struct ModelImportOptions {
    /// Dosyadaki 1 birimin metre karşılığı; 0 = otomatik. Yalnız birim bilgisi taşımayan
    /// biçimlerde kullanılır: OBJ (otomatik = metre), Alembic (otomatik = yazan uygulamadan
    /// tahmin) ve metersPerUnit yazılmamış USD (otomatik = santimetre, USD'nin varsayılanı).
    /// FBX, glTF ve birimi yazılmış USD kendi birimlerini bildirir.
    float unitMeters = 0.0f;
    /// Ek ölçek (her biçimde, birim dönüşümünün üstüne).
    float scale = 1.0f;
    /// Z yukarı → Y yukarı (CAD ve bazı OBJ dışa aktarıcıları). FBX kendi eksenini bildirir; Rhino
    /// (.3dm) her zaman Z yukarıdır, ayar ona uygulanmaz.
    bool zUp = false;
    /// Alembic: okunacak zaman (saniye); < 0 → ilk kare.
    double alembicTime = -1.0;
    /// glTF'i eski düz biçimde aç (her primitive dünya uzayına gömülü "Parça N"): düğüm ağacından
    /// önce kaydedilmiş projeler parçalarını bu sırayla ve bu uzayda eşler.
    bool legacyFlatGltf = false;
    /// STEP/IGES/Rhino: NURBS yüzeylerinin üçgenleme kalitesi, Rhino SubD'lerinin bölme sayısı
    /// (proje dosyasında saklanır).
    CadQuality cadQuality = CadQuality::Normal;
};

/// Model dosyasından gelen kameralar, ışıklar ve ortam (FBX: 3ds Max, Maya, Blender; USD).
/// İçe aktarılan grubun YEREL uzayındadır: uygulama modeli yerleştirdikten (zemine oturtma,
/// bırakılan nokta) sonra grubun dünya dönüşümüyle transformImportExtras() çağırır; böylece
/// DCC'deki kadraj ve ışık düzeni modelle birlikte taşınır.
struct ImportExtras {
    std::vector<LightDesc> lights;
    /// Her kamera bir iz: tek anahtarlı = sabit kamera (kayıtlı kamera olur), çok anahtarlı =
    /// her karede örneklenmiş animasyon.
    std::vector<CameraTrack> cameras;
    /// USD kubbe ışığı (DomeLight): HDRI, şiddet ve dönüş. Yalnız Image türü alanları anlamlıdır.
    std::optional<EnvironmentDesc> environment;
    bool empty() const { return lights.empty() && cameras.empty() && !environment; }
};

/// Grubun dünya dönüşümünü kameralara ve ışıklara uygular. Nokta/spot şiddeti ölçeğin karesiyle
/// çarpılır (aynı uzaklık oranında aynı aydınlık); alan ışığı boyutları ölçeklenir. Ortamın dönüşüne
/// grubun Y ekseni etrafındaki dönüşü eklenir.
void transformImportExtras(ImportExtras& extras, const Transform& toWorld);

/// Dünya uzayında (metre, Y yukarı) içe aktarılmış ışık ve kubbeleri belge tanımlarına çevirir;
/// içe aktarıcının kuralıyla aynı (Hydra delegesi kullanır). Kamera alanı boş kalır.
ImportExtras importExtrasFromWorld(const std::vector<ImportedLight>& lights,
                                   const std::vector<ImportedEnvironment>& environments);

/// İçe aktarılmış hacim (USD UsdVolVolume / Hydra hacmi) → hacim düğümü: ızgaralar paylaşımlı
/// önbellekten, ayarlar alan adlarından. Dosya okunamazsa nullptr ve @p warnings'e bir satır.
std::unique_ptr<SceneNode> importedVolumeNode(const ImportedVolume& volume, const Transform& local,
                                              std::vector<std::string>* warnings = nullptr);

/// İçe aktarıcının malzemesiz parçalara verdiği nötr gri plastik (her çağrıda yeni kopya).
std::shared_ptr<Material> defaultImportMaterial();

/// Desteklenen model uzantısı mı (.obj, .gltf, .glb, .fbx, .abc, .usd, .usda, .usdc, .usdz; Open
/// CASCADE derlemesinde .stp, .step, .igs, .iges; openNURBS derlemesinde .3dm; OpenVDB derlemesinde .vdb hacimleri de:
/// importModelFile onları tek bir hacim düğümü olarak döndürür)?
bool isSupportedModelFile(const std::string& path);

/// Dosya diyaloğu filtresi için desteklenen uzantılar ("*.obj;*.fbx;...").
std::string supportedModelPatterns();

/// Dosyayı okuyup bir grup düğümü döndürür. OBJ: her mesh bir çocuk ("Parça N").
/// FBX/glTF/Alembic/USD/STEP/IGES/Rhino: dosyadaki düğüm hiyerarşisi, adlar ve yerel dönüşümler korunur; aynı mesh'i
/// kullanan düğümler geometriyi paylaşır. Mesh düğümlerinin sourceIndex'i dosyadaki kararlı
/// sıradır (proje yeniden yüklemede eşleme). Malzemesi olmayan parçalar nötr gri plastik alır.
/// Başarısızsa nullptr ve @p error dolar; @p warnings (varsa) kayıpsız olmayan dönüşümleri sayar.
/// @p extras doluysa dosyadaki kameralar ve ışıklar (FBX, glTF, USD) ve kubbe ortamı (USD) da okunur.
std::unique_ptr<SceneNode> importModelFile(const std::string& path, std::string* error = nullptr,
                                           const ModelImportOptions& options = {},
                                           std::vector<std::string>* warnings = nullptr,
                                           ImportExtras* extras = nullptr);

/// OpenVDB hacmi mi (.vdb) ve bu derleme okuyabiliyor mu?
bool isSupportedVolumeFile(const std::string& path);
/// .vdb dosyasını bir hacim düğümü olarak açar (duman, bulut, ateş). Izgara adlarından varsayılan
/// ayarlar seçilir (yoğunluk; sıcaklık → kara cisim; alev → emisyon). Aynı dosya bellekteyse
/// paylaşılır. Başarısızsa nullptr ve @p error.
std::unique_ptr<SceneNode> importVolumeFile(const std::string& path, std::string* error = nullptr,
                                            std::vector<std::string>* warnings = nullptr);

/// MaterialX belgesi mi (.mtlx) ve bu derlemede okunabilir mi?
bool isSupportedMaterialFile(const std::string& path);
/// Bu derleme MaterialX malzemesi okuyabiliyor mu (OpenUSD MaterialX desteğiyle)?
bool materialFileImportAvailable();

/// Dosyadaki malzemeler (MaterialX .mtlx; nesneye uygulanmak üzere, geometrisiz). Düğüm grafikleri
/// standart kütüphanenin tanımıyla değerlendirilir; dokuya bağlı sonuçlar doku önbelleğine pişirilir.
/// Başarısızsa boş ve @p error dolar; @p warnings kayıpsız olmayan dönüşümleri sayar.
struct NamedMaterial {
    std::string name;
    std::shared_ptr<Material> material;
};
std::vector<NamedMaterial> importMaterialFile(const std::string& path, std::string* error = nullptr,
                                              std::vector<std::string>* warnings = nullptr);

} // namespace photon
