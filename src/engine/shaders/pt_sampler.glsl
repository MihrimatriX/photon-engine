// pt_sampler.glsl — GPU rastgele sayı üreteci (PCG32) ve ekran uzayı mavi gürültü (Owen-Sobol + Morton)
// örnekleyicisi. CPU samplers/blue_noise_sampler.cpp ve samplers/sobol_bits.h'nin GLSL 4.60 karşılığı.
// pathtracer_common.glsl içinden dahil edilir.

uint pcgHash(uint v) {
    uint state = v * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

uint initRng(uint px, uint py, uint sampleIdx) {
    uint frameSeed = floatBitsToUint(u.camEndHoriz_p.w);
    uint sTerm = sampleIdx * 9781u + 12345u + frameSeed * 0x9e3779b9u;
    return pcgHash(px + pcgHash(py + pcgHash(sTerm)));
}

float rand1(inout uint state) {
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    uint r = (word >> 22u) ^ word;
    return float(r & 0x00FFFFFFu) * (1.0 / 16777216.0);
}

vec2 rand2(inout uint state) {
    return vec2(rand1(state), rand1(state));
}

// ── Ekran uzayı Mavi Gürültü (Ahmed & Wonka 2020 / Laine–Karras Owen-Sobol) ──
bool g_bnActive = false;
uint g_bnDim = 0u;
uint g_bnRevIndex = 0u;
uint g_bnBlockSeed = 0u;

uint bnMix32(uint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

uint bnHashCombine(uint h, uint v) {
    return bnMix32(h ^ (v + 0x9e3779b9u + (h << 6u) + (h >> 2u)));
}

uint bnPart1By1(uint v) {
    v &= 0x0000FFFFu;
    v = (v | (v << 8u)) & 0x00FF00FFu;
    v = (v | (v << 4u)) & 0x0F0F0F0Fu;
    v = (v | (v << 2u)) & 0x33333333u;
    v = (v | (v << 1u)) & 0x55555555u;
    return v;
}

uint bnLaineKarras(uint x, uint seed) {
    x += seed;
    x ^= x * 0x6c50b47cu;
    x ^= x * 0xb82f1e52u;
    x ^= x * 0xc7afe638u;
    x ^= x * 0x8d22f6e6u;
    return x;
}

// bitfieldReverse(sobolDim1(index)) — 5 adımlı bit-paralel GF(2) Pascal dönüşümü (döngüsüz).
uint bnReversedSobolDim1(uint x) {
    x ^= (x >> 1u) & 0x55555555u;
    x ^= (x >> 2u) & 0x33333333u;
    x ^= (x >> 4u) & 0x0F0F0F0Fu;
    x ^= (x >> 8u) & 0x00FF00FFu;
    x ^= (x >> 16u) & 0x0000FFFFu;
    return x;
}

float bnToUnitFloat(uint x) {
    return float(x >> 8u) * (1.0 / 16777216.0);
}

void initBlueNoise(uint px, uint py, uint sampleIdx) {
    g_bnActive = false;
    g_bnDim = 0u;
    if ((u.flags.w & 128u) == 0u) return;
    uint log2Spp = min(floatBitsToUint(u.camEndFwd_p.w), 16u);
    if (sampleIdx >= (1u << log2Spp)) return;

    uint morton = (bnPart1By1(py) << 1u) | bnPart1By1(px);
    uint lo = morton << log2Spp;
    uint hi = (log2Spp > 0u) ? (morton >> (32u - log2Spp)) : 0u;
    uint frameSeed = floatBitsToUint(u.camEndHoriz_p.w);
    uint seedLo = 12345u ^ (frameSeed * 0x9e3779b9u);
    uint seedHi = frameSeed * 0x7f4a7c15u;
    uint seedHash = bnMix32(seedLo ^ bnMix32(seedHi) ^ 0x5bd1e995u);
    g_bnBlockSeed = (hi != 0u) ? bnHashCombine(seedHash, hi) : seedHash;
    g_bnRevIndex = bitfieldReverse(lo | sampleIdx);
    g_bnActive = true;
}

float sample1D(inout uint rng) {
    if (g_bnActive && g_bnDim < 16u) {
        uint seed = bnHashCombine(g_bnBlockSeed, g_bnDim++);
        uint index = bitfieldReverse(bnLaineKarras(g_bnRevIndex, seed));
        uint x = bitfieldReverse(bnLaineKarras(index, bnHashCombine(seed, 0u)));
        return bnToUnitFloat(x);
    }
    return rand1(rng);
}

vec2 sample2D(inout uint rng) {
    if (g_bnActive && g_bnDim < 16u) {
        uint seed = bnHashCombine(g_bnBlockSeed, g_bnDim++);
        uint index = bitfieldReverse(bnLaineKarras(g_bnRevIndex, seed));
        uint x = bitfieldReverse(bnLaineKarras(index, bnHashCombine(seed, 0u)));
        uint y = bitfieldReverse(bnLaineKarras(bnReversedSobolDim1(index), bnHashCombine(seed, 1u)));
        return vec2(bnToUnitFloat(x), bnToUnitFloat(y));
    }
    return rand2(rng);
}
