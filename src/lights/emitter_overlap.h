// emitter_overlap.h — Aynı düzlemde üst üste binen yayıcı yüzeyleri sayar.
// Eş düzlemli örtüşen yayıcılarda (CAD'de üst üste kopyalanmış LED'ler, aynı yere iki kez konmuş
// alan ışığı) BSDF ışını yalnız birine çarpar, ışık örneklemesi ise her birini ayrı sayar: MIS
// tutarsızlaşır ve enerji kaybolur (bulgu [lighting-2026-12-12]). Render bunu düzeltemez; kullanıcı
// uyarılır.
#pragma once

#include <cstddef>
#include <vector>

namespace photon {

class Light;

/// Yayıcı üçgenler (mesh yayıcıları) ve dikdörtgen alan ışıkları arasında, aynı düzlemde olup
/// iç bölgeleri kesişen çiftlerin sayısı. Yalnız kenar ya da köşe paylaşan komşu üçgenler
/// sayılmaz. Çok büyük sahnelerde iş sınırlıdır (sonuç alt sınırdır); en çok @p maxPairs döner.
size_t countOverlappingEmitters(const std::vector<const Light*>& lights, size_t maxPairs = 1000);

} // namespace photon
