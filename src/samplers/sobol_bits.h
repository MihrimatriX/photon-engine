// sobol_bits.h — Sobol örnekleyicilerinin ortak bit işlemleri: bit ters çevirme, Sobol'ün ilk iki
// boyutu (bayt tablolu), Laine–Karras (Owen) karıştırması ve tamsayı karmaları.
// SobolSampler (piksel başına bağımsız karıştırma) ve BlueNoiseSampler (Morton sıralı, hatayı
// ekran uzayında mavi gürültü olarak dağıtan) aynı yapı taşlarını buradan alır; işlevler
// satır içidir (örnekleyici render süresinin ölçülebilir bir payıdır).
#pragma once

#include <cstdint>

namespace photon::sobolbits {


/// 32 bitin sırasını ters çevirir (bit 0 ↔ bit 31, ...). Böl-ve-yönet: baytların sırası
/// ters çevrilir (bswap), sonra her bayt içinde 4'lü, 2'li ve komşu bit grupları yer değiştirir.
/// Grup takasları birbirinden bağımsız olduğu için sıra sonucu değiştirmez.
inline uint32_t reverseBits(uint32_t x) {
#if defined(__GNUC__) || defined(__clang__)
    x = __builtin_bswap32(x); // 8'li ve 16'lı grupların takası tek komutta
#else
    x = ((x >> 8) & 0x00FF00FFu) | ((x & 0x00FF00FFu) << 8);
    x = (x >> 16) | (x << 16);
#endif
    x = ((x >> 1) & 0x55555555u) | ((x & 0x55555555u) << 1);
    x = ((x >> 2) & 0x33333333u) | ((x & 0x33333333u) << 2);
    x = ((x >> 4) & 0x0F0F0F0Fu) | ((x & 0x0F0F0F0Fu) << 4);
    return x;
}

/// Sobol boyut 1. İlkel polinom x + 1, yön sayıları v_k = v_{k-1} ^ (v_{k-1} >> 1),
/// v_0 = 2^31. Bu, Pascal üçgeninin mod 2 hali olan üreteç matrisidir
/// (0x80000000, 0xC0000000, 0xA0000000, 0xF0000000, 0x88000000, ...).
/// Sonuç: indeksin 1 olan her biti k için v_k'lerin XOR'u.
inline uint32_t sobolDim1(uint32_t index) {
    uint32_t result = 0;
    for (uint32_t v = 0x80000000u; index != 0; index >>= 1, v ^= v >> 1) {
        if (index & 1u) result ^= v;
    }
    return result;
}

/// reverseBits(sobolDim1(i)) bayt tablolarıyla. Sobol üreteci GF(2) üzerinde doğrusaldır
/// (s(a ^ b) = s(a) ^ s(b)), bit ters çevirme de öyle; bu yüzden 32 bitlik indeks dört bayta
/// bölünür ve her baytın katkısı önceden hesaplanmış tablodan XOR'lanır. Karıştırılmış indeks
/// rastgele 32 bit olduğu için döngü her çağrıda ~32 tur ve tahmin edilemez dallanma demekti
/// (profilde örnekleyici render süresinin ~%28'iydi).
struct ReversedSobolDim1Table {
    uint32_t t[4][256];
    ReversedSobolDim1Table() {
        for (int k = 0; k < 4; ++k)
            for (uint32_t b = 0; b < 256; ++b) t[k][b] = reverseBits(sobolDim1(b << (8 * k)));
    }
};

inline uint32_t reversedSobolDim1(uint32_t index) {
    static const ReversedSobolDim1Table tab;
    return tab.t[0][index & 0xFFu] ^ tab.t[1][(index >> 8) & 0xFFu] ^ tab.t[2][(index >> 16) & 0xFFu] ^
           tab.t[3][index >> 24];
}

/// Laine–Karras permütasyonu (Burley 2020'nin iyileştirilmiş sabitleri). Çift sayılarla
/// çarpıp XOR'lamak, çıktının k. bitinin yalnızca girdinin ≤ k bitlerine bağlı olmasını
/// sağlar. Bit sırası ters çevrilmiş bir sayıda bu tam olarak Owen karıştırmasıdır:
/// her bit, kendinden daha "anlamlı" bitlerin belirlediği bir yazı-turaya göre çevrilir.
inline uint32_t laineKarras(uint32_t x, uint32_t seed) {
    x += seed;
    x ^= x * 0x6c50b47cu;
    x ^= x * 0xb82f1e52u;
    x ^= x * 0xc7afe638u;
    x ^= x * 0x8d22f6e6u;
    return x;
}

/// lowbias32 (C. Wellons): iyi çığ etkili 32-bit tamsayı karması.
inline uint32_t mix32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

/// Mevcut karmaya yeni bir değer katar (boost::hash_combine kalıbı; 0x9e3779b9 = 2^32/φ,
/// altın oran sabiti). Sonuç mix32'den geçirilir ki benzer girdiler ilişkisiz tohum versin.
inline uint32_t hashCombine(uint32_t h, uint32_t v) {
    return mix32(h ^ (v + 0x9e3779b9u + (h << 6) + (h >> 2)));
}

/// Üst 24 bit × 2^-24: float'ta tam temsil edilir ve en fazla 1 - 2^-24 olur (asla 1.0).
inline float toUnitFloat(uint32_t x) { return static_cast<float>(x >> 8) * 0x1p-24f; }


} // namespace photon::sobolbits
