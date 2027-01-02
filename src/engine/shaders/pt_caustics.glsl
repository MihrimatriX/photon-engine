// pt_caustics.glsl — Kostikler: camın, sıvının ve aynanın bir yüzeye düşürdüğü ışık (foton haritası).
//
// Kamera yolu bu ışığı ancak rastgele bir sekme camdan geçip küçük ışığa isabet ederse bulur; nokta ışıkta hiç
// bulamaz. Burada her örnekten önce ışıklardan kırıcı ve yansıtıcı cisimlere doğru fotonlar atılır (caustics.comp),
// cisimden çıkıp ilk değdikleri yüzeye yazılır, yol izleyici de o yüzeyde yakındakileri toplar
// (Jensen 1996; Hachisuka, Ogaki, Jensen 2008: yarıçap örnekle birlikte küçülür, sapma sıfıra gider).
//
// Çift sayım olmaz: bir yol "yüzey → kostik cisimler (≥ 1) → ışık" diye bitiyorsa yalnız fotonlarındır.
// Yol izleyici böyle bir zincirde ışığa isabeti ve cisim üstündeki ışık örneğini saymaz (causticChain).

const uint FEAT_CAUSTICS = 8u;
const float CAUSTIC_ROUGHNESS = 0.2;   // üstünde parıltı geniştir, yol izleyici yeter (vulkan_device.cpp ile aynı)
const uint CAUSTIC_GATHER_MAX = 48u;   // hücre başına okunan foton; fazlası oranla ölçeklenir

struct CausticPhoton {
    vec4 p_next; // xyz=konum, w=uintBits(listedeki sonraki + 1)
    uvec4 data;  // x=geliş yönü, y=normal (22 bit) | cisim sayısı << 22 | ışık grubu << 27, z=en büyük kanal (floatBits), w=renk
};

layout(set = 0, binding = 27, std430) buffer CausticGridBuf { uint causticGrid[]; };      // hücre başına ilk foton + 1, sayı
layout(set = 0, binding = 28, std430) buffer CausticPhotonBuf { CausticPhoton causticPhotons[]; };
layout(set = 0, binding = 29, std430) readonly buffer CausticInfoBuf {
    uvec4 causticInfo;    // x=hedef kutu, y=örnek başına foton, z=ızgara maskesi
    vec4 causticParams;   // x=ilk yarıçap
    vec4 causticTargets[]; // kutu başına: alt köşe + birikimli olasılık, üst köşe + olasılık
};

// Mat bir yüzeye kostik düşürebilen malzeme mi? Karar noktaya özgüdür (pürüzlülük haritası, kir), yöne bağlı değildir.
bool isCausticCaster(ResolvedMat rm) {
    if (rm.type == 3u) return true;
    if (rm.roughness > CAUSTIC_ROUGHNESS) return false;
    if (rm.type == 2u) return !rm.thinWalled;
    return rm.type == 0u && rm.subsurface <= 0.0 && max(rm.metallic, rm.specTrans) >= 0.5;
}

float causticRadius(uint sampleIdx) { return causticParams.x * pow(float(sampleIdx) + 1.0, -1.0 / 6.0); }

uint causticCell(ivec3 c) {
    return pcgHash(uint(c.x) + pcgHash(uint(c.y) + pcgHash(uint(c.z)))) & causticInfo.z;
}

// Sekizyüzlü eşleme: birim yön ↔ 2 × bits.
uint packOct(vec3 v, uint bits) {
    v /= abs(v.x) + abs(v.y) + abs(v.z);
    vec2 e = v.z >= 0.0 ? v.xy : (1.0 - abs(v.yx)) * vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
    float m = float((1u << bits) - 1u);
    uvec2 q = uvec2(clamp(e * 0.5 + 0.5, 0.0, 1.0) * m + 0.5);
    return q.x | (q.y << bits);
}

vec3 unpackOct(uint p, uint bits) {
    uint mask = (1u << bits) - 1u;
    vec2 e = vec2(float(p & mask), float((p >> bits) & mask)) / float(mask) * 2.0 - 1.0;
    vec3 v = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    float t = max(-v.z, 0.0);
    v.xy += vec2(v.x >= 0.0 ? -t : t, v.y >= 0.0 ? -t : t);
    return normalize(v);
}

// Fotonu yazar ve ızgaranın listesine ekler. @p slot yalnız bu fotonundur.
void storeCausticPhoton(uint slot, float radius, vec3 p, vec3 wi, vec3 n, vec3 flux, uint hops, uint group) {
    float m = max(flux.r, max(flux.g, flux.b));
    if (!(m > 0.0) || isinf(m) || !isFiniteVec3(flux)) return;
    uvec3 c = uvec3(flux / m * 1023.0 + 0.5);
    uint cell = causticCell(ivec3(floor(p / (2.0 * radius)))) * 2u;
    causticPhotons[slot].data = uvec4(packOct(wi, 16u), packOct(n, 11u) | (min(hops, 31u) << 22u) | (min(group, 31u) << 27u),
                                      floatBitsToUint(m), c.r | (c.g << 10u) | (c.b << 20u));
    uint prev = atomicExchange(causticGrid[cell], slot + 1u);
    causticPhotons[slot].p_next = vec4(p, uintBitsToFloat(prev));
    atomicAdd(causticGrid[cell + 1u], 1u);
}

// Yüzeye düşen kostik ışığın wo yönündeki payı, loblarına ayrılmış. @p group < 0: bütün ışık grupları.
vec3 gatherCaustics(ResolvedMat rm, vec3 wo, SurfHit sh, uint sampleIdx, uint bounce, int group,
                    out vec3 diff, out vec3 spec, out vec3 trans) {
    diff = spec = trans = vec3(0.0);
    float r = causticRadius(sampleIdx);
    float inv = 1.0 / (2.0 * r);
    vec3 ng = dot(sh.ng, sh.ng) > 1e-12 ? normalize(sh.ng) : sh.n;
    ivec3 base = ivec3(floor(sh.p * inv - 0.5));
    for (int k = 0; k < 8; ++k) {
        ivec3 c = base + ivec3(k & 1, (k >> 1) & 1, k >> 2);
        uint cell = causticCell(c) * 2u;
        uint next = causticGrid[cell];
        if (next == 0u) continue;
        uint seen = 0u;
        vec3 d0 = vec3(0.0), s0 = vec3(0.0), t0 = vec3(0.0);
        for (; next != 0u && seen < CAUSTIC_GATHER_MAX; ++seen) {
            CausticPhoton ph = causticPhotons[next - 1u];
            next = floatBitsToUint(ph.p_next.w);
            vec3 d = ph.p_next.xyz - sh.p;
            float q = dot(d, d) / (r * r);
            if (q >= 1.0 || any(notEqual(ivec3(floor(ph.p_next.xyz * inv)), c))) continue;
            if (group >= 0 && int(ph.data.y >> 27u) != group) continue;
            if (bounce + ((ph.data.y >> 22u) & 31u) >= u.counts.w) continue;
            if (abs(dot(unpackOct(ph.data.y & 0x3FFFFFu, 11u), ng)) < 0.8) continue;
            vec3 wi = unpackOct(ph.data.x, 16u);
            vec3 f, fd, fs, ft;
            float pdf;
            evalBsdf(rm, wo, wi, sh, f, pdf, fd, fs, ft);
            // Yoğunluk geometrik yüzeyedir; normal haritalı yüzeyde kosinüs gölgeleme normaline çevrilir.
            float w = 2.0 * (1.0 - q) * uintBitsToFloat(ph.data.z) * min(abs(dot(wi, sh.n)) / max(abs(dot(wi, ng)), 0.05), 4.0);
            vec3 flux = vec3(float(ph.data.w & 1023u), float((ph.data.w >> 10u) & 1023u), float(ph.data.w >> 20u)) * (w / 1023.0);
            d0 += flux * fd;
            s0 += flux * fs;
            t0 += flux * ft;
        }
        float scale = float(causticGrid[cell + 1u]) / float(seen);
        diff += d0 * scale;
        spec += s0 * scale;
        trans += t0 * scale;
    }
    float norm = 1.0 / (PI * r * r);
    diff *= norm;
    spec *= norm;
    trans *= norm;
    vec3 sum = diff + spec + trans;
    if (!isFiniteVec3(sum)) {
        diff = spec = trans = vec3(0.0);
        return vec3(0.0);
    }
    return sum;
}
