// uv_checker.h — UV kontrol deseni: 8×8 renkli kare, her karede sütun harfi ve satır numarası (A1…H8).
// Karelerin boyu dokunun ne kadar gerildiğini, harfler aynalanma ve dönmeyi, kalın çerçeve karonun
// (0–1) sınırını gösterir. Viewport'un UV görünümü ve UV penceresi kullanır.
#pragma once

#include "core/image/image.h"

#include <memory>

namespace photon {

std::shared_ptr<Image> makeUvChecker(int size = 1024);

} // namespace photon
