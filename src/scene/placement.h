// placement.h — İçe aktarılan modeli sahneye yerleştirme ve boyutlandırma yardımcıları:
// zemine oturtma, var olan içeriğin yanına koyma, birim hatası tahmini (mm ↔ m, inç ...),
// tabanı sabit tutarak ölçekleme ve gerçek boyuta (ör. yükseklik = 120 mm) getirme.
// Hepsi SceneGraph düğümleri ve sınır kutuları üzerinde çalışan saf işlevlerdir (arayüz yok);
// uygulama bunları içe aktarma sonrasında ve Özellikler → Nesne → Boyut bölümünde kullanır.
#pragma once

#include "scene/scene_graph.h"

#include <string>

namespace photon {

/// İçe aktarılan modelin sahnedeki ilk konumu.
enum class ImportPlacement : int {
    Ground = 0,   ///< tabanı zemine (y = 0) oturt; boş sahnede ayrıca merkeze al
    Beside = 1,   ///< zemine oturt ve var olan içeriğin yanına koy (çakışmasın)
    Original = 2, ///< dosyadaki koordinatlar aynen (parçaları ayrı dosyalardan birleştirmek için)
};

/// @p model kutusunu @p placement kuralına göre taşıyacak öteleme. @p scene var olan içeriğin
/// kutusu (boş sahnede geçersiz kutu: pMin.x > pMax.x).
Vec3f placementShift(ImportPlacement placement, const AABB& model, const AABB& scene);

/// Birim hatası tahmini. Model, karşılaştırma boyutuna (@p referenceSize: sahnedeki nesnelerin
/// tipik boyu; ≤ 0 ise ürün ölçeği varsayılır: 5 cm – 5 m makul) göre aşırı büyük ya da küçükse
/// yaygın birim çarpanlarından (mm, cm, inç ve tersleri) modeli makul aralığa en iyi getireni döner.
struct UnitSuggestion {
    float factor = 1.0f;      ///< uygulanacak ölçek çarpanı (1 = öneri yok)
    std::string description;  ///< ör. "milimetre → metre (×0.001)"
    bool valid() const { return factor != 1.0f; }
};
UnitSuggestion suggestUnitFix(float modelSize, float referenceSize);

/// Düğümü dünya uzayında @p factor kadar düzgün ölçekler; taban merkezi (kutunun alt yüzünün
/// ortası) yerinde kalır, yani zemine oturan model zeminde kalır.
void scaleNodeAboutBase(SceneNode& node, float factor);

/// Düğümü, dünya kutusunun @p axis (0 x, 1 y, 2 z) boyutu @p size olacak şekilde düzgün ölçekler.
/// O eksende boyutu olmayan (düz) düğümde false döner ve bir şey yapmaz.
bool setNodeDimension(SceneNode& node, int axis, float size);

/// Düğümü dünya ekseni etrafında @p degrees döndürür; kutunun merkezi yerinde kalır, sonra
/// taban eski yüksekliğine geri oturtulur (yatık gelen modeli ayağa kaldırmak için).
void rotateNodeAboutCenter(SceneNode& node, int axis, float degrees);

/// Yüzeye oturtma: @p box kutusunu, @p point noktasındaki @p normal yönlü yüzeye DEĞECEK biçimde
/// taşıyan öteleme. Kutunun merkezi noktanın üstüne, normal boyunca kutunun o yöndeki yarı
/// kalınlığı kadar uzağa gelir: zeminde taban yüzeye oturur, duvarda yan yüz duvara yaslanır,
/// eğik yüzeyde kutu yüzeye gömülmez.
Vec3f surfaceSnapShift(const AABB& box, const Vec3f& point, const Vec3f& normal);

/// Yüzeye oturtma + normal hizalama (F4.34): düğümün +Y eksenini @p normal yönüne en kısa
/// yayla döndürür ve dönmüş sınır kutusunu @p point noktasındaki yüzeye teğet oturtacak yeni
/// yerel dönüşümü (localTransform) döner.
Transform surfaceSnapAlignTransform(const SceneNode& node, const Vec3f& point, const Vec3f& normal);

/// Tutamacın döndürme / ölçekleme merkezi.
enum class PivotMode : int {
    Center = 0, ///< sınır kutusunun ortası (içe aktarılan parçaların orijini çoğu zaman modelin dışındadır)
    Base = 1,   ///< tabanın ortası: zemindeki nesne döndürülür ve ölçeklenirken zeminde kalır
    Origin = 2, ///< düğümün kendi orijini (dosyadaki pivot)
};

/// Düğümün dünya uzayındaki pivotu: özel pivotu varsa o, yoksa @p mode'a göre.
Vec3f nodePivotWorld(const SceneNode& node, PivotMode mode);
/// Özel pivotu dünya uzayındaki @p worldPoint'e koyar (yerel uzayda saklanır).
void setNodePivotWorld(SceneNode& node, const Vec3f& worldPoint);

/// Model yenilenirken (kaynaktan yeniden yükleme, başka dosyayla değiştirme) kullanıcının atadığı
/// malzemeleri parça adına göre @p from ağacından @p to ağacına taşır. Aynı adlı birden çok parça
/// sırayla eşlenir. Dönen değer: malzemesi korunan parça sayısı.
size_t transferMaterialsByName(const SceneNode& from, SceneNode& to);

/// Sahnedeki mesh'li üst düzey nesnelerin en büyük boyutlarının ortancası (0 = nesne yok).
/// @p exclude verilirse o düğüm sayılmaz (yeni gelen modelin kendisi).
float typicalObjectSize(const SceneGraph& graph, const SceneNode* exclude = nullptr);

} // namespace photon
