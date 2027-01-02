// pathtracer_common.glsl — Megakernel (Vulkan 1.1 Compute & VK_KHR_ray_query RT) ve Wavefront
// çekirdeklerinin ortak fizik, matematik, BVH2/RT kesişim, OpenPBR/Disney, Işık/Gölge Bağlama,
// Hareket Bulanıklığı ve Light Groups / Cryptomatte kütüphanesi.

const float PI = 3.14159265359;
const float TWO_PI = 6.28318530718;
const float INV_PI = 0.31830988618;
const float INV_FOUR_PI = 0.07957747155;
const float INF_T = 1e30;

const uint VIS_CAMERA       = 1u << 0;
const uint VIS_DIFFUSE      = 1u << 1;
const uint VIS_GLOSSY       = 1u << 2;
const uint VIS_TRANSMISSION = 1u << 3;
const uint VIS_SHADOW       = 1u << 4;
const uint VIS_ALL          = 0x1Fu;

const uint PASS_STRIDE = 29u;

struct GpuPrim {
    vec4 p0_mat;
    vec4 e1_flags;
    vec4 e2_meta;
    vec4 n0_u0;
    vec4 n1_v0;
    vec4 n2_u1;
    vec4 ng_v1;
    vec4 uv2_crypto;
    vec4 objColor_p;
};

struct GpuBvhNode {
    vec4 bmin_left;
    vec4 bmax_meta;
};

struct GpuMaterial {
    vec4 base_metallic;
    vec4 rough_spec_ior_t;
    vec4 coat_cr_ci_sheen;
    vec4 coatTint_opacity;
    vec4 sheenCol_type;
    vec4 emit_flags;
    vec4 tex0;
    vec4 tex1;
    vec4 edge_diffRough;
    vec4 sheenR_dTrans;
    vec4 thinFilm_emitTex; // x=thicknessNm, y=filmIor, z=intBits(emissionTex), w=subsurface
    vec4 flakes;           // x=density, y=size, z=roughness
    vec4 flakeCol_ssScale; // rgb=flakeColor, w=subsurfaceScale
    vec4 ssRad_ssAniso;    // rgb=subsurfaceRadius, w=subsurfaceAnisotropy
    vec4 labelMeta;        // x=uintBits(firstLabel), y=uintBits(labelCount), z=uintBits(baseMatIdx)
    vec4 texXf;            // doku yerleşimi 2x2 (m00, m01, m10, m11); kaydırma tex1.yz
    vec4 mapRange;         // doku aralığı: pürüzlülük (alt, fark), metalik (alt, fark)
    vec4 mapNormal;        // normal gücü x, y (DirectX'te eksi), kabartma gücü, AO gücü
    vec4 tint_specTex;     // rgb=taban dokusu tonu, w=intBits(yansıma rengi dokusu)
    vec4 specF_sheenTex;   // rgb=yansıma rengi çarpanı (S/G), w=intBits(kumaş rengi dokusu)
    vec4 tex2;             // intBits: AO, kabartma normali, vernik, vernik pürüzlülüğü
    vec4 tex3;             // intBits: geçirgenlik, yansıma gücü, yüzey altı, anizotropi
    vec4 dirtCol_amount;   // rgb=kir rengi, w=miktar
    vec4 dirtParams;       // pürüzlülük, yarıçap, üste çökme, intBits(maske)
    vec4 wearCol_amount;   // rgb=aşınmanın altındaki renk, w=miktar
    vec4 wearParams;       // pürüzlülük, yarıçap, metallik
};

struct GpuLight {
    vec4 pos_type;
    vec4 u_area;
    vec4 v_cosIn;
    vec4 rad_cosOut;
    vec4 norm_power;
};

struct GpuTexInfo {
    uvec4 info; // x=w, y=h, z=offset, w: 1 sRGB, 2 UDIM seti (gpu_types.h)
};

struct GpuLinkEntry {
    uvec4 lightMask;  // xy=inc64, zw=exc64
    uvec4 shadowMask; // xy=sInc64, zw=sExc64
};

struct GpuPrimTangent {
    vec4 t0; // xyz=tangent, w=sign
    vec4 t1;
    vec4 t2;
};

struct GpuVolume {
    vec4 w2iRow0;
    vec4 w2iRow1;
    vec4 w2iRow2;
    vec4 lo_cell;
    uvec4 majRes_off;
    vec4 voxOrigin_density;
    vec4 voxScale_aniso;
    uvec4 voxRes_densOff;
    uvec4 emitOff_tempOff_fl;
    vec4 albedo_emitStr;
    vec4 emitCol_bbInt;
    vec4 bbTint_tScale;
    vec4 tOff_pad;
};

struct GpuLabel {
    vec4 origin_width;
    vec4 axisU_height;
    vec4 axisV_radius;
    vec4 normal_opacity;
    vec4 rightU_flags;
    vec4 upU_rough;
    vec4 normU_tex;
    vec4 surf_halfTex;
};

// Işık BVH düğümü (lights/light_sampler.h Node): ilk çocuk hemen sonraki düğümdür.
struct GpuLightNode {
    vec4 lo_phi;  // xyz=kutu alt köşesi, w=güç
    vec4 hi_cosO; // xyz=kutu üst köşesi, w=normal konisinin kosinüsü
    vec4 w_cosE;  // xyz=koni ekseni, w=yayılma kosinüsü
    ivec4 link;   // x=ikinci çocuk, y=yaprakta ışık sırası (yoksa -1), z=iki yüzlü
};

struct GpuInstanceMotion {
    vec4 pos0;
    vec4 quat0;
    vec4 scale0;
    vec4 pos1;
    vec4 quat1;
    vec4 scale1;
};

layout(set = 0, binding = 0, std140) uniform UniformBlock {
    uvec4 dims;          // x=w, y=h, z=firstSample, w=sampleCount
    uvec4 counts;        // x=primCount, y=bvhNodeCount, z=lightCount, w=maxBounces
    uvec4 envInfo;       // x=envW, y=envH, z=bgMode, w=envGroupIdx
    uvec4 flags;         // x=wantAovs, y=geçişler (0 yok, 1 hepsi, 2 yalnız ışık grupları), z=lightGroupCount, w=bitflags
    vec4 camPos_lens;
    vec4 camLL_ortho;
    vec4 camHoriz_ao;
    vec4 camVert_clamp;
    vec4 camU_rot;
    vec4 camV_int;
    vec4 camFwd_shadowQ;
    vec4 bgColor_filter;
    vec4 sunDir_cosMax;
    vec4 sunRad_ftype;
    vec4 camEndPos_lens;
    vec4 camEndLL_sec;
    vec4 camEndHoriz_p;
    vec4 camEndVert_p;
    vec4 camEndFwd_p;
    uvec4 lightSel;      // x=kip (pt_lights.glsl), y=lightSamp'ta ışık tablosu, z=sınırsız aday, w=BVH düğümü
    vec4 envSamp;        // x=güneş konisinin payı, y=ortalama parlaklık, z=1: görüntü dağılımı var
    uvec4 extra;         // x=ortamın telafisiz alias tabloları (0xFFFFFFFF: yok), y=IES tabloları (lightSamp),
                         // z=özellikler (pt_media.glsl FEAT_*), w=telafisiz pdf ölçeği (floatBits)
} u;

layout(set = 0, binding = 1, std430) readonly buffer PrimBuf { GpuPrim prims[]; };
layout(set = 0, binding = 2, std430) readonly buffer BvhBuf { GpuBvhNode bvhNodes[]; };
layout(set = 0, binding = 3, std430) readonly buffer MatBuf { GpuMaterial materials[]; };
layout(set = 0, binding = 4, std430) readonly buffer LightBuf { GpuLight lights[]; };
layout(set = 0, binding = 5, std430) readonly buffer TexInfoBuf { GpuTexInfo texInfos[]; };
layout(set = 0, binding = 6, std430) readonly buffer TexPixBuf { uint texPixels[]; };
layout(set = 0, binding = 7, std430) readonly buffer EnvPixBuf { vec4 envPixels[]; }; // rgb, w=seçim pdf'i (uv)
layout(set = 0, binding = 8, std430) buffer OutBeautyBuf { vec4 outBeauty[]; };
layout(set = 0, binding = 9, std430) buffer OutAovBuf { vec4 outAovs[]; };
layout(set = 0, binding = 10, std430) readonly buffer LinkBuf { GpuLinkEntry linkTable[]; };
layout(set = 0, binding = 11, std430) readonly buffer MotionBuf { GpuInstanceMotion motionTable[]; };
layout(set = 0, binding = 12, std430) buffer OutPassBuf { vec4 outPasses[]; };

// Geçiş tamponu yerleşimi (vulkan_device.cpp passStride ile aynı): hepsi istenince piksel başına
// PASS_STRIDE vec4 (gruplar 8. yuvadan), yalnız ışık grupları istenince grup başına bir vec4.
uint passGroupCount() { return u.flags.y != 0u ? min(u.flags.z, 16u) : 0u; }
uint passStride() { return u.flags.y == 2u ? max(passGroupCount(), 1u) : PASS_STRIDE; }
uint groupSlot(uint pixIdx, uint g) {
    return pixIdx * passStride() + (u.flags.y == 2u ? 0u : 8u) + min(g, passGroupCount() - 1u);
}
// Düz renk arka planın grubu (Scene::backgroundLightGroupIndex).
uint backgroundGroup() { return (u.flags.w & 256u) != 0u ? 0u : u.envInfo.w; }
// Mikro-yüzey enerji tabloları (CPU materials/microfacet.cpp'nin aynısı, düzen: microfacetEnergyTables()).
layout(set = 0, binding = 20, std430) readonly buffer BsdfLutBuf { float bsdfLut[]; };
layout(set = 0, binding = 21, std430) readonly buffer PrimTanBuf { GpuPrimTangent primTans[]; };
layout(set = 0, binding = 22, std430) readonly buffer VolumeBuf { GpuVolume volumes[]; };
layout(set = 0, binding = 23, std430) readonly buffer VolDataBuf { float volData[]; };
layout(set = 0, binding = 24, std430) readonly buffer LabelBuf { GpuLabel labels[]; };
layout(set = 0, binding = 25, std430) readonly buffer LightSampBuf { uint lightSamp[]; };
layout(set = 0, binding = 26, std430) readonly buffer LightNodeBuf { GpuLightNode lightNodes[]; };

#ifdef PHOTON_USE_RAY_QUERY
layout(set = 0, binding = 13) uniform accelerationStructureEXT topLevelAS;
#endif

#include "pt_sampler.glsl"

float luminance(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

bool isFiniteVec3(vec3 v) {
    return !(any(isnan(v)) || any(isinf(v)));
}

float powerHeuristic(float nf, float fPdf, float ng, float gPdf) {
    float f = nf * fPdf;
    float g = ng * gPdf;
    float denom = f * f + g * g;
    return denom > 0.0 ? (f * f) / denom : 0.0;
}

// ── Çerçeve (ONB, Frisvad / Duff) ──
void makeFrame(vec3 n, out vec3 s, out vec3 t) {
    float sg = n.z >= 0.0 ? 1.0 : -1.0;
    float a = -1.0 / (sg + n.z);
    float b = n.x * n.y * a;
    s = vec3(1.0 + sg * n.x * n.x * a, sg * b, -sg * n.x);
    t = vec3(b, sg + n.y * n.y * a, -n.y);
}

vec3 toLocal(vec3 v, vec3 s, vec3 t, vec3 n) {
    return vec3(dot(v, s), dot(v, t), dot(v, n));
}

vec3 toWorld(vec3 v, vec3 s, vec3 t, vec3 n) {
    return s * v.x + t * v.y + n * v.z;
}

vec2 sampleDisk(vec2 u) {
    float r = sqrt(max(u.x, 0.0));
    float theta = TWO_PI * u.y;
    return vec2(r * cos(theta), r * sin(theta));
}

vec3 cosineSampleHemisphere(vec2 u) {
    vec2 d = sampleDisk(u);
    float z = sqrt(max(0.0, 1.0 - dot(d, d)));
    return vec3(d.x, d.y, z);
}

#include "pt_materials_ext.glsl"

// ── Kuaterniyon SLERP + TRS hareket enterpolasyonu ──
vec4 quatSlerp(vec4 a, vec4 b, float t) {
    float d = dot(a, b);
    if (d < 0.0) { b = -b; d = -d; }
    if (d > 0.9995) return normalize(mix(a, b, t));
    float theta = acos(clamp(d, -1.0, 1.0));
    float s = sin(theta);
    return normalize((sin((1.0 - t) * theta) * a + sin(t * theta) * b) / max(s, 1e-6));
}

vec3 quatRotate(vec4 q, vec3 v) {
    vec3 uq = q.xyz;
    float s = q.w;
    return 2.0 * dot(uq, v) * uq + (s * s - dot(uq, uq)) * v + 2.0 * s * cross(uq, v);
}

void evalMotionPointNormal(uint motionIdx, float t, vec3 lp0, vec3 le1, vec3 le2,
                           out vec3 wp0, out vec3 we1, out vec3 we2, out vec4 qOut, out vec3 scaleOut) {
    GpuInstanceMotion m = motionTable[motionIdx];
    vec3 pos = mix(m.pos0.xyz, m.pos1.xyz, t);
    vec4 q = quatSlerp(m.quat0, m.quat1, t);
    vec3 sc = mix(m.scale0.xyz, m.scale1.xyz, t);
    wp0 = quatRotate(q, lp0 * sc) + pos;
    vec3 wp1 = quatRotate(q, (lp0 + le1) * sc) + pos;
    vec3 wp2 = quatRotate(q, (lp0 + le2) * sc) + pos;
    we1 = wp1 - wp0;
    we2 = wp2 - wp0;
    qOut = q;
    scaleOut = sc;
}

vec3 motionTransformNormal(vec4 q, vec3 sc, vec3 ln) {
    vec3 invS = vec3(
        abs(sc.x) > 1e-8 ? 1.0 / sc.x : 0.0,
        abs(sc.y) > 1e-8 ? 1.0 / sc.y : 0.0,
        abs(sc.z) > 1e-8 ? 1.0 / sc.z : 0.0
    );
    return normalize(quatRotate(q, ln * invS));
}

// ── Doku & Ortam Haritası Örneklemesi ──
float srgbToLinear(float c) {
    return c <= 0.04045 ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4);
}

vec4 decodeTexel(uint packed, bool isSrgb) {
    vec4 c = vec4(
        float(packed & 0xFFu),
        float((packed >> 8u) & 0xFFu),
        float((packed >> 16u) & 0xFFu),
        float((packed >> 24u) & 0xFFu)
    ) * (1.0 / 255.0);
    if (isSrgb) {
        c.r = srgbToLinear(c.r);
        c.g = srgbToLinear(c.g);
        c.b = srgbToLinear(c.b);
    }
    return c;
}

// Doku yerleşimi (core/math/texture_placement.h ile aynı): UV ya da kutu izdüşümü → tex = M · uv + t.
vec2 textureCoord(bool boxMap, vec2 uv, vec3 p, vec3 n, vec4 xf, vec2 t) {
    if (boxMap) {
        vec3 a = abs(n);
        if (a.x >= a.y && a.x >= a.z) uv = vec2(n.x < 0.0 ? p.z : -p.z, -p.y);
        else if (a.y >= a.z) uv = vec2(p.x, n.y < 0.0 ? -p.z : p.z);
        else uv = vec2(n.z < 0.0 ? -p.x : p.x, -p.y);
    }
    return vec2(dot(xf.xy, uv), dot(xf.zw, uv)) + t;
}

// Kutu eşlemede görüntünün sağ yönü (texture_placement.h boxMapTangent).
vec3 boxMapTangent(vec3 n) {
    vec3 a = abs(n);
    if (a.x >= a.y && a.x >= a.z) return vec3(0.0, 0.0, n.x < 0.0 ? 1.0 : -1.0);
    if (a.y >= a.z) return vec3(1.0, 0.0, 0.0);
    return vec3(n.z < 0.0 ? -1.0 : 1.0, 0.0, 0.0);
}

// Specular/Glossiness -> metal/pürüzlülük (materials/pbr_maps.h specGlossToMetalRough).
void specGlossToMetalRough(vec3 diffuse, vec3 specular, out vec3 base, out float metallic) {
    const float kD = 0.04;
    const vec3 lum = vec3(0.299, 0.587, 0.114);
    float oneMinusSpec = 1.0 - max(specular.r, max(specular.g, specular.b));
    float d = sqrt(dot(lum, diffuse * diffuse)), s = sqrt(dot(lum, specular * specular));
    metallic = 0.0;
    if (s >= kD) {
        float b = d * oneMinusSpec / (1.0 - kD) + s - 2.0 * kD;
        float disc = max(b * b - 4.0 * kD * (kD - s), 0.0);
        metallic = clamp((-b + sqrt(disc)) / (2.0 * kD), 0.0, 1.0);
    }
    vec3 fromDiffuse = diffuse * (oneMinusSpec / (1.0 - kD) / max(1.0 - metallic, 1e-4));
    vec3 fromSpec = (specular - vec3(kD * (1.0 - metallic))) / max(metallic, 1e-4);
    base = clamp(mix(fromDiffuse, fromSpec, metallic * metallic), 0.0, 1.0);
}

// Normal haritasının xy'si (x sağ, y yukarı) görüntüyle birlikte döner (TextureMatrix::rotateNormal).
vec2 rotateNormalXY(vec2 n, vec4 xf) {
    if (xf.y == 0.0 && xf.x > 0.0) return n;
    float len = length(xf.xy);
    if (len <= 1e-20) return n;
    vec2 cs = vec2(xf.x, -xf.y) / len;
    return vec2(cs.x * n.x - cs.y * n.y, cs.y * n.x + cs.x * n.y);
}

// UDIM setinde uv'nin karosu (Image::UdimGrid::find): set = (sütun, satır, ilk karo, ·). Karolar satır satır
// durur; sonuncunun ardındaki girdi "karo yok" rengidir. uv karonun içine taşınır.
uint udimTile(uvec4 set, inout vec2 uv) {
    vec2 c = floor(uv);
    vec2 n = vec2(set.xy);
    uv -= c;
    if (c.x == n.x && uv.x < 1e-5) { c.x -= 1.0; uv.x = 1.0; } // son karonun tam sağ ve alt kenarı
    if (c.y == 1.0 && uv.y < 1e-5) { c.y = 0.0; uv.y = 1.0; }
    if (!(c.x >= 0.0 && c.x < n.x && c.y <= 0.0 && -c.y < n.y)) return set.z + set.x * set.y;
    return set.z + uint(-c.y) * set.x + uint(c.x);
}

vec4 sampleTexture(int texId, vec2 uv) {
    if (texId < 0) return vec4(1.0);
    uvec4 info = texInfos[texId].info;
    bool tile = (info.w & 2u) != 0u;
    if (tile) info = texInfos[udimTile(info, uv)].info;
    else uv = fract(uv);
    uint w = info.x;
    uint off = info.z;
    bool isSrgb = (info.w & 1u) != 0u;
    if (w == 0u || info.y == 0u) return vec4(1.0);
    ivec2 n = ivec2(info.xy);
    vec2 f = uv * vec2(n) - 0.5;
    ivec2 p0 = ivec2(floor(f));
    float fx = f.x - float(p0.x);
    float fy = f.y - float(p0.y);
    ivec2 p1 = p0 + 1;
    if (tile) { // karo komşusuna taşmaz
        p0 = max(p0, ivec2(0));
        p1 = min(p1, n - 1);
    } else {
        p0 = (p0 % n + n) % n;
        p1 = (p0 + 1) % n;
    }
    uint ux0 = uint(p0.x), uy0 = uint(p0.y), ux1 = uint(p1.x), uy1 = uint(p1.y);
    vec4 c00 = decodeTexel(texPixels[off + uy0 * w + ux0], isSrgb);
    vec4 c10 = decodeTexel(texPixels[off + uy0 * w + ux1], isSrgb);
    vec4 c01 = decodeTexel(texPixels[off + uy1 * w + ux0], isSrgb);
    vec4 c11 = decodeTexel(texPixels[off + uy1 * w + ux1], isSrgb);
    return mix(mix(c00, c10, fx), mix(c01, c11, fx), fy);
}

vec3 evalEnvironment(vec3 dir) {
    if ((u.flags.w & 2u) == 0u) return vec3(0.0);
    vec3 d = normalize(dir);
    vec3 col = vec3(0.5 * u.camV_int.w);
    uint ew = u.envInfo.x;
    uint eh = u.envInfo.y;
    if (ew > 0u && eh > 0u) {
        float theta = acos(clamp(d.y, -1.0, 1.0));
        float phi = atan(-d.z, d.x) + PI + u.camU_rot.w;
        float fu = fract(phi / TWO_PI) * float(ew) - 0.5;
        float fv = clamp(theta / PI, 0.0, 1.0) * float(eh) - 0.5;
        int x0 = int(floor(fu));
        int y0 = clamp(int(floor(fv)), 0, int(eh) - 1);
        int y1 = clamp(y0 + 1, 0, int(eh) - 1);
        float fx = fu - float(x0);
        float fy = clamp(fv - float(y0), 0.0, 1.0);
        int iew = int(ew);
        uint ux0 = uint(((x0 % iew) + iew) % iew);
        uint ux1 = (ux0 + 1u) % ew;
        vec3 c00 = envPixels[uint(y0) * ew + ux0].rgb;
        vec3 c10 = envPixels[uint(y0) * ew + ux1].rgb;
        vec3 c01 = envPixels[uint(y1) * ew + ux0].rgb;
        vec3 c11 = envPixels[uint(y1) * ew + ux1].rgb;
        col = mix(mix(c00, c10, fx), mix(c01, c11, fx), fy) * u.camV_int.w;
    }
    if ((u.flags.w & 4u) != 0u && dot(d, u.sunDir_cosMax.xyz) >= u.sunDir_cosMax.w) {
        col += u.sunRad_ftype.rgb;
    }
    return col;
}

// ── Light Linking & Shadow Linking (O(1) 64-bit bitmask) ──
bool bitTest64(uint lo, uint hi, uint slot) {
    if (slot >= 64u) return false;
    return slot < 32u ? ((lo & (1u << slot)) != 0u) : ((hi & (1u << (slot - 32u))) != 0u);
}

const uint LINK_ANY = 0xFFFFFFFFu; // alıcı henüz belli değil: bağlantıya bakılmaz

bool isLightLinked(uint lightIdx, uint slot) {
    if ((u.flags.w & 64u) == 0u || slot == LINK_ANY) return true;
    uvec4 m = linkTable[lightIdx].lightMask;
    if ((m.x | m.y) != 0u) return bitTest64(m.x, m.y, slot);
    if ((m.z | m.w) != 0u) return !bitTest64(m.z, m.w, slot);
    return true;
}

bool isShadowLinked(int lightIdx, uint slot) {
    if (lightIdx < 0 || (u.flags.w & 32u) == 0u) return true;
    uvec4 m = linkTable[uint(lightIdx)].shadowMask;
    if ((m.x | m.y) != 0u) return bitTest64(m.x, m.y, slot);
    if ((m.z | m.w) != 0u) return !bitTest64(m.z, m.w, slot);
    return true;
}

// ── Kesişim veri yapısı & BVH2 / VK_KHR_ray_query ──
struct HitInfo {
    bool hit;
    float t;
    float u;
    float v;
    uint primIdx;
};

bool intersectAabb(vec3 bmin, vec3 bmax, vec3 ro, vec3 invRd, float tMin, float tMax) {
    vec3 t0 = (bmin - ro) * invRd;
    vec3 t1 = (bmax - ro) * invRd;
    vec3 tsmall = min(t0, t1);
    vec3 tbig = max(t0, t1);
    float tn = max(max(tsmall.x, tsmall.y), max(tsmall.z, tMin));
    float tf = min(min(tbig.x, tbig.y), min(tbig.z, tMax));
    return tf >= tn;
}

bool intersectPrim(uint idx, vec3 ro, vec3 rd, float tMin, float tMax, float rayTime, uint visMask, bool camRay,
                   out float outT, out float outU, out float outV) {
    GpuPrim p = prims[idx];
    uint flags = floatBitsToUint(p.e1_flags.w);
    uint pVis = (flags >> 8u) & 0x1Fu;
    if ((pVis & visMask) == 0u) return false;
    if (camRay && ((flags & 2u) != 0u)) return false;

    if ((flags & 1u) != 0u) {
        // Küre. Ayırtaç halfB² − a·c uzak/küçük kürede iptale uğrar (kenara yakın ışınlar ıskalanır);
        // eşdeğer a·(r² − |f|²), f = ışının merkeze en yakın noktası (CPU Sphere ile aynı).
        vec3 oc = ro - p.p0_mat.xyz;
        float r = p.e1_flags.x;
        float a = dot(rd, rd);
        float halfB = dot(oc, rd);
        float c = dot(oc, oc) - r * r;
        float fl = length(oc - rd * (halfB / a));
        float disc = a * (r + fl) * (r - fl);
        if (disc < 0.0) return false;
        float sq = sqrt(disc);
        float qq = -(halfB + (halfB < 0.0 ? -sq : sq));
        float t0 = qq / a;
        float t1 = qq != 0.0 ? c / qq : t0;
        float root = min(t0, t1);
        if (root <= tMin || root >= tMax) {
            root = max(t0, t1);
            if (root <= tMin || root >= tMax) return false;
        }
        outT = root;
        outU = 0.0;
        outV = 0.0;
        return true;
    }
    if ((flags & 16u) != 0u) {
        // Disk (elips): p0 merkez, e1/e2 yarı eksenler, ng normal, n0/n1 ters eksenler.
        vec3 nrm = p.ng_v1.xyz;
        float denom = dot(rd, nrm);
        if (abs(denom) < 1e-12) return false;
        float t = dot(p.p0_mat.xyz - ro, nrm) / denom;
        if (t <= tMin || t >= tMax) return false;
        vec3 q = ro + rd * t - p.p0_mat.xyz;
        float es = dot(q, p.n0_u0.xyz), er = dot(q, p.n1_v0.xyz);
        if (es * es + er * er > 1.0) return false;
        outT = t;
        outU = es;
        outV = er;
        return true;
    }
    if ((flags & 32u) != 0u) {
        // Açık silindir: p0 merkez, e1 birim eksen, e2.x yarıçap, e2.y yarı boy. Eksene dik
        // bileşenlerde kararlı ikinci derece denklem, sonra boy sınırı (CPU Cylinder ile aynı).
        vec3 ax = p.e1_flags.xyz;
        float rad = p.e2_meta.x, hl = p.e2_meta.y;
        vec3 o = ro - p.p0_mat.xyz;
        float oz = dot(o, ax), dz = dot(rd, ax);
        vec3 op = o - ax * oz, dp = rd - ax * dz;
        float a = dot(dp, dp);
        if (a <= 1e-12 * dot(rd, rd)) return false;
        float b = 2.0 * dot(op, dp), c = dot(op, op) - rad * rad;
        float fl = length(op - dp * (0.5 * b / a));
        float disc = 4.0 * a * (rad + fl) * (rad - fl);
        if (disc < 0.0) return false;
        float rq = sqrt(disc);
        float qq = -0.5 * (b < 0.0 ? b - rq : b + rq);
        float ta = qq / a;
        float tb = qq != 0.0 ? c / qq : ta;
        float t0 = min(ta, tb), t1 = max(ta, tb);
        float t = t0;
        if (t <= tMin || t >= tMax || abs(oz + t * dz) > hl) {
            t = t1;
            if (t <= tMin || t >= tMax || abs(oz + t * dz) > hl) return false;
        }
        outT = t;
        outU = 0.0;
        outV = 0.0;
        return true;
    }

    // Üçgen (statik veya hareketli MeshInstance)
    vec3 v0 = p.p0_mat.xyz;
    vec3 e1 = p.e1_flags.xyz;
    vec3 e2 = p.e2_meta.xyz;
    if ((flags & 8u) != 0u) {
        uint meta = floatBitsToUint(p.e2_meta.w);
        uint mIdx = (meta >> 16u) - 1u;
        vec4 qTmp;
        vec3 sTmp;
        evalMotionPointNormal(mIdx, rayTime, v0, e1, e2, v0, e1, e2, qTmp, sTmp);
    }
    vec3 h = cross(rd, e2);
    float a = dot(e1, h);
    if (abs(a) < 1e-20) return false; // milimetrenin altındaki üçgenler de sayılır
    float f = 1.0 / a;
    vec3 s = ro - v0;
    float bu = f * dot(s, h);
    if (bu < 0.0 || bu > 1.0) return false;
    vec3 q = cross(s, e1);
    float bv = f * dot(rd, q);
    if (bv < 0.0 || bu + bv > 1.0) return false;
    float t = f * dot(e2, q);
    if (t <= tMin || t >= tMax) return false;
    outT = t;
    outU = bu;
    outV = bv;
    return true;
}

void traverseBvh(uint rootIdx, vec3 ro, vec3 rd, float tMin, float rayTime, uint visMask, bool camRay,
                 inout HitInfo best) {
    if (u.counts.y == 0u || rootIdx >= u.counts.y) return;
    vec3 invRd = 1.0 / vec3(
        abs(rd.x) > 1e-12 ? rd.x : (rd.x >= 0.0 ? 1e-12 : -1e-12),
        abs(rd.y) > 1e-12 ? rd.y : (rd.y >= 0.0 ? 1e-12 : -1e-12),
        abs(rd.z) > 1e-12 ? rd.z : (rd.z >= 0.0 ? 1e-12 : -1e-12)
    );
    uint stack[64];
    int sp = 0;
    stack[sp++] = rootIdx;
    while (sp > 0) {
        uint ni = stack[--sp];
        GpuBvhNode node = bvhNodes[ni];
        if (!intersectAabb(node.bmin_left.xyz, node.bmax_meta.xyz, ro, invRd, tMin, best.t)) continue;
        uint w1 = floatBitsToUint(node.bmin_left.w);
        uint w2 = floatBitsToUint(node.bmax_meta.w);
        if ((w2 & 0x80000000u) != 0u) {
            uint cnt = w2 & 0x7FFFFFFFu;
            for (uint i = 0u; i < cnt; ++i) {
                float ht, hu, hv;
                if (intersectPrim(w1 + i, ro, rd, tMin, best.t, rayTime, visMask, camRay, ht, hu, hv)) {
                    best.hit = true;
                    best.t = ht;
                    best.u = hu;
                    best.v = hv;
                    best.primIdx = w1 + i;
                }
            }
        } else {
            if (sp + 2 <= 64) {
                stack[sp++] = w2;
                stack[sp++] = w1;
            }
        }
    }
}

HitInfo traceScene(vec3 ro, vec3 rd, float tMin, float tMax, float rayTime, uint visMask, bool camRay) {
    HitInfo best;
    best.hit = false;
    best.t = tMax;
    best.u = 0.0;
    best.v = 0.0;
    best.primIdx = 0u;

#ifdef PHOTON_USE_RAY_QUERY
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, topLevelAS, gl_RayFlagsNoneEXT, visMask, ro, tMin, rd, tMax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint pIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false) +
                        rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
            uint pFlags = floatBitsToUint(prims[pIdx].e1_flags.w);
            if (camRay && ((pFlags & 2u) != 0u)) continue;
            rayQueryConfirmIntersectionEXT(rq);
        }
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionTriangleEXT) {
        best.hit = true;
        best.t = rayQueryGetIntersectionTEXT(rq, true);
        vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
        best.u = bary.x;
        best.v = bary.y;
        best.primIdx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true) +
                       rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
    }
    if ((u.flags.w & 16u) != 0u) {
        uint secRoot = floatBitsToUint(u.camEndLL_sec.w);
        traverseBvh(secRoot, ro, rd, tMin, rayTime, visMask, camRay, best);
    }
#else
    traverseBvh(0u, ro, rd, tMin, rayTime, visMask, camRay, best);
#endif
    return best;
}

// ── Kesişim yüzey verisi çözümlemesi ──
struct SurfHit {
    vec3 p;
    float pErr;       ///< p'nin yuvarlama hatası sınırı: yeni ışın yüzeyden bu kadar uzakta başlar (offsetOrigin)
    vec3 n;
    vec3 ng;
    vec3 lift;        ///< üçgenin düz yüzeyinden köşe normallerinin tarif ettiği yumuşak yüzeye (terminatorShift)
    vec3 tangent;
    float tangentSign;
    vec2 uv;
    bool frontFace;
    uint matIdx;
    uint linkSlot;
    int emitterIdx;
    bool shadowCatcher;
    float cryptoObj;
    float cryptoMat;
    vec3 objColor;
    uint matIdHash;
};

float maxAbs(vec3 v) { return max(abs(v.x), max(abs(v.y), abs(v.z))); }

// Işın ofseti geometrinin büyüklüğüyle ölçeklenir (CPU'daki pError'ın karşılığı; 64 ulp, RT çekirdeklerinin
// hassasiyetine pay bırakır). Sabit 0.1 mm, küçük ürünlerde camın önündeki etiketi ya da içindeki sıvıyı atlatıyordu.
float rayError(float magnitude) { return max(magnitude * 4e-6, 2e-6); }

// Üçgende yalnız hatanın normal yönündeki payı gerekir (ray_spawn.h: |n| · pError); kenar boyu ayrıca, çekirdeğin
// kesişim hatası için küçük bir katsayıyla girer (Binder ve ark. 2021, "Self-Intersection Avoidance").
// Bileşenlerin toplamı alınsaydı sahnenin 200 katı olan otomatik zeminde ofset santimetrelere çıkar, gölge ışını
// alan ışığının panelini geçip ona takılırdı.
float triangleRayError(vec3 n, vec3 p0, vec3 e1, vec3 e2) {
    return max(dot(abs(n), abs(p0) + abs(e1) + abs(e2)) * 4e-6 + max(maxAbs(e1), maxAbs(e2)) * 6e-7, 2e-6);
}

SurfHit resolveHit(HitInfo h, vec3 ro, vec3 rd, float rayTime) {
    SurfHit sh;
    GpuPrim pr = prims[h.primIdx];
    uint flags = floatBitsToUint(pr.e1_flags.w);
    uint meta = floatBitsToUint(pr.e2_meta.w);
    sh.p = ro + rd * h.t;
    sh.matIdx = floatBitsToUint(pr.p0_mat.w);
    sh.linkSlot = (flags >> 16u) & 0xFFu;
    sh.emitterIdx = int(meta & 0xFFFFu) - 1;
    sh.shadowCatcher = (flags & 4u) != 0u;
    sh.cryptoObj = pr.uv2_crypto.z;
    sh.cryptoMat = pr.uv2_crypto.w;
    sh.objColor = pr.objColor_p.rgb;
    sh.matIdHash = floatBitsToUint(pr.objColor_p.w);
    sh.lift = vec3(0.0);
    sh.tangent = vec3(0.0);
    sh.tangentSign = 1.0;

    if ((flags & 1u) != 0u) {
        vec3 outN = normalize(sh.p - pr.p0_mat.xyz);
        sh.p = pr.p0_mat.xyz + outN * pr.e1_flags.x; // ışının uzaklık hatası kürenin üstüne geri alınır
        sh.pErr = rayError(maxAbs(pr.p0_mat.xyz) + pr.e1_flags.x);
        sh.ng = outN;
        sh.n = outN;
        float theta = acos(clamp(outN.y, -1.0, 1.0));
        float phi = atan(-outN.z, outN.x) + PI; // sphere.cpp ile aynı: görüntü dışarıdan aynalanmaz
        sh.uv = vec2(phi / TWO_PI, theta / PI);
        float rXZ = outN.x * outN.x + outN.z * outN.z;
        sh.tangent = rXZ > 1e-8 ? normalize(vec3(outN.z, 0.0, -outN.x)) : vec3(1.0, 0.0, 0.0);
    } else if ((flags & 16u) != 0u) {
        // Disk: düz normal; uv kutupsal (açı / 2π, merkezden kenara 0..1). h.u, h.v elips koordinatları.
        sh.pErr = rayError(maxAbs(sh.p) + h.t);
        sh.ng = pr.ng_v1.xyz;
        sh.n = sh.ng;
        float phi = (h.u == 0.0 && h.v == 0.0) ? 0.0 : atan(h.v, h.u);
        if (phi < 0.0) phi += TWO_PI;
        sh.uv = vec2(phi / TWO_PI, sqrt(h.u * h.u + h.v * h.v));
        sh.tangent = dot(pr.e1_flags.xyz, pr.e1_flags.xyz) > 1e-12 ? normalize(pr.e1_flags.xyz) : vec3(1.0, 0.0, 0.0);
    } else if ((flags & 32u) != 0u) {
        // Silindir: dış normal eksenden radyal; uv = (açı / 2π, boy boyunca 0..1).
        sh.pErr = rayError(maxAbs(sh.p) + h.t);
        vec3 ax = pr.e1_flags.xyz;
        vec3 q = sh.p - pr.p0_mat.xyz;
        float z = dot(q, ax);
        vec3 radial = q - ax * z;
        vec3 outN = dot(radial, radial) > 0.0 ? normalize(radial) : pr.n0_u0.xyz;
        sh.ng = outN;
        sh.n = outN;
        float phi = atan(dot(outN, pr.n1_v0.xyz), dot(outN, pr.n0_u0.xyz));
        if (phi < 0.0) phi += TWO_PI;
        sh.uv = vec2(phi / TWO_PI, 0.5 * (z / max(pr.e2_meta.y, 1e-20) + 1.0));
        vec3 tv = cross(ax, outN);
        sh.tangent = dot(tv, tv) > 1e-12 ? normalize(tv) : pr.n1_v0.xyz;
    } else {
        float w = 1.0 - h.u - h.v;
        vec3 n0 = pr.n0_u0.xyz, n1 = pr.n1_v0.xyz, n2 = pr.n2_u1.xyz;
        vec3 sn = normalize(n0 * w + n1 * h.u + n2 * h.v);
        vec3 gn = pr.ng_v1.xyz;
        GpuPrimTangent pt = primTans[h.primIdx];
        vec3 tn = pt.t0.xyz * w + pt.t1.xyz * h.u + pt.t2.xyz * h.v;
        sh.tangentSign = pt.t0.w < 0.0 ? -1.0 : 1.0;
        // Nokta barisentrik koordinatlardan: ışının uzunluğuna bağlı hata taşımaz, üçgenin düzleminde kalır.
        vec3 tp0 = pr.p0_mat.xyz, te1 = pr.e1_flags.xyz, te2 = pr.e2_meta.xyz;
        if ((flags & 8u) != 0u) {
            uint mIdx = (meta >> 16u) - 1u;
            vec3 wp0, we1, we2, sc;
            vec4 q;
            evalMotionPointNormal(mIdx, rayTime, pr.p0_mat.xyz, pr.e1_flags.xyz, pr.e2_meta.xyz, wp0, we1, we2, q, sc);
            sn = motionTransformNormal(q, sc, sn);
            gn = motionTransformNormal(q, sc, gn);
            n0 = motionTransformNormal(q, sc, n0);
            n1 = motionTransformNormal(q, sc, n1);
            n2 = motionTransformNormal(q, sc, n2);
            tn = quatRotate(q, tn * sc);
            tp0 = wp0;
            te1 = we1;
            te2 = we2;
        }
        sh.p = tp0 + te1 * h.u + te2 * h.v;
        sh.lift = n0 * (w * max(0.0, dot(tp0 - sh.p, n0))) + n1 * (h.u * max(0.0, dot(tp0 + te1 - sh.p, n1))) +
                  n2 * (h.v * max(0.0, dot(tp0 + te2 - sh.p, n2)));
        sh.n = dot(sn, sn) > 1e-12 ? normalize(sn) : normalize(gn);
        sh.ng = dot(gn, gn) > 1e-12 ? normalize(gn) : sh.n;
        sh.pErr = triangleRayError(sh.ng, tp0, te1, te2);
        sh.tangent = dot(tn, tn) > 1e-12 ? normalize(tn) : vec3(0.0);
        vec2 uv0 = vec2(pr.n0_u0.w, pr.n1_v0.w);
        vec2 uv1 = vec2(pr.n2_u1.w, pr.ng_v1.w);
        vec2 uv2 = pr.uv2_crypto.xy;
        sh.uv = uv0 * w + uv1 * h.u + uv2 * h.v;
    }

    sh.frontFace = dot(rd, sh.ng) < 0.0;
    if (!sh.frontFace) {
        sh.ng = -sh.ng;
        sh.n = -sh.n;
        sh.tangentSign = -sh.tangentSign; // cross(n, t) da döndü: bitangent yerinde kalsın (triangle.cpp)
    } else if (dot(sh.n, sh.ng) < 0.0) {
        sh.n = -sh.n;
    }
    // Kaba üçgenli modelin siluetinde yumuşak normal bakıştan öteye dönebilir: ufka kadar geri yatırılır (CPU setFaceNormal).
    float away = dot(sh.n, rd) + 1e-3;
    if (away > 0.0) sh.n = normalize(sh.n - rd * away);
    return sh;
}

vec3 offsetOrigin(SurfHit sh, vec3 dir) {
    return sh.p + sh.ng * (dot(dir, sh.ng) >= 0.0 ? sh.pErr : -sh.pErr);
}

// ── Birleşik OpenPBR / Disney + Lambert + Dielectric + Mirror BSDF ──
float schlickFresnel(float cosT, float f0) {
    float x = clamp(1.0 - cosT, 0.0, 1.0);
    float x2 = x * x;
    return f0 + (1.0 - f0) * x2 * x2 * x;
}

vec3 schlickFresnel3(float cosT, vec3 f0) {
    float x = clamp(1.0 - cosT, 0.0, 1.0);
    float x2 = x * x;
    return f0 + (vec3(1.0) - f0) * (x2 * x2 * x);
}

struct ResolvedMat {
    uint type; // 0=Disney, 1=Lambert, 2=Glass, 3=Mirror
    vec3 baseColor;
    float metallic;
    float roughness;
    float specular;
    float ior;
    float specTrans;
    float coat;
    float coatRough;
    float coatIor;
    vec3 coatTint;
    float sheen;
    vec3 sheenColor;
    vec3 emission;
    float opacity;
    bool thinWalled;
    vec3 edgeTint;
    float diffuseRoughness;
    float sheenRoughness;
    float diffuseTransmission;
    bool customSheenColor;
    float anisotropy;
    float thinFilmThickness;
    float thinFilmIor;
    float subsurface;
    bool inFlake;
    vec3 flakeNormal;
};

#include "pt_labels.glsl"

// ── Kir ve kenar aşınması (CPU: path_tracer.cpp pickSurfaceLayer, disney.cpp resolve) ──
const uint FEAT_DIRT = 4u;

bool surfaceNearby(SurfHit sh, vec3 n, float side, float radius, float rayTime, inout uint rng) {
    for (int i = 0; i < 3; ++i) {
        vec3 T, B;
        makeFrame(n, T, B);
        vec3 l = cosineSampleHemisphere(rand2(rng));
        vec3 dir = normalize(T * l.x + B * l.y + n * l.z) * side;
        if (traceScene(offsetOrigin(sh, dir), dir, 0.0, radius * rand1(rng), rayTime, VIS_SHADOW, false).hit) return true;
    }
    return false;
}

void applySurfaceDirt(GpuMaterial m, SurfHit sh, vec3 n, vec2 uv, float rayTime, inout uint rng, inout ResolvedMat r) {
    if (r.specTrans > 0.0 && !sh.frontFace) n = -n; // kapalı camda içeriden de dış yüzeyin kiri
    uint layer = 0u;
    if (m.wearCol_amount.w > 0.0 && rand1(rng) < m.wearCol_amount.w && surfaceNearby(sh, n, -1.0, m.wearParams.y, rayTime, rng)) {
        layer = 2u;
    } else if (m.dirtCol_amount.w > 0.0) {
        float up = clamp(n.y, 0.0, 1.0);
        float w = m.dirtCol_amount.w * sampleTexture(floatBitsToInt(m.dirtParams.w), uv).r * mix(1.0, up * up, m.dirtParams.z);
        if (rand1(rng) < w && (m.dirtParams.y <= 0.0 || surfaceNearby(sh, n, 1.0, m.dirtParams.y, rayTime, rng))) layer = 1u;
    }
    if (layer == 0u) return;
    r.baseColor = layer == 1u ? m.dirtCol_amount.rgb : m.wearCol_amount.rgb;
    r.roughness = max(0.001, layer == 1u ? m.dirtParams.x : m.wearParams.x);
    r.metallic = layer == 1u ? 0.0 : m.wearParams.z;
    r.specular = 0.5;
    r.specTrans = r.coat = r.sheen = r.anisotropy = r.thinFilmThickness = r.subsurface = r.diffuseTransmission = 0.0;
    r.edgeTint = vec3(1.0);
    r.inFlake = false;
}

ResolvedMat resolveMaterial(uint matIdx, inout SurfHit sh, vec3 wo, float rayTime, inout uint rng) {
    GpuMaterial m = materials[matIdx];
    ResolvedMat r;
    uint firstLabel = floatBitsToUint(m.labelMeta.x);
    uint labelCount = floatBitsToUint(m.labelMeta.y);
    if (labelCount > 0u && tryResolveLabel(firstLabel, labelCount, sh, r)) {
        return r;
    }

    r.type = floatBitsToUint(m.sheenCol_type.w);
    r.baseColor = m.base_metallic.rgb;
    r.metallic = m.base_metallic.w;
    r.roughness = m.rough_spec_ior_t.x;
    r.specular = m.rough_spec_ior_t.y;
    r.ior = m.rough_spec_ior_t.z;
    r.specTrans = m.rough_spec_ior_t.w;
    r.coat = m.coat_cr_ci_sheen.x;
    r.coatRough = m.coat_cr_ci_sheen.y;
    r.coatIor = m.coat_cr_ci_sheen.z;
    r.sheen = m.coat_cr_ci_sheen.w;
    r.coatTint = m.coatTint_opacity.rgb;
    r.opacity = m.coatTint_opacity.w;
    r.sheenColor = m.sheenCol_type.rgb;
    r.emission = m.emit_flags.rgb;
    uint mf = floatBitsToUint(m.emit_flags.w);
    if ((mf & 8u) != 0u && !sh.frontFace) r.emission = vec3(0.0); // tek yüzlü yayıcının arka yüzü
    r.thinWalled = (mf & 1u) != 0u;
    r.customSheenColor = (mf & 16u) != 0u;
    r.edgeTint = m.edge_diffRough.rgb;
    r.diffuseRoughness = m.edge_diffRough.w;
    r.sheenRoughness = m.sheenR_dTrans.x;
    r.diffuseTransmission = m.sheenR_dTrans.y;
    r.anisotropy = m.tex1.w;
    r.thinFilmThickness = m.thinFilm_emitTex.x;
    r.thinFilmIor = m.thinFilm_emitTex.y;
    r.subsurface = m.thinFilm_emitTex.w;
    r.inFlake = false;
    r.flakeNormal = sh.n;
    vec3 smoothN = sh.n; // normal haritasından önceki normal: kir ona göre yerleşir

    vec2 uv = textureCoord((mf & 2u) != 0u, sh.uv, sh.p, sh.ng, m.texXf, m.tex1.yz);
    int tAlb  = floatBitsToInt(m.tex0.x);
    int tRgh  = floatBitsToInt(m.tex0.y);
    int tMet  = floatBitsToInt(m.tex0.z);
    int tNorm = floatBitsToInt(m.tex0.w);
    int tOp   = floatBitsToInt(m.tex1.x);
    int tEmit = floatBitsToInt(m.thinFilm_emitTex.z);
    int tBump = floatBitsToInt(m.tex2.y);
    if (tAlb >= 0) r.baseColor = sampleTexture(tAlb, uv).rgb * m.tint_specTex.rgb;
    if (tRgh >= 0) r.roughness = max(0.001, m.mapRange.x + m.mapRange.y * sampleTexture(tRgh, uv).g);
    if (tMet >= 0) r.metallic = clamp(m.mapRange.z + m.mapRange.w * sampleTexture(tMet, uv).b, 0.0, 1.0);
    if (tOp >= 0)  r.opacity *= sampleTexture(tOp, uv).r;
    if (tEmit >= 0 && max(r.emission.r, max(r.emission.g, r.emission.b)) > 0.0) {
        r.emission *= sampleTexture(tEmit, uv).rgb;
    }
    if ((mf & 64u) != 0u) {
        vec3 spec = m.specF_sheenTex.rgb * sampleTexture(floatBitsToInt(m.tint_specTex.w), uv).rgb;
        specGlossToMetalRough(r.baseColor, spec, r.baseColor, r.metallic);
        r.specular = 0.5;
    }
    if ((mf & 32u) != 0u) {
        // Tek değerli ek haritalar kaydırıcıyla çarpılır; olmayan doku 1 döner.
        int tAo = floatBitsToInt(m.tex2.x), tSheen = floatBitsToInt(m.specF_sheenTex.w);
        if (tAo >= 0) r.baseColor *= 1.0 - m.mapNormal.w * (1.0 - sampleTexture(tAo, uv).r);
        r.coat *= sampleTexture(floatBitsToInt(m.tex2.z), uv).r;
        r.coatRough = max(0.001, r.coatRough * sampleTexture(floatBitsToInt(m.tex2.w), uv).r);
        r.specTrans *= sampleTexture(floatBitsToInt(m.tex3.x), uv).r;
        r.specular *= sampleTexture(floatBitsToInt(m.tex3.y), uv).r;
        r.subsurface *= sampleTexture(floatBitsToInt(m.tex3.z), uv).r;
        r.anisotropy *= sampleTexture(floatBitsToInt(m.tex3.w), uv).r;
        if (tSheen >= 0) {
            r.sheenColor = (r.customSheenColor ? r.sheenColor : vec3(1.0)) * sampleTexture(tSheen, uv).rgb;
            r.customSheenColor = true;
        }
    }
    if (tNorm >= 0 || tBump >= 0) {
        vec3 nc = vec3(0.0, 0.0, 1.0);
        if (tNorm >= 0) {
            nc = sampleTexture(tNorm, uv).rgb * 2.0 - vec3(1.0);
            nc.xy *= m.mapNormal.xy;
        }
        if (tBump >= 0) {
            // Kabartma eğimi normal haritasının eğimine eklenir.
            vec3 bc = sampleTexture(tBump, uv).rgb * 2.0 - vec3(1.0);
            nc.xy += bc.xy * (m.mapNormal.z * nc.z / max(bc.z, 0.05));
        }
        nc.xy = rotateNormalXY(nc.xy, m.texXf);
        vec3 T, B;
        // Kutu eşlemede teğet UV'den değil izdüşüm ekseninden gelir.
        if ((mf & 2u) != 0u) shadingFrame(sh.n, boxMapTangent(sh.ng), sh.frontFace ? 1.0 : -1.0, T, B);
        else shadingFrame(sh.n, sh.tangent, sh.tangentSign, T, B);
        vec3 mapped = T * nc.x + B * nc.y + sh.n * nc.z;
        vec3 nNew = dot(mapped, mapped) > 1e-12 ? normalize(mapped) : sh.n;
        if (dot(nNew, sh.n) < 0.0) nNew = -nNew;
        if (dot(wo, wo) > 0.0) {
            vec3 ngRef = dot(sh.ng, sh.ng) > 1e-12 ? normalize(sh.ng) : sh.n;
            if (dot(ngRef, sh.n) < 0.0) ngRef = -ngRef;
            if (dot(ngRef, wo) <= 1e-4) ngRef = sh.n;
            nNew = ensureValidReflection(ngRef, wo, nNew);
        }
        sh.n = nNew;
    }
    if (m.flakes.x > 0.0) {
        resolveFlake(sh.p, m.flakes.y, m.flakes.x, m.flakes.z, sh.n, r.inFlake, r.flakeNormal);
        if (r.inFlake) r.sheenColor = m.flakeCol_ssScale.rgb; // pulda sheen kullanılmaz, register tasarrufu
    }
    if ((u.extra.z & FEAT_DIRT) != 0u && r.type == 0u && max(m.dirtCol_amount.w, m.wearCol_amount.w) > 0.0)
        applySurfaceDirt(m, sh, smoothN, uv, rayTime, rng, r);
    return r;
}

// Bu üçgenin malzemesinde opaklık var mı (haritalı ya da yarı saydam)? Yoksa yüzey çözülmeden geçilir.
bool primHasCutout(uint primIdx) {
    uint mi = floatBitsToUint(prims[primIdx].p0_mat.w);
    return materials[mi].coatTint_opacity.w < 0.999 || floatBitsToInt(materials[mi].tex1.x) >= 0;
}

// Hafif opaklık değerlendirmesi (kesik yüzey atlaması ve gölge ışını için: etiket/pul/normal haritası olmadan).
float evalMaterialOpacity(uint matIdx, SurfHit sh) {
    GpuMaterial m = materials[matIdx];
    float op = m.coatTint_opacity.w;
    int tOp = floatBitsToInt(m.tex1.x);
    if (tOp >= 0) {
        uint mf = floatBitsToUint(m.emit_flags.w);
        vec2 uv = textureCoord((mf & 2u) != 0u, sh.uv, sh.p, sh.ng, m.texXf, m.tex1.yz);
        op *= sampleTexture(tOp, uv).r;
    }
    return clamp(op, 0.0, 1.0);
}

#include "pt_volumes.glsl"

// ── Gölge ışını geçirgenliği (Shadow Linking + ince duvar cam/film + kesik opaklık + hacimler) ──
vec3 traceShadowTransmittance(vec3 ro, vec3 rd, float tMax, float rayTime, int lightIdx, inout uint rng) {
    vec3 T = vec3(1.0);
    vec3 curO = ro;
    float rem = tMax;
    for (int step = 0; step < 32; ++step) {
        HitInfo h = traceScene(curO, rd, 0.0, rem, rayTime, VIS_SHADOW, false);
        if (!h.hit) break;
        GpuPrim p = prims[h.primIdx];
        uint pFlags = floatBitsToUint(p.e1_flags.w);
        uint linkSlot = (pFlags >> 16u) & 0xFFu;
        if (!isShadowLinked(lightIdx, linkSlot)) {
            curO = offsetOrigin(resolveHit(h, curO, rd, rayTime), rd);
            rem -= h.t;
            if (rem <= 0.0) break;
            continue;
        }
        uint matIdx = floatBitsToUint(p.p0_mat.w);
        GpuMaterial m = materials[matIdx];
        uint mFlags = floatBitsToUint(m.emit_flags.w);
        if ((mFlags & 4u) == 0u) return vec3(0.0);
        // İnce duvarlı cam (hava|film|hava dahil) ya da kısmi/dokulu opaklık geçirgenliği
        uint mType = floatBitsToUint(m.sheenCol_type.w);
        SurfHit sh = resolveHit(h, curO, rd, rayTime);
        if (mType == 2u) {
            vec3 R = dielectricThinWallReflectance(dot(rd, sh.ng), m.rough_spec_ior_t.z, m.thinFilm_emitTex.x);
            T *= (vec3(1.0) - R) * m.base_metallic.rgb;
        } else {
            T *= (1.0 - evalMaterialOpacity(matIdx, sh));
        }
        if (max(T.r, max(T.g, T.b)) < 1e-4) return vec3(0.0);
        curO = offsetOrigin(sh, rd);
        rem -= h.t;
        if (rem <= 0.0) break;
        if (step == 31) return vec3(0.0);
    }
    if (max(T.r, max(T.g, T.b)) > 0.0) {
        T *= traceVolumeTransmittance(ro, rd, tMax, rng);
    }
    return T;
}

// ── Disney / OpenPBR BSDF: CPU materials/disney.cpp'nin GLSL karşılığı ──
// EON difüz, GGX speküler (VNDF), F82 metal kenar tonu, Turquin çoklu saçılma telafisi,
// Kulla–Conty katman enerjisi, Charlie sheen, clearcoat, difüz ve speküler geçirgenlik.
// Tüm vektörler yerel çerçevede (+z = gölgeleme normali). Enerji tabloları CPU'nunkiyle aynı
// (binding 20).
const int LUT_N = 32;
const uint LUT_E = 0u;
const uint LUT_EA = 1024u;
const uint LUT_EB = 2048u;
const uint LUT_AVG0 = 3072u;
const uint LUT_AVG1 = 3104u;
const uint LUT_AVG2 = 3136u;
const uint LUT_SHEEN = 3168u;

float lut2D(uint base, float mu, float alpha) {
    float x = clamp(mu, 0.0, 1.0) * float(LUT_N - 1);
    float y = clamp(alpha, 0.0, 1.0) * float(LUT_N - 1);
    int x0 = clamp(int(floor(x)), 0, LUT_N - 1);
    int y0 = clamp(int(floor(y)), 0, LUT_N - 1);
    int x1 = min(x0 + 1, LUT_N - 1);
    int y1 = min(y0 + 1, LUT_N - 1);
    float fx = clamp(x - float(x0), 0.0, 1.0);
    float fy = clamp(y - float(y0), 0.0, 1.0);
    float a = bsdfLut[base + uint(y0 * LUT_N + x0)] * (1.0 - fx) + bsdfLut[base + uint(y0 * LUT_N + x1)] * fx;
    float b = bsdfLut[base + uint(y1 * LUT_N + x0)] * (1.0 - fx) + bsdfLut[base + uint(y1 * LUT_N + x1)] * fx;
    return a * (1.0 - fy) + b * fy;
}

float lut1D(uint base, float alpha) {
    float y = clamp(alpha, 0.0, 1.0) * float(LUT_N - 1);
    int y0 = clamp(int(floor(y)), 0, LUT_N - 1);
    int y1 = min(y0 + 1, LUT_N - 1);
    float fy = clamp(y - float(y0), 0.0, 1.0);
    return bsdfLut[base + uint(y0)] * (1.0 - fy) + bsdfLut[base + uint(y1)] * fy;
}

float ggxDirectionalAlbedo(float mu, float alpha) { return clamp(lut2D(LUT_E, mu, alpha), 1e-3, 1.0); }

float ggxSchlickAlbedo(float mu, float alpha, float f0) {
    float E = clamp(lut2D(LUT_E, mu, alpha), 1e-3, 1.0);
    float ss = f0 * lut2D(LUT_EA, mu, alpha) + lut2D(LUT_EB, mu, alpha);
    return clamp(ss * (1.0 + f0 * (1.0 / E - 1.0)), 0.0, 1.0);
}

float ggxSchlickAverageAlbedo(float alpha, float f0) {
    float v = lut1D(LUT_AVG0, alpha) + f0 * lut1D(LUT_AVG1, alpha) + f0 * f0 * lut1D(LUT_AVG2, alpha);
    return clamp(v, 0.0, 1.0);
}

float charlieSheenAlbedo(float mu, float r) { return max(lut2D(LUT_SHEEN, mu, r), 0.0); }

// Pürüzlü dielektrik çoklu saçılma tabloları (materials/microfacet.cpp DielectricTables ile aynı düzen).
const int DIEL_MU = 24;
const int DIEL_ROUGH = 21;
const int DIEL_IOR = 17;
const uint LUT_DIEL_ENTER    = 4192u;
const uint LUT_DIEL_EXIT     = LUT_DIEL_ENTER + uint(DIEL_IOR * DIEL_ROUGH * DIEL_MU);
const uint LUT_DIEL_FAVG     = LUT_DIEL_EXIT  + uint(DIEL_IOR * DIEL_ROUGH * DIEL_MU);
const uint LUT_DIEL_AVG_EN   = LUT_DIEL_FAVG  + uint(DIEL_IOR);
const uint LUT_DIEL_AVG_EX   = LUT_DIEL_AVG_EN + uint(DIEL_IOR * DIEL_ROUGH);

uint dielIdx(int ii, int ir, int im) {
    return uint((ii * DIEL_ROUGH + ir) * DIEL_MU + im);
}

uint dielAvgIdx(int ii, int ir) {
    return uint(ii * DIEL_ROUGH + ir);
}

float dielTFromIor(float ior) {
    return sqrt(clamp((ior - 1.0) * 0.5, 0.0, 1.0));
}

float ggxDielectricAvgFresnel(float ior, bool entering) {
    float z = dielTFromIor(ior) * float(DIEL_IOR - 1);
    int z0 = clamp(int(floor(z)), 0, DIEL_IOR - 1);
    int z1 = min(z0 + 1, DIEL_IOR - 1);
    float fz = clamp(z - float(z0), 0.0, 1.0);
    float fOut = bsdfLut[LUT_DIEL_FAVG + uint(z0)] * (1.0 - fz) +
                 bsdfLut[LUT_DIEL_FAVG + uint(z1)] * fz;
    if (entering) return fOut;
    return clamp(1.0 - (1.0 - fOut) / (ior * ior), 0.0, 1.0);
}

float ggxDielectricAlbedo(float mu, float alpha, float ior, bool entering) {
    uint base = entering ? LUT_DIEL_ENTER : LUT_DIEL_EXIT;
    float r = sqrt(clamp(alpha, 0.0, 1.0));
    float x = clamp(mu, 0.0, 1.0) * float(DIEL_MU) - 0.5;
    float y = r * float(DIEL_ROUGH - 1);
    float z = dielTFromIor(ior) * float(DIEL_IOR - 1);
    int x0 = clamp(int(floor(x)), 0, DIEL_MU - 1);
    int y0 = clamp(int(floor(y)), 0, DIEL_ROUGH - 1);
    int z0 = clamp(int(floor(z)), 0, DIEL_IOR - 1);
    int x1 = min(x0 + 1, DIEL_MU - 1);
    int y1 = min(y0 + 1, DIEL_ROUGH - 1);
    int z1 = min(z0 + 1, DIEL_IOR - 1);
    float fx = clamp(x - float(x0), 0.0, 1.0);
    float fy = clamp(y - float(y0), 0.0, 1.0);
    float fz = clamp(z - float(z0), 0.0, 1.0);

    float s0a = bsdfLut[base + dielIdx(z0, y0, x0)] * (1.0 - fx) + bsdfLut[base + dielIdx(z0, y0, x1)] * fx;
    float s0b = bsdfLut[base + dielIdx(z0, y1, x0)] * (1.0 - fx) + bsdfLut[base + dielIdx(z0, y1, x1)] * fx;
    float s0 = s0a * (1.0 - fy) + s0b * fy;

    float s1a = bsdfLut[base + dielIdx(z1, y0, x0)] * (1.0 - fx) + bsdfLut[base + dielIdx(z1, y0, x1)] * fx;
    float s1b = bsdfLut[base + dielIdx(z1, y1, x0)] * (1.0 - fx) + bsdfLut[base + dielIdx(z1, y1, x1)] * fx;
    float s1 = s1a * (1.0 - fy) + s1b * fy;

    return clamp(s0 * (1.0 - fz) + s1 * fz, 1e-3, 1.0);
}

float dielLookupOneMinusAvg(float alpha, float ior, bool entering) {
    uint base = entering ? LUT_DIEL_AVG_EN : LUT_DIEL_AVG_EX;
    float r = sqrt(clamp(alpha, 0.0, 1.0));
    float y = r * float(DIEL_ROUGH - 1);
    float z = dielTFromIor(ior) * float(DIEL_IOR - 1);
    int y0 = clamp(int(floor(y)), 0, DIEL_ROUGH - 1);
    int z0 = clamp(int(floor(z)), 0, DIEL_IOR - 1);
    int y1 = min(y0 + 1, DIEL_ROUGH - 1);
    int z1 = min(z0 + 1, DIEL_IOR - 1);
    float fy = clamp(y - float(y0), 0.0, 1.0);
    float fz = clamp(z - float(z0), 0.0, 1.0);
    float a = bsdfLut[base + dielAvgIdx(z0, y0)] * (1.0 - fy) + bsdfLut[base + dielAvgIdx(z0, y1)] * fy;
    float b = bsdfLut[base + dielAvgIdx(z1, y0)] * (1.0 - fy) + bsdfLut[base + dielAvgIdx(z1, y1)] * fy;
    return max(0.0, a * (1.0 - fz) + b * fz);
}

float dielLookupMissingBin(int bin, float alpha, float ior, bool entering) {
    uint base = entering ? LUT_DIEL_ENTER : LUT_DIEL_EXIT;
    float r = sqrt(clamp(alpha, 0.0, 1.0));
    float y = r * float(DIEL_ROUGH - 1);
    float z = dielTFromIor(ior) * float(DIEL_IOR - 1);
    int y0 = clamp(int(floor(y)), 0, DIEL_ROUGH - 1);
    int z0 = clamp(int(floor(z)), 0, DIEL_IOR - 1);
    int y1 = min(y0 + 1, DIEL_ROUGH - 1);
    int z1 = min(z0 + 1, DIEL_IOR - 1);
    float fy = clamp(y - float(y0), 0.0, 1.0);
    float fz = clamp(z - float(z0), 0.0, 1.0);
    float a = bsdfLut[base + dielIdx(z0, y0, bin)] * (1.0 - fy) + bsdfLut[base + dielIdx(z0, y1, bin)] * fy;
    float b = bsdfLut[base + dielIdx(z1, y0, bin)] * (1.0 - fy) + bsdfLut[base + dielIdx(z1, y1, bin)] * fy;
    return max(0.0, 1.0 - clamp(a * (1.0 - fz) + b * fz, 1e-3, 1.0));
}

float ggxDielectricMsWeight(float cosTheta, float alpha, float ior, bool entering) {
    if (alpha <= 1e-3) return 0.0;
    float missing = 1.0 - ggxDielectricAlbedo(cosTheta, alpha, ior, entering);
    if (missing <= 1e-4) return 0.0;
    if (dielLookupOneMinusAvg(alpha, ior, true) <= 1e-5 || dielLookupOneMinusAvg(alpha, ior, false) <= 1e-5)
        return 0.0;
    return missing;
}

float ggxDielectricMsEval(float cosO, float cosI, float alpha, float ior, bool entering, bool isReflect) {
    if (alpha <= 1e-3 || cosO <= 0.0 || cosI <= 0.0) return 0.0;
    float missingO = 1.0 - ggxDielectricAlbedo(cosO, alpha, ior, entering);
    if (missingO <= 1e-4) return 0.0;
    bool targetSide = isReflect ? entering : !entering;
    float oneMinusEavg = dielLookupOneMinusAvg(alpha, ior, targetSide);
    if (oneMinusEavg <= 1e-5) return 0.0;
    int bin = clamp(int(clamp(cosI, 0.0, 1.0) * float(DIEL_MU)), 0, DIEL_MU - 1);
    float missingI = dielLookupMissingBin(bin, alpha, ior, targetSide);
    if (missingI <= 0.0) return 0.0;
    float fAvg = ggxDielectricAvgFresnel(ior, entering);
    float branch = isReflect ? fAvg : (1.0 - fAvg);
    float etap = isReflect ? 1.0 : (entering ? ior : (1.0 / ior));
    return branch * missingO * missingI / (PI * oneMinusEavg * etap * etap);
}

float ggxDielectricMsPdf(float cosI, float alpha, float ior, bool entering, bool isReflect) {
    if (alpha <= 1e-3 || cosI <= 0.0) return 0.0;
    bool targetSide = isReflect ? entering : !entering;
    float oneMinusEavg = dielLookupOneMinusAvg(alpha, ior, targetSide);
    if (oneMinusEavg <= 1e-5) return 0.0;
    int bin = clamp(int(clamp(cosI, 0.0, 1.0) * float(DIEL_MU)), 0, DIEL_MU - 1);
    float missingI = dielLookupMissingBin(bin, alpha, ior, targetSide);
    if (missingI <= 0.0) return 0.0;
    float fAvg = ggxDielectricAvgFresnel(ior, entering);
    float branch = isReflect ? fAvg : (1.0 - fAvg);
    return branch * missingI * cosI / (PI * oneMinusEavg);
}

uint dielHash32(uint x) {
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return x;
}

vec3 ggxDielectricMsSampleResidual(float alpha, float ior, bool entering, float uRem, float u1Prev, float u2Prev,
                                   out bool outReflect) {
    float fAvg = ggxDielectricAvgFresnel(ior, entering);
    float u = clamp(uRem, 0.0, 0.99999994);
    outReflect = (u < fAvg);
    float uPolar = outReflect ? clamp(u / max(fAvg, 1e-6), 0.0, 0.99999994)
                              : clamp((u - fAvg) / max(1.0 - fAvg, 1e-6), 0.0, 0.99999994);
    uint h = dielHash32(floatBitsToUint(uPolar) ^ dielHash32(floatBitsToUint(u1Prev) * 0x9e3779b9u) ^
                        dielHash32(floatBitsToUint(u2Prev) * 0x85ebca6bu));
    float uPhi = float(h >> 8u) * (1.0 / 16777216.0);

    bool targetSide = outReflect ? entering : !entering;
    uint base = targetSide ? LUT_DIEL_ENTER : LUT_DIEL_EXIT;
    float r = sqrt(clamp(alpha, 0.0, 1.0));
    float y = r * float(DIEL_ROUGH - 1);
    float z = dielTFromIor(ior) * float(DIEL_IOR - 1);
    int y0 = clamp(int(floor(y)), 0, DIEL_ROUGH - 1);
    int z0 = clamp(int(floor(z)), 0, DIEL_IOR - 1);
    int y1 = min(y0 + 1, DIEL_ROUGH - 1);
    int z1 = min(z0 + 1, DIEL_IOR - 1);
    float fy = clamp(y - float(y0), 0.0, 1.0);
    float fz = clamp(z - float(z0), 0.0, 1.0);
    float w00 = (1.0 - fy) * (1.0 - fz);
    float w10 = fy * (1.0 - fz);
    float w01 = (1.0 - fy) * fz;
    float w11 = fy * fz;
    uint o00 = base + dielIdx(z0, y0, 0);
    uint o10 = base + dielIdx(z0, y1, 0);
    uint o01 = base + dielIdx(z1, y0, 0);
    uint o11 = base + dielIdx(z1, y1, 0);

    float oneMinusEavg = dielLookupOneMinusAvg(alpha, ior, targetSide);
    float invN = 1.0 / float(DIEL_MU);
    float target = uPolar * oneMinusEavg;
    int chosen = -1;
    int lastPos = 0;
    float rem = 0.5;
    float acc = 0.0;
    for (int b = 0; b < DIEL_MU; ++b) {
        uint ub = uint(b);
        float E = clamp(w00 * bsdfLut[o00 + ub] + w10 * bsdfLut[o10 + ub] +
                        w01 * bsdfLut[o01 + ub] + w11 * bsdfLut[o11 + ub], 1e-3, 1.0);
        float m = max(0.0, 1.0 - E);
        float mu0 = float(b) * invN;
        float mu1 = float(b + 1) * invN;
        float w = m * (mu1 * mu1 - mu0 * mu0);
        if (w > 0.0) {
            lastPos = b;
            if (acc + w >= target) {
                chosen = b;
                rem = clamp((target - acc) / w, 0.0, 1.0);
                break;
            }
            acc += w;
        }
    }
    if (chosen < 0) {
        chosen = lastPos;
        rem = 1.0;
    }
    float mu0 = float(chosen) * invN;
    float mu1 = float(chosen + 1) * invN;
    float cosT = clamp(sqrt(mu0 * mu0 + rem * (mu1 * mu1 - mu0 * mu0)), 1e-6, 1.0);
    float sinT = sqrt(max(0.0, 1.0 - cosT * cosT));
    float phi = TWO_PI * uPhi;
    return vec3(sinT * cos(phi), sinT * sin(phi), outReflect ? cosT : -cosT);
}

// İzotrop GGX, yerel çerçeve; iptalsiz D ve yükseklik-korelasyonlu Smith G (microfacet.h).
float ggxDL(vec3 h, float a) {
    if (h.z <= 0.0) return 0.0;
    a = max(a, 1e-4);
    float e = (h.x * h.x + h.y * h.y) / (a * a) + h.z * h.z;
    return 1.0 / (PI * a * a * e * e);
}

float ggxLambdaL(vec3 w, float a) {
    float z2 = w.z * w.z;
    if (z2 <= 1e-12) return 1e12;
    a = max(a, 1e-4);
    float t2 = a * a * (w.x * w.x + w.y * w.y) / z2;
    return 0.5 * (-1.0 + sqrt(1.0 + t2));
}

float ggxG1L(vec3 w, float a) { return 1.0 / (1.0 + ggxLambdaL(w, a)); }
float ggxG2L(vec3 wo, vec3 wi, float a) { return 1.0 / (1.0 + ggxLambdaL(wo, a) + ggxLambdaL(wi, a)); }

float ggxVisiblePdfL(vec3 wo, vec3 h, float a) {
    float cosO = abs(wo.z);
    if (cosO <= 0.0) return 0.0;
    return ggxG1L(wo, a) * abs(dot(wo, h)) * ggxDL(h, a) / cosO;
}

// Heitz 2018 görünür normal örneklemesi.
vec3 ggxSampleVisibleNormalL(vec3 wo, float a, vec2 u) {
    a = max(a, 1e-4);
    if (wo.z < 0.0) wo = -wo;
    vec3 vh = normalize(vec3(a * wo.x, a * wo.y, wo.z));
    float lenSq = vh.x * vh.x + vh.y * vh.y;
    vec3 t1 = lenSq > 0.0 ? vec3(-vh.y, vh.x, 0.0) / sqrt(lenSq) : vec3(1.0, 0.0, 0.0);
    vec3 t2 = cross(vh, t1);
    float r = sqrt(u.x);
    float phi = TWO_PI * u.y;
    float p1 = r * cos(phi);
    float p2 = r * sin(phi);
    float s = 0.5 * (1.0 + vh.z);
    p2 = (1.0 - s) * sqrt(max(0.0, 1.0 - p1 * p1)) + s * p2;
    vec3 nh = t1 * p1 + t2 * p2 + vh * sqrt(max(0.0, 1.0 - p1 * p1 - p2 * p2));
    return normalize(vec3(a * nh.x, a * nh.y, max(1e-6, nh.z)));
}


// F82-tint (OpenPBR metal kenar tonu, materials/fresnel.h).
vec3 fresnelF82Tint(vec3 f0, vec3 tint, float cosT) {
    const float muBar = 1.0 / 7.0;
    const float om = 1.0 - muBar;
    const float denom = muBar * om * om * om * om * om * om;
    float mu = clamp(cosT, 0.0, 1.0);
    float m = 1.0 - mu;
    float m6 = m * m * m * m * m * m;
    vec3 fsBar = schlickFresnel3(muBar, f0);
    vec3 b = fsBar * (vec3(1.0) - tint) / denom;
    return clamp(schlickFresnel3(mu, f0) - b * (mu * m6), vec3(0.0), vec3(1.0));
}

// EON difüz (Portsmouth, Kutz, Hill 2025; materials/eon.h).
const float FON_C1 = 0.5 - 2.0 / (3.0 * PI);
const float FON_C2 = 2.0 / 3.0 - 28.0 / (15.0 * PI);

float fonAlbedo(float mu, float r) {
    mu = clamp(mu, 1e-4, 1.0);
    float AF = 1.0 / (1.0 + FON_C1 * r);
    float BF = r * AF;
    float Si = sqrt(max(0.0, 1.0 - mu * mu));
    float G = Si * (acos(mu) - Si * mu) + (2.0 / 3.0) * ((Si / mu) * (1.0 - Si * Si * Si) - Si);
    return AF + (BF * INV_PI) * G;
}

vec3 eonEval(vec3 rho, float r, vec3 wi, vec3 wo) {
    if (r <= 0.0) return rho * INV_PI;
    float muI = wi.z, muO = wo.z;
    float s = dot(wi, wo) - muI * muO;
    float sOverT = s > 0.0 ? s / max(muI, muO) : s;
    float AF = 1.0 / (1.0 + FON_C1 * r);
    vec3 fss = rho * (INV_PI * AF * (1.0 + r * sOverT));
    float EFo = fonAlbedo(muO, r), EFi = fonAlbedo(muI, r);
    float avgEF = AF * (1.0 + FON_C2 * r);
    vec3 rhoMs = rho * rho * avgEF / max(vec3(1e-6), vec3(1.0) - rho * (1.0 - avgEF));
    const float eps = 1e-7;
    float ms = max(eps, 1.0 - EFo) * max(eps, 1.0 - EFi) / max(eps, 1.0 - avgEF);
    return fss + rhoMs * (INV_PI * ms);
}

float f0FromIor(float ior) {
    float r = (ior - 1.0) / (ior + 1.0);
    return r * r;
}

// Yalıtkan speküler ağırlığı w = min(1, 2·specular) ve ağırlık öncesi F0 (disney.cpp ile aynı).
float disneyDielectricWeight(ResolvedMat rm) { return clamp(2.0 * rm.specular, 0.0, 1.0); }
float disneyDielectricF0(ResolvedMat rm) { return clamp(f0FromIor(rm.ior) * max(1.0, 2.0 * rm.specular), 0.0, 1.0); }
float disneyCoatF0(ResolvedMat rm) { return clamp(f0FromIor(rm.coatIor), 0.0, 1.0); }
float disneyAlpha(ResolvedMat rm) { return rm.roughness * rm.roughness; }

vec3 disneySpecularFresnel(ResolvedMat rm, float cosD) {
    float f0d = disneyDielectricF0(rm);
    float w = disneyDielectricWeight(rm);
    if (rm.thinFilmThickness <= 0.0) {
        vec3 fd = vec3(w * schlickFresnel(cosD, f0d));
        if (rm.metallic <= 0.0) return fd;
        return mix(fd, fresnelF82Tint(rm.baseColor, rm.edgeTint, cosD), rm.metallic);
    }
    vec3 fd = vec3(0.0);
    vec3 fm = vec3(0.0);
    int passes = (rm.metallic > 0.0) ? 2 : 1;
    for (int p = 0; p < passes; ++p) {
        vec2 nR, nG, nB;
        if (p == 0) {
            float sd = sqrt(clamp(f0d, 0.0, 0.99));
            vec2 nd = vec2((1.0 + sd) / (1.0 - sd), 0.0);
            nR = nd; nG = nd; nB = nd;
        } else {
            nR = gulbrandsenIor(rm.baseColor.r, rm.edgeTint.r);
            nG = gulbrandsenIor(rm.baseColor.g, rm.edgeTint.g);
            nB = gulbrandsenIor(rm.baseColor.b, rm.edgeTint.b);
        }
        vec3 tf = thinFilmRGB(cosD, rm.thinFilmIor, nR, nG, nB, rm.thinFilmThickness);
        if (p == 0) fd = tf * w;
        else fm = tf;
    }
    return (rm.metallic > 0.0) ? mix(fd, fm, rm.metallic) : fd;
}

vec3 disneyMultiScatter(ResolvedMat rm, float cosO, float ax, float ay) {
    float E = ggxDirectionalAlbedo(cosO, sqrt(ax * ay));
    vec3 f0 = mix(vec3(disneyDielectricF0(rm)), rm.baseColor, rm.metallic);
    return vec3(1.0) + f0 * (1.0 / E - 1.0);
}

// Yalıtkan speküler katmanın tabana bıraktığı pay (Kulla–Conty): T(μo)·T(μi)/(1 − w·E_avg).
float disneyLayerTransmit(ResolvedMat rm, float mu) {
    return max(0.0, 1.0 - disneyDielectricWeight(rm) * ggxSchlickAlbedo(mu, disneyAlpha(rm), disneyDielectricF0(rm)));
}

float disneyLayerFactor(ResolvedMat rm, float muO, float muI) {
    float avg = ggxSchlickAverageAlbedo(disneyAlpha(rm), disneyDielectricF0(rm));
    float inv = 1.0 / max(1e-4, 1.0 - disneyDielectricWeight(rm) * avg);
    return disneyLayerTransmit(rm, muO) * disneyLayerTransmit(rm, muI) * inv;
}

float disneyCoatTransmit(ResolvedMat rm, float mu) {
    if (rm.coat <= 0.0) return 1.0;
    return 1.0 - rm.coat * ggxSchlickAlbedo(mu, rm.coatRough * rm.coatRough, disneyCoatF0(rm));
}

vec3 disneyCoatTint(ResolvedMat rm) { return rm.coat > 0.0 ? mix(vec3(1.0), rm.coatTint, rm.coat) : vec3(1.0); }

vec3 disneySheenColor(ResolvedMat rm) {
    if (rm.sheen <= 0.0 || rm.metallic >= 1.0) return vec3(0.0);
    float k = rm.sheen * (1.0 - rm.metallic);
    if (rm.customSheenColor) return rm.sheenColor * k;
    float lum = luminance(rm.baseColor);
    vec3 tint = lum > 1e-6 ? rm.baseColor / lum : vec3(1.0);
    return (vec3(0.5) + clamp(tint, vec3(0.0), vec3(1.0)) * 0.5) * k;
}

float disneySheenScale(ResolvedMat rm, float s, float muO, float muI) {
    if (s <= 0.0) return 1.0;
    float eo = min(1.0, charlieSheenAlbedo(muO, rm.sheenRoughness));
    float ei = min(1.0, charlieSheenAlbedo(muI, rm.sheenRoughness));
    return max(0.0, min(1.0 - s * eo, 1.0 - s * ei));
}

float charlieD(float cosH, float r) {
    float a = max(r * r, 1e-4);
    float inv = 1.0 / a;
    float sin2 = max(0.0, 1.0 - cosH * cosH);
    return (2.0 + inv) * pow(sin2, 0.5 * inv) * (0.5 * INV_PI);
}

float charlieV(float cosI, float cosO) { return 1.0 / max(4.0 * (cosI + cosO - cosI * cosO), 1e-6); }

vec3 disneyEvalSheen(vec3 color, ResolvedMat rm, float cosO, float cosI, float cosH) {
    float norm = max(1.0, max(charlieSheenAlbedo(cosO, rm.sheenRoughness), charlieSheenAlbedo(cosI, rm.sheenRoughness)));
    return color * (charlieD(cosH, rm.sheenRoughness) * charlieV(cosI, cosO) / norm);
}

float maxComp(vec3 c) { return max(c.r, max(c.g, c.b)); }

// Walter 2007 GGX kırılma + Kulla–Conty çoklu saçılma lobu (wo.z > 0, wi.z < 0).
vec3 disneyEvalSpecTrans(ResolvedMat rm, vec3 wo, vec3 wi, bool frontFace) {
    float stW = rm.inFlake ? 0.0 : clamp(rm.specTrans, 0.0, 1.0) * (1.0 - rm.metallic);
    if (stW <= 0.0 || wo.z <= 0.0 || wi.z >= 0.0) return vec3(0.0);
    float a = max(disneyAlpha(rm), 1e-4);
    float etap = frontFace ? rm.ior : (1.0 / rm.ior);
    vec3 f = vec3(0.0);
    vec3 wm = wi * etap + wo;
    if (dot(wm, wm) > 1e-12) {
        wm = normalize(wm);
        if (wm.z < 0.0) wm = -wm;
        float woDotH = dot(wo, wm);
        float wiDotH = dot(wi, wm);
        if (woDotH > 0.0 && wiDotH < 0.0) {
            float F = fresnelDielectricExact(frontFace ? woDotH : -woDotH, 1.0, rm.ior);
            float D = ggxDL(wm, a);
            float G = ggxG2L(wo, vec3(wi.xy, -wi.z), a);
            float s = wiDotH + woDotH / etap;
            float denom = s * s * abs(wi.z * wo.z);
            if (denom > 1e-12) {
                float ft = D * (1.0 - F) * G * abs(wiDotH * woDotH) / (denom * etap * etap);
                f += rm.baseColor * (stW * ft);
            }
        }
    }
    if (ggxDielectricMsWeight(wo.z, a, rm.ior, frontFace) > 0.0) {
        float fMs = ggxDielectricMsEval(wo.z, -wi.z, a, rm.ior, frontFace, false);
        if (fMs > 0.0) f += rm.baseColor * rm.baseColor * (stW * fMs);
    }
    return f;
}

float disneyPdfSpecTrans(ResolvedMat rm, vec3 wo, vec3 wi, bool frontFace) {
    if (wo.z <= 0.0 || wi.z >= 0.0) return 0.0;
    float a = max(disneyAlpha(rm), 1e-4);
    float wMs = ggxDielectricMsWeight(wo.z, a, rm.ior, frontFace);
    float pdfSs = 0.0;
    float etap = frontFace ? rm.ior : (1.0 / rm.ior);
    vec3 wm = wi * etap + wo;
    if (dot(wm, wm) > 1e-12) {
        wm = normalize(wm);
        if (wm.z < 0.0) wm = -wm;
        float woDotH = dot(wo, wm);
        float wiDotH = dot(wi, wm);
        if (woDotH > 0.0 && wiDotH < 0.0) {
            float s = wiDotH + woDotH / etap;
            if (s * s > 1e-12) {
                float F = fresnelDielectricExact(frontFace ? woDotH : -woDotH, 1.0, rm.ior);
                float accept = wMs > 0.0 ? (ggxG2L(wo, vec3(wi.xy, -wi.z), a) / ggxG1L(wo, a)) : 1.0;
                pdfSs = accept * (1.0 - F) * ggxVisiblePdfL(wo, wm, a) * abs(wiDotH) / (s * s);
            }
        }
    }
    float pdfMs = wMs > 0.0 ? wMs * ggxDielectricMsPdf(-wi.z, a, rm.ior, frontFace, false) : 0.0;
    return pdfSs + pdfMs;
}

// ── Pürüzlü cam (materials/dielectric.cpp evalRoughLocal / pdfRoughLocal ile birebir) ──
// Kırılma yarısı Disney cam lobuyla aynıdır; yansıma yarısı da camın rengiyle boyanır.
ResolvedMat glassAsTransmission(ResolvedMat rm) {
    rm.specTrans = 1.0;
    rm.metallic = 0.0;
    rm.inFlake = false;
    return rm;
}

vec3 glassEval(ResolvedMat rm, vec3 wo, vec3 wi, bool frontFace) {
    if (wo.z <= 0.0 || wi.z == 0.0) return vec3(0.0);
    if (wi.z < 0.0) return disneyEvalSpecTrans(glassAsTransmission(rm), wo, wi, frontFace);
    float a = max(disneyAlpha(rm), 1e-4);
    vec3 h = normalize(wo + wi);
    float cosD = dot(wo, h);
    float F = fresnelDielectricExact(frontFace ? cosD : -cosD, 1.0, rm.ior);
    vec3 f = rm.baseColor * (F * ggxDL(h, a) * ggxG2L(wo, wi, a) / (4.0 * wo.z * wi.z));
    if (ggxDielectricMsWeight(wo.z, a, rm.ior, frontFace) > 0.0) {
        f += rm.baseColor * rm.baseColor * ggxDielectricMsEval(wo.z, wi.z, a, rm.ior, frontFace, true);
    }
    return f;
}

float glassPdfReflect(ResolvedMat rm, vec3 wo, vec3 wi, bool frontFace) {
    float a = max(disneyAlpha(rm), 1e-4);
    vec3 h = normalize(wo + wi);
    float cosD = dot(wo, h);
    if (cosD <= 0.0) return 0.0;
    float wMs = ggxDielectricMsWeight(wo.z, a, rm.ior, frontFace);
    float accept = wMs > 0.0 ? (ggxG2L(wo, wi, a) / ggxG1L(wo, a)) : 1.0;
    float F = fresnelDielectricExact(frontFace ? cosD : -cosD, 1.0, rm.ior);
    float pdf = accept * F * ggxVisiblePdfL(wo, h, a) / (4.0 * cosD);
    if (wMs > 0.0) pdf += wMs * ggxDielectricMsPdf(wi.z, a, rm.ior, frontFace, true);
    return pdf;
}

float glassPdf(ResolvedMat rm, vec3 wo, vec3 wi, bool frontFace) {
    if (wo.z <= 0.0 || wi.z == 0.0) return 0.0;
    return wi.z < 0.0 ? disneyPdfSpecTrans(rm, wo, wi, frontFace) : glassPdfReflect(rm, wo, wi, frontFace);
}

// Görünür normal + Fresnel seçimi + maskelenen örnekler için çoklu saçılma lobu (wo.z > 0).
bool glassSampleLobe(ResolvedMat rm, vec3 wo, bool frontFace, float ug, vec2 u, out vec3 wi, out bool refracted) {
    refracted = false;
    wi = vec3(0.0, 0.0, 1.0);
    float ag = max(disneyAlpha(rm), 1e-4);
    float wMs = ggxDielectricMsWeight(wo.z, ag, rm.ior, frontFace);
    vec3 wm = ggxSampleVisibleNormalL(wo, ag, u);
    float cosI = dot(wm, wo);
    if (cosI <= 0.0) return false;
    float R = fresnelDielectricExact(frontFace ? cosI : -cosI, 1.0, rm.ior);
    bool valid = false;
    float uAccept = 0.0;
    if (ug < R) {
        uAccept = min(ug / R, 0.99999994);
        wi = 2.0 * cosI * wm - wo;
        valid = (wi.z > 0.0);
    } else {
        uAccept = min((ug - R) / max(1.0 - R, 1e-7), 0.99999994);
        float eta = frontFace ? (1.0 / rm.ior) : rm.ior;
        float sin2T = eta * eta * max(0.0, 1.0 - cosI * cosI);
        if (sin2T < 1.0) {
            wi = eta * (-wo) + (eta * cosI - sqrt(1.0 - sin2T)) * wm;
            valid = (wi.z < 0.0);
            refracted = valid;
        }
    }
    if (wMs > 0.0) {
        vec3 wiForG = vec3(wi.xy, abs(wi.z));
        float a = valid ? clamp(ggxG2L(wo, wiForG, ag) / ggxG1L(wo, ag), 0.0, 1.0) : 0.0;
        if (uAccept >= a) {
            float uRem = (uAccept - a) / max(1.0 - a, 1e-7);
            bool isReflect = false;
            wi = ggxDielectricMsSampleResidual(ag, rm.ior, frontFace, uRem, u.x, u.y, isReflect);
            refracted = !isReflect;
            return isReflect ? (wi.z > 0.0) : (wi.z < 0.0);
        }
    }
    return valid;
}

// Albedoya göre lob seçim olasılıkları (disney.cpp lobeWeights ile birebir, F5.12 + pullar + SSS).
void disneyLobeWeights(ResolvedMat rm, float cosThetaO, out float pCoat, out float pSpec,
                       out float pSpecTrans, out float pDiffRefl, out float pSss, out float pTrans) {
    float mu = clamp(cosThetaO, 1e-3, 1.0);
    float coatO = disneyCoatTransmit(rm, mu);
    float wCoat = rm.coat > 0.0 ? max(1e-3, 1.0 - coatO) : 0.0;

    if (rm.inFlake) {
        float wFlake = coatO * max(0.05, luminance(rm.sheenColor));
        float sum = wCoat + wFlake;
        pCoat = sum > 0.0 ? (wCoat / sum) : 0.0;
        pSpec = 1.0 - pCoat;
        pSpecTrans = 0.0;
        pDiffRefl = 0.0;
        pSss = 0.0;
        pTrans = 0.0;
        return;
    }

    float stRaw = clamp(rm.specTrans, 0.0, 1.0);
    float st = stRaw * (1.0 - rm.metallic);
    float opaqueDielectric = (1.0 - rm.metallic) * (1.0 - stRaw);
    float dTrans = clamp(rm.diffuseTransmission, 0.0, 1.0);

    float ax, ay;
    anisoAlpha(rm.roughness, rm.anisotropy, ax, ay);
    float alpha = sqrt(ax * ay);
    float f0d = disneyDielectricF0(rm);
    float wd = disneyDielectricWeight(rm);
    float specDielAlb = wd * ggxSchlickAlbedo(mu, alpha, f0d);
    float baseLum = max(0.0, luminance(rm.baseColor));
    float metalAlb = rm.metallic * max(0.05, baseLum);
    float opaqueSpecAlb = opaqueDielectric * specDielAlb;

    float wSpec = coatO * (metalAlb + opaqueSpecAlb);
    if ((rm.metallic > 0.0 || (opaqueDielectric > 0.0 && wd > 0.0)) && wSpec < 1e-3) {
        wSpec = 1e-3;
    }
    float wSt = st > 0.0 ? coatO * st * max(0.05, mix(baseLum, 1.0, 0.25)) : 0.0;

    float dlTrans = max(0.0, 1.0 - specDielAlb);
    vec3 sc = disneySheenColor(rm);
    float sheenMax = maxComp(sc);
    float sheenAlb = sheenMax > 0.0 ? sheenMax * min(1.0, charlieSheenAlbedo(mu, rm.sheenRoughness)) : 0.0;
    float diffEnergy = coatO * opaqueDielectric * dlTrans * max(0.02, baseLum);

    float wTrans = (dTrans > 0.0 && opaqueDielectric > 0.0) ? max(1e-3, diffEnergy * dTrans) : 0.0;
    float wSss = (rm.subsurface > 0.0 && opaqueDielectric > 0.0 && dTrans < 1.0)
                     ? max(1e-3, diffEnergy * (1.0 - dTrans) * rm.subsurface)
                     : 0.0;
    bool hasDiff = opaqueDielectric > 0.0 && dTrans < 1.0 && rm.subsurface < 1.0;
    float wDiff = (hasDiff ? diffEnergy * (1.0 - dTrans) * (1.0 - rm.subsurface) : 0.0) + coatO * sheenAlb;
    if ((hasDiff || sheenMax > 0.0) && wDiff < 1e-3) wDiff = 1e-3;

    float total = wCoat + wSpec + wSt + wDiff + wSss + wTrans;
    if (!(total > 0.0)) {
        pCoat = 0.0; pSpec = 0.0; pSpecTrans = 0.0; pDiffRefl = 1.0; pSss = 0.0; pTrans = 0.0;
        return;
    }
    float invTotal = 1.0 / total;
    pCoat = wCoat * invTotal;
    pSpec = wSpec * invTotal;
    pSpecTrans = wSt * invTotal;
    pDiffRefl = wDiff * invTotal;
    pSss = wSss * invTotal;
    pTrans = wTrans * invTotal;
}

// f(wo, wi) ve difüz / parlak / geçirgen ayrımı (render geçişleri için), yerel çerçevede.
vec3 disneyEval(ResolvedMat rm, vec3 wo, vec3 wi, vec3 woW, vec3 wiW, bool frontFace,
                out vec3 fDiff, out vec3 fSpec, out vec3 fTrans) {
    fDiff = vec3(0.0);
    fSpec = vec3(0.0);
    fTrans = vec3(0.0);
    if (wo.z <= 0.0) return vec3(0.0);
    float cosO = wo.z;
    float coatO = disneyCoatTransmit(rm, cosO);
    vec3 cTint = disneyCoatTint(rm);
    float st = clamp(rm.specTrans, 0.0, 1.0);
    float stW = rm.inFlake ? 0.0 : st * (1.0 - rm.metallic);
    float opaqueDielectric = (1.0 - rm.metallic) * (1.0 - st);
    float dTrans = clamp(rm.diffuseTransmission, 0.0, 1.0);
    float trans = rm.inFlake ? 0.0 : dTrans * opaqueDielectric;
    vec3 sc = disneySheenColor(rm);

    if (wi.z <= 0.0) {
        vec3 ft = vec3(0.0);
        if (trans > 0.0) {
            float muI = -wi.z;
            float shs = disneySheenScale(rm, maxComp(sc), cosO, muI);
            ft += rm.baseColor * (trans * INV_PI * coatO * disneyLayerFactor(rm, cosO, muI) * shs) * cTint;
        }
        if (stW > 0.0) ft += disneyEvalSpecTrans(rm, wo, wi, frontFace) * coatO * cTint;
        fTrans = ft;
        return ft;
    }

    vec3 h = normalize(wo + wi);
    float cosI = wi.z;
    float cosD = dot(wo, h);

    vec3 base;
    vec3 baseDiffuse = vec3(0.0);
    if (rm.inFlake) {
        base = evalFlake(woW, wiW, rm.flakeNormal, rm.sheenColor);
    } else {
        float diffW = opaqueDielectric * (1.0 - dTrans) * (1.0 - rm.subsurface);
        baseDiffuse = diffW > 0.0
            ? eonEval(rm.baseColor, rm.diffuseRoughness, wi, wo) * (diffW * disneyLayerFactor(rm, cosO, cosI))
            : vec3(0.0);
        float ax, ay;
        anisoAlpha(rm.roughness, rm.anisotropy, ax, ay);
        vec3 F = disneySpecularFresnel(rm, cosD);
        vec3 ms = disneyMultiScatter(rm, cosO, ax, ay);
        if (stW > 0.0) {
            if (rm.thinFilmThickness <= 0.0 || !frontFace) {
                F = mix(F, vec3(fresnelDielectricExact(frontFace ? cosD : -cosD, 1.0, rm.ior)), stW);
            }
            ms = mix(ms, vec3(1.0), stW);
        }
        vec3 fSpecular = F * (ggxDLA(h, ax, ay) * ggxG2LA(wo, wi, ax, ay) / (4.0 * cosO * cosI)) * ms;
        if (stW > 0.0) {
            float ag = max(disneyAlpha(rm), 1e-4);
            if (ggxDielectricMsWeight(cosO, ag, rm.ior, frontFace) > 0.0) {
                float fMs = ggxDielectricMsEval(cosO, cosI, ag, rm.ior, frontFace, true);
                if (fMs > 0.0) fSpecular += rm.baseColor * rm.baseColor * (stW * fMs);
            }
        }
        base = baseDiffuse + fSpecular;
        if (maxComp(sc) > 0.0) {
            float s = disneySheenScale(rm, maxComp(sc), cosO, cosI);
            base = base * s + disneyEvalSheen(sc, rm, cosO, cosI, h.z);
            baseDiffuse *= s;
        }
    }
    if (rm.coat <= 0.0) {
        fDiff = baseDiffuse;
        fSpec = base - baseDiffuse;
        return base;
    }
    float ac = rm.coatRough * rm.coatRough;
    float f0c = disneyCoatF0(rm);
    float msC = 1.0 + f0c * (1.0 / ggxDirectionalAlbedo(cosO, ac) - 1.0);
    vec3 fCoat = vec3(rm.coat * schlickFresnel(cosD, f0c) * ggxDL(h, ac) * ggxG2L(wo, wi, ac) / (4.0 * cosO * cosI) * msC);
    vec3 coatAtt = cTint * (coatO * disneyCoatTransmit(rm, cosI));
    fDiff = baseDiffuse * coatAtt;
    fSpec = (base - baseDiffuse) * coatAtt + fCoat;
    return base * coatAtt + fCoat;
}

float disneyPdf(ResolvedMat rm, vec3 wo, vec3 wi, vec3 woW, vec3 wiW, bool frontFace) {
    if (wo.z <= 0.0) return 0.0;
    float pCoat, pSpec, pSpecTrans, pDiffRefl, pSss, pTrans;
    disneyLobeWeights(rm, wo.z, pCoat, pSpec, pSpecTrans, pDiffRefl, pSss, pTrans);
    if (wi.z <= 0.0) {
        float pdf = 0.0;
        if (pTrans > 0.0) pdf += pTrans * (-wi.z * INV_PI);
        if (pSpecTrans > 0.0) pdf += pSpecTrans * disneyPdfSpecTrans(rm, wo, wi, frontFace);
        return pdf;
    }
    vec3 h = normalize(wo + wi);
    float cosD = dot(wo, h);
    if (cosD <= 0.0) return 0.0;
    float pdfSpec;
    if (rm.inFlake) {
        pdfSpec = pdfFlake(woW, wiW, rm.flakeNormal);
    } else {
        float ax, ay;
        anisoAlpha(rm.roughness, rm.anisotropy, ax, ay);
        pdfSpec = ggxVisiblePdfLA(wo, h, ax, ay) / (4.0 * cosD);
    }
    float pdf = pDiffRefl * (wi.z * INV_PI) + pSpec * pdfSpec;
    if (pCoat > 0.0) pdf += pCoat * ggxVisiblePdfL(wo, h, rm.coatRough * rm.coatRough) / (4.0 * cosD);
    if (pSpecTrans > 0.0) {
        pdf += pSpecTrans * glassPdfReflect(rm, wo, wi, frontFace);
    }
    return pdf;
}

// Lob seçimi + yön (disney.cpp sampleFull); false → örnek yok.
bool disneySampleDir(ResolvedMat rm, vec3 wo, vec3 woW, vec3 fs, vec3 ft, vec3 shN, bool frontFace,
                     float uc, vec2 u, out vec3 wi, out bool refracted, out bool glassRefracted,
                     out bool isSss, out vec3 sssWeight) {
    refracted = false;
    glassRefracted = false;
    isSss = false;
    sssWeight = vec3(0.0);
    wi = vec3(0.0, 0.0, 1.0);
    float pCoat, pSpec, pSpecTrans, pDiffRefl, pSss, pTrans;
    disneyLobeWeights(rm, wo.z, pCoat, pSpec, pSpecTrans, pDiffRefl, pSss, pTrans);
    if (uc < pCoat) {
        vec3 h = ggxSampleVisibleNormalL(wo, rm.coatRough * rm.coatRough, u);
        wi = 2.0 * dot(wo, h) * h - wo;
        return wi.z > 0.0;
    }
    if (uc < pCoat + pSpec) {
        if (rm.inFlake) {
            vec3 ffs, fft;
            makeFrame(rm.flakeNormal, ffs, fft);
            vec3 oF = toLocal(woW, ffs, fft, rm.flakeNormal);
            if (oF.z <= 0.0) return false;
            vec3 hF = ggxSampleVisibleNormalLA(oF, FLAKE_ALPHA, FLAKE_ALPHA, u);
            vec3 iF = 2.0 * dot(oF, hF) * hF - oF;
            if (iF.z <= 0.0) return false;
            vec3 wiW = toWorld(iF, ffs, fft, rm.flakeNormal);
            wi = toLocal(wiW, fs, ft, shN);
            return wi.z > 0.0;
        }
        float ax, ay;
        anisoAlpha(rm.roughness, rm.anisotropy, ax, ay);
        vec3 h = ggxSampleVisibleNormalLA(wo, ax, ay, u);
        wi = 2.0 * dot(wo, h) * h - wo;
        return wi.z > 0.0;
    }
    if (uc < pCoat + pSpec + pSpecTrans) {
        float ug = min((uc - pCoat - pSpec) / pSpecTrans, 0.99999994);
        bool ok = glassSampleLobe(rm, wo, frontFace, ug, u, wi, refracted);
        glassRefracted = refracted;
        return ok;
    }
    if (uc < pCoat + pSpec + pSpecTrans + pDiffRefl) {
        wi = cosineSampleHemisphere(u);
        return true;
    }
    if (uc < pCoat + pSpec + pSpecTrans + pDiffRefl + pSss) {
        wi = cosineSampleHemisphere(u);
        wi.z = -wi.z;
        float stRaw = clamp(rm.specTrans, 0.0, 1.0);
        float opaqueDielectric = (1.0 - rm.metallic) * (1.0 - stRaw);
        float dTrans = clamp(rm.diffuseTransmission, 0.0, 1.0);
        float coatO = disneyCoatTransmit(rm, wo.z);
        vec3 sc = disneySheenColor(rm);
        float sheenO = disneySheenScale(rm, maxComp(sc), wo.z, 1.0);
        float layerO = disneyLayerTransmit(rm, wo.z);
        float w = rm.subsurface * opaqueDielectric * (1.0 - dTrans) * coatO * sheenO * layerO / max(pSss, 1e-6);
        isSss = true;
        sssWeight = disneyCoatTint(rm) * w;
        refracted = true;
        return true;
    }
    wi = cosineSampleHemisphere(u);
    wi.z = -wi.z;
    refracted = true;
    return true;
}

bool isMatDelta(ResolvedMat rm) {
    if (rm.type == 3u) return true;
    if (rm.type == 2u && (rm.thinWalled || rm.roughness <= 0.005)) return true;
    return false;
}

void evalBsdf(ResolvedMat rm, vec3 wo, vec3 wi, SurfHit sh,
              out vec3 fTotal, out float pdfOut, out vec3 fDiff, out vec3 fSpec, out vec3 fTrans) {
    fTotal = vec3(0.0);
    pdfOut = 0.0;
    fDiff = vec3(0.0);
    fSpec = vec3(0.0);
    fTrans = vec3(0.0);

    if (rm.type == 3u) return;
    float NoO = dot(sh.n, wo);
    float NoI = dot(sh.n, wi);
    if (rm.type == 1u) {
        if (NoO > 0.0 && NoI > 0.0) {
            fDiff = rm.baseColor * INV_PI;
            fTotal = fDiff;
            pdfOut = NoI * INV_PI;
        }
        return;
    }
    if (rm.type == 2u) {
        if (rm.thinWalled || rm.roughness <= 0.005) return;
        vec3 gs, gt;
        shadingFrame(sh.n, sh.tangent, sh.tangentSign, gs, gt);
        vec3 oL = vec3(dot(wo, gs), dot(wo, gt), NoO);
        vec3 iL = vec3(dot(wi, gs), dot(wi, gt), NoI);
        fTotal = glassEval(rm, oL, iL, sh.frontFace);
        if (NoI > 0.0) fSpec = fTotal;
        else fTrans = fTotal;
        pdfOut = glassPdf(rm, oL, iL, sh.frontFace);
        return;
    }

    // Birleşik OpenPBR / Disney (teğet çerçevesinde anizotropi + thin film + pullar)
    vec3 fs, ft;
    shadingFrame(sh.n, sh.tangent, sh.tangentSign, fs, ft);
    vec3 woL = vec3(dot(wo, fs), dot(wo, ft), NoO);
    vec3 wiL = vec3(dot(wi, fs), dot(wi, ft), NoI);
    fTotal = disneyEval(rm, woL, wiL, wo, wi, sh.frontFace, fDiff, fSpec, fTrans);
    pdfOut = disneyPdf(rm, woL, wiL, wo, wi, sh.frontFace);
}

struct BsdfSampleGpu {
    bool valid;
    vec3 wi;
    vec3 f;
    float pdf;
    bool delta;
    bool passThrough;
    bool refracted;
    bool subsurface;
    vec3 sssWeight;
    /// Kırılmanın radyans ölçeği için Rus ruleti düzeltmesi (PBRT-v4 etaScale).
    float etaScale;
    vec3 lobeFrac0;
    vec3 lobeFrac1;
    vec3 lobeFrac2;
};

BsdfSampleGpu sampleBsdf(ResolvedMat rm, vec3 wo, SurfHit sh, inout uint rng) {
    BsdfSampleGpu bs;
    bs.valid = false;
    bs.delta = false;
    bs.passThrough = false;
    bs.refracted = false;
    bs.subsurface = false;
    bs.sssWeight = vec3(0.0);
    bs.etaScale = 1.0;
    bs.lobeFrac0 = vec3(1.0);
    bs.lobeFrac1 = vec3(0.0);
    bs.lobeFrac2 = vec3(0.0);

    vec3 fs, ft;
    if (rm.type == 0u) shadingFrame(sh.n, sh.tangent, sh.tangentSign, fs, ft);
    else makeFrame(sh.n, fs, ft);
    float NoO = dot(sh.n, wo);
    if (NoO <= 0.0) return bs;

    if (rm.type == 3u) {
        // Ayna
        bs.wi = reflect(-wo, sh.n);
        bs.f = rm.baseColor / max(abs(dot(bs.wi, sh.n)), 1e-6);
        bs.pdf = 1.0;
        bs.delta = true;
        bs.valid = true;
        bs.lobeFrac0 = vec3(0.0);
        bs.lobeFrac1 = vec3(1.0);
        return bs;
    }

    if (rm.type == 1u) {
        // Lambert
        vec3 wl = cosineSampleHemisphere(sample2D(rng));
        bs.wi = normalize(toWorld(wl, fs, ft, sh.n));
        bs.f = rm.baseColor * INV_PI;
        bs.pdf = max(wl.z, 1e-6) * INV_PI;
        bs.valid = true;
        return bs;
    }

    if (rm.type == 2u) {
        // Cam (pürüzsüz delta veya kaba GGX + ince duvar + Airy film)
        float eta = sh.frontFace ? (1.0 / rm.ior) : rm.ior;
        if (rm.thinWalled) {
            vec3 R = dielectricThinWallReflectance(NoO, rm.ior, rm.thinFilmThickness);
            float pr = clamp((R.r + R.g + R.b) * (1.0 / 3.0), 1e-4, 1.0 - 1e-4);
            if (sample1D(rng) < pr) {
                bs.wi = reflect(-wo, sh.n);
                bs.f = rm.baseColor * R / max(abs(dot(bs.wi, sh.n)), 1e-6);
                bs.pdf = pr;
                bs.delta = true;
                bs.valid = true;
                bs.lobeFrac0 = vec3(0.0);
                bs.lobeFrac1 = vec3(1.0);
            } else {
                bs.wi = -wo;
                bs.f = rm.baseColor * (vec3(1.0) - R) / max(abs(dot(bs.wi, sh.n)), 1e-6);
                bs.pdf = 1.0 - pr;
                bs.delta = true;
                bs.passThrough = true;
                bs.refracted = true;
                bs.valid = true;
                bs.lobeFrac0 = vec3(0.0);
                bs.lobeFrac2 = vec3(1.0);
            }
            return bs;
        }
        if (rm.roughness <= 0.005) {
            vec3 refr = refract(-wo, sh.n, eta);
            float F = dot(refr, refr) < 1e-6 ? 1.0 : fresnelDielectricExact(sh.frontFace ? NoO : -NoO, 1.0, rm.ior);
            if (sample1D(rng) < F) {
                bs.wi = reflect(-wo, sh.n);
                bs.f = rm.baseColor / max(abs(dot(bs.wi, sh.n)), 1e-6);
                bs.pdf = 1.0;
                bs.delta = true;
                bs.valid = true;
                bs.lobeFrac0 = vec3(0.0);
                bs.lobeFrac1 = vec3(1.0);
            } else {
                bs.wi = normalize(refr);
                bs.f = rm.baseColor * (eta * eta) / max(abs(dot(bs.wi, sh.n)), 1e-6);
                bs.pdf = 1.0;
                bs.delta = true;
                bs.refracted = true;
                bs.etaScale = 1.0 / (eta * eta);
                bs.valid = true;
                bs.lobeFrac0 = vec3(0.0);
                bs.lobeFrac2 = vec3(1.0);
            }
            return bs;
        }
        vec3 oL = vec3(dot(wo, fs), dot(wo, ft), NoO);
        vec3 iL;
        float ug = sample1D(rng);
        if (!glassSampleLobe(rm, oL, sh.frontFace, ug, sample2D(rng), iL, bs.refracted)) return bs;
        bs.wi = normalize(toWorld(iL, fs, ft, sh.n));
        if (bs.refracted) bs.etaScale = 1.0 / (eta * eta);
    } else {
        // Birleşik OpenPBR / Disney örneklemesi (disney.cpp sampleFull)
        float uc = sample1D(rng);
        vec2 u2 = sample2D(rng);
        vec3 woL = vec3(dot(wo, fs), dot(wo, ft), NoO);
        vec3 wiL;
        bool refr, glassRefr, isSss;
        vec3 sssW;
        if (!disneySampleDir(rm, woL, wo, fs, ft, sh.n, sh.frontFace, uc, u2,
                             wiL, refr, glassRefr, isSss, sssW)) return bs;
        bs.wi = normalize(toWorld(wiL, fs, ft, sh.n));
        bs.refracted = refr;
        if (isSss) {
            bs.subsurface = true;
            bs.sssWeight = sssW;
            bs.valid = true;
            bs.lobeFrac0 = vec3(1.0);
            bs.lobeFrac1 = vec3(0.0);
            bs.lobeFrac2 = vec3(0.0);
            return bs;
        }
        if (glassRefr) bs.etaScale = sh.frontFace ? rm.ior * rm.ior : 1.0 / (rm.ior * rm.ior);
    }

    vec3 fd, fsp, ftr;
    evalBsdf(rm, wo, bs.wi, sh, bs.f, bs.pdf, fd, fsp, ftr);
    bs.valid = bs.pdf > 1e-7 && max(bs.f.r, max(bs.f.g, bs.f.b)) > 0.0;
    if (rm.type == 2u) {
        bs.lobeFrac0 = vec3(0.0);
        bs.lobeFrac1 = bs.refracted ? vec3(0.0) : vec3(1.0);
        bs.lobeFrac2 = bs.refracted ? vec3(1.0) : vec3(0.0);
    } else {
        vec3 ssum = fd + fsp + ftr;
        bs.lobeFrac0 = vec3(ssum.r > 0.0 ? fd.r / ssum.r : 1.0, ssum.g > 0.0 ? fd.g / ssum.g : 1.0, ssum.b > 0.0 ? fd.b / ssum.b : 1.0);
        bs.lobeFrac1 = vec3(ssum.r > 0.0 ? fsp.r / ssum.r : 0.0, ssum.g > 0.0 ? fsp.g / ssum.g : 0.0, ssum.b > 0.0 ? fsp.b / ssum.b : 0.0);
        bs.lobeFrac2 = vec3(ssum.r > 0.0 ? ftr.r / ssum.r : 0.0, ssum.g > 0.0 ? ftr.g / ssum.g : 0.0, ssum.b > 0.0 ? ftr.b / ssum.b : 0.0);
    }
    return bs;
}

// Rastgele yürüyüş yüzey altı saçılma (CPU path_tracer.cpp randomWalkSubsurface).
bool randomWalkSubsurfaceGpu(inout SurfHit sh, vec3 dir, vec3 baseColor, float rayTime,
                             inout uint rng, inout vec3 throughput) {
    float ssScale = materials[sh.matIdx].flakeCol_ssScale.w;
    vec3 ssRad = materials[sh.matIdx].ssRad_ssAniso.rgb;
    float ssAniso = materials[sh.matIdx].ssRad_ssAniso.w;
    vec3 sigmaT, albedo;
    subsurfaceCoeffsGpu(baseColor, ssRad, ssScale, ssAniso, sigmaT, albedo);
    vec3 sigmaS = albedo * sigmaT;
    vec3 d = normalize(dir);
    vec3 orig = offsetOrigin(sh, d);
    for (int step = 0; step < 64; ++step) {
        HitInfo h = traceScene(orig, d, 0.0, INF_T, rayTime, VIS_ALL, false);
        float tMax = h.hit ? h.t : INF_T;
        float tScat;
        bool scattered = sampleFreeFlightGpu(sigmaT, sigmaS, tMax, h.hit, throughput * albedo,
                                             rng, throughput, tScat);
        if (!isFiniteVec3(throughput) || max(throughput.r, max(throughput.g, throughput.b)) <= 0.0) return false;
        if (!scattered) {
            if (!h.hit) return false;
            sh = resolveHit(h, orig, d, rayTime);
            // Çıkış normali dışarı bakar (resolveHit ışının geldiği iç yöne çevirmişti).
            sh.n = -sh.n;
            sh.ng = -sh.ng;
            return true;
        }
        orig = orig + d * tScat;
        d = sampleHenyeyGreenstein(d, ssAniso, rand2(rng));
        if (step >= 8) {
            float q = max(throughput.r, max(throughput.g, throughput.b));
            if (q < 1.0) {
                if (!(q > 0.0) || rand1(rng) >= q) return false;
                throughput /= q;
            }
        }
    }
    return false;
}

// ── Işık örneklemesi (NEE) & MIS PDF ──
struct LightSampleGpu {
    bool valid;
    vec3 wi;
    vec3 Li;
    float pdf;
    float dist;
    bool delta;
    uint groupIdx;
    int lightIdx;
};

// Gölge terminatörü (CPU ray_spawn.h shadowOrigin; Hanika 2021): kaba üçgenli yumuşak modelde ışığa neredeyse teğet
// bakan noktada gölge ışını yumuşak yüzeyden başlar, yoksa üçgenler birbirini gölgeler ve ışık sınırı kırıklı görünür.
float terminatorShift(SurfHit sh, vec3 toLight) {
    vec3 nOut = sh.frontFace ? sh.n : -sh.n;
    float NL = dot(nOut, toLight);
    if (NL <= 0.0) return 0.0;
    float NgL = dot(sh.ng, toLight) * (dot(sh.ng, nOut) >= 0.0 ? 1.0 : -1.0);
    return NL < 0.1 ? clamp(2.0 - (NgL + NL) * 10.0, 0.0, 1.0) : clamp(1.0 - NgL * 10.0, 0.0, 1.0);
}

// Işık örneğine giden gölge ışını. Örnek yüzey noktasına göre ölçüldüğü için ışın, ofsetli başlangıçtan ışıktaki
// noktaya yeniden yönelir (CPU spawnRayTo); aynı yönde gitseydi yakın ışıkta panelin kendisine çarpardı.
void shadowRay(SurfHit sh, LightSampleGpu ls, out vec3 o, out vec3 d, out float tMax) {
    o = offsetOrigin(sh, ls.wi) + sh.lift * terminatorShift(sh, ls.wi);
    d = ls.wi;
    tMax = ls.dist;
    if (ls.dist >= 1e29) return;
    vec3 v = sh.p + ls.wi * ls.dist - o;
    float len = length(v);
    if (len > 0.0) {
        d = v / len;
        tMax = len;
    }
}

// Küre ışığının refP'den görülen konisi: 1 − cos θmax (içerideyse 0). Küçük açıda Taylor (PBRT-v4).
float sphereOneMinusCosMax(vec3 refP, vec3 c, float r, out float sin2Max) {
    vec3 d = c - refP;
    float dc2 = dot(d, d);
    float r2 = r * r;
    sin2Max = 0.0;
    if (dc2 <= r2 * (1.0 + 1e-5)) return 0.0;
    sin2Max = r2 / dc2;
    if (sin2Max < 0.00068523) return 0.5 * sin2Max;
    return 1.0 - sqrt(max(0.0, 1.0 - sin2Max));
}

// Tüp ışığının refP'den görülen yan yüzeyi: eksen etrafında phi0 ± alpha (ρ ≤ r: görünmez).
bool tubeVisibleArc(GpuLight l, vec3 refP, out float phi0, out float alpha) {
    vec3 ax = l.u_area.xyz;
    float r = l.v_cosIn.w;
    vec3 q = refP - l.pos_type.xyz;
    vec3 qp = q - ax * dot(q, ax);
    float rho = length(qp);
    phi0 = 0.0;
    alpha = 0.0;
    if (rho <= r * (1.0 + 1e-5)) return false;
    phi0 = atan(dot(qp, l.norm_power.xyz), dot(qp, l.v_cosIn.xyz));
    alpha = acos(clamp(r / rho, 0.0, 1.0));
    return alpha > 0.0;
}

// Tek yüzlü dikdörtgen/disk: refP ışıyan yüzün önünde mi?
bool planarLightFacing(GpuLight l, vec3 refP) {
    return l.v_cosIn.w < 0.5 || dot(refP - l.pos_type.xyz, l.norm_power.xyz) > 0.0;
}

#include "pt_lights.glsl"

float lightPdfHit(uint li, vec3 refP, vec3 hitP) {
    GpuLight l = lights[li];
    uint meta = floatBitsToUint(l.pos_type.w);
    uint type = meta & 0xFFu;
    if (type == 6u) {
        float sin2Max;
        float omc = sphereOneMinusCosMax(refP, l.pos_type.xyz, l.u_area.x, sin2Max);
        return omc > 0.0 ? 1.0 / (TWO_PI * omc) : 0.0;
    }
    if (type == 7u) {
        float phi0, alpha;
        if (!tubeVisibleArc(l, refP, phi0, alpha)) return 0.0;
        vec3 dt = hitP - refP;
        float dt2 = dot(dt, dt);
        if (dt2 < 1e-12) return 0.0;
        vec3 qh = hitP - l.pos_type.xyz;
        vec3 radial = qh - l.u_area.xyz * dot(qh, l.u_area.xyz);
        if (dot(radial, radial) <= 0.0) return 0.0;
        float cosT = -dot(dt, normalize(radial)) / sqrt(dt2); // iç yüz isabeti (uçtan giren ışın): 0
        float visArea = 2.0 * alpha * l.v_cosIn.w * 2.0 * l.rad_cosOut.w;
        if (cosT < 1e-6 || visArea <= 0.0) return 0.0;
        return dt2 / (visArea * cosT);
    }
    if (type != 0u && type != 4u && type != 5u) return 0.0;
    if (type != 4u && !planarLightFacing(l, refP)) return 0.0;
    if (type == 0u && l.rad_cosOut.w > 0.5) {
        float omega = setupSphRect(refP, l.pos_type.xyz, l.u_area.xyz, l.v_cosIn.xyz).omega;
        if (omega >= MIN_RECT_OMEGA) return 1.0 / omega;
    }
    vec3 d = hitP - refP;
    float d2 = dot(d, d);
    float dist = sqrt(max(d2, 1e-12));
    float cosL = abs(dot(d / dist, l.norm_power.xyz));
    float area = l.u_area.w;
    if (cosL < 1e-6 || area <= 0.0) return 0.0;
    return d2 / (area * cosL);
}

// fullEnv: ortam MIS telafisiz dağılımla örneklenir (MIS kullanmayan gölge yakalayıcı için).
LightSampleGpu sampleOneLight(vec3 refP, vec3 refN, uint receiverSlot, bool fullEnv, inout uint rng) {
    LightSampleGpu ls;
    ls.valid = false;
    ls.delta = false;
    ls.groupIdx = 0u;
    ls.lightIdx = -1;

    uint nExplicit = u.counts.z;
    bool hasEnv = (u.flags.w & 2u) != 0u;
    uint total = nExplicit + (hasEnv ? 1u : 0u);
    if (total == 0u) return ls;

    float pmf;
    int picked = pickLight(refP, refN, sample1D(rng), pmf);
    vec2 u2 = sample2D(rng);
    if (picked < 0 || !(pmf > 0.0)) return ls;
    uint idx = uint(picked);

    if (idx >= nExplicit) {
        float dirPdf;
        ls.wi = sampleEnvDir(u2, fullEnv ? vec3(0.0) : refN, fullEnv, dirPdf);
        if (!(dirPdf > 0.0)) return ls;
        ls.Li = evalEnvironment(ls.wi);
        ls.pdf = pmf * dirPdf;
        ls.dist = INF_T;
        ls.delta = false;
        ls.groupIdx = u.envInfo.w;
        ls.lightIdx = -1;
        ls.valid = ls.pdf > 0.0 && max(ls.Li.r, max(ls.Li.g, ls.Li.b)) > 0.0;
        return ls;
    }

    if (!isLightLinked(idx, receiverSlot)) return ls;

    GpuLight l = lights[idx];
    uint meta = floatBitsToUint(l.pos_type.w);
    uint type = meta & 0xFFu;
    ls.groupIdx = (meta >> 8u) & 0xFFu;
    ls.lightIdx = int(idx);

    if (type == 0u || type == 5u) {
        // Dikdörtgen (0) ya da disk/elips (5) alan ışığı; v_cosIn.w = 1 ise tek yüzlü.
        if (!planarLightFacing(l, refP)) return ls;
        if (type == 0u && l.rad_cosOut.w > 0.5) {
            SphRect sr = setupSphRect(refP, l.pos_type.xyz, l.u_area.xyz, l.v_cosIn.xyz);
            if (sr.omega >= MIN_RECT_OMEGA) {
                vec3 toL = sampleSphRect(sr, u2);
                float dl = length(toL);
                if (!(dl > 0.0)) return ls;
                ls.wi = toL / dl;
                ls.Li = l.rad_cosOut.rgb;
                ls.pdf = pmf / sr.omega;
                ls.dist = dl * 0.9995;
                ls.valid = true;
                return ls;
            }
        }
        vec2 sp = type == 0u ? u2 : sampleDisk(u2);
        vec3 lp = l.pos_type.xyz + l.u_area.xyz * sp.x + l.v_cosIn.xyz * sp.y;
        vec3 d = lp - refP;
        float d2 = dot(d, d);
        if (d2 < 1e-10) return ls;
        float dist = sqrt(d2);
        ls.wi = d / dist;
        float cosL = abs(dot(ls.wi, l.norm_power.xyz));
        if (cosL < 1e-6 || l.u_area.w <= 0.0) return ls;
        ls.Li = l.rad_cosOut.rgb;
        ls.pdf = pmf * d2 / (l.u_area.w * cosL);
        ls.dist = dist * 0.9995;
        ls.delta = false;
        ls.valid = true;
    } else if (type == 4u) {
        // Üçgen Işık (dokulu emisyon desteğiyle)
        float su = sqrt(max(u2.x, 0.0));
        float b0 = 1.0 - su;
        float b1 = u2.y * su;
        vec3 lp = l.pos_type.xyz + l.u_area.xyz * b0 + l.v_cosIn.xyz * b1;
        vec3 d = lp - refP;
        float d2 = dot(d, d);
        if (d2 < 1e-10) return ls;
        float dist = sqrt(d2);
        ls.wi = d / dist;
        float cosL = abs(dot(ls.wi, l.norm_power.xyz));
        if (cosL < 1e-6 || l.u_area.w <= 0.0) return ls;
        ls.Li = l.rad_cosOut.rgb;
        uint primIdxP1 = floatBitsToUint(l.v_cosIn.w);
        if (primIdxP1 > 0u) {
            GpuPrim pr = prims[primIdxP1 - 1u];
            GpuMaterial em = materials[floatBitsToUint(pr.p0_mat.w)];
            int tEmit = floatBitsToInt(em.thinFilm_emitTex.z);
            if (tEmit >= 0) {
                float w0 = 1.0 - b0 - b1;
                uint mf = floatBitsToUint(em.emit_flags.w);
                vec2 uv0 = vec2(pr.n0_u0.w, pr.n1_v0.w);
                vec2 uv1 = vec2(pr.n2_u1.w, pr.ng_v1.w);
                vec2 uv2 = pr.uv2_crypto.xy;
                vec2 luv = textureCoord((mf & 2u) != 0u, uv0 * w0 + uv1 * b0 + uv2 * b1, lp, l.norm_power.xyz,
                                        em.texXf, em.tex1.yz);
                ls.Li = em.emit_flags.rgb * sampleTexture(tEmit, luv).rgb;
                if (max(ls.Li.r, max(ls.Li.g, ls.Li.b)) <= 0.0) return ls;
            }
        }
        ls.pdf = pmf * d2 / (l.u_area.w * cosL);
        ls.dist = dist * 0.9995;
        ls.delta = false;
        ls.valid = true;
    } else if (type == 6u) {
        // Küre ışığı: alıcıdan görülen koni içinde katı açıda düzgün (PBRT-v4 §6.2.4).
        vec3 c = l.pos_type.xyz;
        float r = l.u_area.x;
        float sin2Max;
        float omc = sphereOneMinusCosMax(refP, c, r, sin2Max);
        if (omc <= 0.0) return ls;
        float sinMax = sqrt(sin2Max);
        float cosT = 1.0 - omc * u2.x;
        float sin2T = 1.0 - cosT * cosT;
        if (sin2Max < 0.00068523) {
            sin2T = sin2Max * u2.x;
            cosT = sqrt(1.0 - sin2T);
        }
        float cosA = sin2T / sinMax + cosT * sqrt(max(0.0, 1.0 - sin2T / sin2Max));
        float sinA = sqrt(max(0.0, 1.0 - cosA * cosA));
        float ph = u2.y * TWO_PI;
        vec3 w = normalize(c - refP);
        vec3 fs, ft;
        makeFrame(w, fs, ft);
        vec3 nL = toWorld(vec3(-sinA * cos(ph), -sinA * sin(ph), -cosA), fs, ft, w);
        vec3 d = c + nL * r - refP;
        float d2 = dot(d, d);
        if (d2 < 1e-10) return ls;
        float dist = sqrt(d2);
        ls.wi = d / dist;
        ls.Li = l.rad_cosOut.rgb;
        ls.pdf = pmf / (TWO_PI * omc);
        ls.dist = dist * 0.9995;
        ls.delta = false;
        ls.valid = true;
    } else if (type == 7u) {
        // Tüp ışığı: görünür yarım şeritte (phi0 ± alpha, tüm boy) alanda düzgün.
        float phi0, alpha;
        if (!tubeVisibleArc(l, refP, phi0, alpha)) return ls;
        float r = l.v_cosIn.w, hl = l.rad_cosOut.w;
        float ph = phi0 + alpha * (2.0 * u2.x - 1.0);
        float z = hl * (2.0 * u2.y - 1.0);
        vec3 nL = l.v_cosIn.xyz * cos(ph) + l.norm_power.xyz * sin(ph);
        vec3 d = l.pos_type.xyz + l.u_area.xyz * z + nL * r - refP;
        float d2 = dot(d, d);
        if (d2 < 1e-10) return ls;
        float dist = sqrt(d2);
        ls.wi = d / dist;
        float cosL = -dot(ls.wi, nL);
        float visArea = 2.0 * alpha * r * 2.0 * hl;
        if (cosL < 1e-6 || visArea <= 0.0) return ls;
        ls.Li = l.rad_cosOut.rgb;
        ls.pdf = pmf * d2 / (visArea * cosL);
        ls.dist = dist * 0.9995;
        ls.delta = false;
        ls.valid = true;
    } else if (type == 1u) {
        // Nokta Işık
        vec3 d = l.pos_type.xyz - refP;
        float d2 = max(dot(d, d), 1e-10);
        float dist = sqrt(d2);
        ls.wi = d / dist;
        ls.Li = l.rad_cosOut.rgb / d2;
        ls.pdf = pmf;
        ls.dist = dist * 0.9995;
        ls.delta = true;
        ls.valid = true;
    } else if (type == 2u) {
        // Yönlü Işık
        ls.wi = -normalize(l.pos_type.xyz);
        ls.Li = l.rad_cosOut.rgb;
        ls.pdf = pmf;
        ls.dist = INF_T;
        ls.delta = true;
        ls.valid = true;
    } else if (type == 3u) {
        // Spot Işık
        vec3 d = l.pos_type.xyz - refP;
        float d2 = max(dot(d, d), 1e-10);
        float dist = sqrt(d2);
        ls.wi = d / dist;
        float fall = spotFalloff(l, -ls.wi);
        if (fall <= 0.0) return ls;
        ls.Li = l.rad_cosOut.rgb * (fall / d2);
        ls.pdf = pmf;
        ls.dist = dist * 0.9995;
        ls.delta = true;
        ls.valid = true;
    }
    return ls;
}

#include "pt_media.glsl"
#include "pt_caustics.glsl"

// BSDF ışını ortama kaçtı: NEE'nin son köşeden (lastP, lastN) aynı yönü bulma pdf'i.
float envNeePdf(vec3 wi, vec3 lastP, vec3 lastN) {
    if ((u.flags.w & 2u) == 0u) return 0.0;
    float dirPdf = envDirPdf(wi, lastN, false);
    return dirPdf > 0.0 ? lightPmf(u.counts.z, lastP, lastN) * dirPdf : 0.0;
}

// ── Kamera ışını üretimi (hareket bulanıklığı + DOF + ortografik) ──
void generateCameraRay(uint px, uint py, inout uint rng, out vec3 ro, out vec3 rd, out float rayTime) {
    vec2 jitter = sample2D(rng) - vec2(0.5);
    float su = (float(px) + 0.5 + jitter.x) / float(u.dims.x);
    float sv = 1.0 - (float(py) + 0.5 + jitter.y) / float(u.dims.y);
    vec2 lensU = sample2D(rng);
    rayTime = ((u.flags.w & 1u) != 0u) ? sample1D(rng) : 0.0;

    bool camMb = ((u.flags.w & 8u) != 0u) && rayTime > 0.0;
    vec3 pos = camMb ? mix(u.camPos_lens.xyz, u.camEndPos_lens.xyz, rayTime) : u.camPos_lens.xyz;
    vec3 ll  = camMb ? mix(u.camLL_ortho.xyz, u.camEndLL_sec.xyz, rayTime) : u.camLL_ortho.xyz;
    vec3 hor = camMb ? mix(u.camHoriz_ao.xyz, u.camEndHoriz_p.xyz, rayTime) : u.camHoriz_ao.xyz;
    vec3 ver = camMb ? mix(u.camVert_clamp.xyz, u.camEndVert_p.xyz, rayTime) : u.camVert_clamp.xyz;
    float lensR = camMb ? mix(u.camPos_lens.w, u.camEndPos_lens.w, rayTime) : u.camPos_lens.w;

    if (u.camLL_ortho.w > 0.5) {
        vec3 fwd = camMb ? normalize(mix(u.camFwd_shadowQ.xyz, u.camEndFwd_p.xyz, rayTime)) : u.camFwd_shadowQ.xyz;
        ro = ll + hor * su + ver * sv;
        rd = normalize(fwd);
    } else {
        ro = pos;
        if (lensR > 0.0) {
            vec2 lp = sampleDisk(lensU) * lensR;
            ro += u.camU_rot.xyz * lp.x + u.camV_int.xyz * lp.y;
        }
        vec3 target = ll + hor * su + ver * sv;
        rd = normalize(target - ro);
    }
}
