// explode.h — Patlatılmış görünüm: montajın parçalarını merkezden ya da bir eksen boyunca ayırır.
//
// Patlatma bir montaj grubunun (kök) ayarıdır (SceneNode::explode). Uygulamak, hareket eden her
// düğümün localTransform'una ebeveyn uzayında bir öteleme ekler ve bunu SceneNode::explodeOffset'te
// hatırlar: render, seçim, gizmo ve GPU modları ayrı bir şey bilmeden patlatılmış hali görür; öteleme
// her zaman geri çıkarılabildiği için kullanıcı patlatılmış bir parçayı taşısa bile birleşik konumu
// bozulmaz. Merkezler her uygulamada birleşik halde ölçülür, sonuç yalnız ayarlara bağlıdır.
//
// Kural: bir patlatma kökü tüm alt ağacının sahibidir. Kök uygulanınca alt ağaçtaki eski ötelemeler
// kaldırılır ve iç içe kökler kapatılır (iç içe patlatma için "Kademeli" seviye vardır).
#pragma once

#include "scene/scene_node.h"

namespace photon {

/// Kayma: v · (1 + kExplodeGap · boyut / |v|) · uzaklık · açıklık. v parçanın merkezden uzaklığı (eksen
/// kipinde o bileşeni), boyut montajın (kademelide grubun) kutu köşegeni. Orantılı kısım üst üste dizilen
/// parçaları birbirinden ayırır, sabit kısım merkeze yakın ince parçaların (ön cam, kapak) da gövdeden
/// görünür biçimde ayrılmasını sağlar. Merkeze boyutun %1'inden yakın parçalar kımıldamaz.
inline constexpr float kExplodeGap = 0.2f;
inline constexpr float kExplodeDeadZone = 0.01f;

/// En az iki çocuğu geometri içeriyor mu (patlatılabilir montaj).
bool canExplode(const SceneNode& node);

/// Seçili düğüm için patlatma kökü. Sırayla: patlatılmış (amount > 0) en üst ata ya da kendisi; kendisi
/// ya da tek çocuklu zincirle altındaki ilk montaj; en yakın montaj atası. Yoksa nullptr.
SceneNode* explodeTargetFor(SceneNode* node);

/// Alt ağaçtaki patlatma ötelemelerini kaldırır (kökün kendi ötelemesi hariç) ve iç içe kökleri kapatır.
void clearExplodeOffsets(SceneNode& root);

struct ExplodeResult {
    int units = 0; ///< patlatma birimi (seviyeye göre hareket edebilen düğümler)
    int moved = 0; ///< ötelemesi sıfır olmayan
};

/// root.explode'a göre patlatır (amount 0 ise yalnız birleştirir).
ExplodeResult applyExplode(SceneNode& root);

/// Animasyon eğrisi: 0..1 → 0..1, yavaş başlayıp yavaş biter (smoothstep).
float explodeEase(float u);

/// Patlatma animasyonunda @p frame / @p frames karesinin miktarı. mode: 0 açılış (0 → 1),
/// 1 kapanış (1 → 0), 2 açılış ve kapanış (0 → 1 → 0). İlk ve son kare uçlara tam oturur.
float explodeAnimationAmount(int frame, int frames, int mode);

/// Patlatılmış görünüm kılavuz çizgisi: parçanın birleşik merkezi → patlatılmış merkezi (F4.29).
struct ExplodeGuideLine {
    Vec3f assembledWorld{0.0f};
    Vec3f explodedWorld{0.0f};
    int step = 0;
};

/// @p root altındaki patlatılmış (explodeOffset != 0) düğümler için dünya uzayında montaj kılavuz
/// çizgilerini toplar (viewport kesikli çizgi bindirmesi için).
std::vector<ExplodeGuideLine> collectExplodeGuides(const SceneNode& root);

} // namespace photon
