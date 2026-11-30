// vdb_file.h — OpenVDB (.vdb) dosyası okuma/yazma. Skaler ızgaralar (float, double, half) okunup
// NanoVDB'ye çevrilir; render yalnız NanoVDB ile örnekler. Motor OpenVDB'siz derlendiyse
// (PHOTON_HAS_OPENVDB yok) okuma bir hata mesajıyla boş döner.
//
// Desteklenmeyenler (uyarıyla atlanır): vektör ızgaraları (hız, renk "Cd"), tam sayı/bool
// ızgaraları ve doğrusal olmayan (frustum) dönüşümler.
#pragma once

#include "volumes/volume_grid.h"
#include <memory>
#include <string>
#include <vector>

namespace photon {

/// Motor OpenVDB ile derlendi mi?
bool vdbSupported();

/// @p path'teki skaler ızgaraları okur. Başarısızsa nullptr ve @p error. Atlanan ızgaralar
/// @p warnings'e yazılır.
std::shared_ptr<VolumeAsset> loadVdb(const std::string& path, std::string* error = nullptr,
                                     std::vector<std::string>* warnings = nullptr);

/// loadVdb, ama aynı dosya (yol + değişiklik zamanı) bellekteyse onu paylaşır: aynı .vdb'yi
/// kullanan düğümler, geri al kopyaları ve proje yeniden yüklemeleri ızgaraları bir kez tutar.
std::shared_ptr<const VolumeAsset> loadVdbShared(const std::string& path, std::string* error = nullptr,
                                                 std::vector<std::string>* warnings = nullptr);

/// Izgaraları fog volume olarak .vdb'ye yazar (testler, yordamsal hacmi dışa aktarma).
bool writeVdb(const std::string& path, const std::vector<const VolumeGrid*>& grids, std::string* error = nullptr);

} // namespace photon
