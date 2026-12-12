// blue_noise_sampler.h — Mavi gürültü dağılımlı Sobol örnekleyici (Ahmed & Wonka 2020,
// "Screen-Space Blue-Noise Diffusion of Monte Carlo Sampling Error via Hierarchical Ordering of
// Pixels"; pbrt-v4 ZSobolSampler ve Cycles "Blue-Noise" örnekleme deseniyle aynı fikir).
//
// SobolSampler her piksele bağımsız bir karıştırma verir: piksellerin hataları ilişkisizdir, yani
// görüntüdeki gürültü "beyaz"dır (her uzamsal frekansta eşit enerji). Burada ise bütün görüntü TEK
// bir Sobol dizisini paylaşır: pikseller Morton (Z) eğrisi sırasına dizilir ve her piksel dizinin
// ardışık bir bloğunu alır. Komşu 2×2, 4×4, ... piksel blokları dizinin hizalı bloklarına denk
// geldiği için örnekleri birlikte de iyi tabakalanmış bir ağ oluşturur; komşu piksellerin hataları
// birbirini götürür ve hata yüksek frekanslara ("mavi gürültü") itilir. Göz ve gürültü giderici
// (OIDN) yüksek frekanslı hatayı çok daha kolay eler: aynı örnek sayısında, aynı piksel başına
// varyansla görüntü belirgin biçimde daha temiz görünür. Piksel başına yakınsama aynı kalır
// (her piksel yine bir (0, k, 2)-ağı alır).
//
// Z eğrisinin kendi düzeni görüntüde ızgara izi bırakmasın diye Morton indeksi boyut başına
// Owen karıştırmasından geçer: her bit, üstündeki bitlere bağlı bir yazı-turayla çevrilir.
// Hizalı bloklar hizalı kalır (ağ özelliği bozulmaz), blok içindeki sıra rastgele olur.
//
// Kısıt: sıralama piksel başına örnek bütçesini (2^k) baştan bilmek ister; dizi sonradan
// uzatılamaz. Bu yüzden iki kip vardır (Cycles'ın "Pure" ve "First" kipleri gibi):
//   * bütçe = N (son render):   ilk 2^ceil(log2 N) örnek mavi gürültülü dizidendir.
//   * bütçe = 1 (viewport):     yalnız ilk örnek mavi gürültülüdür (etkileşimde 1 örnek + gürültü
//                               giderme tam da bunun en çok işe yaradığı yerdir).
// Bütçeyi aşan örnekler piksel başına Owen-Sobol'a (SobolSampler) düşer; ilerlemeli render
// sınırsız sürebilir ve yansız kalır.
#pragma once

/// @file blue_noise_sampler.h
/// @brief Morton-ordered Owen-scrambled Sobol sampler with blue-noise error distribution.

#include "samplers/sobol_sampler.h"

#include <cstdint>
#include <memory>

namespace photon {

class BlueNoiseSampler final : public Sampler {
public:
    /// @param budgetSpp piksel başına mavi gürültülü örnek bütçesi (2'nin kuvvetine yuvarlanır, ≥ 1)
    /// @param width, height film boyutu (clone() için saklanır)
    BlueNoiseSampler(int budgetSpp, int width, int height, uint64_t seed = 0);

    float get1D() override;
    Vec2f get2D() override;
    std::unique_ptr<Sampler> clone(uint64_t seed) const override;
    void startPixel(int x, int y) override;
    void startSample(int sampleIndex) override;

    /// Mavi gürültülü diziden gelen örnek sayısı (2^k).
    int budget() const { return 1 << m_log2Spp; }

private:
    SobolSampler m_fallback;      ///< bütçeyi aşan örnekler
    uint64_t m_seed;
    uint32_t m_seedHash;          ///< boyut başına karıştırma tohumlarının kökü (pikselden bağımsız)
    int m_budgetSpp, m_width, m_height;
    int m_log2Spp;
    uint32_t m_pixelIndex = 0;    ///< (Morton(x, y) << log2Spp)'nin alt 32 biti
    uint32_t m_blockSeed = 0;     ///< m_seedHash + 32 bite sığmayan üst Morton bitleri
    uint32_t m_revIndex = 0;      ///< reverseBits(m_pixelIndex | örnek): örnek başına bir kez
    uint32_t m_dimension = 0;
    bool m_useFallback = false;
};

} // namespace photon
