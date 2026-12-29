// tiff_reader.h — TIFF dokuları (Substance, Photoshop, Megascans). Windows'ta sistemin kendi çözücüsü (WIC)
// kullanılır; ek kütüphane gerekmez. Öteki sistemlerde tiffSupported() false döner.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace photon {

bool tiffSupported();
/// Dosya imzasından: "II*" ya da "MM*" (BigTIFF dahil).
bool fileIsTiff(const std::string& path);
/// İlk sayfa, @p channels (3 ya da 4) kanallı 8-bit piksel olarak. @p maxDim: bir kenarın üst sınırı.
bool decodeTiffFile(const std::string& path, int channels, int maxDim, std::vector<uint8_t>& out, int& w, int& h);

} // namespace photon
