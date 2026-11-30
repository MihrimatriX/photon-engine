// volume_grid.h — Tek bir skaler hacim ızgarası (yoğunluk, sıcaklık, alev): indis uzayında
// trilineer örneklenen seyrek ya da yoğun alan.
//
// İndis uzayı OpenVDB kuralıdır: (i, j, k) vokselinin merkezi tam sayı koordinatta durur, değer
// komşu sekiz merkez arasında trilineer karışır. Etkin bölgenin dışı arka plan değeridir (sis
// hacimlerinde 0). Izgaranın kendi dönüşümü (voksel boyu, ofset) indexToObject'tedir; sahne
// düğümünün dönüşümü bunun üstüne biner (GridVolume).
//
// İki gerçekleme: NanoVDB (dosyadan, io: vdb_file.h) ve yoğun dizi (testler, yordamsal hacimler).
// Unity karşılığı: Texture3D + VFX Graph SDF/Volume; Unreal: Sparse Volume Texture (SVT).
#pragma once

#include "core/math/transform.h"
#include "core/math/vec.h"
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace photon {

/// Kapalı tam sayı indis kutusu [lo, hi] (iki uç dahil).
struct IndexBox {
    int lo[3] = {0, 0, 0};
    int hi[3] = {-1, -1, -1};
    bool empty() const { return hi[0] < lo[0] || hi[1] < lo[1] || hi[2] < lo[2]; }
};

class VolumeGrid {
public:
    virtual ~VolumeGrid() = default;

    /// Sürekli indis konumunda trilineer değer. Etkin bölgenin dışında arka plan.
    virtual float sample(const Vec3f& indexPos) const = 0;

    /// Etkin değerleri dolaşır: her voksel (lo == hi) ya da sabit değerli etkin karo (geniş kutu)
    /// için bir kez. Majorant ızgarası bununla kurulur.
    virtual void forEachActive(const std::function<void(const IndexBox&, float)>& fn) const = 0;

    /// Bellekteki boyut (arayüzde gösterilir).
    virtual size_t memoryBytes() const = 0;

    const std::string& name() const { return m_name; }
    /// Etkin vokselleri saran kutu (boş ızgarada empty()).
    const IndexBox& activeBox() const { return m_activeBox; }
    /// İndis → nesne uzayı (ızgaranın voksel boyu ve konumu).
    const Transform& indexToObject() const { return m_indexToObject; }
    float background() const { return m_background; }
    float minValue() const { return m_minValue; }
    float maxValue() const { return m_maxValue; }

protected:
    std::string m_name;
    IndexBox m_activeBox;
    Transform m_indexToObject;
    float m_background = 0.0f;
    float m_minValue = 0.0f;
    float m_maxValue = 0.0f;
};

/// Yoğun dizi ızgarası: @p values x en hızlı değişen sırayla (i + nx·(j + ny·k)), (0,0,0) vokseli
/// indis 0'da. Tüm vokseller etkindir; dışarısı 0. Testler ve yordamsal hacimler için.
std::shared_ptr<VolumeGrid> makeDenseGrid(std::string name, int nx, int ny, int nz, std::vector<float> values,
                                          const Transform& indexToObject = Transform());

struct VolumeMajorant;

/// Bir .vdb dosyasındaki ızgaralar (değişmez; sahne kopyaları paylaşır).
struct VolumeAsset {
    std::string path;
    std::vector<std::shared_ptr<const VolumeGrid>> grids;
    /// Majorant önbelleği (GridVolume doldurur; anahtar: ızgara/emisyon seçimi).
    mutable std::mutex cacheMutex;
    mutable std::vector<std::pair<std::string, std::shared_ptr<const VolumeMajorant>>> majorantCache;

    const VolumeGrid* find(const std::string& name) const {
        for (const auto& g : grids)
            if (g && g->name() == name) return g.get();
        return nullptr;
    }
    size_t memoryBytes() const {
        size_t n = 0;
        for (const auto& g : grids) n += g ? g->memoryBytes() : 0;
        return n;
    }
};

} // namespace photon
