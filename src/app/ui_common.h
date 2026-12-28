// ui_common.h — Panellerin paylaştığı küçük yardımcılar: küçük
// resim kartı, dönüşümü konum/dönüş/ölçeğe ayırma ve geri birleştirme.
#pragma once

#include "core/color/spectrum.h"
#include "core/math/transform.h"
#include "core/math/vec.h"
#include "ui/theme.h"

#include <imgui.h>
#include <string>

namespace photon::ui {

/// Küçük resim kartı (resim + altında ad). Tıklanınca true; çift tıklama için
/// ImGui::IsMouseDoubleClicked kullanılabilir. @p active: vurgu kenarlığı. @p labelLines: ad en çok kaç
/// satıra sığdırılır (sözcükten bölünür, sığmayanı üç noktayla biter); kart yüksekliği hep bu kadardır.
bool ThumbCard(const char* id, unsigned int texture, const char* label, const ImVec2& imageSize,
               bool active, const ImVec4& fallbackColor, int labelLines = 1);

/// Doğrusal rengin kutusu. Renkler doğrusal saklanır, ekranda sRGB görünür: kutudaki renk render'daki yüzey
/// rengidir ve yazılan marka kodu (#E4572E) o renge gider.
bool ColorEdit(const char* id, Color3f& linear);

/// Konum (T), Euler dönüş derece (R, XYZ sırası: önce X sonra Y sonra Z) ve ölçek (S).
struct TRS {
    Vec3f t{0.0f};
    Vec3f rDeg{0.0f};
    Vec3f s{1.0f};
};

/// M = T · Rz · Ry · Rx · S ayrıştırması. Sütun uzunlukları ölçeği, normalize
/// sütunlar dönüş matrisini verir; Euler açıları bu matristen çıkarılır.
TRS decompose(const Transform& xf);
Transform compose(const TRS& trs);

} // namespace photon::ui
