// sobol_sampler.cpp — Burley 2020 hash tabanlı Owen karıştırmalı Sobol örnekleyicisinin uygulaması.
// Yalnızca Sobol'ün ilk iki boyutu kullanılır (bit ters çevirme + Pascal üçgeni
// üreteci); daha yüksek boyutlar her çağrıda bağımsız karıştırma ile "dolgu" yapılır.

#include "samplers/sobol_sampler.h"
#include "samplers/sobol_bits.h"

namespace photon {

using namespace sobolbits;

SobolSampler::SobolSampler(uint64_t seed) : m_seed(seed) {
    startPixel(0, 0);
}

/// Bir boyut için 2B nokta (Burley 2020, Listing 3 "shuffled_scrambled_sobol2d"):
///  1) Bu (piksel, boyut) için bağımsız bir tohum türet.
///  2) Örnek indeksini Owen-karıştır (shuffle). Karıştırma yüksek bitleri yalnızca
///     daha yüksek bitlere göre değiştirdiği için ilk 2^k indeks, Sobol dizisinin hizalı
///     bir 2^k'lık bloğuna gider → her 2'nin kuvveti ön-ek yine iyi tabakalanmış bir ağdır
///     ((0,2)-ağı). Farklı boyutlar farklı karıştırma aldığı için birbirinden bağımsızdır.
///  3) Sobol boyut 0 ve 1'i hesapla, her koordinatı kendi tohumuyla Owen-karıştır.
///     Owen karıştırması ağ özelliğini korur ama sonucu rastgele (yansız) yapar.
///
/// Uygulama, iç içe düzgün karıştırmanın tanımını (NUS(x) = rev(LK(rev(x)))) açarak gereksiz
/// bit ters çevirmelerini sadeleştirir; sonuç tanımla bit bit aynıdır (test_sobol.cpp
/// MatchesReferenceDefinitionBitExact):
///   index = NUS(m_index)          = rev(LK(rev(m_index), seed))    — rev(m_index) örnek başına bir kez
///   x     = NUS(sobol0(index))    = rev(LK(index, s0))             — sobol0 = rev, rev∘rev = birim
///   y     = NUS(sobol1(index))    = rev(LK(rev(sobol1(index)), s1)) — rev∘sobol1 bayt tablolarından
Vec2f SobolSampler::get2D() {
    const uint32_t seed = hashCombine(m_pixelHash, m_dimension++);
    const uint32_t index = reverseBits(laineKarras(m_revIndex, seed));
    const uint32_t x = reverseBits(laineKarras(index, hashCombine(seed, 0x0u)));
    const uint32_t y = reverseBits(laineKarras(reversedSobolDim1(index), hashCombine(seed, 0x1u)));
    return {toUnitFloat(x), toUnitFloat(y)};
}

float SobolSampler::get1D() {
    // 1B istek de bir 2B boyut harcar (boyut numaralaması değişmesin) ama y hiç hesaplanmaz:
    // değer get2D().x ile bit bit aynıdır.
    const uint32_t seed = hashCombine(m_pixelHash, m_dimension++);
    const uint32_t index = reverseBits(laineKarras(m_revIndex, seed));
    return toUnitFloat(reverseBits(laineKarras(index, hashCombine(seed, 0x0u))));
}

std::unique_ptr<Sampler> SobolSampler::clone(uint64_t seed) const {
    return std::make_unique<SobolSampler>(seed);
}

// Piksel karması = karma(tohum, x, y): her piksel kendi karıştırmasını alır. Komşu piksellerin
// hataları ilişkisiz olur ve yapısal desen (moiré) yerine ince gürültü görünür.
void SobolSampler::startPixel(int x, int y) {
    uint32_t h = mix32(static_cast<uint32_t>(m_seed) ^ mix32(static_cast<uint32_t>(m_seed >> 32)));
    h = hashCombine(h, static_cast<uint32_t>(x));
    m_pixelHash = hashCombine(h, static_cast<uint32_t>(y));
    m_index = 0;
    m_revIndex = 0;
    m_dimension = 0;
}

void SobolSampler::startSample(int sampleIndex) {
    m_index = static_cast<uint32_t>(sampleIndex);
    m_revIndex = reverseBits(m_index);
    m_dimension = 0;
}

std::unique_ptr<Sampler> createSobolSampler(uint64_t seed) {
    return std::make_unique<SobolSampler>(seed);
}

} // namespace photon
