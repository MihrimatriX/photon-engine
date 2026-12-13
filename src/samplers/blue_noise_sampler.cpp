// blue_noise_sampler.cpp — Morton sıralı, indeksi Owen karıştırmalı Sobol örnekleyicinin uygulaması
// (Ahmed & Wonka 2020; pbrt-v4 ZSobolSampler'ın hash tabanlı Owen karıştırmalı karşılığı).
// Sobol'ün ilk iki boyutu her "boyut çifti" için yeniden kullanılır (dolgu); boyut çiftleri
// arasındaki bağ, boyuta özgü indeks karıştırması ve Owen tohumlarıyla koparılır.

#include "samplers/blue_noise_sampler.h"
#include "samplers/sobol_bits.h"

#include <algorithm>

namespace photon {

using namespace sobolbits;

namespace {

/// 16 bitin arasına birer sıfır yerleştirir (Morton kodunun yarısı).
uint32_t part1By1(uint32_t v) {
    v &= 0x0000FFFFu;
    v = (v | (v << 8)) & 0x00FF00FFu;
    v = (v | (v << 4)) & 0x0F0F0F0Fu;
    v = (v | (v << 2)) & 0x33333333u;
    v = (v | (v << 1)) & 0x55555555u;
    return v;
}

int ceilLog2(int v) {
    int k = 0;
    while ((1 << k) < v && k < 30) ++k;
    return k;
}

} // namespace

BlueNoiseSampler::BlueNoiseSampler(int budgetSpp, int width, int height, uint64_t seed)
    : m_fallback(seed)
    , m_seed(seed)
    , m_seedHash(mix32(static_cast<uint32_t>(seed) ^ mix32(static_cast<uint32_t>(seed >> 32)) ^ 0x5bd1e995u))
    , m_budgetSpp(budgetSpp)
    , m_width(width)
    , m_height(height)
    , m_log2Spp(std::min(16, ceilLog2(std::max(1, budgetSpp)))) {
    startPixel(0, 0);
}

/// Bir boyut çifti için 2B nokta. SobolSampler::get2D ile aynı üç adım, iki farkla:
///  * indeks pikselin örnek sayacı değil, görüntünün ortak dizisindeki Morton indeksidir;
///  * tohumlar pikselden BAĞIMSIZDIR: pikseller aynı karıştırılmış dizinin farklı bloklarını
///    görür, mavi gürültüyü veren de budur.
/// İndeksin Owen karıştırması (rev ∘ LK ∘ rev) her biti yalnız ÜSTÜNDEKİ bitlere göre çevirir:
/// dizinin hizalı 2^j'lik bloğu yine hizalı bir 2^j'lik bloğa gider. Yani 2×2, 4×4, ... piksel
/// blokları (ve tek pikselin 2^k örneği) ağ olarak kalır, ama blok içinde hangi pikselin hangi
/// örneği aldığı boyuta göre rastgele değişir; Z eğrisinin düzeni görüntüye iz bırakmaz ve boyut
/// çiftleri birbirinden bağımsızlaşır. (Ahmed & Wonka'nın 4 tabanlı basamak permütasyonunun ikili
/// karşılığı; maliyeti piksel başına Owen-Sobol ile aynıdır.)
Vec2f BlueNoiseSampler::get2D() {
    if (m_useFallback) return m_fallback.get2D();
    const uint32_t seed = hashCombine(m_blockSeed, m_dimension++);
    const uint32_t index = reverseBits(laineKarras(m_revIndex, seed));
    const uint32_t x = reverseBits(laineKarras(index, hashCombine(seed, 0x0u)));
    const uint32_t y = reverseBits(laineKarras(reversedSobolDim1(index), hashCombine(seed, 0x1u)));
    return {toUnitFloat(x), toUnitFloat(y)};
}

float BlueNoiseSampler::get1D() {
    if (m_useFallback) return m_fallback.get1D();
    const uint32_t seed = hashCombine(m_blockSeed, m_dimension++);
    const uint32_t index = reverseBits(laineKarras(m_revIndex, seed));
    return toUnitFloat(reverseBits(laineKarras(index, hashCombine(seed, 0x0u))));
}

std::unique_ptr<Sampler> BlueNoiseSampler::clone(uint64_t seed) const {
    return std::make_unique<BlueNoiseSampler>(m_budgetSpp, m_width, m_height, seed);
}

/// Morton indeksi (piksel) << log2Spp | örnek. 32 bite sığmayan üst Morton bitleri (çok büyük
/// film × çok örnek: 4K'da 256 örnekten sonrası) indeksten düşer ve tohuma katılır: o büyüklükteki
/// piksel blokları kendi içinde mavi gürültülü, birbirinden bağımsız olur.
void BlueNoiseSampler::startPixel(int x, int y) {
    m_fallback.startPixel(x, y);
    const uint64_t morton = (static_cast<uint64_t>(part1By1(static_cast<uint32_t>(y))) << 1) |
                            static_cast<uint64_t>(part1By1(static_cast<uint32_t>(x)));
    const uint64_t full = morton << m_log2Spp;
    m_pixelIndex = static_cast<uint32_t>(full);
    const uint32_t high = static_cast<uint32_t>(full >> 32);
    m_blockSeed = high ? hashCombine(m_seedHash, high) : m_seedHash;
    m_revIndex = reverseBits(m_pixelIndex);
    m_dimension = 0;
    m_useFallback = false;
}

void BlueNoiseSampler::startSample(int sampleIndex) {
    const int n = 1 << m_log2Spp;
    m_dimension = 0;
    if (sampleIndex >= n) {
        // Bütçe doldu: piksel başına bağımsız Owen-Sobol dizisi baştan başlar.
        m_useFallback = true;
        m_fallback.startSample(sampleIndex - n);
        return;
    }
    m_useFallback = false;
    m_revIndex = reverseBits(m_pixelIndex | static_cast<uint32_t>(std::max(0, sampleIndex)));
}

} // namespace photon
