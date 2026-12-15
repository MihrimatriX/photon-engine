// pt_materials_ext.glsl — İnce film girişimi (Airy), anizotropik GGX (Heitz 2018 VNDF), teğet
// çerçevesi + ensureValidReflection, metalik pullar (3B Voronoi), yüzey altı saçılma (Chiang 2016)
// ve Henyey–Greenstein faz fonksiyonu. CPU materials/fresnel.h, disney.cpp, phase.h karşılığı.
// pathtracer_common.glsl içinden dahil edilir.

// ── Karmaşık sayı işlemleri (vec2: x=gerçel, y=sanal) ──
vec2 cMul(vec2 a, vec2 b) {
    return vec2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

vec2 cDiv(vec2 a, vec2 b) {
    float d = max(dot(b, b), 1e-20);
    return vec2(a.x * b.x + a.y * b.y, a.y * b.x - a.x * b.y) / d;
}

vec2 cSqrt(vec2 z) {
    float r = length(z);
    float re = sqrt(max(0.0, 0.5 * (r + z.x)));
    float im = sqrt(max(0.0, 0.5 * (r - z.x)));
    return vec2(re, z.y < 0.0 ? -im : im);
}

float cNorm(vec2 z) {
    return dot(z, z);
}

// Gulbrandsen 2014: r (=F0) ve kenar tonu g'den karmaşık metal kırılma indisi n + ik.
vec2 gulbrandsenIor(float r, float g) {
    r = clamp(r, 0.0, 0.99);
    g = clamp(g, 0.0, 1.0);
    float sr = sqrt(r);
    float nMin = (1.0 - r) / (1.0 + r);
    float nMax = (1.0 + sr) / (1.0 - sr);
    float n = g * nMin + (1.0 - g) * nMax;
    float k2 = (r * (n + 1.0) * (n + 1.0) - (n - 1.0) * (n - 1.0)) / (1.0 - r);
    return vec2(n, sqrt(max(0.0, k2)));
}

// Airy ince film yansıması: ortam n1 → film (n2, thicknessNm) → karmaşık taban n3.
float thinFilmReflectance(float cos1, float n1, float n2, vec2 n3, float thicknessNm, float lambdaNm) {
    cos1 = clamp(cos1, 0.0, 1.0);
    float sin1sq = 1.0 - cos1 * cos1;
    float sin2sq = (n1 / n2) * (n1 / n2) * sin1sq;
    if (sin2sq >= 1.0) return 1.0;
    float cos2 = sqrt(1.0 - sin2sq);
    vec2 n3sq = cMul(n3, n3);
    vec2 cos3 = cSqrt(vec2(1.0, 0.0) - cDiv(vec2(n1 * n1 * sin1sq, 0.0), n3sq));
    float r12s = (n1 * cos1 - n2 * cos2) / (n1 * cos1 + n2 * cos2);
    float r12p = (n2 * cos1 - n1 * cos2) / (n2 * cos1 + n1 * cos2);
    vec2 n3c3 = cMul(n3, cos3);
    vec2 r23s = cDiv(vec2(n2 * cos2, 0.0) - n3c3, vec2(n2 * cos2, 0.0) + n3c3);
    vec2 n3c2 = n3 * cos2;
    vec2 n2c3 = cos3 * n2;
    vec2 r23p = cDiv(n3c2 - n2c3, n3c2 + n2c3);
    float delta = 4.0 * PI * n2 * thicknessNm * cos2 / lambdaNm;
    vec2 e = vec2(cos(delta), sin(delta));
    vec2 r23se = cMul(r23s, e);
    vec2 r23pe = cMul(r23p, e);
    vec2 rs = cDiv(vec2(r12s, 0.0) + r23se, vec2(1.0, 0.0) + r12s * r23se);
    vec2 rp = cDiv(vec2(r12p, 0.0) + r23pe, vec2(1.0, 0.0) + r12p * r23pe);
    return clamp(0.5 * (cNorm(rs) + cNorm(rp)), 0.0, 1.0);
}

// Kanal başına 3 dalga boyunun ortalaması (materials/fresnel.h thinFilmRGB: R=610/640/670, G=515/540/565, B=440/465/490).
vec3 thinFilmRGB(float cos1, float filmIor, vec2 n3R, vec2 n3G, vec2 n3B, float thicknessNm) {
    vec3 outC = vec3(0.0);
    for (int c = 0; c < 3; ++c) {
        vec2 n3 = (c == 0) ? n3R : ((c == 1) ? n3G : n3B);
        float l0 = (c == 0) ? 610.0 : ((c == 1) ? 515.0 : 440.0);
        float dl = (c == 0) ? 30.0 : 25.0;
        float s = 0.0;
        for (int k = 0; k < 3; ++k) {
            s += thinFilmReflectance(cos1, 1.0, filmIor, n3, thicknessNm, l0 + dl * float(k));
        }
        outC[c] = s * (1.0 / 3.0);
    }
    return outC;
}

// Tam yalıtkan Fresnel (core/math/utils.h fresnelDielectric).
float fresnelDielectricExact(float cosI, float etaI, float etaT) {
    cosI = clamp(cosI, -1.0, 1.0);
    if (cosI <= 0.0) {
        float tmp = etaI;
        etaI = etaT;
        etaT = tmp;
        cosI = abs(cosI);
    }
    float sinI = sqrt(max(0.0, 1.0 - cosI * cosI));
    float sinT = (etaI / etaT) * sinI;
    if (sinT >= 1.0) return 1.0;
    float cosT = sqrt(max(0.0, 1.0 - sinT * sinT));
    float rs = (etaT * cosI - etaI * cosT) / (etaT * cosI + etaI * cosT);
    float rp = (etaI * cosI - etaT * cosT) / (etaI * cosI + etaT * cosT);
    return 0.5 * (rs * rs + rp * rp);
}

// İnce duvarlı cam / sabun köpüğü yansıması (materials/dielectric.cpp thinWallReflectance).
vec3 dielectricThinWallReflectance(float cosT, float ior, float filmThickness) {
    cosT = clamp(abs(cosT), 0.0, 1.0);
    if (filmThickness > 0.0) {
        return thinFilmRGB(cosT, ior, vec2(1.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 0.0), filmThickness);
    }
    float R = fresnelDielectricExact(cosT, 1.0, ior);
    return vec3(2.0 * R / (1.0 + R));
}

// ── Teğet çerçevesi ve normal haritası yansıma tutarlılığı (F5.3) ──
void shadingFrame(vec3 nIn, vec3 tangentIn, float tangentSign, out vec3 s, out vec3 t) {
    vec3 n = dot(nIn, nIn) > 0.0 ? normalize(nIn) : vec3(0.0, 1.0, 0.0);
    vec3 tv = tangentIn - n * dot(tangentIn, n);
    if (dot(tv, tv) < 1e-8) {
        makeFrame(n, s, t);
        return;
    }
    s = normalize(tv);
    vec3 bv = cross(n, s);
    if (dot(bv, bv) < 1e-8) {
        makeFrame(n, s, t);
        return;
    }
    t = normalize(bv) * (tangentSign < 0.0 ? -1.0 : 1.0);
}

vec3 ensureValidReflection(vec3 ngFacingWo, vec3 wo, vec3 ns) {
    float nDotWo = dot(ns, wo);
    vec3 R = ns * (2.0 * nDotWo) - wo;
    float ngDotWo = dot(ngFacingWo, wo);
    float threshold = min(0.9 * ngDotWo, 0.01);
    if (dot(ngFacingWo, R) >= threshold && nDotWo > 1e-4) return ns;

    float nDotR = dot(ngFacingWo, R);
    vec3 rTan = R - ngFacingWo * nDotR;
    float rTanLenSq = dot(rTan, rTan);
    if (rTanLenSq < 1e-12) return ngFacingWo;
    float sinT = sqrt(max(0.0, 1.0 - threshold * threshold));
    vec3 rNew = rTan * (sinT / sqrt(rTanLenSq)) + ngFacingWo * threshold;
    vec3 nNew = wo + rNew;
    return dot(nNew, nNew) > 1e-12 ? normalize(nNew) : ngFacingWo;
}

// ── Anizotropik GGX (Burley aspect + Heitz 2018 VNDF) ──
void anisoAlpha(float roughness, float anisotropy, out float ax, out float ay) {
    float aspect = sqrt(max(0.1, 1.0 - 0.9 * clamp(anisotropy, 0.0, 1.0)));
    float a = roughness * roughness;
    ax = a / aspect;
    ay = a * aspect;
}

float ggxDLA(vec3 h, float ax, float ay) {
    if (h.z <= 0.0) return 0.0;
    ax = max(ax, 1e-4);
    ay = max(ay, 1e-4);
    float e = (h.x * h.x) / (ax * ax) + (h.y * h.y) / (ay * ay) + h.z * h.z;
    return 1.0 / (PI * ax * ay * e * e);
}

float ggxLambdaLA(vec3 w, float ax, float ay) {
    float z2 = w.z * w.z;
    if (z2 <= 1e-12) return 1e12;
    ax = max(ax, 1e-4);
    ay = max(ay, 1e-4);
    float t2 = (ax * ax * w.x * w.x + ay * ay * w.y * w.y) / z2;
    return 0.5 * (-1.0 + sqrt(1.0 + t2));
}

float ggxG1LA(vec3 w, float ax, float ay) {
    return 1.0 / (1.0 + ggxLambdaLA(w, ax, ay));
}

float ggxG2LA(vec3 wo, vec3 wi, float ax, float ay) {
    return 1.0 / (1.0 + ggxLambdaLA(wo, ax, ay) + ggxLambdaLA(wi, ax, ay));
}

float ggxVisiblePdfLA(vec3 wo, vec3 h, float ax, float ay) {
    float cosO = abs(wo.z);
    if (cosO <= 0.0) return 0.0;
    return ggxG1LA(wo, ax, ay) * abs(dot(wo, h)) * ggxDLA(h, ax, ay) / cosO;
}

vec3 ggxSampleVisibleNormalLA(vec3 wo, float ax, float ay, vec2 u) {
    ax = max(ax, 1e-4);
    ay = max(ay, 1e-4);
    if (wo.z < 0.0) wo = -wo;
    vec3 vh = normalize(vec3(ax * wo.x, ay * wo.y, wo.z));
    float lenSq = vh.x * vh.x + vh.y * vh.y;
    vec3 t1 = lenSq > 0.0 ? vec3(-vh.y, vh.x, 0.0) / sqrt(lenSq) : vec3(1.0, 0.0, 0.0);
    vec3 t2 = cross(vh, t1);
    float r = sqrt(max(u.x, 0.0));
    float phi = TWO_PI * u.y;
    float p1 = r * cos(phi);
    float p2 = r * sin(phi);
    float s = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - s) * sqrt(max(0.0, 1.0 - p1 * p1)) + s * p2;
    vec3 nh = t1 * p1 + t2 * p2 + vh * sqrt(max(0.0, 1.0 - p1 * p1 - p2 * p2));
    return normalize(vec3(ax * nh.x, ay * nh.y, max(1e-6, nh.z)));
}

// ── Metalik Pullar (3B Voronoi, disney.cpp resolveFlake/evalFlake/pdfFlake) ──
const float FLAKE_ALPHA = 0.06;

uint flakeHashU32(uint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

uint flakeHashCell(int x, int y, int z) {
    return flakeHashU32(uint(x) * 0x8da6b343u ^
                        flakeHashU32(uint(y) * 0xd8163841u ^
                                     flakeHashU32(uint(z) * 0xcb1ab31fu)));
}

float flakeUnitFloat(uint h) {
    return float(h >> 8u) * (1.0 / 16777216.0);
}

void resolveFlake(vec3 point, float size, float density, float rough, vec3 surfN,
                  out bool inFlake, out vec3 flakeNormal) {
    inFlake = false;
    flakeNormal = surfN;
    if (density <= 0.0 || size <= 0.0) return;
    vec3 q = point / size;
    ivec3 c = ivec3(floor(q));
    float best = 1e30;
    uint bestHash = 0u;
    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                uint h = flakeHashCell(c.x + dx, c.y + dy, c.z + dz);
                vec3 f = vec3(float(c.x + dx) + flakeUnitFloat(h),
                              float(c.y + dy) + flakeUnitFloat(flakeHashU32(h ^ 0x68e31da4u)),
                              float(c.z + dz) + flakeUnitFloat(flakeHashU32(h ^ 0xb5297a4du)));
                vec3 diff = q - f;
                float d2 = dot(diff, diff);
                if (d2 < best) {
                    best = d2;
                    bestHash = h;
                }
            }
        }
    }
    if (flakeUnitFloat(flakeHashU32(bestHash ^ 0x1b56c4e9u)) >= density) return;
    float u1 = min(flakeUnitFloat(flakeHashU32(bestHash ^ 0x2c1b3c6du)), 0.999);
    float u2 = flakeUnitFloat(flakeHashU32(bestHash ^ 0x297a2d39u));
    float tan2 = rough * rough * u1 / (1.0 - u1);
    float cosT = 1.0 / sqrt(1.0 + tan2);
    float sinT = sqrt(max(0.0, 1.0 - cosT * cosT));
    float phi = TWO_PI * u2;
    vec3 fs, ft;
    makeFrame(surfN, fs, ft);
    inFlake = true;
    flakeNormal = normalize(toWorld(vec3(sinT * cos(phi), sinT * sin(phi), cosT), fs, ft, surfN));
}

vec3 evalFlake(vec3 wo, vec3 wi, vec3 flakeNormal, vec3 flakeColor) {
    vec3 fs, ft;
    makeFrame(flakeNormal, fs, ft);
    vec3 o = toLocal(wo, fs, ft, flakeNormal);
    vec3 i = toLocal(wi, fs, ft, flakeNormal);
    if (o.z <= 0.0 || i.z <= 0.0) return vec3(0.0);
    vec3 h = normalize(o + i);
    float D = ggxDLA(h, FLAKE_ALPHA, FLAKE_ALPHA);
    float G = ggxG2LA(o, i, FLAKE_ALPHA, FLAKE_ALPHA);
    float c = dot(o, h);
    float x = clamp(1.0 - c, 0.0, 1.0);
    float x2 = x * x;
    vec3 F = flakeColor + (vec3(1.0) - flakeColor) * (x2 * x2 * x);
    return F * (D * G / (4.0 * o.z * i.z));
}

float pdfFlake(vec3 wo, vec3 wi, vec3 flakeNormal) {
    vec3 fs, ft;
    makeFrame(flakeNormal, fs, ft);
    vec3 o = toLocal(wo, fs, ft, flakeNormal);
    vec3 i = toLocal(wi, fs, ft, flakeNormal);
    if (o.z <= 0.0 || i.z <= 0.0) return 0.0;
    vec3 h = normalize(o + i);
    float c = dot(o, h);
    if (c <= 0.0) return 0.0;
    return ggxVisiblePdfLA(o, h, FLAKE_ALPHA, FLAKE_ALPHA) / (4.0 * c);
}

// ── Henyey–Greenstein faz fonksiyonu (core/sampling/phase.h) ──
float henyeyGreenstein(float cosTheta, float g) {
    float denom = max(1e-6, 1.0 + g * g - 2.0 * g * cosTheta);
    return (1.0 - g * g) / (4.0 * PI * denom * sqrt(denom));
}

vec3 sampleHenyeyGreenstein(vec3 d, float g, vec2 u) {
    float cosT;
    if (abs(g) < 1e-3) {
        cosT = 1.0 - 2.0 * u.x;
    } else {
        float sq = (1.0 - g * g) / (1.0 - g + 2.0 * g * u.x);
        cosT = (1.0 + g * g - sq * sq) / (2.0 * g);
    }
    cosT = clamp(cosT, -1.0, 1.0);
    float sinT = sqrt(max(0.0, 1.0 - cosT * cosT));
    float phi = TWO_PI * u.y;
    vec3 fs, ft;
    makeFrame(d, fs, ft);
    return normalize(toWorld(vec3(sinT * cos(phi), sinT * sin(phi), cosT), fs, ft, d));
}

// ── Chiang 2016 SSS katsayıları (disney.cpp subsurfaceCoeffs) ──
void subsurfaceCoeffsGpu(vec3 baseColor, vec3 ssRadius, float ssScale, float g,
                         out vec3 sigmaT, out vec3 albedo) {
    for (int c = 0; c < 3; ++c) {
        float A = clamp(baseColor[c], 0.0, 0.999);
        float d = max(ssRadius[c] * ssScale, 1e-7);
        float alpha = 1.0 - exp(A * (-5.09406 + A * (2.61188 - 4.31805 * A)));
        float sVal = 1.9 - A + 3.5 * (A - 0.8) * (A - 0.8);
        float st = 1.0 / max(d * sVal, 1e-12);
        float ss = alpha * st;
        float sa = st - ss;
        ss /= (1.0 - g);
        st = ss + sa;
        sigmaT[c] = st;
        albedo[c] = st > 0.0 ? (ss / st) : 0.0;
    }
}

// Homojen serbest uçuş örneklemesi, spektral MIS ile (path_tracer.cpp sampleFreeFlight).
bool sampleFreeFlightGpu(vec3 sigmaT, vec3 sigmaS, float tMax, bool hitSurface, vec3 chanW,
                         inout uint rng, inout vec3 throughput, out float tScatter) {
    tScatter = 0.0;
    float wsum = chanW.r + chanW.g + chanW.b;
    if (!(wsum > 0.0)) {
        chanW = vec3(1.0);
        wsum = 3.0;
    }
    vec3 pc = chanW / wsum;
    float uc = rand1(rng);
    int c = uc < pc.r ? 0 : (uc < pc.r + pc.g ? 1 : 2);
    float u1 = rand1(rng);
    float st = sigmaT[c];
    float t = st > 0.0 ? -log(max(1.0 - u1, 1e-12)) / st : INF_T;
    if (t < tMax) {
        vec3 Tr = exp(-sigmaT * t);
        float pdf = pc.r * sigmaT.r * Tr.r + pc.g * sigmaT.g * Tr.g + pc.b * sigmaT.b * Tr.b;
        if (!(pdf > 0.0)) {
            throughput = vec3(0.0);
            return false;
        }
        throughput *= sigmaS * Tr / pdf;
        tScatter = t;
        return true;
    }
    vec3 Tr = vec3(
        hitSurface ? exp(-sigmaT.r * tMax) : (sigmaT.r > 0.0 ? 0.0 : 1.0),
        hitSurface ? exp(-sigmaT.g * tMax) : (sigmaT.g > 0.0 ? 0.0 : 1.0),
        hitSurface ? exp(-sigmaT.b * tMax) : (sigmaT.b > 0.0 ? 0.0 : 1.0)
    );
    float P = pc.r * Tr.r + pc.g * Tr.g + pc.b * Tr.b;
    throughput = P > 0.0 ? (throughput * Tr / P) : vec3(0.0);
    return false;
}
