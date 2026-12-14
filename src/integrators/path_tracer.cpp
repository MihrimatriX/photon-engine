// Çok sekmeli yol izleyici (path tracer): her yüzey noktasında ışık örneklemesi (NEE)
// ve BSDF örneklemesi yapılır, ikisi Veach'in güç sezgiseli (MIS) ile birleştirilir.
// Rus ruleti, NaN/Inf koruması ve isteğe bağlı kontak AO da burada.

#include "integrators/path_tracer.h"
#include "integrators/mnee.h"
#include "integrators/path_guiding.h"
#include "materials/material.h"
#include "materials/lambertian.h"
#include "lights/light.h"
#include "lights/area_light.h"
#include "lights/environment_light.h"
#include "samplers/sampler.h"
#include "engine/scene.h"
#include "core/math/frame.h"
#include "core/math/utils.h"
#include "geometry/ray_spawn.h"
#include "core/sampling/sampling.h"
#include "core/sampling/phase.h"
#include "core/color/spectral.h"
#include "volumes/volume_set.h"
#include <algorithm>
#include <cmath>

namespace photon {

namespace {

float approxAo(const Scene& scene, const SurfaceInteraction& isect, Sampler& sampler,
               float strength, int samples, float rayTime) {
    if (strength <= 0.0f || samples <= 0) return 1.0f;

    Frame frame(isect.normal);
    float occ = 0.0f;
    const float maxDist = 0.35f; // ponytail: short-range contact AO, not full GI
    for (int i = 0; i < samples; ++i) {
        Vec3f local = cosineSampleHemisphere(sampler.get2D());
        Vec3f dir = frame.toWorld(local).normalized();
        Ray aoRay(spawnOrigin(isect, dir), dir, 0.0f, maxDist);
        aoRay.time = rayTime;
        aoRay.visibilityMask = VisShadow;
        if (scene.intersectAny(aoRay)) occ += 1.0f;
    }
    float visibility = 1.0f - (occ / static_cast<float>(samples));
    return lerp(1.0f, visibility, strength);
}

} // namespace

namespace {

/// Yoğun ortamda (süt, mum) tek yolun saçılma olayı sınırı: sonsuz döngü sigortası.
constexpr int kMaxMediumEvents = 1024;
constexpr int kMaxWalkSteps = 256;

/// Rastgele yürüyüşün çıkış köşesi: Cycles gibi yürüyüşten çıkan ışık, çıkış noktasında
/// beyaz bir Lambert yüzeyiyle (normal DIŞA) saçılır; renk zaten yürüyüşte uygulandı.
const Lambertian& subsurfaceExitMaterial() {
    static const Lambertian m(Color3f(1.0f));
    return m;
}

/// Kırılan yolun hangi cismin içinde olduğunu izleyen küçük yığın. İç içe hacimler
/// (camın içinde sıvı) için en üstteki geçerlidir. Taşma sessizce yok sayılır.
struct MediumStack {
    struct Entry {
        const Material* owner;
        const Medium* medium;
    };
    Entry e[4]{};
    int n = 0;

    const Medium* current() const { return n > 0 ? e[n - 1].medium : nullptr; }
    void enter(const Material* m) {
        if (n < 4) e[n++] = {m, m->interiorMedium()};
    }
    void leave(const Material* m) {
        for (int i = n - 1; i >= 0; --i) {
            if (e[i].owner != m) continue;
            for (int j = i; j < n - 1; ++j) e[j] = e[j + 1];
            --n;
            return;
        }
    }
};

Color3f expNeg(const Color3f& sigma, float t) {
    return Color3f(std::exp(-sigma.r * t), std::exp(-sigma.g * t), std::exp(-sigma.b * t));
}

/// Homojen ortamda serbest uçuş örneklemesi, spektral MIS ile (PBRT-v4 §14.2, Cycles).
///
/// σt kanaldan kanala değişir (renkli ortam). Bir kanal c, @p channelWeights'e orantılı
/// olasılıkla seçilir; mesafe o kanalın üstel dağılımından çekilir: t = −ln(1−u)/σt[c].
/// Birleşik pdf tüm kanalların karışımıdır, böylece tahminci yansızdır:
///   saçılma (t < tMax):  pdf = Σ p_c σt_c e^{−σt_c t},  ağırlık = σs · e^{−σt t} / pdf
///   yüzeye ulaşma:       P   = Σ p_c e^{−σt_c tMax},    ağırlık = e^{−σt tMax} / P
/// @return true → t = @p tScatter'da saçılma oldu; false → yüzeye (ya da sonsuza) ulaşıldı.
bool sampleFreeFlight(const Color3f& sigmaT, const Color3f& sigmaS, float tMax, bool hitSurface,
                      Color3f channelWeights, Sampler& sampler, Color3f& throughput, float& tScatter) {
    float wsum = channelWeights.r + channelWeights.g + channelWeights.b;
    if (!(wsum > 0.0f)) {
        channelWeights = Color3f(1.0f);
        wsum = 3.0f;
    }
    const Color3f pc = channelWeights / wsum;
    const float uc = sampler.get1D();
    const int c = uc < pc.r ? 0 : (uc < pc.r + pc.g ? 1 : 2);
    const float u = sampler.get1D();
    const float st = sigmaT[c];
    const float t = st > 0.0f ? -std::log(std::max(1.0f - u, 1e-12f)) / st : INFINITY_F;

    if (t < tMax) {
        const Color3f Tr = expNeg(sigmaT, t);
        const float pdf = pc.r * sigmaT.r * Tr.r + pc.g * sigmaT.g * Tr.g + pc.b * sigmaT.b * Tr.b;
        if (!(pdf > 0.0f)) {
            throughput = Color3f::black();
            return false;
        }
        throughput *= sigmaS * Tr / pdf;
        tScatter = t;
        return true;
    }
    // Yüzeye ulaşıldı. Iskalayan ışında (tMax = ∞) σt > 0 olan kanallar tamamen söner.
    Color3f Tr;
    for (int k = 0; k < 3; ++k) Tr[k] = hitSurface ? std::exp(-sigmaT[k] * tMax) : (sigmaT[k] > 0.0f ? 0.0f : 1.0f);
    const float P = pc.r * Tr.r + pc.g * Tr.g + pc.b * Tr.b;
    throughput = P > 0.0f ? throughput * Tr / P : Color3f::black();
    return false;
}

/// Rus ruleti: yol, throughput'unun en büyük bileşeni kadar olasılıkla sürer (≥ 1 ise hep);
/// süren yolun ağırlığı o olasılığa bölünür (yansız). false → yol öldü.
///
/// @p etaScale camın içindeki yollar için düzeltmedir (PBRT-v4 "etaScale", Mitsuba "eta²"):
/// kırılan ışının radyansı sınırda 1/η² ile ölçeklenir (L/η² korunur) ve camdan çıkarken geri
/// gelir. Ham throughput'a bakılsaydı η = 1.5 camın içindeki her yol, taşıdığı enerji azalmadığı
/// hâlde, her rulette %56 olasılıkla öldürülürdü: kostikleri taşıyan yollar tam da bunlardır.
/// Ölçüm (kostikli Cornell, 256², 256 örnek, 8192 örnek referans): relMSE 0.0213 → 0.0131,
/// verim (1 / (relMSE · süre)) 4.2 → 6.5. Camsız sahnede görüntü bit bit aynıdır.
/// @p boost verilirse hayatta kalan yolun ağırlık çarpanı (1 / olasılık) yazılır.
bool russianRoulette(Color3f& throughput, Sampler& sampler, float etaScale = 1.0f, float* boost = nullptr) {
    const float q = std::max({throughput.r, throughput.g, throughput.b}) * etaScale;
    if (q >= 1.0f) return true;
    if (!(q > 0.0f) || sampler.get1D() >= q) return false;
    throughput /= q;
    if (boost) *boost = 1.0f / q;
    return true;
}

/// NEE gölge ışını. Başlangıç alıcının yüzeyinden sağlam biçimde ofsetlenir (ray_spawn.h).
/// Işık örneği alıcıya göre ölçüldüğü için wi boyunca gidilirse ışığın düzlemi örnekten ÖNCE
/// kesilebilir ve alan ışığının kendi dörtgeni kendi örneğini örter (yakın ışıkta tam karanlık).
/// Bu yüzden sonlu uzaklıktaki ışıklarda ışın ofsetli başlangıçtan örnek noktasına yönelir ve
/// göreli bir payla önce durur. false → ışın kurulamadı (örnek alıcıya fazla yakın).
bool makeShadowRay(const SurfaceInteraction& isect, const LightSample& ls, bool /*pointOnSurface*/,
                   float rayTime, Ray& out) {
    if (!(ls.distance < INFINITY_F) || ls.distance >= 1e29f) {
        out = Ray(shadowOrigin(isect, ls.wi), ls.wi, 0.0f, 1e30f);
        out.time = rayTime;
        out.visibilityMask = VisShadow;
        return true;
    }
    // ponytail: stop short of the sample; a contact occluder inside the slack is missed until shadow rays skip light prims
    if (!spawnRayTo(isect, isect.point + ls.wi * ls.distance, out)) return false;
    out.time = rayTime;
    out.visibilityMask = VisShadow;
    return true;
}

/// Yüzey noktası bu ışın için "yok" mu? (alfa kesiği, Material::opacity)
/// true dönerse çağıran ışını doğrultusunu bozmadan sürdürür: köşe sayılmaz, sekme harcanmaz.
bool passesCutout(const SurfaceInteraction& isect, Sampler& sampler) {
    if (!isect.material) return false;
    const float alpha = isect.material->opacity(isect);
    if (alpha >= 1.0f) return false;
    if (alpha <= 0.0f) return true;
    return sampler.get1D() >= alpha;
}

/// Gölge ışınının yüzeylerden geçirgenliği: ince duvarlı camlar, kesik yüzeyler ve gölge
/// bağlantısı dışında bırakılan engelleyiciler aşılır; başka her yüzey ışığı tamamen keser. Sahnede
/// böyle bir malzeme ya da gölge bağlantısı yoksa hızlı "herhangi bir isabet" testi kullanılır.
Color3f surfaceShadowTransmittance(const Scene& scene, const Ray& shadow, int lightIndex) {
    const bool needShadowLink = scene.hasShadowLinkFor(lightIndex);
    if (!scene.hasShadowTransmitters() && !needShadowLink) {
        return scene.intersectAny(shadow) ? Color3f::black() : Color3f(1.0f);
    }
    Color3f T(1.0f);
    Vec3f origin = shadow.origin;
    const Vec3f dir = shadow.direction;
    float remaining = shadow.tMax;
    for (int i = 0; i < 64; ++i) {
        Ray r(origin, dir, 0.0f, remaining);
        r.time = shadow.time;
        r.visibilityMask = VisShadow;
        SurfaceInteraction hit;
        if (!scene.intersect(r, hit)) return T;
        if (needShadowLink && !scene.isShadowLinked(lightIndex, scene.nodeUidOf(hit))) {
            origin = offsetRayOrigin(hit.point, hit.pError, hit.ng.lengthSquared() > 0.0f ? hit.ng : hit.normal, dir);
            remaining -= hit.t;
            if (remaining <= 0.0f) return T;
            continue;
        }
        if (!hit.material || !hit.material->transmitsShadows()) return Color3f::black();
        T *= hit.material->shadowTransmittance(hit, dir);
        if (T.isBlack()) return T;
        // Zarın öbür yüzüne sağlam ofsetle geç (terminatör noktası değil: doğrultu korunur).
        origin = offsetRayOrigin(hit.point, hit.pError, hit.ng.lengthSquared() > 0.0f ? hit.ng : hit.normal, dir);
        remaining -= hit.t;
        if (remaining <= 0.0f) return T;
    }
    return Color3f::black();
}

/// Gölge ışınının tam geçirgenliği: yüzeyler × heterojen hacimler (oran izleme; yüzeyler ışığı
/// kesmediyse). @p volumeSeed hacim izlemesinin tohumu (VolumeSet::seedFrom).
Color3f shadowTransmittance(const Scene& scene, const Ray& shadow, int lightIndex, uint64_t volumeSeed) {
    Color3f T = surfaceShadowTransmittance(scene, shadow, lightIndex);
    if (T.isBlack() || !scene.hasVolumes()) return T;
    const float len = shadow.direction.length();
    if (!(len > 0.0f)) return T;
    return T * scene.volumes().transmittance(shadow.origin, shadow.direction / len, shadow.tMax * len, volumeSeed);
}

/// Yuvarlatılmış kenar normali (Cycles "Bevel" düğümünün sadeleştirilmiş hali). Nokta
/// etrafında R yarıçaplı bir diskte örnek noktalar seçilir; her birinden üç eksenden biri
/// boyunca (normal ya da iki teğet) 2R uzunluğunda kısa ışın atılır. Aynı nesneye R'nin
/// içinde çarpan ışınların yüzey normalleri ortalanır: düz yüzde sonuç değişmez, kenarın
/// R yakınında komşu yüzün normali karışır ve keskin kenar yumuşak bir pah gibi parlar.
Vec3f roundedEdgeNormal(const Scene& scene, const SurfaceInteraction& isect, float radius, Sampler& sampler,
                        float rayTime = 0.0f) {
    const Vec3f N = isect.normal;
    const Frame f(N);
    Vec3f sum = N * 0.25f; // hiç isabet yoksa (ince parça) orijinal normal kalır
    constexpr int kSamples = 6;
    for (int i = 0; i < kSamples; ++i) {
        const float ua = sampler.get1D();
        const Vec2f d = uniformSampleDisk(sampler.get2D()) * radius;
        Vec3f axis, s, t;
        if (ua < 0.5f) { axis = f.n; s = f.s; t = f.t; }
        else if (ua < 0.75f) { axis = f.s; s = f.t; t = f.n; }
        else { axis = f.t; s = f.n; t = f.s; }
        // Eksenin iki yönünü de dene: kenarın hangi tarafta olduğunu bilmiyoruz.
        for (float sign : {1.0f, -1.0f}) {
            const Vec3f origin = isect.point + s * d.x + t * d.y + axis * (sign * radius);
            Ray r(origin, axis * -sign, 0.0f, 2.0f * radius);
            r.time = rayTime;
            SurfaceInteraction hit;
            if (!scene.intersect(r, hit) || hit.hitObject != isect.hitObject) continue;
            if ((hit.point - isect.point).lengthSquared() > 2.25f * radius * radius) continue;
            const Vec3f outward = hit.frontFace ? hit.normal : -hit.normal;
            sum += outward * std::abs(outward.dot(axis)); // eksene dik yüzleri az say (izdüşüm)
        }
    }
    // Ortalama dış normal; çarpılan yüzün ışına bakan tarafına çevrilir.
    Vec3f n = sum.normalized();
    const Vec3f outwardN = isect.frontFace ? N : -N;
    if (n.dot(outwardN) < 0.0f) n = -n;
    return isect.frontFace ? n : -n;
}

} // namespace

const char* lightPassName(LightPass pass) {
    switch (pass) {
        case LightPass::DiffuseDirect: return "DiffDir";
        case LightPass::DiffuseIndirect: return "DiffInd";
        case LightPass::GlossyDirect: return "GlossDir";
        case LightPass::GlossyIndirect: return "GlossInd";
        case LightPass::TransmissionDirect: return "TransDir";
        case LightPass::TransmissionIndirect: return "TransInd";
        case LightPass::Emission: return "Emit";
        case LightPass::Background: return "Env";
        case LightPass::Count: break;
    }
    return "Pass";
}

Vec3f PathTracer::roundedEdgeNormalForTest(const Scene& scene, const SurfaceInteraction& isect, float radius,
                                           Sampler& sampler) {
    return roundedEdgeNormal(scene, isect, radius, sampler);
}

bool PathTracer::randomWalkSubsurface(const Scene& scene, const SurfaceInteraction& entry, const Vec3f& dir,
                                      const SubsurfaceCoeffs& coeffs, Sampler& sampler, Color3f& throughput,
                                      SurfaceInteraction& exitSi, float rayTime) {
    const Color3f sigmaS = coeffs.albedo * coeffs.sigmaT;
    Vec3f d = dir.normalized();
    // Giriş: yüzeyin hemen içinden başla (normal ışığın geldiği tarafa bakar).
    Vec3f origin = spawnOrigin(entry, d);
    for (int step = 0; step < kMaxWalkSteps; ++step) {
        Ray r(origin, d);
        r.time = rayTime;
        r.visibilityMask = VisAll;
        SurfaceInteraction hit;
        const bool h = scene.intersect(r, hit);
        const float tMax = h ? hit.t : INFINITY_F;
        float t = 0.0f;
        // Kanal seçimi throughput · albedo ile (Cycles): sönmekte olan kanalı seçmek boşa iş.
        const bool scattered =
            sampleFreeFlight(coeffs.sigmaT, sigmaS, tMax, h, throughput * coeffs.albedo, sampler, throughput, t);
        if (!throughput.isFinite() || throughput.isBlack()) return false;
        if (!scattered) {
            if (!h) return false; // açık geometriden kaçtı
            exitSi = hit;
            return true;
        }
        origin = r.at(t);
        d = sampleHenyeyGreenstein(d, coeffs.g, sampler.get2D());
        if (step >= 8 && !russianRoulette(throughput, sampler)) return false;
    }
    return false;
}



/// Bir kamera ışını boyunca gelen radyansın tek örnekli tahmini.
///
/// MIS (Veach 1997 §9.2): Aynı ışık yolu iki stratejiyle bulunabilir:
///   (a) NEE: ışıktan bir nokta seç, pdf_l = P(ışık seçimi) · pdf_ışık(ω)
///   (b) BSDF: BSDF'den yön seç ve ışığa çarp, pdf_b = pdf_bsdf(ω)
/// Her katkı güç sezgiseli w = (n_a p_a)² / ((n_a p_a)² + (n_b p_b)²) ile tartılır;
/// iki ağırlığın toplamı 1 olduğu için hiçbir şey iki kez sayılmaz. Bunun için İKİ
/// tarafta da AYNI pdf_l kullanılmalıdır: ışık seçim olasılığı (1/ışıkSayısı) ve NEE
/// örnek sayısı (shadowSamples) her iki ağırlıkta da vardır (bulgu lighting-9).
///
/// Derinlik kuralı (PBRT ile aynı): m_maxDepth = en fazla saçılma (sekme) sayısı.
/// Son saçılmada NEE yapılır ve BSDF yönü de izlenir; o yöndeki ışık yayımı bir sonraki
/// turda MIS ağırlığıyla eklenip döngü biter. Eskiden son noktada NEE yapılıyor ama
/// tamamlayıcı BSDF ışını hiç izlenmiyordu, enerji kayboluyordu (bulgu lighting-m1).
///
/// Hacimler: kırılan yol bir cismin içine girince (cam, sıvı) o cismin ortamı yığına
/// itilir; içerideki her doğru parçasında soğurma (Beer–Lambert) ve gerekirse saçılma
/// örneklenir. İçeride NEE yapılmaz: ışıklar kırıcı sınırın dışında, gölge ışını sınıra
/// takılır; bu yüzden saçılmadan sonra bulunan ışık yayımı tam ağırlık alır.
///
/// Yüzey altı (SSS): malzeme "subsurface" lobunu seçerse rastgele yürüyüş yapılır ve yol
/// çıkış noktasında beyaz Lambert ile devam eder (NEE dahil). Yürüyüş sekme sayılmaz.
///
/// Dispersiyon: yol dalga boyuna bağlı bir cama ilk çarptığında tek bir λ seçilir;
/// throughput λ'nın RGB ağırlığıyla çarpılır ve yolun geri kalanı bu λ ile izlenir.
Color3f PathTracer::Li(const Ray& ray, const Scene& scene, Sampler& sampler, PrimaryHit* primary,
                       LightPasses* passes) const {
    Color3f L = Color3f::black();
    Color3f throughput = Color3f::white();
    Ray currentRay = ray;
    if (currentRay.visibilityMask == VisAll) currentRay.visibilityMask = VisCamera;
    bool specularBounce = true;
    float lastBsdfPdf = 0.0f;
    Vec3f lastNormal(0, 1, 0);
    Vec3f lastPoint = ray.origin;
    uint64_t prevReceiverUid = 0;
    MediumStack media;
    float lambda = 0.0f;       // 0 = RGB; > 0 = dispersiyon nedeniyle tek dalga boylu yol
    int mediumEvents = 0;
    float rrEtaScale = 1.0f;   // Rus ruleti için: yolun geçtiği kırılmaların η² çarpımı (russianRoulette)
    bool firstSegment = true;
    bool pendingExit = false;  // SSS çıkış köşesi: isect yürüyüş tarafından dolduruldu
    SurfaceInteraction isect;
    int depth = 0;

    // Environment participates in NEE when present (product-studio IBL).
    const EnvironmentLight* env = scene.environment();
    const auto& lights = scene.lights();
    const int explicitLights = static_cast<int>(lights.size());
    const int lightCount = explicitLights + (env ? 1 : 0);
    // Işık seçimi köşeye özeldir (lights/light_sampler.h: az ışıkta kapsamlı, çok ışıkta ışık
    // BVH'si); MIS'te bir önceki köşenin dağılımı lazım, bu yüzden bağlam yalnız NEE yapılan
    // köşede yeniden kurulur ve sonraki isabete kadar kalır.
    const LightSampler& lightSampler = scene.lightSampler();
    LightSampler::Context picker;
    const int shadowSamples = m_shadowQuality;
    const bool hasVolumes = scene.hasVolumes(); // OpenVDB hacimleri (duman, bulut, ateş)
    bool cameraRay = true; // birincil ışın ya da yalnız delta kırılmalarla devamı

    // Tek bir NaN/Inf katkı ilerleyen (progressive) pikseli kalıcı olarak bozar;
    // böyle bir katkıyı atlarız (bulgu lighting-10). Sonlu değerler aynen eklenir.
    auto accumulate = [&L](const Color3f& c) -> Color3f {
        if (!c.isFinite()) return Color3f::black();
        L += c;
        return c;
    };
    // Delta olmayan (difüz/parlak/yüzey altı) saçılma sayısı: kırpma "doğrudan"ı (ilk böyle
    // köşeden görülen ışık) korur; cam ve ayna zinciri doğrudanlığı bozmaz.
    int diffuseBounces = 0;
    int passThroughs = 0;
    bool mneeFromNonSpecular = false;
    int mneeCausticChain = 0;
    // Dolaylı katkı: ışığa ikinci ya da sonraki köşeden ulaşan yol (isteğe bağlı kırpma).
    auto accumulateIndirect = [&](const Color3f& c) -> Color3f {
        if (m_clampIndirect > 0.0f) {
            const float m = std::max({c.r, c.g, c.b});
            if (m > m_clampIndirect) return accumulate(c * (m_clampIndirect / m));
        }
        return accumulate(c);
    };

    // ── Render geçişleri & Light Groups (LG_*) ──
    // İlk yüzeyde örneklenen yönün lob payları (difüz, parlak, geçirgen; kanal başına, toplam 1).
    Color3f firstLobe[3] = {Color3f(1.0f), Color3f(0.0f), Color3f(0.0f)};
    const int numLightGroups = static_cast<int>(scene.lightGroupNames().size());
    const int envGroupIdx = scene.envLightGroupIndex();
    auto passAt = [](int lobe, bool direct) {
        return static_cast<int>(lobe == 0 ? (direct ? LightPass::DiffuseDirect : LightPass::DiffuseIndirect)
                                : lobe == 1 ? (direct ? LightPass::GlossyDirect : LightPass::GlossyIndirect)
                                            : (direct ? LightPass::TransmissionDirect : LightPass::TransmissionIndirect));
    };
    auto credit = [&](LightPass p, const Color3f& added) {
        if (passes) passes->c[static_cast<int>(p)] += added;
    };
    auto creditGroup = [&](int groupIdx, const Color3f& added) {
        if (!passes || numLightGroups <= 0 || added.isBlack()) return;
        const int g = (groupIdx >= 0 && groupIdx < numLightGroups) ? groupIdx : 0;
        if (g < LightPasses::kMaxLightGroups) passes->lightGroups[g] += added;
    };
    // İlk yüzeyden sonra bulunan ışık: ilk yüzeyin lob paylarıyla; ilk sekmede doğrudan.
    auto creditPath = [&](const Color3f& added, bool direct) {
        if (!passes) return;
        for (int k = 0; k < 3; ++k) passes->c[passAt(k, direct)] += added * firstLobe[k];
    };

    // ── SD-Tree Path Guiding eğitim kaydı (bölmesiz geriye dönük sonek radyansı) ──
    struct GuideVertex {
        Vec3f p;
        Vec3f wi;
        Color3f bsdfWeight;
        Color3f localEmit;
        Color3f localNee;
        float pdf = 1.0f;
        bool recordable = false;
    };
    GuideVertex gVerts[32];
    int gCount = 0;
    Color3f gTerminalEmit = Color3f::black();

    for (;;) {
        bool hit = true;
        Vec3f wo;
        Color3f stepEmit = Color3f::black();
        Color3f stepNee = Color3f::black();
        const bool pendingExitVertex = pendingExit;
        if (pendingExit) {
            pendingExit = false;
            wo = isect.normal; // Lambert çıkışı: wo yalnız yarıküre testi için
        } else {
            isect = SurfaceInteraction{};
            const Vec3f segmentStart = currentRay.origin;
            hit = scene.intersect(currentRay, isect);
            // Kameraya görünmez ışık dörtgenleri ve kesik yüzeyler: ışın içinden geçip devam eder.
            // Köşe sayılmaz: sekme, MIS durumu ve birincil isabet (AOV) ilk gerçek yüzeye aittir.
            for (int skip = 0; hit && skip < 64; ++skip) {
                if (!(cameraRay && scene.cameraInvisible(isect)) && !passesCutout(isect, sampler)) break;
                const float nextW = currentRay.coneWidth + currentRay.coneSpread * std::max(0.0f, isect.t);
                const float prevSpread = currentRay.coneSpread;
                const uint8_t prevMask = currentRay.visibilityMask;
                currentRay = Ray(offsetRayOrigin(isect.point, isect.pError, isect.ng, currentRay.direction),
                                 currentRay.direction, 0.0f, 1e30f);
                currentRay.time = ray.time;
                currentRay.coneWidth = nextW;
                currentRay.coneSpread = prevSpread;
                currentRay.visibilityMask = prevMask;
                isect = SurfaceInteraction{};
                hit = scene.intersect(currentRay, isect);
            }
            if (firstSegment && primary) {
                primary->hit = hit;
                if (hit) primary->isect = isect;
            }
            firstSegment = false;

            // Ray Cone (RTG §20): kesişim anındaki ışın konisi genişliği ve yüzey eğimine göre
            // ayak izi (mipmap LOD). Koni yayılmıyorsa (test ışınları: coneSpread=0, coneWidth=0) 0 kalır.
            float coneWidthAtHit = 0.0f;
            if (hit && (currentRay.coneWidth > 0.0f || currentRay.coneSpread > 0.0f)) {
                coneWidthAtHit = currentRay.coneWidth + currentRay.coneSpread * std::max(0.0f, isect.t);
                const Vec3f nGeom = isect.ng.lengthSquared() > 0.0f ? isect.ng : isect.normal;
                const float cosInc = std::max(0.15f, std::abs((-currentRay.direction).dot(nGeom)));
                isect.rayFootprint = coneWidthAtHit / cosInc;
            }

            // Heterojen hacimler (OpenVDB): yüzeye kadarki aralıkta delta izleme. İlk gerçek
            // çarpışma bir saçılma köşesidir (aşağıda); aralığın emisyon integrali burada eklenir.
            // Işın homojen bir ortamın (cam içi sıvı) içindeyse emisyon onun geçirgenliğiyle
            // zayıflatılır, iki ortamın ilk çarpışması aşağıda karşılaştırılır.
            const GridVolume* scatterVolume = nullptr;
            float volumeT = 0.0f;
            Vec3f segDir = currentRay.direction;
            if (hasVolumes) {
                segDir = currentRay.direction / currentRay.direction.length();
                const float segment = hit ? (isect.point - segmentStart).length() : INFINITY_F;
                const Medium* hm = media.current();
                Color3f volEmit(0.0f);
                const uint64_t seed = VolumeSet::seedFrom(sampler.get1D(), segmentStart);
                const VolumeSet::Hit vh = scene.volumes().sample(segmentStart, segDir, segment, seed, &volEmit,
                                                                 hm ? hm->sigmaT() : Color3f(0.0f));
                if (!volEmit.isBlack() && volEmit.isFinite()) {
                    // Hacim emisyonu ışık örneklemesinde yok: yalnız yol bulur, tam ağırlık.
                    if (m_trainGuiding) stepEmit += volEmit;
                    const Color3f added = diffuseBounces >= 2 ? accumulateIndirect(throughput * volEmit)
                                                              : accumulate(throughput * volEmit);
                    if (depth == 0) credit(LightPass::Emission, added);
                    else creditPath(added, depth == 1);
                    creditGroup(0, added);
                }
                if (vh.volume) {
                    scatterVolume = vh.volume;
                    volumeT = vh.t;
                }
            }

            // Işın bir cismin içinde ilerliyorsa: soğurma ve (varsa) saçılma. Hacimde bir çarpışma
            // bulunduysa aralık orada biter: homojen ortam ondan önce saçılırsa o kazanır.
            if (const Medium* med = media.current()) {
                const float dirLen = currentRay.direction.length();
                const bool endsAtPoint = hit || scatterVolume;
                const float segment = scatterVolume ? volumeT : (hit ? (isect.point - segmentStart).length() : INFINITY_F);
                if (med->scatters()) {
                    float t = 0.0f;
                    if (sampleFreeFlight(med->sigmaT(), med->sigmaS, segment, endsAtPoint, throughput, sampler, throughput, t)) {
                        if (++mediumEvents > kMaxMediumEvents || !throughput.isFinite()) break;
                        const Vec3f d = currentRay.direction / dirLen;
                        const Vec3f p = segmentStart + d * t;
                        const bool canMedNee = lightCount > 0;
                        if (canMedNee) {
                            picker = lightSampler.prepare(p, Vec3f(0.0f));
                            SurfaceInteraction msi;
                            msi.point = p;
                            const Color3f st = med->sigmaT();
                            for (int s = 0; s < shadowSamples; ++s) {
                                float lightPmf = 0.0f;
                                const int li = picker.sample(sampler.get1D(), lightPmf);
                                const float uVol = hasVolumes ? sampler.get1D() : 0.0f;
                                if (li < 0 || !(lightPmf > 0.0f)) {
                                    sampler.get2D();
                                    continue;
                                }
                                const bool fromEnv = li >= explicitLights;
                                const LightSample ls = fromEnv ? env->sampleLi(msi, sampler.get2D())
                                                               : lights[static_cast<size_t>(li)]->sampleLi(msi, sampler.get2D());
                                if (!ls.isValid()) continue;
                                const bool finite = ls.distance < 1e29f;
                                Color3f medTr;
                                for (int k = 0; k < 3; ++k) {
                                    medTr[k] = finite ? std::exp(-st[k] * ls.distance) : (st[k] > 0.0f ? 0.0f : 1.0f);
                                }
                                if (medTr.isBlack()) continue;
                                Ray sh(p, ls.wi, 0.0f, finite ? ls.distance * (1.0f - 1e-4f) : 1e30f);
                                sh.time = ray.time;
                                sh.visibilityMask = VisShadow;
                                const Color3f vis =
                                    shadowTransmittance(scene, sh, fromEnv ? -1 : li, VolumeSet::seedFrom(uVol, p)) * medTr;
                                if (vis.isBlack()) continue;
                                const float phase = henyeyGreenstein(d.dot(ls.wi), med->g);
                                const float lightPdf = lightPmf * ls.pdf;
                                const bool delta = !fromEnv && lights[static_cast<size_t>(li)]->isDelta();
                                const float w = delta ? 1.0f : powerHeuristic(shadowSamples, lightPdf, 1, phase);
                                const Color3f neeLocal =
                                    ls.Li * vis * (phase * w / (lightPdf * static_cast<float>(shadowSamples)));
                                const Color3f c = throughput * neeLocal;
                                const Color3f added = diffuseBounces >= 1 ? accumulateIndirect(c) : accumulate(c);
                                if (passes && !added.isBlack()) {
                                    creditGroup(fromEnv ? envGroupIdx : scene.lightGroupIndex(li), added);
                                    creditPath(added, depth == 0);
                                }
                            }
                        }
                        const Vec3f wiMed = sampleHenyeyGreenstein(d, med->g, sampler.get2D());
                        const float phasePdf = henyeyGreenstein(d.dot(wiMed), med->g);
                        currentRay = Ray(p, wiMed);
                        currentRay.time = ray.time;
                        currentRay.visibilityMask = VisDiffuse;
                        cameraRay = false;
                        lastBsdfPdf = phasePdf;
                        lastNormal = Vec3f(0.0f);
                        lastPoint = p;
                        prevReceiverUid = 0;
                        specularBounce = !canMedNee;
                        mneeFromNonSpecular = false;
                        mneeCausticChain = 0;
                        ++diffuseBounces;
                        if (mediumEvents > 8 && !russianRoulette(throughput, sampler, rrEtaScale)) break;
                        continue;
                    }
                } else if (endsAtPoint) {
                    throughput *= expNeg(med->sigmaA, segment);
                } else if (!med->sigmaA.isBlack()) {
                    break; // açık mesh: sonsuz soğurucu yol
                }
                if (throughput.isBlack() || !throughput.isFinite()) break;
            }

            // Hacim saçılma köşesi: ışık örneklemesi (faz fonksiyonuyla MIS) ve Henyey–Greenstein
            // yönü. Saçılma da bir sekmedir (PBRT/Mitsuba "max_depth" kuralı).
            if (scatterVolume) {
                const Vec3f p = segmentStart + segDir * volumeT;
                if (depth >= m_maxDepth || ++mediumEvents > kMaxMediumEvents) {
                    if (m_trainGuiding) gTerminalEmit = stepEmit;
                    break;
                }
                const Color3f albedo = scatterVolume->albedo();
                if (albedo.isBlack()) {
                    if (m_trainGuiding) gTerminalEmit = stepEmit;
                    break; // saf soğurucu: çarpışma yolu bitirir
                }
                const float g = scatterVolume->anisotropy();
                const uint64_t volUid = scatterVolume->nodeUid();
                // Homojen ortamın içinde (cam içi duman) gölge ışını camdan çıkamaz: NEE yok.
                const bool canNee = lightCount > 0 && !media.current();
                if (canNee) {
                    picker = lightSampler.prepare(p, Vec3f(0.0f));
                    SurfaceInteraction vsi; // normal 0: ışıklar yalnız noktayı kullanır
                    vsi.point = p;
                    for (int s = 0; s < shadowSamples; ++s) {
                        float lightPmf = 0.0f;
                        const int li = picker.sample(sampler.get1D(), lightPmf);
                        const float uVol = sampler.get1D();
                        if (li < 0 || !(lightPmf > 0.0f)) {
                            sampler.get2D();
                            continue;
                        }
                        const bool fromEnv = li >= explicitLights;
                        if (!fromEnv && scene.hasLightLinks() && !scene.isLightLinked(li, volUid)) {
                            sampler.get2D();
                            continue;
                        }
                        const LightSample ls = fromEnv ? env->sampleLi(vsi, sampler.get2D())
                                                       : lights[static_cast<size_t>(li)]->sampleLi(vsi, sampler.get2D());
                        if (!ls.isValid()) continue;
                        // Işığın kendi yüzeyi (alan ışığı dörtgeni) örneği örtmesin: göreli pay.
                        const bool finite = ls.distance < 1e29f;
                        Ray sh(p, ls.wi, 0.0f, finite ? ls.distance * (1.0f - 1e-4f) : 1e30f);
                        sh.time = ray.time;
                        sh.visibilityMask = VisShadow;
                        const Color3f vis = shadowTransmittance(scene, sh, fromEnv ? -1 : li, VolumeSet::seedFrom(uVol, p));
                        if (vis.isBlack()) continue;
                        const float phase = henyeyGreenstein(segDir.dot(ls.wi), g);
                        const float lightPdf = lightPmf * ls.pdf;
                        const bool delta = !fromEnv && lights[static_cast<size_t>(li)]->isDelta();
                        const float w = delta ? 1.0f : powerHeuristic(shadowSamples, lightPdf, 1, phase);
                        const Color3f neeLocal =
                            albedo * ls.Li * vis * (phase * w / (lightPdf * static_cast<float>(shadowSamples)));
                        if (m_trainGuiding && neeLocal.isFinite()) stepNee += neeLocal;
                        const Color3f c = throughput * neeLocal;
                        const Color3f added = diffuseBounces >= 1 ? accumulateIndirect(c) : accumulate(c);
                        if (passes && !added.isBlack()) {
                            creditGroup(fromEnv ? envGroupIdx : scene.lightGroupIndex(li), added);
                            creditPath(added, depth == 0);
                        }
                    }
                }
                // Faz fonksiyonu kendi pdf'i: ağırlık yalnız albedo (σs/σt).
                const Vec3f wi = sampleHenyeyGreenstein(segDir, g, sampler.get2D());
                const float phasePdf = henyeyGreenstein(segDir.dot(wi), g);
                throughput *= albedo;
                int volRecorded = -1;
                if (m_trainGuiding && gCount < 32) {
                    volRecorded = gCount++;
                    gVerts[volRecorded] = {p, wi, albedo, stepEmit, stepNee, phasePdf, false};
                }
                if (throughput.isBlack() || !throughput.isFinite()) {
                    if (m_trainGuiding) gTerminalEmit = Color3f::black();
                    break;
                }
                lastBsdfPdf = phasePdf;
                lastNormal = Vec3f(0.0f);
                lastPoint = p;
                prevReceiverUid = volUid;
                specularBounce = !canNee; // NEE yoksa bulunan yayım tam ağırlık alır
                mneeFromNonSpecular = false;
                mneeCausticChain = 0;
                ++diffuseBounces;
                cameraRay = false;
                const float nextW = currentRay.coneWidth + currentRay.coneSpread * volumeT;
                const float nextSpread = currentRay.coneSpread + 0.12f;
                currentRay = Ray(p, wi);
                currentRay.time = ray.time;
                currentRay.coneWidth = nextW;
                currentRay.coneSpread = nextSpread;
                currentRay.visibilityMask = VisDiffuse;
                ++depth;
                if (depth > m_russianRouletteDepth) {
                    float rrBoost = 1.0f;
                    if (!russianRoulette(throughput, sampler, rrEtaScale, &rrBoost)) break;
                    if (volRecorded >= 0 && rrBoost > 1.0f) gVerts[volRecorded].bsdfWeight *= rrBoost;
                }
                continue;
            }
            wo = -currentRay.direction;

            if (!hit) {
                // Kameradan doğrudan görülen arka plan (birincil ışın ya da ince duvardan düz geçen
                // devamı; yansımalar ve kırıcı cam arkası her zaman ortamı görür). İnce camın tonu
                // throughput'ta olduğu için arka plan onunla çarpılır. Şeffafta renk katkısı 0;
                // kapsama, camın geçirmediği orandır (yalnız düz geçiş varsa ≠ 1).
                if (depth == 0 && primary && scene.background().mode != Background::Mode::Environment) {
                    if (scene.background().mode == Background::Mode::Color) {
                        const Color3f added = accumulate(throughput * scene.background().color);
                        credit(LightPass::Background, added);
                        creditGroup(envGroupIdx, added);
                    } else if (passThroughs > 0) {
                        primary->coverage = std::max(0.0f, 1.0f - throughput.luminance());
                    }
                    break;
                }
                if (env) {
                    Color3f Le = env->eval(currentRay.direction);
                    float weight = 1.0f;
                    if (!specularBounce) {
                        // BSDF örneği ortama kaçtı: NEE'nin aynı yönü bulma pdf'i ile MIS.
                        float lightPdf = picker.pmf(explicitLights) * env->pdfLi(currentRay.direction, lastNormal);
                        weight = powerHeuristic(1, lastBsdfPdf, shadowSamples, lightPdf);
                    }
                    const Color3f envLocal = Le * weight;
                    if (m_trainGuiding && envLocal.isFinite()) gTerminalEmit = envLocal;
                    const Color3f added = diffuseBounces >= 2 ? accumulateIndirect(throughput * envLocal)
                                                              : accumulate(throughput * envLocal);
                    if (depth == 0) credit(LightPass::Background, added);
                    else creditPath(added, depth == 1);
                    creditGroup(envGroupIdx, added);
                }
                break;
            }

            // Gölge yakalayıcı: kamera zemin yerine arka planı görür, üzerine zemine düşen
            // gölgenin oranı biner. Oran = örneklenen doğrudan ışığın görünen payı (Cycles'ın
            // "shadow catcher"ı gibi oran tahmini). Dolaylı ışınlar zemini normal yüzey görür:
            // nesneler zeminden sekme ışığı alır ve onu yansıtır.
            if (cameraRay && scene.isShadowCatcher(isect)) {
                const Background& bgd = scene.background();
                Color3f bg;
                if (bgd.mode == Background::Mode::Color) bg = bgd.color;
                else if (bgd.mode == Background::Mode::Environment && env) bg = env->eval(currentRay.direction);
                float visible = 0.0f, total = 0.0f;
                if (lightCount > 0) {
                    picker = lightSampler.prepare(isect.point, isect.normal);
                    const int n = 4 * shadowSamples;
                    for (int k = 0; k < n; ++k) {
                        float pmf = 0.0f;
                        const int li = picker.sample(sampler.get1D(), pmf);
                        if (li < 0 || !(pmf > 0.0f)) {
                            sampler.get2D();
                            continue;
                        }
                        if (li < explicitLights && scene.hasLightLinks() &&
                            !scene.isLightLinked(li, scene.nodeUidOf(isect))) {
                            sampler.get2D();
                            continue;
                        }
                        const LightSample ls = li < explicitLights ? lights[static_cast<size_t>(li)]->sampleLi(isect, sampler.get2D())
                                                                   : env->sampleLiFull(sampler.get2D());
                        const float uVol = hasVolumes ? sampler.get1D() : 0.0f;
                        const float cosT = ls.wi.dot(isect.normal);
                        if (!ls.isValid() || cosT <= 0.0f) continue;
                        const float c = ls.Li.luminance() * cosT / (pmf * ls.pdf);
                        if (!(c > 0.0f) || !std::isfinite(c)) continue;
                        total += c;
                        const bool onSurface = li < explicitLights && !lights[static_cast<size_t>(li)]->isDelta();
                        Ray shadow;
                        if (makeShadowRay(isect, ls, onSurface, ray.time, shadow))
                            visible += c * shadowTransmittance(scene, shadow, li < explicitLights ? li : -1,
                                                               VolumeSet::seedFrom(uVol, shadow.origin)).luminance();
                    }
                }
                const float ratio = total > 0.0f ? std::clamp(visible / total, 0.0f, 1.0f) : 1.0f;
                if (primary && depth == 0) {
                    primary->catcherAlpha = 1.0f - ratio;
                    primary->catcherBackground = bg;
                }
                const Color3f added = accumulate(throughput * bg * ratio);
                credit(LightPass::Background, added);
                creditGroup(envGroupIdx, added);
                break;
            }

            if (isect.material) {
                Color3f emitted = isect.material->emitted(isect);
                if (!emitted.isBlack()) {
                    const int li = scene.emitterIndex(isect);
                    // Light Linking MIS tutarlılığı: bir önceki alıcı düğüm bu ışığa bağlı değilse
                    // BSDF çarpması da sıfırlanır (kamera ışınları depth==0 her zaman görür).
                    const bool linked = (depth == 0) || (li < 0) || !scene.hasLightLinks() ||
                                        scene.isLightLinked(li, prevReceiverUid);
                    // MNEE çift sayım koruması: açık bir alan ışığına kırıcı kostik zinciriyle ulaşan
                    // BSDF yolu MNEE tarafından doğrudan hesaplanmıştır.
                    const bool suppressedByMnee = m_enableMnee && li >= 0 && mneeFromNonSpecular &&
                                                  mneeCausticChain >= 1 && mneeCausticChain <= 4;
                    if (linked && !suppressedByMnee) {
                        float weight = 1.0f;
                        if (!specularBounce) {
                            // Diffuse/glossy hit of an emissive quad: complement of NEE's weight.
                            // Kayıtlı ışık değilse (lightPdf = 0) NEE onu bulamaz → ağırlık 1.
                            float lightPdf = li >= 0 ? picker.pmf(li) * lights[static_cast<size_t>(li)]->pdfLiHit(lastPoint, isect)
                                                     : 0.0f;
                            if (lightPdf > 0.0f && lastBsdfPdf > 0.0f) {
                                weight = powerHeuristic(1, lastBsdfPdf, shadowSamples, lightPdf);
                            }
                        }
                        const Color3f emitLocal = emitted * weight;
                        if (m_trainGuiding && emitLocal.isFinite()) stepEmit += emitLocal;
                        const Color3f added = diffuseBounces >= 2 ? accumulateIndirect(throughput * emitLocal)
                                                                  : accumulate(throughput * emitLocal);
                        if (depth == 0) credit(LightPass::Emission, added);
                        else creditPath(added, depth == 1);
                        creditGroup(li >= 0 ? scene.lightGroupIndex(li) : 0, added);
                    }
                }
            }
        }

        if (!isect.material || depth >= m_maxDepth) {
            if (m_trainGuiding) gTerminalEmit = stepEmit;
            break;
        }

        // Dispersiyon: ilk dalga boyuna bağlı yüzeyde λ seçilir, yol tek renkli olur.
        if (lambda == 0.0f && isect.material->isDispersive()) {
            Color3f w;
            lambda = sampleWavelength(sampler.get1D(), w);
            throughput *= w;
        }
        isect.wavelength = lambda;

        // Yuvarlatılmış kenarlar: gölgelendirme normali komşu yüzeylerle harmanlanır (ilk üç
        // köşede; daha derin sekmelerde görünmez, maliyete değmez). wo'yu arkada bırakan bir
        // eğim siyah kenar yapacağından o durumda orijinal normal korunur.
        if (depth <= 2 && isect.material->roundEdgeRadius() > 0.0f && !pendingExitVertex) {
            const Vec3f n = roundedEdgeNormal(scene, isect, isect.material->roundEdgeRadius(), sampler, ray.time);
            if (n.dot(wo) > 0.02f) isect.normal = n;
        }

        // Approximate contact AO (multiplies remaining path; cheap studio polish).
        // m_aoStrength = 0 iken tamamen etkisizdir (örnek de tüketmez).
        if (m_aoStrength > 0.0f && depth == 0) {
            throughput *= approxAo(scene, isect, sampler, m_aoStrength, m_shadowQuality, ray.time);
        }

        const uint64_t receiverUid = scene.nodeUidOf(isect);
        const bool isSpecular = isect.material->isDelta();
        // Normal haritası / yansıma tutarlılığı sonrası gölgelendirme normali (F5.3):
        // hem NEE hem BSDF sekmesi aynı kosinüsü kullanır (enerji korunumu + MIS tutarlılığı).
        const Vec3f shadingN = isect.material->shadingNormal(wo, isect);
        // SD-Tree Path Guiding etkin mi? NEE'deki devam-ışını PDF'i ile BSDF+Guiding karışım
        // PDF'inin birebir tutması yansızlık için şarttır.
        const bool useGuiding = m_sampleGuiding && m_sampleGuiding->ready() && !isSpecular &&
                                !isect.material->isVolumeBoundary() && !isect.material->transmitsShadows() &&
                                m_sampleGuiding->hasLeafData(isect.point);

        if (lightCount > 0 && !isSpecular) {
            picker = lightSampler.prepare(isect.point, shadingN);
            for (int s = 0; s < shadowSamples; ++s) {
                float lightPmf = 0.0f;
                const int lightIndex = picker.sample(sampler.get1D(), lightPmf);
                // Hacimli sahnede gölge ışınının hacim izlemesi için bir sayı (her dalda çekilir).
                const float uVol = hasVolumes ? sampler.get1D() : 0.0f;
                if (lightIndex < 0 || !(lightPmf > 0.0f)) {
                    sampler.get2D(); // boyut düzeni sabit kalsın
                    continue;
                }
                const bool fromEnv = lightIndex >= explicitLights;
                if (!fromEnv && scene.hasLightLinks() && !scene.isLightLinked(lightIndex, receiverUid)) {
                    sampler.get2D();
                    continue;
                }
                LightSample ls;
                if (!fromEnv) {
                    ls = lights[lightIndex]->sampleLi(isect, sampler.get2D());
                    if (!ls.isValid()) continue;
                } else {
                    ls = env->sampleLi(isect, sampler.get2D());
                    if (!ls.isValid()) continue;
                }

                Ray shadowRay;
                if (!makeShadowRay(isect, ls, !fromEnv && !lights[lightIndex]->isDelta(), ray.time, shadowRay)) continue;
                const Color3f vis = shadowTransmittance(scene, shadowRay, fromEnv ? -1 : lightIndex,
                                                        VolumeSet::seedFrom(uVol, shadowRay.origin));

                if (!vis.isBlack()) {
                    float bsdfPdf = 0.0f;
                    Color3f f = isect.material->evalPdf(wo, ls.wi, isect, bsdfPdf);
                    float cosTheta = std::abs(ls.wi.dot(shadingN));

                    if (!f.isBlack() && cosTheta > 0.0f) {
                        float lightPdf = lightPmf * ls.pdf;
                        float weight = 1.0f;
                        bool delta = !fromEnv && lights[lightIndex]->isDelta();
                        if (!delta) {
                            const float contPdf =
                                useGuiding ? (0.5f * bsdfPdf + 0.5f * m_sampleGuiding->pdf(isect.point, ls.wi))
                                           : bsdfPdf;
                            weight = powerHeuristic(shadowSamples, lightPdf, 1, contPdf);
                        }
                        // Tahminci: f·Li·|cos| / (n_l · pdf_l), MIS ağırlığıyla.
                        const Color3f neeLocal =
                            f * ls.Li * vis * (cosTheta * weight / (lightPdf * static_cast<float>(shadowSamples)));
                        if (m_trainGuiding && neeLocal.isFinite()) stepNee += neeLocal;
                        const Color3f c = throughput * neeLocal;
                        const Color3f added = diffuseBounces >= 1 ? accumulateIndirect(c) : accumulate(c);
                        if (passes && !added.isBlack()) {
                            creditGroup(fromEnv ? envGroupIdx : scene.lightGroupIndex(lightIndex), added);
                            if (depth == 0) {
                                // İlk yüzey: bu ışık örneğinin değeri lob gruplarına bölünür.
                                const LobeSplit sp = isect.material->evalSplit(wo, ls.wi, isect);
                                const Color3f* parts[3] = {&sp.diffuse, &sp.glossy, &sp.transmission};
                                const Color3f sum = sp.diffuse + sp.glossy + sp.transmission;
                                for (int k = 0; k < 3; ++k) {
                                    Color3f frac;
                                    for (int ch = 0; ch < 3; ++ch) frac[ch] = sum[ch] > 0.0f ? (*parts[k])[ch] / sum[ch] : (k == 0 ? 1.0f : 0.0f);
                                    passes->c[passAt(k, true)] += added * frac;
                                }
                            } else {
                                creditPath(added, false);
                            }
                        }
                    }
                } else if (m_enableMnee && !fromEnv) {
                    // Düz gölge ışını kırıcı bir yüzeye takıldıysa MNEE ile kostik yolu ara.
                    const MneeResult mnee = evaluateMnee(scene, isect, wo, shadingN, *lights[lightIndex], ls,
                                                         lightIndex, ray.time);
                    if (mnee.valid) {
                        const Color3f neeLocal = mnee.contribution / (lightPmf * static_cast<float>(shadowSamples));
                        if (m_trainGuiding && neeLocal.isFinite()) stepNee += neeLocal;
                        const Color3f c = throughput * neeLocal;
                        const Color3f added = diffuseBounces >= 1 ? accumulateIndirect(c) : accumulate(c);
                        if (passes && !added.isBlack()) {
                            creditGroup(scene.lightGroupIndex(lightIndex), added);
                            if (depth == 0) {
                                const LobeSplit sp = isect.material->evalSplit(wo, mnee.wi, isect);
                                const Color3f* parts[3] = {&sp.diffuse, &sp.glossy, &sp.transmission};
                                const Color3f sum = sp.diffuse + sp.glossy + sp.transmission;
                                for (int k = 0; k < 3; ++k) {
                                    Color3f frac;
                                    for (int ch = 0; ch < 3; ++ch) frac[ch] = sum[ch] > 0.0f ? (*parts[k])[ch] / sum[ch] : (k == 0 ? 1.0f : 0.0f);
                                    passes->c[passAt(k, true)] += added * frac;
                                }
                            } else {
                                creditPath(added, false);
                            }
                        }
                    }
                }
            }
        }

        // BSDF (ve etkinse %50/%50 1-örnekli MIS SD-Tree kılavuzlama) örneklemesi.
        BSDFSample bs;
        bool sampled = false;
        if (useGuiding) {
            const float uBranch = sampler.get1D();
            if (uBranch < 0.5f) {
                Vec3f gWi;
                float gPdf = 0.0f;
                if (m_sampleGuiding->sample(isect.point, sampler.get2D(), gWi, gPdf) && gPdf > 0.0f) {
                    float bPdf = 0.0f;
                    const Color3f f = isect.material->evalPdf(wo, gWi, isect, bPdf);
                    const float mixPdf = 0.5f * gPdf + 0.5f * bPdf;
                    if (!f.isBlack() && mixPdf > 0.0f) {
                        bs.wi = gWi;
                        bs.f = f;
                        bs.pdf = mixPdf;
                        bs.delta = false;
                        bs.shadingNormal = shadingN;
                        bs.flags = gWi.dot(isect.ng) * wo.dot(isect.ng) < 0.0f ? BsdfTransmission : BsdfDiffuse;
                        sampled = true;
                    }
                }
            } else {
                const float uc = sampler.get1D();
                const Vec2f u = sampler.get2D();
                if (isect.material->sampleFull(wo, isect, uc, u, bs)) {
                    sampled = true;
                    if (bs.subsurface) {
                        bs.weight *= 2.0f;
                    } else if (bs.delta || bs.passThrough) {
                        bs.pdf *= 0.5f;
                    } else if (bs.pdf > 0.0f) {
                        const float gPdf = m_sampleGuiding->pdf(isect.point, bs.wi);
                        bs.pdf = 0.5f * bs.pdf + 0.5f * gPdf;
                    }
                }
            }
        } else {
            const float uc = sampler.get1D();
            const Vec2f u = sampler.get2D();
            sampled = isect.material->sampleFull(wo, isect, uc, u, bs);
        }
        if (!sampled) {
            if (m_trainGuiding) gTerminalEmit = stepEmit + stepNee;
            break;
        }

        if (bs.subsurface) {
            SubsurfaceCoeffs coeffs;
            if (!isect.material->subsurfaceCoeffs(isect, coeffs)) {
                if (m_trainGuiding) gTerminalEmit = stepEmit + stepNee;
                break;
            }
            throughput *= bs.weight; // yüzey altı ışığı "doğrudan" sayılır: kırpılmaz
            SurfaceInteraction exitSi;
            if (!randomWalkSubsurface(scene, isect, bs.wi, coeffs, sampler, throughput, exitSi, ray.time)) {
                if (m_trainGuiding) gTerminalEmit = stepEmit + stepNee;
                break;
            }
            // Çıkış köşesi: normal dışa, malzeme beyaz Lambert. Derinlik artmaz.
            exitSi.normal = -exitSi.normal;
            exitSi.material = &subsurfaceExitMaterial();
            isect = exitSi;
            pendingExit = true;
            cameraRay = false;
            mneeFromNonSpecular = false;
            mneeCausticChain = 0;
            continue;
        }

        if (bs.pdf <= 0.0f || bs.f.isBlack()) {
            if (m_trainGuiding) gTerminalEmit = stepEmit + stepNee;
            break;
        }

        if (bs.passThrough) {
            // İnce duvardan düz geçiş: yol bir önceki köşenin MIS durumunu korur (lastPoint,
            // lastBsdfPdf, specularBounce değişmez). Aynı ışık gölge ışınıyla da (geçirgenlikle)
            // bulunduğu için iki strateji böylece tutarlı tartılır.
            throughput *= bs.f * (std::abs(bs.wi.dot(isect.normal)) / bs.pdf);
            if (!throughput.isFinite()) break;
            const float nextW = currentRay.coneWidth + currentRay.coneSpread * std::max(0.0f, isect.t);
            const float prevSpread = currentRay.coneSpread;
            const uint8_t prevMask = currentRay.visibilityMask;
            currentRay = spawnRay(isect, bs.wi);
            currentRay.time = ray.time;
            currentRay.coneWidth = nextW;
            currentRay.coneSpread = prevSpread;
            currentRay.visibilityMask = prevMask;
            if (++passThroughs > 64) break; // sonsuz cam yığınına karşı sigorta (sekme sayılmaz)
            continue;
        }

        const Vec3f wi = bs.wi;
        const bool refracted = wo.dot(isect.ng) * wi.dot(isect.ng) < 0.0f;
        if (refracted) {
            const float ior = isect.material->refractiveIndex(isect);
            if (ior > 0.0f) rrEtaScale *= wo.dot(isect.ng) > 0.0f ? ior * ior : 1.0f / (ior * ior);
        }

        if (passes && depth == 0) {
            // İlk yüzeyin lob payları: bu yönden gelecek tüm ışık bunlarla geçişlere dağılır.
            if (bs.delta) {
                firstLobe[0] = Color3f(0.0f);
                firstLobe[1] = refracted ? Color3f(0.0f) : Color3f(1.0f);
                firstLobe[2] = refracted ? Color3f(1.0f) : Color3f(0.0f);
            } else {
                const LobeSplit bounceSplit = isect.material->evalSplit(wo, wi, isect);
                const Color3f sum = bounceSplit.diffuse + bounceSplit.glossy + bounceSplit.transmission;
                for (int ch = 0; ch < 3; ++ch) {
                    const bool ok = sum[ch] > 0.0f;
                    firstLobe[0][ch] = ok ? bounceSplit.diffuse[ch] / sum[ch] : 1.0f;
                    firstLobe[1][ch] = ok ? bounceSplit.glossy[ch] / sum[ch] : 0.0f;
                    firstLobe[2][ch] = ok ? bounceSplit.transmission[ch] / sum[ch] : 0.0f;
                }
            }
        }
        const Vec3f nsBounce = bs.shadingNormal.lengthSquared() > 0.0f ? bs.shadingNormal : shadingN;
        const float cosTheta = std::abs(wi.dot(nsBounce));
        const Color3f bounceWeight = bs.f * (cosTheta / bs.pdf);
        throughput *= bounceWeight;
        if (!throughput.isFinite()) {
            if (m_trainGuiding) gTerminalEmit = stepEmit + stepNee;
            break;
        }

        int recordedIdx = -1;
        if (m_trainGuiding && gCount < 32) {
            recordedIdx = gCount++;
            gVerts[recordedIdx] = {isect.point, wi, bounceWeight, stepEmit, stepNee,
                                   bs.pdf, !bs.delta && !isect.material->isVolumeBoundary()};
        }

        lastBsdfPdf = bs.pdf;
        lastNormal = nsBounce;
        lastPoint = isect.point;
        prevReceiverUid = receiverUid;
        specularBounce = bs.delta;
        if (!bs.delta && !isMneeCausticCaster(isect.material)) {
            mneeFromNonSpecular = true;
            mneeCausticChain = 0;
        } else if (mneeFromNonSpecular && refracted && isMneeCausticCaster(isect.material)) {
            ++mneeCausticChain;
        } else {
            mneeFromNonSpecular = false;
            mneeCausticChain = 0;
        }
        if (!bs.delta) ++diffuseBounces;
        cameraRay = cameraRay && bs.delta && wi.dot(isect.normal) < 0.0f; // yalnız delta kırılma

        // Hacim sınırından geçiş: wo ve wi geometrik normalin farklı taraflarındaysa ışın
        // kırıldı. Dışarıdan geldiyse cismin ortamına gir, içeriden geldiyse çık.
        if (isect.material->isVolumeBoundary()) {
            const float a = wo.dot(isect.ng);
            const float b = wi.dot(isect.ng);
            if (a * b < 0.0f) {
                if (a > 0.0f) media.enter(isect.material);
                else media.leave(isect.material);
            }
        }

        // Lob bayrağından ışın görünürlük maskesi (F5.2: ekstra evalSplit çağrısı kalktı).
        uint8_t nextMask = VisDiffuse;
        if (refracted || (bs.flags & BsdfTransmission)) nextMask = VisTransmission;
        else if (bs.delta || (bs.flags & (BsdfGlossy | BsdfSpecular))) nextMask = VisGlossy;

        const float nextConeWidth = currentRay.coneWidth + currentRay.coneSpread * std::max(0.0f, isect.t);
        const float nextConeSpread = currentRay.coneSpread + (bs.delta ? 0.0f : 0.12f);
        currentRay = spawnRay(isect, wi);
        currentRay.coneWidth = nextConeWidth;
        currentRay.coneSpread = nextConeSpread;
        currentRay.time = ray.time;
        currentRay.visibilityMask = nextMask;
        ++depth;

        if (depth > m_russianRouletteDepth) {
            float rrBoost = 1.0f;
            if (!russianRoulette(throughput, sampler, rrEtaScale, &rrBoost)) {
                break;
            }
            if (recordedIdx >= 0 && rrBoost > 1.0f) {
                gVerts[recordedIdx].bsdfWeight *= rrBoost;
            }
        }
    }

    if (m_trainGuiding && gCount > 0) {
        Color3f suffix = gTerminalEmit;
        for (int i = gCount - 1; i >= 0; --i) {
            const GuideVertex& v = gVerts[i];
            if (v.recordable) {
                const float lum = suffix.luminance();
                if (lum > 0.0f && std::isfinite(lum)) {
                    // Müller 2017: yansız yönlü akı tahmini L_i(p, ω) / p(ω)
                    m_trainGuiding->record(v.p, v.wi, lum / std::max(v.pdf, 1e-4f));
                }
            }
            suffix = v.localEmit + v.localNee + v.bsdfWeight * suffix;
            if (!suffix.isFinite()) suffix = Color3f::black();
        }
    }

    return L;
}

} // namespace photon
