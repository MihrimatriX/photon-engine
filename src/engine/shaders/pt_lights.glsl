// pt_lights.glsl — Işık seçimi ve önem örneklemesi (CPU karşılıkları: lights/light_sampler.cpp,
// light_bounds.cpp, environment_light.cpp, area_light.cpp SphericalRect).
//
// Seçim: ≤ 33 adayda her ışığın noktaya tahmini katkısı (%85 orantılı + %15 düzgün); çok ışıkta
// ışık BVH'si. Ortam: alias tablosu (O(1)) + güneş konisi. MIS için aynı dağılımın olasılığı
// lightPmf() / envDirPdf() ile yeniden hesaplanır; bu yüzden örnekleme ve pdf aynı formülleri kullanır.

const uint LIGHT_SEL_UNIFORM = 0u;
const uint LIGHT_SEL_ALL = 1u;
const uint LIGHT_SEL_BVH = 2u;
const float LIGHT_UNIFORM_SHARE = 0.15;
const float ONE_MINUS_EPS = 0.99999994;

float receiverCosine(vec3 n, vec3 toLight) { return max(dot(n, toLight), 0.05); }

// ── Spot ışığının yön çarpanı: koni düşüşü × IES profili (lights/spot_light.cpp falloff) ──
float iesData(uint i) { return uintBitsToFloat(lightSamp[i]); }

// Artan dizide x'in alt sırası ve kesri (kenetli).
void iesBracket(uint base, uint n, float x, out uint i0, out uint i1, out float f) {
    f = 0.0;
    i0 = 0u;
    i1 = 0u;
    if (n <= 1u || x <= iesData(base)) return;
    if (x >= iesData(base + n - 1u)) {
        i0 = n - 1u;
        i1 = i0;
        return;
    }
    i1 = n - 1u;
    while (i1 - i0 > 1u) {
        uint mid = (i0 + i1) >> 1u;
        if (iesData(base + mid) <= x) i0 = mid;
        else i1 = mid;
    }
    float a = iesData(base + i0), b = iesData(base + i1);
    f = b > a ? (x - a) / (b - a) : 0.0;
}

// Tablo: yatay açı sayısı, dikey açı sayısı, yatay açılar, dikey açılar, değerler [yatay][dikey] (derece).
float iesEvaluate(uint o, float gammaDeg, float phi) {
    uint nh = lightSamp[o], nv = lightSamp[o + 1u];
    uint hb = o + 2u, vb = hb + nh, val = vb + nv;
    if (gammaDeg < iesData(vb) - 1e-3 || gammaDeg > iesData(vb + nv - 1u) + 1e-3) return 0.0;
    if (phi < 0.0) phi += 360.0;
    float last = iesData(hb + nh - 1u);
    if (nh == 1u || last <= 0.0) {
        phi = 0.0;
    } else if (last <= 90.0 + 1e-3) {
        if (phi > 180.0) phi = 360.0 - phi;
        if (phi > 90.0) phi = 180.0 - phi;
    } else if (last <= 180.0 + 1e-3) {
        if (phi > 180.0) phi = 360.0 - phi;
    }
    uint h0, h1, v0, v1;
    float fh, fv;
    iesBracket(hb, nh, phi, h0, h1, fh);
    iesBracket(vb, nv, gammaDeg, v0, v1, fv);
    float a = mix(iesData(val + h0 * nv + v0), iesData(val + h0 * nv + v1), fv);
    float b = mix(iesData(val + h1 * nv + v0), iesData(val + h1 * nv + v1), fv);
    return max(0.0, mix(a, b, fh));
}

// w: ışıktan çıkan birim yön. v.xyz ve norm.xyz koninin dik tabanı, u.w = IES tablosunun yeri + 1.
float spotFalloff(GpuLight l, vec3 w) {
    float c = dot(w, l.u_area.xyz);
    float cosOut = l.rad_cosOut.w, cosIn = l.v_cosIn.w;
    float k = 1.0;
    if (cosOut > -1.0) {
        if (c <= cosOut) return 0.0;
        if (c < cosIn) {
            float t = (c - cosOut) / max(cosIn - cosOut, 1e-6);
            k = t * t * (3.0 - 2.0 * t);
        }
    }
    uint ies = floatBitsToUint(l.u_area.w);
    if (ies != 0u)
        k *= iesEvaluate(u.extra.y + ies - 1u, degrees(acos(clamp(c, -1.0, 1.0))),
                         degrees(atan(dot(w, l.norm_power.xyz), dot(w, l.v_cosIn.xyz))));
    return k;
}

// ── Işık başına önem ──
float lightImportance(uint li, vec3 p, vec3 n) {
    GpuLight l = lights[li];
    uint type = floatBitsToUint(l.pos_type.w) & 0xFFu;
    float lum = max(luminance(l.rad_cosOut.rgb), 0.0);
    if (type == 2u) return lum * receiverCosine(n, -normalize(l.pos_type.xyz)); // yönlü
    vec3 c = l.pos_type.xyz;
    if (type == 0u) c += (l.u_area.xyz + l.v_cosIn.xyz) * 0.5;
    else if (type == 4u) c += (l.u_area.xyz + l.v_cosIn.xyz) / 3.0;
    vec3 d = c - p;
    float d2 = dot(d, d);
    if (type == 1u || type == 3u) {
        d2 = max(d2, 1e-6);
        vec3 wi = d / sqrt(d2);
        float fall = type == 3u ? spotFalloff(l, -wi) : 1.0;
        return lum * fall * receiverCosine(n, wi) / d2;
    }
    if ((type == 0u || type == 5u) && !planarLightFacing(l, p)) return 0.0;
    if (!(d2 > 0.0)) return lum * TWO_PI;
    vec3 w = d / sqrt(d2);
    float omega;
    if (type == 6u) {
        float sin2Max;
        omega = TWO_PI * sphereOneMinusCosMax(p, c, l.u_area.x, sin2Max);
    } else if (type == 7u) {
        float phi0, alpha;
        if (!tubeVisibleArc(l, p, phi0, alpha)) return 0.0;
        float cosA = dot(w, l.u_area.xyz);
        float sinA = max(sqrt(max(0.0, 1.0 - cosA * cosA)), 0.2);
        omega = min(4.0 * l.v_cosIn.w * l.rad_cosOut.w * sinA / d2, TWO_PI);
    } else {
        float cosL = max(abs(dot(w, l.norm_power.xyz)), 0.2);
        omega = min(l.u_area.w * cosL / d2, TWO_PI);
    }
    return lum * omega * receiverCosine(n, w);
}

float envImportance(vec3 n) {
    float imp = PI * u.envSamp.y;
    if (u.envSamp.x > 0.0)
        imp += max(luminance(u.sunRad_ftype.rgb), 0.0) * TWO_PI * (1.0 - u.sunDir_cosMax.w) *
               receiverCosine(n, u.sunDir_cosMax.xyz);
    return imp;
}

// ── Işık BVH'si (Conty & Kulla 2018 / PBRT-v4) ──
float cosSubClamped(float sinA, float cosA, float sinB, float cosB) {
    return cosA > cosB ? 1.0 : cosA * cosB + sinA * sinB;
}
float sinSubClamped(float sinA, float cosA, float sinB, float cosB) {
    return cosA > cosB ? 0.0 : sinA * cosB - cosA * sinB;
}
float sinFromCos(float c) { return sqrt(max(0.0, 1.0 - c * c)); }

float lightNodeImportance(uint ni, vec3 p, vec3 n) {
    GpuLightNode nd = lightNodes[ni];
    float phi = nd.lo_phi.w;
    if (!(phi > 0.0)) return 0.0;
    vec3 pc = (nd.lo_phi.xyz + nd.hi_cosO.xyz) * 0.5;
    vec3 diag = nd.hi_cosO.xyz - nd.lo_phi.xyz;
    vec3 wi = p - pc;
    float dc2 = dot(wi, wi);
    float r2 = 0.25 * dot(diag, diag);
    float d2 = max(dc2, r2);
    if (!(d2 > 0.0)) return phi;
    wi = dc2 > 0.0 ? wi / sqrt(dc2) : nd.w_cosE.xyz;
    float cosW = dot(nd.w_cosE.xyz, wi);
    if (nd.link.z != 0) cosW = abs(cosW);
    float sinW = sinFromCos(cosW);
    float cosB = dc2 <= r2 ? -1.0 : sqrt(max(0.0, 1.0 - r2 / dc2));
    float sinB = sinFromCos(cosB);
    float cosO = nd.hi_cosO.w;
    float sinO = sinFromCos(cosO);
    float cosX = cosSubClamped(sinW, cosW, sinO, cosO);
    float sinX = sinSubClamped(sinW, cosW, sinO, cosO);
    float cosP = cosSubClamped(sinX, cosX, sinB, cosB);
    if (cosP < nd.w_cosE.w) return 0.0;
    float imp = phi * cosP / d2;
    if (dot(n, n) > 0.0) {
        float cosI = abs(dot(wi, n));
        imp *= cosSubClamped(sinFromCos(cosI), cosI, sinB, cosB);
    }
    return max(imp, 0.0);
}

// ── Üst seviye adaylar: ALL kipinde her ışık + ortam; BVH kipinde sınırsız ışıklar + ağacın kendisi ──
// lightSamp[]: önce ortamın alias tabloları, u.lightSel.y'den sonra ışık başına 4 sözcük
// (iz düşük, iz yüksek, derinlik, üst yuva + 1), ardından sınırsız adayların sıra listesi.
uint lightTotal() { return u.counts.z + ((u.flags.w & 2u) != 0u ? 1u : 0u); }

uint lightCandCount() {
    return u.lightSel.x == LIGHT_SEL_BVH ? u.lightSel.z + (u.lightSel.w > 0u ? 1u : 0u) : lightTotal();
}

float lightCandWeight(uint k, vec3 p, vec3 n) {
    uint idx = k;
    if (u.lightSel.x == LIGHT_SEL_BVH) {
        // Düğüm ölçüsü π × ışınımdır; diğerleri ışınım.
        if (k >= u.lightSel.z) return lightNodeImportance(0u, p, n) * INV_PI;
        idx = lightSamp[u.lightSel.y + lightTotal() * 4u + k];
    }
    float w = idx < u.counts.z ? lightImportance(idx, p, n) : envImportance(n);
    return (w > 0.0 && w < 1e30) ? w : 0.0;
}

// @return aday sırası (ortam = ışık sayısı), seçilemezse -1.
int pickLight(vec3 p, vec3 n, float uu, out float pmf) {
    uint total = lightTotal();
    if (total <= 1u || u.lightSel.x == LIGHT_SEL_UNIFORM) {
        pmf = 1.0 / float(max(total, 1u));
        return int(min(uint(uu * float(total)), total - 1u));
    }
    uint cnt = lightCandCount();
    float sum = 0.0;
    for (uint i = 0u; i < cnt; ++i) sum += lightCandWeight(i, p, n);
    float a = sum > 0.0 ? (1.0 - LIGHT_UNIFORM_SHARE) / sum : 0.0;
    float b = (sum > 0.0 ? LIGHT_UNIFORM_SHARE : 1.0) / float(cnt);
    uint k = 0u;
    float acc = 0.0;
    float pk = 0.0;
    for (;; ++k) {
        pk = lightCandWeight(k, p, n) * a + b;
        if (k + 1u >= cnt || uu < acc + pk) break;
        acc += pk;
    }
    pmf = pk;
    if (u.lightSel.x == LIGHT_SEL_ALL) return int(k);
    if (k < u.lightSel.z) return int(lightSamp[u.lightSel.y + total * 4u + k]);

    float ur = clamp((uu - acc) / pk, 0.0, ONE_MINUS_EPS);
    uint node = 0u;
    for (int depth = 0; depth < 64; ++depth) {
        ivec4 link = lightNodes[node].link;
        if (link.y >= 0) return link.y;
        uint c0 = node + 1u, c1 = uint(link.x);
        float i0 = lightNodeImportance(c0, p, n);
        float i1 = lightNodeImportance(c1, p, n);
        if (!(i0 + i1 > 0.0)) break;
        float p0 = i0 / (i0 + i1);
        if (ur < p0) {
            node = c0;
            ur = min(ur / p0, ONE_MINUS_EPS);
            pmf *= p0;
        } else {
            node = c1;
            ur = min((ur - p0) / (1.0 - p0), ONE_MINUS_EPS);
            pmf *= 1.0 - p0;
        }
    }
    pmf = 0.0;
    return -1;
}

// pickLight'ın @p idx adayını seçme olasılığı.
float lightPmf(uint idx, vec3 p, vec3 n) {
    uint total = lightTotal();
    if (total <= 1u || u.lightSel.x == LIGHT_SEL_UNIFORM) return 1.0 / float(max(total, 1u));
    uint cnt = lightCandCount();
    uint slot = idx;
    uvec4 pick = uvec4(0u);
    if (u.lightSel.x == LIGHT_SEL_BVH) {
        uint o = u.lightSel.y + idx * 4u;
        pick = uvec4(lightSamp[o], lightSamp[o + 1u], lightSamp[o + 2u], lightSamp[o + 3u]);
        slot = pick.w > 0u ? pick.w - 1u : u.lightSel.z;
    }
    float sum = 0.0;
    float mine = 0.0;
    for (uint i = 0u; i < cnt; ++i) {
        float w = lightCandWeight(i, p, n);
        sum += w;
        if (i == slot) mine = w;
    }
    float pmf = sum > 0.0 ? mine / sum * (1.0 - LIGHT_UNIFORM_SHARE) + LIGHT_UNIFORM_SHARE / float(cnt)
                          : 1.0 / float(cnt);
    if (u.lightSel.x == LIGHT_SEL_ALL || pick.w > 0u) return pmf;

    uint node = 0u;
    for (uint d = 0u; d < pick.z; ++d) {
        uint c0 = node + 1u, c1 = uint(lightNodes[node].link.x);
        float i0 = lightNodeImportance(c0, p, n);
        float i1 = lightNodeImportance(c1, p, n);
        if (!(i0 + i1 > 0.0)) return 0.0;
        bool right = ((d < 32u ? pick.x >> d : pick.y >> (d - 32u)) & 1u) != 0u;
        pmf *= (right ? i1 : i0) / (i0 + i1);
        node = right ? c1 : c0;
    }
    return pmf;
}

// ── Ortam: satır × sütun alias tabloları (prob: üst 16 bit, alias: alt 16 bit) + güneş konisi ──
uint aliasPick(uint base, uint n, float uu, out float coord) {
    float v = min(uu, ONE_MINUS_EPS) * float(n);
    uint i = min(uint(v), n - 1u);
    float r = v - float(i);
    uint e = lightSamp[base + i];
    float prob = float(e >> 16u) / 65535.0;
    uint idx = i;
    float rem;
    if (r < prob) {
        rem = r / prob;
    } else {
        idx = e & 0xFFFFu;
        rem = prob < 1.0 ? (r - prob) / (1.0 - prob) : 0.0;
    }
    coord = (float(idx) + clamp(rem, 0.0, ONE_MINUS_EPS)) / float(n);
    return idx;
}

// Ortam ışığının (görüntü + güneş) katı açı pdf'i; aday seçim olasılığı hariç.
// Görüntü yoksa (düz ortam): yüzeyde kosinüs yarıküre, hacimde (n = 0) düzgün küre.
// full: MIS telafisiz dağılım (parlaklık · sinθ); telafi yoksa tek tablo zaten odur.
bool envUsesFull(bool full) { return full && u.extra.x != 0xFFFFFFFFu; }

float envDirPdf(vec3 wi, vec3 n, bool full) {
    float pdf;
    if (u.envSamp.z > 0.5) {
        vec3 d = normalize(wi);
        float sinT = sqrt(max(0.0, 1.0 - d.y * d.y));
        uint w = u.envInfo.x, h = u.envInfo.y;
        uint x = min(uint(fract((atan(-d.z, d.x) + PI + u.camU_rot.w) / TWO_PI) * float(w)), w - 1u);
        uint y = min(uint(acos(clamp(d.y, -1.0, 1.0)) / PI * float(h)), h - 1u);
        vec4 px = envPixels[y * w + x];
        float pUv = envUsesFull(full) ? max(luminance(px.rgb), 0.0) * sin(PI * (float(y) + 0.5) / float(h)) * uintBitsToFloat(u.extra.w)
                                      : px.w;
        pdf = sinT < 1e-4 ? 0.0 : pUv / (TWO_PI * PI * sinT);
    } else {
        pdf = dot(n, n) < 0.25 ? 1.0 / (4.0 * PI) : max(dot(wi, n), 0.0) * INV_PI;
    }
    float sunW = u.envSamp.x;
    if (sunW > 0.0) {
        pdf *= 1.0 - sunW;
        if (dot(normalize(wi), u.sunDir_cosMax.xyz) >= u.sunDir_cosMax.w)
            pdf += sunW / (TWO_PI * (1.0 - u.sunDir_cosMax.w));
    }
    return pdf;
}

vec3 sampleEnvDir(vec2 uv, vec3 n, bool full, out float pdf) {
    float sunW = u.envSamp.x;
    vec3 wi;
    vec3 fs, ft;
    if (uv.x < sunW) {
        float cosT = 1.0 - min(uv.x / sunW, ONE_MINUS_EPS) * (1.0 - u.sunDir_cosMax.w);
        float sinT = sqrt(max(0.0, 1.0 - cosT * cosT));
        float phi = TWO_PI * uv.y;
        makeFrame(u.sunDir_cosMax.xyz, fs, ft);
        wi = normalize(toWorld(vec3(sinT * cos(phi), sinT * sin(phi), cosT), fs, ft, u.sunDir_cosMax.xyz));
    } else {
        if (sunW >= 1.0) {
            pdf = 0.0;
            return n;
        }
        uv.x = min((uv.x - sunW) / (1.0 - sunW), ONE_MINUS_EPS);
        if (u.envSamp.z > 0.5) {
            uint w = u.envInfo.x, h = u.envInfo.y;
            float cu, cv;
            bool useFull = envUsesFull(full);
            uint tab = useFull ? u.extra.x : 0u;
            uint y = aliasPick(tab + w * h, h, uv.y, cv);
            uint x = aliasPick(tab + y * w, w, uv.x, cu);
            float theta = cv * PI;
            float sinT = max(sin(theta), 1e-6);
            float a = cu * TWO_PI - PI - u.camU_rot.w;
            wi = normalize(vec3(sinT * cos(a), cos(theta), -sinT * sin(a)));
            if (sunW <= 0.0 && !useFull) {
                pdf = envPixels[y * w + x].w / (TWO_PI * PI * sinT);
                return wi;
            }
        } else if (dot(n, n) < 0.25) {
            float z = 1.0 - 2.0 * uv.x;
            float r = sqrt(max(0.0, 1.0 - z * z));
            float phi = TWO_PI * uv.y;
            wi = vec3(r * cos(phi), r * sin(phi), z);
        } else {
            makeFrame(n, fs, ft);
            wi = normalize(toWorld(cosineSampleHemisphere(uv), fs, ft, n));
        }
    }
    pdf = envDirPdf(wi, n, full);
    return wi;
}

// ── Dikdörtgen ışık: katı açıda düzgün (Ureña, Fajardo, King 2013) ──
const float MIN_RECT_OMEGA = 1e-3; // altında alan örneklemesi sayısal olarak daha sağlam

struct SphRect {
    vec3 x, y, z;
    float x0, y0, z0, x1, y1, b0, b1, g2g3, omega;
};

float angleBetween(vec3 a, vec3 b) {
    if (dot(a, b) < 0.0) return PI - 2.0 * asin(min(length(a + b) * 0.5, 1.0));
    return 2.0 * asin(min(length(b - a) * 0.5, 1.0));
}

SphRect setupSphRect(vec3 ref, vec3 corner, vec3 ex, vec3 ey) {
    SphRect r;
    float exl = length(ex), eyl = length(ey);
    r.x = ex / exl;
    r.y = ey / eyl;
    r.z = cross(r.x, r.y);
    vec3 d = corner - ref;
    r.z0 = dot(d, r.z);
    if (r.z0 > 0.0) {
        r.z = -r.z;
        r.z0 = -r.z0;
    }
    r.x0 = dot(d, r.x);
    r.y0 = dot(d, r.y);
    r.x1 = r.x0 + exl;
    r.y1 = r.y0 + eyl;
    r.b0 = 0.0;
    r.b1 = 0.0;
    r.g2g3 = 0.0;
    r.omega = 0.0;
    if (r.z0 > -1e-7) return r;
    vec3 v00 = vec3(r.x0, r.y0, r.z0), v01 = vec3(r.x0, r.y1, r.z0);
    vec3 v10 = vec3(r.x1, r.y0, r.z0), v11 = vec3(r.x1, r.y1, r.z0);
    vec3 n0 = normalize(cross(v00, v10));
    vec3 n1 = normalize(cross(v10, v11));
    vec3 n2 = normalize(cross(v11, v01));
    vec3 n3 = normalize(cross(v01, v00));
    float g0 = angleBetween(-n0, n1), g1 = angleBetween(-n1, n2);
    float g2 = angleBetween(-n2, n3), g3 = angleBetween(-n3, n0);
    r.omega = g0 + g1 + g2 + g3 - TWO_PI;
    r.b0 = n0.z;
    r.b1 = n2.z;
    r.g2g3 = g2 + g3;
    return r;
}

// Alıcıdan ışıktaki noktaya vektör.
vec3 sampleSphRect(SphRect r, vec2 uv) {
    float au = uv.x * r.omega - r.g2g3;
    float fu = (cos(au) * r.b0 - r.b1) / sin(au);
    float cu = clamp((fu >= 0.0 ? 1.0 : -1.0) / sqrt(fu * fu + r.b0 * r.b0), -0.999999, 0.999999);
    float xu = clamp(-(cu * r.z0) / sqrt(max(1.0 - cu * cu, 1e-12)), r.x0, r.x1);
    float dd = sqrt(xu * xu + r.z0 * r.z0);
    float h0 = r.y0 / sqrt(dd * dd + r.y0 * r.y0);
    float h1 = r.y1 / sqrt(dd * dd + r.y1 * r.y1);
    float hv = h0 + uv.y * (h1 - h0);
    float hv2 = hv * hv;
    float yv = hv2 < 1.0 - 1e-6 ? hv * dd / sqrt(1.0 - hv2) : r.y1;
    return r.x * xu + r.y * clamp(yv, r.y0, r.y1) + r.z * r.z0;
}
