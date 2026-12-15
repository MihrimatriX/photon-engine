// pt_volumes.glsl — Heterojen ızgara hacimleri (3B DDA majorant yürüyüşü, Woodcock delta izleme,
// oran izleme geçirgenliği ve kara cisim + doğrudan hacim emisyonu). CPU volumes/grid_volume.cpp
// ve volume_set.cpp'nin GLSL karşılığı. Doğrudan SSBO okuma ve döngüsüz kara cisim ile düşük
// register baskısı hedeflenir.

const float VOL_STEFAN_BOLTZMANN = 5.670373e-8 * 1e-6 / PI;

// CIE 1931 Planckian locus (800K..12000K) 6. derece Horner uyumu (döngüsüz, maks hata ~0.016).
vec3 volBlackbodyColor(float kelvin) {
    float T = clamp(kelvin, 800.0, 12000.0);
    float u = log(T * (1.0 / 800.0)) * (1.0 / 2.7080502); // log(15)
    float x = (((((1.387755 * u - 5.2313755) * u + 6.8183461) * u - 3.0951853) * u - 0.0142338) * u - 0.2583678) * u + 0.6646044;
    float y = (((((-1.0087169 * u + 0.6595463) * u + 3.5217017) * u - 4.982879) * u + 1.6457705) * u + 0.1033181) * u + 0.3373414;
    y = max(y, 1e-4);
    float X = x / y;
    float Z = (1.0 - x - y) / y;
    vec3 rgb = vec3(
         3.2404542 * X - 1.5371385 - 0.4985314 * Z,
        -0.9692660 * X + 1.8760108 + 0.0415560 * Z,
         0.0556434 * X - 0.2040259 + 1.0572252 * Z
    );
    rgb = max(rgb, vec3(0.0));
    float lum = luminance(rgb);
    return lum > 0.0 ? (rgb / lum) : vec3(1.0);
}

float sampleVolGrid(uint volIdx, uint off, vec3 pi) {
    if (off == 0xFFFFFFFFu) return 0.0;
    uvec3 res = volumes[volIdx].voxRes_densOff.xyz;
    vec3 p = (pi - volumes[volIdx].voxOrigin_density.xyz) * volumes[volIdx].voxScale_aniso.xyz;
    vec3 hi = vec3(res) - vec3(1.0);
    if (any(lessThan(p, vec3(0.0))) || any(greaterThan(p, hi))) return 0.0;
    ivec3 i0 = clamp(ivec3(floor(p)), ivec3(0), ivec3(res) - ivec3(1));
    ivec3 i1 = min(i0 + ivec3(1), ivec3(res) - ivec3(1));
    vec3 f = clamp(p - vec3(i0), vec3(0.0), vec3(1.0));
    uint rx = res.x;
    uint rxy = res.x * res.y;
    uint z0 = uint(i0.z) * rxy, z1 = uint(i1.z) * rxy;
    uint y0 = uint(i0.y) * rx,  y1 = uint(i1.y) * rx;
    uint x0 = uint(i0.x),       x1 = uint(i1.x);

    float c00 = mix(volData[off + x0 + y0 + z0], volData[off + x1 + y0 + z0], f.x);
    float c10 = mix(volData[off + x0 + y1 + z0], volData[off + x1 + y1 + z0], f.x);
    float c01 = mix(volData[off + x0 + y0 + z1], volData[off + x1 + y0 + z1], f.x);
    float c11 = mix(volData[off + x0 + y1 + z1], volData[off + x1 + y1 + z1], f.x);
    return mix(mix(c00, c10, f.y), mix(c01, c11, f.y), f.z);
}

// Ortak 3B DDA yürütücü: modeTrans=false → Woodcock delta + emisyon (dönüş = hitT / INF_T),
// modeTrans=true → oran izleme geçirgenliği (dönüş = T ∈ [0,1]).
float volMarch(uint volIdx, vec3 o, vec3 d, float tMax, bool modeTrans,
               bool wantEmit, float emitStop, inout uint vrng, inout vec3 emitAcc) {
    uint densOff = volumes[volIdx].voxRes_densOff.w;
    float density = volumes[volIdx].voxOrigin_density.w;
    if (modeTrans && (densOff == 0xFFFFFFFFu || density <= 0.0)) return 1.0;

    vec4 r0 = volumes[volIdx].w2iRow0;
    vec4 r1 = volumes[volIdx].w2iRow1;
    vec4 r2 = volumes[volIdx].w2iRow2;
    vec3 oi = vec3(dot(r0.xyz, o) + r0.w, dot(r1.xyz, o) + r1.w, dot(r2.xyz, o) + r2.w);
    vec3 di = vec3(dot(r0.xyz, d), dot(r1.xyz, d), dot(r2.xyz, d));

    vec3 lo = volumes[volIdx].lo_cell.xyz;
    float cellSz = volumes[volIdx].lo_cell.w;
    ivec3 res = ivec3(volumes[volIdx].majRes_off.xyz);
    vec3 aHi = lo + vec3(res) * cellSz;

    float t0 = 0.0;
    float t1 = tMax;
    for (int a = 0; a < 3; ++a) {
        if (abs(di[a]) < 1e-30) {
            if (oi[a] < lo[a] || oi[a] > aHi[a]) return modeTrans ? 1.0 : INF_T;
            continue;
        }
        float inv = 1.0 / di[a];
        float ta = (lo[a] - oi[a]) * inv;
        float tb = (aHi[a] - oi[a]) * inv;
        t0 = max(t0, min(ta, tb));
        t1 = min(t1, max(ta, tb));
        if (!(t0 < t1)) return modeTrans ? 1.0 : INF_T;
    }

    uint majOff = volumes[volIdx].majRes_off.w;
    bool doEmit = !modeTrans && wantEmit && ((volumes[volIdx].emitOff_tempOff_fl.z & 1u) != 0u);
    float emitFloor = uintBitsToFloat(volumes[volIdx].emitOff_tempOff_fl.w);

    vec3 pEnter = oi + di * t0;
    ivec3 cell, stepA;
    vec3 tNext, tDelta;
    for (int a = 0; a < 3; ++a) {
        cell[a] = clamp(int(floor((pEnter[a] - lo[a]) / cellSz)), 0, res[a] - 1);
        if (di[a] > 1e-30) {
            stepA[a] = 1;
            tNext[a] = (lo[a] + float(cell[a] + 1) * cellSz - oi[a]) / di[a];
            tDelta[a] = cellSz / di[a];
        } else if (di[a] < -1e-30) {
            stepA[a] = -1;
            tNext[a] = (lo[a] + float(cell[a]) * cellSz - oi[a]) / di[a];
            tDelta[a] = -cellSz / di[a];
        } else {
            stepA[a] = 0;
            tNext[a] = INF_T;
            tDelta[a] = INF_T;
        }
    }

    float T = 1.0;
    float t = t0;
    int maxSteps = res.x + res.y + res.z + 3;
    for (int s = 0; s < maxSteps && t < t1; ++s) {
        int axis = tNext.x < tNext.y ? (tNext.x < tNext.z ? 0 : 2) : (tNext.y < tNext.z ? 1 : 2);
        float tEnd = min(tNext[axis], t1);
        uint cIdx = uint(cell.x) + uint(res.x) * (uint(cell.y) + uint(res.y) * uint(cell.z));
        float packed = volData[majOff + cIdx];
        bool cellEmit = packed < 0.0;
        float realMaj = cellEmit ? (-packed - 1.0) : packed;
        float sig = density * realMaj;
        if (doEmit && cellEmit) sig = max(sig, emitFloor);

        if (sig > 0.0 && tEnd > t) {
            float tt = t;
            for (int iter = 0; iter < 512; ++iter) {
                tt -= log(max(1.0 - rand1(vrng), 1e-12)) / sig;
                if (!(tt < tEnd)) break;
                if (!modeTrans && emitStop >= 0.0 && tt > emitStop) return INF_T;
                vec3 pi = oi + di * tt;
                float densVal = sampleVolGrid(volIdx, densOff, pi);
                float st = density * max(0.0, densVal);
                if (modeTrans) {
                    T *= 1.0 - min(1.0, st / sig);
                    if (T < 0.1) {
                        if (rand1(vrng) * 0.1 >= T) return 0.0;
                        T = 0.1;
                    }
                    if (T <= 0.0) return 0.0;
                } else {
                    if (doEmit && (emitStop < 0.0 || tt <= emitStop)) {
                        vec3 em = vec3(0.0);
                        float emitStr = volumes[volIdx].albedo_emitStr.w;
                        if (emitStr > 0.0) {
                            uint eOff = volumes[volIdx].emitOff_tempOff_fl.x;
                            float eVal = (eOff != 0xFFFFFFFFu) ? sampleVolGrid(volIdx, eOff, pi) : densVal;
                            if (eVal > 0.0) em += volumes[volIdx].emitCol_bbInt.rgb * (emitStr * eVal);
                        }
                        uint tOff = volumes[volIdx].emitOff_tempOff_fl.y;
                        float bbInt = volumes[volIdx].emitCol_bbInt.w;
                        if (tOff != 0xFFFFFFFFu && bbInt > 0.0) {
                            float rawT = sampleVolGrid(volIdx, tOff, pi);
                            float tempK = volumes[volIdx].tOff_pad.x + volumes[volIdx].bbTint_tScale.w * rawT;
                            if (tempK > 1.0) {
                                float t2 = tempK * tempK;
                                em += volBlackbodyColor(tempK) * volumes[volIdx].bbTint_tScale.rgb *
                                      (bbInt * VOL_STEFAN_BOLTZMANN * t2 * t2);
                            }
                        }
                        emitAcc += em / sig;
                    }
                    if (st > 0.0 && rand1(vrng) * sig < st) return tt;
                }
            }
        }
        t = max(t, tEnd);
        if (tEnd >= t1) break;
        cell[axis] += stepA[axis];
        if (cell[axis] < 0 || cell[axis] >= res[axis]) break;
        tNext[axis] += tDelta[axis];
    }
    return modeTrans ? T : INF_T;
}

void sampleVolumes(vec3 o, vec3 d, float tMax, inout uint rng,
                   out int hitVolIdx, out float hitT, out vec3 volEmit) {
    hitVolIdx = -1;
    hitT = INF_T;
    volEmit = vec3(0.0);
    uint volCount = floatBitsToUint(u.camEndVert_p.w);
    if (volCount == 0u) return;

    uint baseSeed = pcgHash(rng ^ floatBitsToUint(o.x) ^ pcgHash(floatBitsToUint(o.y) ^ floatBitsToUint(o.z)));
    rng = pcgHash(rng + 0x9e3779b9u);

    float bestT = tMax;
    int bestV = -1;
    bool anyEmissive = false;
    uint numPasses = (volCount == 1u) ? 1u : 2u;
    for (uint pass = 0u; pass < numPasses; ++pass) {
        if (pass == 1u && !anyEmissive) break;
        for (uint i = 0u; i < volCount; ++i) {
            bool isEm = (volumes[i].emitOff_tempOff_fl.z & 1u) != 0u;
            if (pass == 1u && !isEm) continue;
            if (pass == 0u && isEm) anyEmissive = true;
            uint vrng = (volCount == 1u) ? baseSeed : pcgHash(baseSeed + i * 0x9e3779b9u);
            vec3 acc = vec3(0.0);
            bool recordEmit = (volCount == 1u) || (pass == 1u);
            float stop = (pass == 1u) ? bestT : -1.0;
            float t = volMarch(i, o, d, bestT, false, isEm, stop, vrng, acc);
            if (recordEmit) volEmit += acc;
            if (pass == 0u && t < bestT) {
                bestT = t;
                bestV = int(i);
            }
        }
    }
    if (bestV >= 0) {
        hitVolIdx = bestV;
        hitT = bestT;
    }
}

float traceVolumeTransmittance(vec3 o, vec3 d, float tMax, inout uint rng) {
    uint volCount = floatBitsToUint(u.camEndVert_p.w);
    if (volCount == 0u) return 1.0;
    uint baseSeed = pcgHash(rng ^ floatBitsToUint(o.x) ^ pcgHash(floatBitsToUint(o.y) ^ floatBitsToUint(o.z)));
    rng = pcgHash(rng + 0x9e3779b9u);
    float T = 1.0;
    vec3 dummy = vec3(0.0);
    for (uint i = 0u; i < volCount; ++i) {
        uint vrng = pcgHash(baseSeed + i * 0x9e3779b9u);
        T *= volMarch(i, o, d, tMax, true, false, -1.0, vrng, dummy);
        if (T <= 0.0) return 0.0;
    }
    return T;
}
