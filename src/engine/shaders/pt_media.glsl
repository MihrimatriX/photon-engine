// pt_media.glsl — Cismin içini dolduran ortam (renkli cam, sıvı, süt), cam dispersiyonu ve gölge
// yakalayıcı. CPU karşılıkları: integrators/path_tracer.cpp (MediumStack, sampleFreeFlight, gölge
// yakalayıcı dalı) ve core/color/spectral.cpp (sampleWavelength, cauchyIor).

// u.extra.z: sahnede bu özellikler var mı? Yoksa çekirdekler ilgili işi hiç yapmaz.
const uint FEAT_MEDIA = 1u;
const uint FEAT_DISPERSION = 2u;

// GpuMaterial emit_flags bitleri (yalnız cam): iç ortam var, iç ortam saçılıyor.
const uint MAT_MEDIUM = 128u;
const uint MAT_SCATTER = 256u;

const uint MAX_MEDIUM_EVENTS = 1024u;

// Bir ışının ilk gerçek yüzeyi: opaklık kesiklerinden (yaprak, delikli sac, baskı maskesi) geçilir.
// hi.t her zaman ro'dan ölçülür.
HitInfo traceSurface(vec3 ro, vec3 rd, float rayTime, uint visMask, bool camRay, inout uint rng) {
    HitInfo hi = traceScene(ro, rd, 0.0, INF_T, rayTime, visMask, camRay);
    if (!hi.hit || !primHasCutout(hi.primIdx)) return hi;
    vec3 o = ro;
    for (int skip = 0; hi.hit && skip < 16 && primHasCutout(hi.primIdx); ++skip) {
        SurfHit s = resolveHit(hi, o, rd, rayTime);
        float op = evalMaterialOpacity(s.matIdx, s);
        if (op >= 0.999 || rand1(rng) < op) break;
        o = offsetOrigin(s, rd);
        hi = traceScene(o, rd, 0.0, INF_T, rayTime, visMask, camRay);
    }
    hi.t += dot(o - ro, rd);
    return hi;
}

// ── Ortam yığını ──
// İç içe cisimler (camın içinde sıvı) için 4 giriş, giriş başına 16 bit: malzeme sırası + 1; en üstteki
// düşük bitlerde. Dolu yığına giriş yok sayılır (CPU MediumStack ile aynı).
uint mediumTop(uvec2 st) { return st.x & 0xFFFFu; }

void mediumEnter(inout uvec2 st, uint matIdx) {
    if ((st.y >> 16u) != 0u) return;
    st.y = (st.y << 16u) | (st.x >> 16u);
    st.x = (st.x << 16u) | ((matIdx + 1u) & 0xFFFFu);
}

void mediumLeave(inout uvec2 st, uint matIdx) {
    uint key = (matIdx + 1u) & 0xFFFFu;
    if ((st.x & 0xFFFFu) == key) {
        st.x = (st.x >> 16u) | (st.y << 16u);
        st.y >>= 16u;
    } else if ((st.x >> 16u) == key) {
        st.x = (st.x & 0xFFFFu) | (st.y << 16u);
        st.y >>= 16u;
    } else if ((st.y & 0xFFFFu) == key) {
        st.y >>= 16u;
    } else if ((st.y >> 16u) == key) {
        st.y &= 0xFFFFu;
    } else if ((floatBitsToUint(materials[matIdx].emit_flags.w) & MAT_MEDIUM) != 0u) {
        // Sıvı–cam arayüzü: aynı ortamı kapatan başka malzemeden girildi (CPU MediumStack::leave).
        uint ids[4] = uint[4](st.x & 0xFFFFu, st.x >> 16u, st.y & 0xFFFFu, st.y >> 16u);
        for (int i = 0; i < 4; ++i) {
            if (ids[i] == 0u) break;
            uint other = ids[i] - 1u;
            if ((floatBitsToUint(materials[other].emit_flags.w) & MAT_MEDIUM) != 0u &&
                materials[other].flakeCol_ssScale == materials[matIdx].flakeCol_ssScale &&
                materials[other].ssRad_ssAniso.rgb == materials[matIdx].ssRad_ssAniso.rgb) {
                for (int j = i; j < 3; ++j) ids[j] = ids[j + 1];
                ids[3] = 0u;
                st = uvec2(ids[0] | (ids[1] << 16u), ids[2] | (ids[3] << 16u));
                break;
            }
        }
    }
}

// Işın bu yüzeyden geçince cismin içine girer ya da çıkar mı? (Material::isVolumeBoundary; etiketli
// malzemede tabanınki)
bool matIsVolumeBoundary(uint matIdx) {
    uint type = floatBitsToUint(materials[matIdx].sheenCol_type.w);
    if (type == 2u) return (floatBitsToUint(materials[matIdx].emit_flags.w) & 1u) == 0u;
    return type == 0u && materials[matIdx].rough_spec_ior_t.w > 0.0;
}

// Yüzeyden geçişte yığını güncelle: wo ve wi geometrik normalin farklı taraflarındaysa ışın kırıldı.
void crossMediumBoundary(inout uvec2 st, SurfHit sh, vec3 wo, vec3 wi) {
    if ((u.extra.z & FEAT_MEDIA) == 0u) return;
    if (dot(wo, sh.ng) * dot(wi, sh.ng) >= 0.0 || !matIsVolumeBoundary(sh.matIdx)) return;
    if (sh.frontFace) mediumEnter(st, sh.matIdx);
    else mediumLeave(st, sh.matIdx);
}

// Yolun içinde bulunduğu ortamdan geçişi: soğurma (Beer–Lambert) ve saçılma. Saçılan ışın burada bir sonraki
// yüzeye kadar izlenir; ro, rd ve hi son doğru parçasına aittir. İçeride ışık örneklenmez: gölge ışını kırıcı
// sınırda durur, bu yüzden sonra bulunan yayım tam ağırlık alır (events > 0 → specBounce).
// @return false: yol bitti.
bool traverseMedium(uvec2 st, inout vec3 ro, inout vec3 rd, inout HitInfo hi, float rayTime, float rrEta,
                    inout uint rng, inout vec3 throughput, out uint events) {
    events = 0u;
    uint top = mediumTop(st);
    if (top == 0u) return true;
    uint mi = top - 1u;
    uint mf = floatBitsToUint(materials[mi].emit_flags.w);
    if ((mf & MAT_MEDIUM) == 0u) return true;
    vec3 sigmaA = materials[mi].flakeCol_ssScale.rgb;
    if ((mf & MAT_SCATTER) == 0u) {
        if (!hi.hit) return maxComp(sigmaA) <= 0.0; // açık yüzey ağı: sonsuz soğurucu yol
        throughput *= exp(-sigmaA * hi.t);
        return maxComp(throughput) > 0.0;
    }
    vec3 sigmaS = materials[mi].ssRad_ssAniso.rgb;
    float g = materials[mi].flakeCol_ssScale.w;
    vec3 sigmaT = sigmaA + sigmaS;
    for (;;) {
        float tScat;
        bool scattered = sampleFreeFlightGpu(sigmaT, sigmaS, hi.hit ? hi.t : INF_T, hi.hit, throughput,
                                             rng, throughput, tScat);
        if (!isFiniteVec3(throughput) || maxComp(throughput) <= 0.0) return false;
        if (!scattered) return true;
        if (++events > MAX_MEDIUM_EVENTS) return false;
        ro += rd * tScat;
        rd = sampleHenyeyGreenstein(rd, g, rand2(rng));
        if (events > 8u) {
            float q = maxComp(throughput) * rrEta;
            if (q < 1.0) {
                if (rand1(rng) >= q) return false;
                throughput /= q;
            }
        }
        hi = traceSurface(ro, rd, rayTime, VIS_DIFFUSE, false, rng);
    }
    return false;
}

// ── Dispersiyon ──
// λ, r + g + b'ye orantılı seçilir; tablo: 351 birikimli olasılık (1 nm), sonra 351 düğümde w(λ) (rgb).
const uint LUT_LAMBDA_CDF = LUT_DIEL_AVG_EX + uint(DIEL_IOR * DIEL_ROUGH);
const uint LUT_LAMBDA_RGB = LUT_LAMBDA_CDF + 351u;

vec3 lambdaNode(uint i) {
    uint o = LUT_LAMBDA_RGB + i * 3u;
    return vec3(bsdfLut[o], bsdfLut[o + 1u], bsdfLut[o + 2u]);
}

float sampleWavelength(float uu, out vec3 weight) {
    uint lo = 0u, hi = 350u;
    while (hi - lo > 1u) {
        uint mid = (lo + hi) >> 1u;
        if (bsdfLut[LUT_LAMBDA_CDF + mid] <= uu) lo = mid;
        else hi = mid;
    }
    float c0 = bsdfLut[LUT_LAMBDA_CDF + lo], c1 = bsdfLut[LUT_LAMBDA_CDF + lo + 1u];
    float f = c1 > c0 ? clamp((uu - c0) / (c1 - c0), 0.0, 1.0) : 0.5;
    weight = mix(lambdaNode(lo), lambdaNode(lo + 1u), f) / (350.0 * max(c1 - c0, 1e-12));
    return 380.0 + float(lo) + f;
}

float cauchyIor(float nd, float abbe, float lambdaNm) {
    const float lD = 0.58756, lF = 0.48613, lC = 0.65627;
    float b = (nd - 1.0) / (abbe * (1.0 / (lF * lF) - 1.0 / (lC * lC)));
    float l = lambdaNm * 1e-3;
    return nd - b / (lD * lD) + b / (l * l);
}

// Dispersiyonlu cam: yol ilk çarpmada tek dalga boyuna iner, kırılma indisi o dalga boyununkidir.
void applyDispersion(uint matIdx, inout ResolvedMat rm, inout float lambda, inout vec3 throughput, inout uint rng) {
    if ((u.extra.z & FEAT_DISPERSION) == 0u || rm.type != 2u || rm.thinWalled) return;
    float abbe = materials[matIdx].ssRad_ssAniso.w;
    if (abbe <= 0.0) return;
    if (lambda <= 0.0) {
        vec3 w;
        lambda = sampleWavelength(rand1(rng), w);
        throughput *= w;
    }
    rm.ior = max(1.0001, cauchyIor(rm.ior, abbe, lambda));
}

// ── Gölge yakalayıcı ──
// Kamera zemini değil arka planı görür; üzerine doğrudan ışığın görünen payı biner (oran tahmini).
// Ortam burada MIS'siz örneklendiği için telafisiz dağılımla seçilir (sampleOneLight fullEnv).
float shadowCatcherRatio(SurfHit sh, float rayTime, inout uint rng) {
    float visible = 0.0, total = 0.0;
    int n = 4 * max(int(u.camFwd_shadowQ.w), 1);
    for (int k = 0; k < n; ++k) {
        LightSampleGpu ls = sampleOneLight(sh.p, sh.n, sh.linkSlot, true, rng);
        if (!ls.valid) continue;
        float cosT = dot(ls.wi, sh.n);
        if (cosT <= 0.0) continue;
        float c = luminance(ls.Li) * cosT / ls.pdf;
        if (!(c > 0.0) || isinf(c)) continue;
        total += c;
        vec3 so, sd;
        float st;
        shadowRay(sh, ls, so, sd, st);
        visible += c * luminance(traceShadowTransmittance(so, sd, st, rayTime, ls.lightIdx, rng));
    }
    return total > 0.0 ? clamp(visible / total, 0.0, 1.0) : 1.0;
}

vec3 shadowCatcherBackground(vec3 rd) {
    if (u.envInfo.z == 1u) return u.bgColor_filter.rgb;
    return u.envInfo.z == 0u ? evalEnvironment(rd) : vec3(0.0);
}

// Görünen arka planın ışık grubu (düz renk ya da ortam).
uint visibleBackgroundGroup() { return u.envInfo.z == 1u ? backgroundGroup() : u.envInfo.w; }
