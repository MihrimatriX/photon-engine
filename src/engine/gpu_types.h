// gpu_types.h — CPU ↔ Vulkan Compute / RT / Wavefront shader std430/std140 ortak veri düzeni.
//
// Tüm yapılar 16 bayt (vec4) hizalıdır; pathtracer.comp ve wf_pathtracer.comp ile birebir
// aynı bayt düzenini paylaşır. static_assert'ler her yapının beklenen boyutunu derlemede doğrular.
#pragma once

#include <cstdint>

namespace photon::gpu {

struct alignas(16) Vec4 {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
};

struct alignas(16) UVec4 {
    uint32_t x = 0, y = 0, z = 0, w = 0;
};

/// binding = 0 (UBO): Kare ve kamera parametreleri (hareket bulanıklığı çift pozu dahil).
struct alignas(16) GpuUniforms {
    UVec4 dims;          ///< x=width, y=height, z=firstSample, w=sampleCount
    UVec4 counts;        ///< x=primCount, y=bvhNodeCount, z=lightCount, w=maxBounces
    UVec4 envInfo;       ///< x=envWidth, y=envHeight, z=bgMode (0=Env,1=Color,2=Transp), w=envGroupIdx
    UVec4 flags;         ///< x=wantAovs, y=geçişler (0 yok, 1 hepsi, 2 yalnız ışık grupları), z=lightGroupCount, w=bitflags (0:MB,1:env,2:sun,3:camMB,4:secBvh,5:shadowLink,6:lightLink)
    Vec4 camPos_lens;    ///< xyz=position, w=lensRadius
    Vec4 camLL_ortho;    ///< xyz=lowerLeft, w=orthographic (0/1)
    Vec4 camHoriz_ao;    ///< xyz=horizontal, w=aoStrength
    Vec4 camVert_clamp;  ///< xyz=vertical, w=clampIndirect
    Vec4 camU_rot;       ///< xyz=u, w=envRotation
    Vec4 camV_int;       ///< xyz=v, w=envIntensity
    Vec4 camFwd_shadowQ; ///< xyz=forward, w=shadowQuality
    Vec4 bgColor_filter; ///< rgb=bgColor, w=filterWidth
    Vec4 sunDir_cosMax;  ///< xyz=sunDir, w=sunCosMax
    Vec4 sunRad_ftype;   ///< rgb=sunRadiance, w=filterType
    Vec4 camEndPos_lens; ///< xyz=endPosition, w=endLensRadius
    Vec4 camEndLL_sec;   ///< xyz=endLowerLeft, w=uintBitsToFloat(secBvhRoot)
    Vec4 camEndHoriz_p;  ///< xyz=endHorizontal, w=uintBitsToFloat(frameSeed)
    Vec4 camEndVert_p;   ///< xyz=endVertical, w=uintBitsToFloat(volumeCount)
    Vec4 camEndFwd_p;    ///< xyz=endForward, w=uintBitsToFloat(blueNoiseLog2Spp)
    UVec4 lightSel;      ///< x=seçim kipi (0 düzgün, 1 kapsamlı, 2 ışık BVH'si), y=ışık tablosunun yeri, z=sınırsız aday, w=düğüm
    Vec4 envSamp;        ///< x=güneş konisinin seçilme payı, y=ortalama parlaklık, z=1: görüntü dağılımı var
    UVec4 extra;         ///< x=ortamın telafisiz alias tabloları (0xFFFFFFFF: yok), y=IES tabloları (ikisi de
                         ///<   binding 25 içinde), z=özellikler (kGpuFeature*), w=floatBitsToUint(telafisiz pdf ölçeği)
};
constexpr uint32_t kGpuFeatureMedia = 1u;      ///< iç ortamı (soğurma, saçılma) olan cam var
constexpr uint32_t kGpuFeatureDispersion = 2u; ///< dispersiyonlu cam var
constexpr uint32_t kGpuFeatureDirt = 4u;       ///< kirli ya da kenarı aşınmış malzeme var
constexpr uint32_t kGpuFeatureCaustics = 8u;   ///< kostik fotonları açık (pt_caustics.glsl)
constexpr uint32_t kGpuMatMedium = 128u;       ///< GpuMaterial::emit_flags: iç ortam var
constexpr uint32_t kGpuMatScatter = 256u;      ///< GpuMaterial::emit_flags: iç ortam saçılıyor
static_assert(sizeof(GpuUniforms) == 22 * 16, "GpuUniforms layout");

/// binding = 1 (SSBO): Üçgen, küre, disk ya da açık silindir ilkeli.
/// e1_flags.w (uint):
///   bit 0: küre (p0 = merkez, e1.x = yarıçap)
///   bit 1: cameraInvisible
///   bit 2: shadowCatcher
///   bit 3: hasMotion (p0, e1, e2 yerel uzayda; motionIdx ile t ∈ [0,1] dönüştürülür)
///   bit 4: disk/elips (p0 = merkez, e1/e2 = yarı eksenler, n0/n1 = ters eksenler ex/|ex|², ng = normal)
///   bit 5: açık silindir (p0 = merkez, e1 = birim eksen, e2.x = yarıçap, e2.y = yarı boy, n0/n1 = dik taban)
///   bit 0, 4, 5 hiçbiri yoksa üçgen. Analitik şekiller ray-query modunda ikincil BVH'dedir.
///   bit 8..12: visibilityMask (5 bit)
///   bit 16..23: linkSlot (0..63, Light/Shadow Linking 64-bit bitmask yuvası)
struct alignas(16) GpuPrim {
    Vec4 p0_mat;     ///< xyz=v0 (veya küre merkezi), w=uintBitsToFloat(matIdx)
    Vec4 e1_flags;   ///< xyz=v1-v0 (veya küre yarıçapı x'te), w=uintBitsToFloat(flags)
    Vec4 e2_meta;    ///< xyz=v2-v0, w=uintBitsToFloat((motionIdx+1)<<16 | (emitterIdx+1))
    Vec4 n0_u0;      ///< xyz=n0, w=uv0.x
    Vec4 n1_v0;      ///< xyz=n1, w=uv0.y
    Vec4 n2_u1;      ///< xyz=n2, w=uv1.x
    Vec4 ng_v1;      ///< xyz=geomNormal, w=uv1.y
    Vec4 uv2_crypto; ///< x=uv2.x, y=uv2.y, z=cryptoObjHash(float), w=cryptoMatHash(float)
    Vec4 objColor_p; ///< rgb=idColor(uid), w=uintBitsToFloat(matIdHash)
};
static_assert(sizeof(GpuPrim) == 9 * 16, "GpuPrim layout");

/// binding = 2 (SSBO): Düzleştirilmiş SAH BVH2 düğümü.
/// bmax_meta.w bit 31 = 1 → yaprak: firstPrim = bmin_left.w, primCount = bmax_meta.w & 0x7FFFFFFF.
/// bmax_meta.w bit 31 = 0 → iç düğüm: leftChild = bmin_left.w, rightChild = bmax_meta.w.
struct alignas(16) GpuBvhNode {
    Vec4 bmin_left;
    Vec4 bmax_meta;
};
static_assert(sizeof(GpuBvhNode) == 32, "GpuBvhNode layout");

/// binding = 3 (SSBO): Birleşik OpenPBR/Disney + Lambert + Dielectric + Mirror + Labeled malzemesi.
struct alignas(16) GpuMaterial {
    Vec4 base_metallic;   ///< rgb=baseColor, w=metallic
    Vec4 rough_spec_ior_t;///< x=roughness, y=specular, z=ior, w=specularTransmission
    Vec4 coat_cr_ci_sheen;///< x=clearcoat, y=clearcoatRoughness, z=coatIor, w=sheen
    Vec4 coatTint_opacity;///< rgb=coatTint, w=opacity
    Vec4 sheenCol_type;   ///< rgb=sheenColor, w=uintBitsToFloat(type: 0=Disney,1=Lambert,2=Glass,3=Mirror)
    Vec4 emit_flags;      ///< rgb=emission, w=uintBitsToFloat(flags: 0:thinWalled,1:boxMap,2:transmitsShadow,
                          ///<   3:oneSidedEmission, 4:customSheenColor, 5:ek haritalar, 6:specGloss, 7:cam içi ortam, 8:ortam saçılıyor)
    Vec4 tex0;            ///< intBitsToFloat: x=albedo, y=rough, z=metal, w=normal (-1=yok)
    Vec4 tex1;            ///< x=intBitsToFloat(opacity), yz=doku kaydırması (TextureMatrix tx, ty), w=anisotropic
    Vec4 edge_diffRough;  ///< rgb=metal kenar tonu (F82), w=difüz pürüzlülük (EON)
    Vec4 sheenR_dTrans;   ///< x=sheen pürüzlülüğü (Charlie), y=difüz geçirgenlik, zw=ayrılmış
    Vec4 thinFilm_emitTex;///< x=thinFilmThicknessNm, y=thinFilmIor, z=intBitsToFloat(emissionTex), w=subsurface
    Vec4 flakes;          ///< x=flakeDensity, y=flakeSize, z=flakeRoughness, w=0
    Vec4 flakeCol_ssScale;///< rgb=flakeColor, w=subsurfaceScale; camda rgb=σa, w=saçılma anizotropisi g
    Vec4 ssRad_ssAniso;   ///< rgb=subsurfaceRadius, w=subsurfaceAnisotropy; camda rgb=σs, w=Abbe sayısı (0 = dispersiyon yok)
    Vec4 labelMeta;       ///< x=uintBitsToFloat(firstLabel), y=uintBitsToFloat(labelCount), z=uintBitsToFloat(baseMatIdx), w=0
    Vec4 texXf;           ///< doku yerleşimi 2×2: m00, m01, m10, m11 (bkz. core/math/texture_placement.h)
    // PBR iş akışları (materials/pbr_maps.h). emit_flags bit 5: tex2/tex3/kabartma/kumaş rengi var; bit 6: Specular/Glossiness.
    Vec4 mapRange;        ///< doku aralığı: x=pürüzlülük alt, y=üst−alt, z=metalik alt, w=üst−alt
    Vec4 mapNormal;       ///< x=normal gücü x, y=normal gücü y (DirectX'te eksi), z=kabartma gücü, w=AO gücü
    Vec4 tint_specTex;    ///< rgb=taban dokusu tonu, w=intBitsToFloat(yansıma rengi dokusu)
    Vec4 specF_sheenTex;  ///< rgb=yansıma rengi çarpanı (S/G), w=intBitsToFloat(kumaş rengi dokusu)
    Vec4 tex2;            ///< intBitsToFloat: x=AO, y=kabartma normali, z=vernik, w=vernik pürüzlülüğü
    Vec4 tex3;            ///< intBitsToFloat: x=geçirgenlik, y=yansıma gücü, z=yüzey altı, w=anizotropi
    Vec4 dirtCol_amount;  ///< rgb=kir rengi, w=miktar (0 = yok)
    Vec4 dirtParams;      ///< x=pürüzlülük, y=yarıçap, z=üste çökme, w=intBitsToFloat(maske dokusu)
    Vec4 wearCol_amount;  ///< rgb=aşınmanın altındaki renk, w=miktar (0 = yok)
    Vec4 wearParams;      ///< x=pürüzlülük, y=yarıçap, z=metallik, w=0
};
static_assert(sizeof(GpuMaterial) == 26 * 16, "GpuMaterial layout");

/// binding = 4 (SSBO): Işık kaynağı. Tür (pos_type.w & 0xFF) ve alanların anlamı:
///   0 dikdörtgen: pos = köşe, u/v kenarlar, u.w alan, v.w 1 = tek yüzlü, norm = normal
///   1 nokta, 2 yönlü,
///   3 spot: u = eksen, u.w = uintBitsToFloat(IES tablosunun yeri + 1; 0 = yok), v.xyz/norm.xyz eksene dik taban
///   4 üçgen (mesh ışığı; v.w = uintBitsToFloat(primIdx+1) dokulu emisyon için)
///   5 disk/elips: pos = merkez, u/v yarı eksenler, u.w alan, v.w 1 = tek yüzlü, norm = normal
///   6 küre: pos = merkez, u.x yarıçap, u.w alan
///   7 tüp: pos = merkez, u = birim eksen (u.w yan alan), v.xyz/norm.xyz eksene dik taban,
///          v.w yarıçap, rad.w yarı boy
struct alignas(16) GpuLight {
    Vec4 pos_type;   ///< xyz=pos (Directional: travelDir), w=uintBitsToFloat(type | (group<<8) | (lightIdx<<16))
    Vec4 u_area;     ///< xyz=u (Spot: axisDir), w=area
    Vec4 v_cosIn;    ///< xyz=v, w=cosInner (veya type 4 için primIdx+1)
    Vec4 rad_cosOut; ///< rgb=radiance/intensity/irradiance, w=cosOuter
    Vec4 norm_power; ///< xyz=normal, w=power
};
static_assert(sizeof(GpuLight) == 5 * 16, "GpuLight layout");

/// binding = 5 (SSBO): Doku havuzu dizini (8-bit RGBA8 paketlenmiş pikseller binding 6'da).
struct alignas(16) GpuTexInfo {
    UVec4 info; ///< x=width, y=height, z=pixelOffset, w=bayrak: 1 sRGB, 2 UDIM seti (x=sütun, y=satır, z=ilk karonun
                ///< dizini; karolar satır satır, ardından "karo yok" rengi)
};
static_assert(sizeof(GpuTexInfo) == 16, "GpuTexInfo layout");

/// binding = 10 (SSBO): Işık başına O(1) 64-bit Light Linking + Shadow Linking maskeleri.
/// includeMask != 0 → yalnızca bit 1 olan yuvalar dahil.
/// excludeMask != 0 → bit 1 olan yuvalar hariç.
struct alignas(16) GpuLinkEntry {
    UVec4 lightMask;  ///< x=incLo, y=incHi, z=excLo, w=excHi
    UVec4 shadowMask; ///< x=sIncLo, y=sIncHi, z=sExcLo, w=sExcHi
};
static_assert(sizeof(GpuLinkEntry) == 32, "GpuLinkEntry layout");

/// binding = 11 (SSBO): Hareketli MeshInstance için t=0 ve t=1 TRS + SLERP kuaterniyon çifti.
struct alignas(16) GpuInstanceMotion {
    Vec4 pos0;   ///< xyz=t0 konum
    Vec4 quat0;  ///< xyzw=t0 birim kuaterniyon
    Vec4 scale0; ///< xyz=t0 ölçek
    Vec4 pos1;   ///< xyz=t1 konum
    Vec4 quat1;  ///< xyzw=t1 birim kuaterniyon (quat0 ile aynı yarımkürede)
    Vec4 scale1; ///< xyz=t1 ölçek
};
static_assert(sizeof(GpuInstanceMotion) == 6 * 16, "GpuInstanceMotion layout");

/// binding = 12 (SSBO): Piksel başına render geçişleri (29 × vec4):
///   [0..7]   LightPass 0..7
///   [8..23]  LightGroups 0..15 (LG_*)
///   [24]     objectId.rgb, matIdHash
///   [25..26] cryptoObject 4×(id, count) çifti
///   [27..28] cryptoMaterial 4×(id, count) çifti
constexpr uint32_t kGpuPassVec4Stride = 29u;

// ── Wavefront yürütme kuyrukları (bindings 14..18) ──

struct alignas(16) GpuPathState {
    Vec4 throughput_t;   ///< rgb=throughput, w=rayTime
    Vec4 radiance_pdf;   ///< rgb=radiance, w=lastBsdfPdf
    Vec4 lastPos_spec;   ///< xyz=lastPoint, w=uintBitsToFloat(flags: bit0=specBounce, bit1=camRay, bit2=firstSeg, bits8..15=saçılma sayısı, bits16..23=diffBounces, bits24..31=prevLinkSlot)
    Vec4 lastNorm_rng;   ///< xyz=lastNormal, w=uintBitsToFloat(rngState)
    Vec4 firstLobe0;     ///< rgb=firstLobe[0], w=uintBitsToFloat(pixelIdx)
    Vec4 firstLobe1;     ///< rgb=firstLobe[1], w=uintBitsToFloat(sampleIdx)
    Vec4 firstLobe2;     ///< rgb=firstLobe[2], w=0
    UVec4 media;         ///< x=floatBitsToUint(Rus ruleti η² çarpımı), yz=ortam yığını (4 × 16 bit), w=floatBitsToUint(λ nm; 0 = RGB)
};
static_assert(sizeof(GpuPathState) == 128, "GpuPathState layout");

struct alignas(16) GpuRayWork {
    Vec4 origin_tMin; ///< xyz=origin, w=tMin
    Vec4 dir_tMax;    ///< xyz=dir, w=tMax
    UVec4 meta;       ///< x=pathIdx, y=visMask, z=floatBitsToUint(rayTime), w=0
};
static_assert(sizeof(GpuRayWork) == 48, "GpuRayWork layout");

struct alignas(16) GpuHitWork {
    Vec4 tuv_prim; ///< x=t, y=u, z=v, w=uintBitsToFloat(primIdx)
    UVec4 meta;    ///< x=pathIdx, y=hitFlag (0/1), z=0, w=0
};
static_assert(sizeof(GpuHitWork) == 32, "GpuHitWork layout");

struct alignas(16) GpuShadowWork {
    Vec4 origin_tMin;   ///< xyz=origin, w=tMin
    Vec4 dir_tMax;      ///< xyz=dir, w=tMax
    Vec4 contrib_group; ///< rgb=unoccludedContrib, w=uintBitsToFloat(lightGroup | (lightIdx<<8) | (lobeFlags<<24))
    UVec4 meta;         ///< x=pathIdx, y=isDepth0, z=floatBitsToUint(rayTime), w=0
};
static_assert(sizeof(GpuShadowWork) == 64, "GpuShadowWork layout");

/// binding = 21 (SSBO): İlkel başına üç köşe teğeti (anizotrop GGX + teğet-uzayı normal haritası, F9.11).
struct alignas(16) GpuPrimTangent {
    Vec4 t0; ///< xyz=tangent0, w=sign (±1)
    Vec4 t1; ///< xyz=tangent1, w=sign
    Vec4 t2; ///< xyz=tangent2, w=sign
};
static_assert(sizeof(GpuPrimTangent) == 48, "GpuPrimTangent layout");

/// binding = 22 (SSBO): Heterojen hacim (duman/bulut/ateş) tanımlayıcısı (F7.22).
/// Vokseller ve majorant ızgarası binding 23 float havuzunda saklanır.
struct alignas(16) GpuVolume {
    Vec4 w2iRow0;             ///< world → refIndex satır 0
    Vec4 w2iRow1;             ///< world → refIndex satır 1
    Vec4 w2iRow2;             ///< world → refIndex satır 2
    Vec4 lo_cell;             ///< xyz=majLo, w=majCell
    UVec4 majRes_off;         ///< xyz=majRes, w=majOffset (volData içinde)
    Vec4 voxOrigin_density;   ///< xyz=voxOrigin, w=density çarpanı
    Vec4 voxScale_aniso;      ///< xyz=voxScale, w=Henyey-Greenstein g
    UVec4 voxRes_densOff;     ///< xyz=voxRes, w=densOffset (0xFFFFFFFF=yok)
    UVec4 emitOff_tempOff_fl; ///< x=emitOff, y=tempOff, z=flags(0:emissive,1:temp,2:emitGrid,3:dens), w=floatBitsToUint(emitFloor)
    Vec4 albedo_emitStr;      ///< rgb=albedo, w=emissionStrength
    Vec4 emitCol_bbInt;       ///< rgb=emissionColor, w=blackbodyIntensity
    Vec4 bbTint_tScale;       ///< rgb=blackbodyTint, w=temperatureScale
    Vec4 tOff_pad;            ///< x=temperatureOffset, yzw=0
};
static_assert(sizeof(GpuVolume) == 13 * 16, "GpuVolume layout");

/// binding = 26 (SSBO): Işık BVH düğümü (LightSampler::Node). binding = 25 düz uint dizisidir:
/// ortamın alias tabloları, sonra ışık başına 4 sözcük ve sınırsız adaylar (pt_lights.glsl).
struct alignas(16) GpuLightNode {
    Vec4 lo_phi;  ///< xyz=kutu alt köşesi, w=güç
    Vec4 hi_cosO; ///< xyz=kutu üst köşesi, w=cosThetaO
    Vec4 w_cosE;  ///< xyz=koni ekseni, w=cosThetaE
    int32_t link[4] = {-1, -1, 0, 0}; ///< ikinci çocuk, yaprakta ışık sırası, iki yüzlü, boş
};
static_assert(sizeof(GpuLightNode) == 64, "GpuLightNode layout");

/// binding = 28 (SSBO): Kostik fotonu (pt_caustics.glsl). binding = 27 hücre başına iki uint'tir: ilk foton + 1, sayı.
struct alignas(16) GpuCausticPhoton {
    Vec4 p_next; ///< xyz=konum, w=uintBitsToFloat(aynı hücredeki sonraki foton + 1)
    UVec4 data;  ///< yön, normal + cisim sayısı + ışık grubu, akı (floatBits), renk
};
static_assert(sizeof(GpuCausticPhoton) == 32, "GpuCausticPhoton layout");

/// binding = 24 (SSBO): GPU etiket (logo/çıkartma) izdüşümü (F4.25: Planar, Cylindrical, Spherical).
struct alignas(16) GpuLabel {
    Vec4 origin_width;    ///< xyz=origin, w=worldWidth
    Vec4 axisU_height;    ///< xyz=axisU (1/w), w=worldHeight
    Vec4 axisV_radius;    ///< xyz=axisV (1/h), w=worldRadius
    Vec4 normal_opacity;  ///< xyz=normal (1/d), w=opacity
    Vec4 rightU_flags;    ///< xyz=rightUnit, w=uintBitsToFloat(mode | (flip<<2) | (twoSided<<3))
    Vec4 upU_rough;       ///< xyz=upUnit, w=roughness
    Vec4 normU_tex;       ///< xyz=normalUnit, w=uintBitsToFloat((colorTex+1) | ((alphaTex+1)<<16))
    Vec4 surf_halfTex;    ///< x=metallic, y=specular, z=halfTexelU, w=halfTexelV
};
static_assert(sizeof(GpuLabel) == 8 * 16, "GpuLabel layout");

} // namespace photon::gpu
