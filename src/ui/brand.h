// brand.h — PhotonEngine'in işareti: bir kürenin çevresinde dönen ışık ve incelen izi.
// Vektör olarak çizilir (her boyutta keskin) ve döndürülünce yükleme göstergesi olur. Dosya hâli
// (simge, PNG, SVG) scripts/gen_brand.ps1 ile aynı ölçülerden üretilir.
#pragma once

#include <imgui.h>

namespace photon::ui {

/// İşareti @p pos köşesinden başlayan @p size kenarlı kareye çizer. @p turn: tur cinsinden dönüş (0..1).
/// @p mono verilirse (0 değilse) tek renk çizilir.
void DrawMark(ImDrawList* dl, const ImVec2& pos, float size, float turn = 0.0f, ImU32 mono = 0, float alpha = 1.0f);

/// Satır içi yükleme göstergesi: dönen işaret (yazı yüksekliğinde).
void Spinner(float size = 0.0f);

} // namespace photon::ui
