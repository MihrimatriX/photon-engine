// graph_functions.h — Düğüm grafiğinin MaterialX'te olmayan işlevleri: döşenebilir desenler (gürültü, hücre,
// tuğla, örgü, çizik...) ve renk işlemleri. Desenler [0, 1]² karosunda dikişsizdir: ölçekler tam sayıya
// yuvarlanır ve ızgara karo sınırında başa döner, yani pişen doku yüzeyde tekrarlanınca ek yeri görünmez.
#pragma once

#include "io/mtlx_graph.h"

namespace photon::mtlx {

/// Op::Function düğümünün işlevi (Node::ip). Girişler parantez içindeki sıradadır; sayılar tek bileşenli.
enum class Fn : int {
    Noise,     ///< (uv, ölçekU, ölçekV, ayrıntı, sertlik, bükülme, tohum, tür 0 yumuşak · 1 kabarık · 2 damarlı) → değer
    Cells,     ///< (uv, ölçek, düzensizlik, tohum) → merkeze uzaklık, kenara uzaklık, hücrenin rastgele sayısı
    Bricks,    ///< (uv, sütun, satır, kaydırma, derz, yumuşaklık, tohum) → tuğla/derz, rastgele, pahlı yükseklik
    Checker,   ///< (uv, sütun, satır) → 0/1
    Stripes,   ///< (uv, adet, genişlik, yumuşaklık, yön 0 dikey · 1 yatay, tohum) → çizgi, rastgele, dalga
    Dots,      ///< (uv, sütun, satır, boyut, yumuşaklık, şaşırtma, şekil 0 daire · 1 kare · 2 baklava, tohum) → nokta, rastgele, uzaklık
    Scratches, ///< (uv, yoğunluk, uzunluk, kalınlık, yön, dağılım, tohum) → çizik
    Weave,     ///< (uv, iplik, tür 0 düz · 1 dimi · 2 saten, tohum) → yükseklik, dikey iplik mi, ipliğin rastgele sayısı
    Gradient,  ///< (uv, tür 0 yatay · 1 dikey · 2 dairesel · 3 açısal) → 0..1
    Blend,     ///< (alt, üst, oran, tür: BlendMode) → renk
    Adjust,    ///< (renk, ton derecesi, doygunluk, parlaklık, karşıtlık) → renk
    Ramp,      ///< (değer, geçiş 0 doğrusal · 1 yumuşak · 2 basamak, durak sayısı, konum₀, renk₀, konum₁, ...) → renk
    Count
};

enum class BlendMode : int { Normal, Multiply, Add, Subtract, Screen, Overlay, Darken, Lighten, Difference, Count };

inline constexpr int kMaxFunctionInputs = 24;
inline constexpr int kMaxRampStops = 8;

/// @p in sayısı @p count girişler (tek bileşenliler [0]'da).
Value evalFunction(Fn f, const Value* in, int count);

} // namespace photon::mtlx
