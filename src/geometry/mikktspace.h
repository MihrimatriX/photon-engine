// mikktspace.h — MikkTSpace (Morten Mikkelsen 2008/2010) köşe teğet uzayı üretimi (F7.7).
// Normal haritalarında üçgen kenar dikişlerini giderir ve aynalanmış UV adalarının
// el yönünü (handedness, w = ±1) korur.
#pragma once

#include "core/math/vec.h"
#include <cstdint>
#include <vector>

namespace photon {

/// MikkTSpace uyumlu köşe başına teğetler (xyz = birim teğet, w = +1 veya -1 bitangent yönü). cross(N, T) · w
/// görüntünün yukarısına bakar: OpenGL normal haritası ve glTF TANGENT ile aynı kural.
/// @param positions Köşe konumları (N)
/// @param normals   Köşe normalleri (N; boşsa yüz normallerinden türetilir)
/// @param uvs       Köşe UV koordinatları (N; boşsa ortonormal taban döner)
/// @param indices   Üçgen indeksleri (3 * M)
/// @return N uzunluklu Vec4f teğet dizisi (B = cross(N, T) * w).
std::vector<Vec4f> computeMikkTSpaceTangents(const std::vector<Vec3f>& positions,
                                             const std::vector<Vec3f>& normals,
                                             const std::vector<Vec2f>& uvs,
                                             const std::vector<uint32_t>& indices);

} // namespace photon
