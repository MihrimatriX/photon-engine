// main.cpp — photon_render: arayüzsüz (komut satırı) renderer ve ölçüm aracı.
//
//   photon_render sahne.photon  [--out sahne.png] [--spp 256] [--res 1920x1080]
//   photon_render sahne.photonpack [...]          (kendi kendine yeten paket)
//   photon_render model.obj     [...]               (stüdyo ışığı + otomatik kadraj)
//   photon_render --cornell     [...]
// Çözünürlük, örnek sayısı, gürültü giderme, gürültü eşiği, süre sınırı ve biçim: komut satırı, yoksa
// projede kayıtlı olan (uygulamanın Render penceresi), yoksa 1280x720 @ 64 PNG (scene/render_job.h).
// Başka bilgisayarda render (paket her şeyi içinde taşır):
//   photon_render sahne.photon --pack sahne.photonpack   (model dosyası da olur; çıkış 3: eksik dosya var)
//   photon_render sahne.photonpack --info                (özet; render etmez)
//   photon_render sahne.photonpack --frames 0-119 [--resume]   (kamera animasyonu: sahne.0000.png …;
//     0-119x2 iki karede bir, 37 tek kare, all bütün iz; birkaç bilgisayar aralığı bölüşebilir)
//   photon_render sahne.photonpack --frames all --video film.mp4   (kareler bitince MP4)
//   photon_render kareler/ --video film.mp4 [--fps 24]             (hazır kare klasörü → MP4)
// Ek seçenekler: --threads N, --denoise, --no-denoise, --bounces N, --stats stats.json,
//   --noise 0.02 (uyarlamalı örnekleme: göreli hata hedefi), --min-spp N,
//   --clamp 10 (dolaylı parlama sınırı), --time SN (süre sınırı; ilerlemeli render),
//   --filter box|triangle|gaussian|blackman-harris, --filter-width PİKSEL,
//   --sampler blue-noise|sobol (örnekleme deseni; varsayılan mavi gürültü),
//   --seed N (örnekleme tohumu; aynı tohum aynı görüntü, kare dizisinde kare numarası),
//   --fnumber 8 --shutter-speed 1/125 --iso 100 (fotoğrafik pozlama; bu üçlü 0 EV'dir),
//   --passes (çok katmanlı EXR: ışık geçişleri, derinlik, konum, ID'ler, albedo, normal),
//   --device auto|cpu|cuda:0 (render cihazı), --list-devices (makinedeki cihazlar)
//   photon_render --hydra sahne.usda [--camera /Kamera] [...]
//     (USD sahnesi Hydra üzerinden: UsdImaging → hdPhoton; usdview/Solaris ile aynı yol)
//   photon_render --vol-to-vdb yogunluk.vol cikti.vdb [ızgara-adı]
//     (Mitsuba .vol yoğun ızgarası → OpenVDB; referans sahneleri iki motorda aynı veriyle kurulur)
// stats.json: süre, örnek sayısı, Mray/s (milyon birincil ışın / saniye).
// Render, uygulamanın son render'ıyla aynı yoldan geçer: RenderDevice + RenderSession (Final).
// Çıkış kodu: 0 tamam, 1 hata, 2 yanlış kullanım, 3 paket yazıldı ama eksik dosya var.
#include "scene/project_io.h"
#include "scene/package.h"
#include "scene/project_camera.h"
#include "scene/render_job.h"
#include "scene/model_import.h"
#include "scene/cornell_box.h"
#include "scene/document.h"
#include "engine/render_session.h"
#include "core/image/image_io.h"
#include "core/image/imager.h"
#include "core/io/video_mp4.h"
#include "core/math/constants.h"
#include "core/platform/path.h"
#include "core/platform/process.h"
#include "core/profiling/profiler.h"
#include "volumes/vdb_file.h"
#ifdef PHOTON_HAS_HYDRA
#include "hydra/hydra_driver.h"
#endif

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <cstdint>
#include <functional>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#endif

using namespace photon;

namespace {

struct Options {
    std::string input;
    bool cornell = false;
    std::string out;      ///< boş → girdinin adı (proje, paket) ya da render.png
    std::string stats;
    // Verilmeyen çıktı ayarı projeden gelir (projectOutput).
    std::optional<int> spp, width, height;
    std::optional<bool> denoise;
    std::optional<float> noise;     ///< > 0 → uyarlamalı örnekleme; 0 → kapalı
    std::optional<float> timeLimit; ///< saniye; kare dizisinde kare başına
    int threads = 0;
    int bounces = -1;
    int minSpp = 16;
    float clamp = -1.0f;  ///< < 0 → projedeki değer
    std::string pack;     ///< --pack: render yerine bu pakete yaz
    bool info = false;    ///< --info: render yerine özet yaz
    bool sequence = false; ///< --frames: kamera animasyonunun kareleri
    FrameRange frames;
    bool resume = false;  ///< --resume: var olan çıktıları atla
    std::string video;    ///< --video: kare dizisinin (ya da girdi klasöründeki karelerin) MP4'ü
    float fps = 0.0f;     ///< --fps; <= 0 → animasyonun kare hızı, klasörde 30
    bool passes = false;       ///< çok katmanlı EXR (yalnız .exr çıktı)
    float fNumber = 0.0f;      ///< > 0 → fotoğrafik pozlama: diyafram (f/N)
    float iso = 0.0f;          ///< > 0 → fotoğrafik pozlama: ISO
    std::string shutterSpeed;  ///< "1/125" ya da saniye → fotoğrafik pozlama: enstantane
    long long seed = -1;       ///< --seed: örnekleme tohumu; <0 → projedeki değer (yoksa 0)
    std::string sampler;       ///< "sobol" | "blue-noise"; boş → projedeki değer (yoksa blue-noise)
    std::string filter;        ///< boş → projedeki değer
    float filterWidth = 0.0f;  ///< ≤ 0 → projedeki / filtrenin varsayılanı
    std::string device = "auto";
    bool listDevices = false;
    bool motionBlur = false;
    float shutterAngle = -1.0f; ///< < 0 → projedeki / varsayılan 180°
    bool guiding = false;
    bool caustics = false;
    std::string gpuMode;        ///< auto|megakernel|wavefront|rt
    std::string tonemap;        ///< boş → projedeki değer
    OcioView ocio;              ///< --ocio-* (biri verilirse ton eşleme "ocio" olur)
    bool ocioSet = false;
    bool hydra = false;         ///< --hydra: USD sahnesi Hydra render delegesi (hdPhoton) üzerinden
    std::string camera;         ///< --camera: Hydra'da kamera prim yolu
    bool profile = false;       ///< --profile: dahili bölge profili özeti yazdır
    std::string profileJson;    ///< --profile-json: profil raporunu JSON dosyasına yaz
};

void usage() {
    std::cout << "photon_render <sahne.photon | sahne.photonpack | model.obj | --cornell> [--out dosya.png|.jpg|.exr] [--spp N]\n"
                 "              [--res GxY] [--threads N] [--bounces N] [--denoise | --no-denoise] [--stats stats.json]\n"
                 "                (verilmeyen boyut, örnek sayısı ve gürültü giderme projede kayıtlı olandır)\n"
                 "              [--frames 0-119 | 0-119x2 | 37 | all] [--resume]  (kamera animasyonu: dosya.0000.png, …)\n"
                 "              [--video film.mp4] [--fps N]  (kare dizisi bitince MP4 video)\n"
                 "              [--profile] [--profile-json profil.json]  (dahili bölge profili raporu)\n"
                 "              [--noise 0.02] [--min-spp N] [--clamp X] [--time saniye]\n"
                 "              [--filter box|triangle|gaussian|blackman-harris] [--filter-width piksel]\n"
                 "              [--sampler blue-noise|sobol]  (örnekleme deseni; varsayılan mavi gürültü)\n"
                 "              [--seed N]  (örnekleme tohumu; kare dizisinde kare numarasını verin)\n"
                 "              [--fnumber 8] [--shutter-speed 1/125] [--iso 100]  (fotoğrafik pozlama; f/8, 1/125, ISO 100 = 0 EV)\n"
                 "              [--passes]  (çıktı .exr: render geçişleri, LG_*, Cryptomatte tek dosyada)\n"
                 "              [--motion-blur] [--shutter 180] [--guiding]\n"
                 "              [--caustics]  (camın, sıvının, aynanın düşürdüğü ışık foton haritasıyla; GPU)\n"
                 "              [--device auto|cpu|vulkan:0|hybrid] [--gpu-mode auto|megakernel|wavefront|rt] [--list-devices]\n"
                 "              [--tonemap pbr-neutral|agx|aces2|aces1|filmic|reinhard|linear|ocio]\n"
                 "              [--ocio-config dosya.ocio] [--ocio-display ad] [--ocio-view ad] [--ocio-look ad]\n"
                 "                (OCIO: varsayılan yapılandırma $OCIO, yoksa yerleşik ACES 2.1)\n"
                 "photon_render <sahne.photon | model.obj> --pack cikti.photonpack  (tek dosyada her şey; başka bilgisayara)\n"
                 "              (çıkış kodu 3: paket yazıldı ama bulunamayan dosya var)\n"
                 "photon_render <sahne.photonpack | sahne.photon> --info  (içindekiler, çıktı ayarları, kare aralığı)\n"
                 "photon_render <kare klasörü> --video film.mp4 [--fps 30]  (hazır PNG/JPG karelerden MP4)\n"
                 "photon_render --hydra sahne.usd[a|c|z] [--camera /Kamera] [--out ...] [--spp N] [--res GxY]\n"
                 "              [--bounces N] [--device ...] [--filter ...] [--filter-width ...] [--time saniye]\n"
                 "              [--tonemap ...]  (Hydra: UsdImaging → hdPhoton; gürültü giderme yok)\n"
                 "photon_render --vol-to-vdb girdi.vol cikti.vdb [ızgara-adı]  (Mitsuba yoğun ızgarası → OpenVDB)\n";
}

/// Mitsuba 3 .vol (sürüm 3, float32, tek kanal) yoğun ızgarasını OpenVDB'ye çevirir. Voksel merkezleri
/// Mitsuba'daki gibi kutunun içinde hücre ortalarıdır: (i + 0.5) / n. Sıfır vokseller etkin yazılmaz
/// (arka plan 0 ile aynı değer).
int volToVdb(const std::string& in, const std::string& out, const std::string& gridName) {
    std::ifstream f(pathFromUtf8(in), std::ios::binary);
    char magic[3];
    uint8_t version = 0;
    int32_t enc = 0, res[3] = {0, 0, 0}, channels = 0;
    float bbox[6];
    f.read(magic, 3);
    f.read(reinterpret_cast<char*>(&version), 1);
    f.read(reinterpret_cast<char*>(&enc), 4);
    f.read(reinterpret_cast<char*>(res), 12);
    f.read(reinterpret_cast<char*>(&channels), 4);
    f.read(reinterpret_cast<char*>(bbox), 24);
    if (!f || std::string(magic, 3) != "VOL" || version != 3 || enc != 1 || channels != 1 || res[0] <= 0 || res[1] <= 0 ||
        res[2] <= 0) {
        std::cerr << "Geçersiz ya da desteklenmeyen .vol (sürüm 3, float32, tek kanal): " << in << std::endl;
        return 2;
    }
    const size_t n = static_cast<size_t>(res[0]) * static_cast<size_t>(res[1]) * static_cast<size_t>(res[2]);
    std::vector<float> values(n);
    f.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(n * sizeof(float)));
    if (!f) {
        std::cerr << "Eksik veri: " << in << std::endl;
        return 2;
    }
    const Vec3f lo(bbox[0], bbox[1], bbox[2]), size(bbox[3] - bbox[0], bbox[4] - bbox[1], bbox[5] - bbox[2]);
    const Vec3f voxel(size.x / static_cast<float>(res[0]), size.y / static_cast<float>(res[1]), size.z / static_cast<float>(res[2]));
    const Transform xf = Transform::translate(lo + voxel * 0.5f) * Transform::scale(voxel);
    auto dense = makeDenseGrid(gridName, res[0], res[1], res[2], std::move(values), xf);
    // Yalnız sıfırdan farklı vokseller: dosya küçük kalır, örnekleme aynıdır.
    struct Sparse final : VolumeGrid {
        explicit Sparse(const VolumeGrid& g) : src(g) {
            m_name = g.name();
            m_indexToObject = g.indexToObject();
        }
        float sample(const Vec3f& p) const override { return src.sample(p); }
        void forEachActive(const std::function<void(const IndexBox&, float)>& fn) const override {
            src.forEachActive([&](const IndexBox& b, float v) {
                if (v != 0.0f) fn(b, v);
            });
        }
        size_t memoryBytes() const override { return 0; }
        const VolumeGrid& src;
    } sparse(*dense);
    std::string err;
    if (!writeVdb(out, {&sparse}, &err)) {
        std::cerr << "VDB yazılamadı: " << err << std::endl;
        return 2;
    }
    std::cout << in << " → " << out << " (" << res[0] << "×" << res[1] << "×" << res[2] << ", ızgara \"" << gridName
              << "\")" << std::endl;
    return 0;
}

void printDevices() {
    for (const DeviceInfo& d : enumerateDevices()) {
        std::cout << (d.usable ? "  [x] " : "  [ ] ") << d.id << "  " << deviceKindName(d.kind) << "  " << d.name;
        if (d.memoryBytes > 0) std::cout << "  " << (d.memoryBytes >> 20) << " MB";
        std::cout << "\n        " << d.note << "\n";
    }
}

} // namespace

/// --hydra: sahneyi Hydra (UsdImaging → hdPhoton) üzerinden render eder. Eklenti, çalıştırılabilirin
/// yanındaki hydra/ dizininden yüklenir: dışarıdaki bir uygulamanın (usdview, Solaris) izlediği yol.
int renderHydra(const Options& o) {
#ifdef PHOTON_HAS_HYDRA
    ToneMapOperator tmo = ToneMapOperator::PBRNeutral;
    if (!o.tonemap.empty() && !toneMapFromId(o.tonemap, tmo)) {
        std::cerr << "Bilinmeyen ton eşleme: " << o.tonemap << std::endl;
        return 2;
    }
    if (o.ocioSet) {
        OcioView v = o.ocio;
        std::string ocioError;
        if (!setOcioView(v, &ocioError)) std::cerr << "Uyarı: " << ocioError << " (ACES 2.0 kullanılıyor)\n";
        tmo = ToneMapOperator::Ocio;
    }
    const ProjectOutput defaults;
    const std::string out = o.out.empty() ? "render.png" : o.out;
    hydra::HydraRenderOptions opt;
    opt.width = o.width.value_or(defaults.width);
    opt.height = o.height.value_or(defaults.height);
    opt.spp = o.spp.value_or(defaults.spp);
    if (o.bounces > 0) opt.maxBounces = o.bounces;
    opt.camera = o.camera;
    opt.device = o.device;
    if (!o.filter.empty()) {
        PixelFilterType t = PixelFilterType::Box;
        if (!parsePixelFilter(o.filter.c_str(), t)) {
            std::cerr << "Bilinmeyen filtre: " << o.filter << std::endl;
            return 2;
        }
        opt.pixelFilter = pixelFilterName(t);
    }
    opt.pixelFilterWidth = o.filterWidth;
    opt.timeLimit = o.timeLimit.value_or(0.0f);
    const auto t0 = std::chrono::steady_clock::now();
    const hydra::HydraRenderResult r = hydra::renderUsdWithHydra(o.input, opt);
    for (const std::string& w : r.warnings) std::cerr << "Uyarı: " << w << std::endl;
    if (!r.image) {
        std::cerr << r.error << std::endl;
        return 1;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const std::string ext = pathToUtf8(pathFromUtf8(out).extension());
    bool ok;
    if (ext == ".exr") ok = saveImageEXR(*r.image, out);
    else if (ext == ".jpg" || ext == ".jpeg") ok = saveImageJPG(*r.image, out, tmo, 0.0f);
    else ok = saveImagePNG(*r.image, out, tmo, 0.0f);
    std::cout << "Hydra: " << seconds << " sn (" << opt.width << "x" << opt.height << " @ " << r.samples << " spp, "
              << r.device << ")\n";
    if (!o.stats.empty()) {
        nlohmann::json s = {{"renderSeconds", seconds}, {"width", opt.width}, {"height", opt.height},
                            {"spp", r.samples}, {"device", r.device}, {"hydra", true}, {"output", out}};
        std::ofstream(pathFromUtf8(o.stats)) << s.dump(2) << "\n";
    }
    if (!ok) {
        std::cerr << "Çıktı yazılamadı: " << out << std::endl;
        return 1;
    }
    return 0;
#else
    (void)o;
    std::cerr << "Bu derlemede Hydra desteği yok (OpenUSD görüntüleme modülleri bulunamadı)" << std::endl;
    return 2;
#endif
}

/// Girdiyi (proje, paket, model ya da Cornell kutusu) yükler. @p missing: yüklenirken bulunamayan dosyalar.
bool loadInput(const Options& o, SceneGraph& graph, ProjectData& data, std::vector<std::string>& missing) {
    std::string err;
    if (o.cornell) {
        buildCornellBox(graph);
        data.environment.groundEnabled = false;
        data.environment.zenith = data.environment.horizon = Color3f(0.0f);
        LightDesc l;
        l.position = Vec3f(278, 548, 279.5f);
        l.target = Vec3f(278, 0, 279.5f);
        l.width = 130;
        l.height = 105;
        l.intensity = 17;
        data.lights.push_back(l);
        data.camera = {{"target", {278, 273, 277.5}}, {"radius", 1050}, {"theta", PI * 0.5f}, {"phi", -PI * 0.5f}, {"fov", 40}};
        return true;
    }
    if (isSupportedModelFile(o.input)) {
        std::vector<std::string> importWarnings;
        auto node = importModelFile(o.input, &err, {}, &importWarnings);
        if (!node) {
            std::cerr << err << std::endl;
            return false;
        }
        for (const std::string& w : importWarnings) {
            std::cerr << "Uyarı: " << w << std::endl;
            // İçe aktarıcılar bulamadığı dokuyu yalnız metinle bildirir ("N doku dosyası bulunamadı").
            if (w.find("bulunamadı") != std::string::npos || w.find("Bulunamayan") != std::string::npos) missing.push_back(w);
        }
        // Uygulamadaki "boş sahneye model" yolunun aynısı: modeli zemine oturt ve
        // ortala, "Ürün Stüdyosu" preset'ini (HDRI + softbox'lar) uygula.
        if (const AABB nb = SceneGraph::nodeWorldBounds(*node); nb.pMin.x <= nb.pMax.x) {
            const Vec3f nc = nb.centroid();
            node->localTransform = Transform::translate(Vec3f(-nc.x, -nb.pMin.y, -nc.z)) * node->localTransform;
        }
        graph.root()->addChild(std::move(node));
        const AABB b = graph.worldBounds();
        const float phi = 0.785f;
        const std::string assets = findAssetsRoot();
        for (const auto& studio : loadStudioPresets(pathToUtf8(pathFromUtf8(assets) / "studios"))) {
            if (studio.id != "product_softbox") continue;
            data.lights = placeStudioLights(studio, b, phi * RAD_TO_DEG);
            data.environment.rotationDeg = studio.rotationDeg;
            data.environment.intensity = studio.intensity;
            if (studio.hasExposure) data.render["exposure"] = studio.exposure;
            // Preset ortamı kimlikle verir ("studio_small_09"); dosya adı çözünürlük ekiyle biter.
            std::error_code ec;
            for (const auto& e : std::filesystem::directory_iterator(pathFromUtf8(assets) / "environments", ec)) {
                const std::string fn = pathToUtf8(e.path().filename());
                if (fn.rfind(studio.environment, 0) == 0 && e.path().extension() == ".hdr")
                    data.environment.hdrPath = pathToUtf8(e.path());
            }
        }
        if (data.lights.empty()) std::cerr << "Uyarı: stüdyo preset'i bulunamadı (" << assets << "/studios)\n";
        const Vec3f c = b.centroid();
        const float r = (b.pMax - b.pMin).length() * 0.5f / std::sin(17.5f * DEG_TO_RAD) * 1.1f;
        data.camera = {{"target", {c.x, c.y, c.z}}, {"radius", r}, {"theta", 1.15}, {"phi", phi}, {"fov", 35}};
        data.render["pixelFilter"] = pixelFilterName(PixelFilter{}.type); // projede alan yoksa kutu sayılır (eski projeler)
        return true;
    }
    const bool ok = isPackageFile(o.input) ? loadPackage(o.input, graph, data, &err) : loadProject(o.input, graph, data, &err);
    if (!ok) {
        std::cerr << (err.empty() ? "Açılamadı: " + o.input : err) << std::endl;
        return false;
    }
    // Başarıda err, yüklenemeyen parçaları satır satır taşır.
    std::istringstream lines(err);
    for (std::string line; std::getline(lines, line);) {
        if (line.empty()) continue;
        std::cerr << "Uyarı: " << line << std::endl;
        missing.push_back(line);
    }
    return true;
}

std::string fileSizeText(const std::string& path) {
    std::error_code ec;
    const double mb = static_cast<double>(std::filesystem::file_size(pathFromUtf8(path), ec)) / (1024.0 * 1024.0);
    char s[32];
    std::snprintf(s, sizeof(s), mb < 1.0 ? "%.3f MB" : "%.1f MB", ec ? 0.0 : mb);
    return s;
}

/// --pack: sahneyi tek dosyaya yazar. Eksik dosya varsa paket yine yazılır ama çıkış kodu 3'tür.
int writePackage(const Options& o, const SceneGraph& graph, ProjectData& data, std::vector<std::string> missing) {
    // Komut satırında verilen çıktı ayarları pakete girer: öteki bilgisayarda yeniden yazmak gerekmez.
    if (!data.render.is_object()) data.render = nlohmann::json::object();
    nlohmann::json& out = data.render["output"];
    if (!out.is_object()) out = nlohmann::json::object();
    if (o.width) out["width"] = *o.width, out["height"] = *o.height;
    if (o.spp) out["spp"] = *o.spp, out["turntableSpp"] = *o.spp;
    if (o.denoise) out["denoise"] = *o.denoise;
    if (o.passes) out["passes"] = true;
    if (o.timeLimit) out["maxSeconds"] = *o.timeLimit;
    if (out.empty()) data.render.erase("output");
    if (o.bounces > 0) data.render["maxBounces"] = o.bounces;
    if (o.noise) {
        data.render["adaptive"] = *o.noise > 0.0f;
        if (*o.noise > 0.0f) data.render["noiseThreshold"] = *o.noise;
    }

    nlohmann::json& render = data.render;
    if (o.caustics) render["caustics"] = true;
    if (o.motionBlur) render["motionBlur"] = true;
    if (o.guiding) render["pathGuiding"] = true;
    if (o.clamp >= 0.0f) render["clampIndirect"] = o.clamp;
    if (o.shutterAngle >= 0.0f) render["shutterAngle"] = o.shutterAngle;
    if (o.seed >= 0) render["seed"] = o.seed;
    if (o.filterWidth > 0.0f) render["filterWidth"] = o.filterWidth;
    if (!o.gpuMode.empty()) render["gpuMode"] = o.gpuMode;
    if (o.ocioSet) render["ocio"] = ocioViewToJson(o.ocio), render["toneMap"] = static_cast<int>(ToneMapOperator::Ocio);
    if (!o.tonemap.empty()) {
        ToneMapOperator op{};
        if (!toneMapFromId(o.tonemap, op)) {
            std::cerr << "Bilinmeyen ton eşleme: " << o.tonemap << std::endl;
            return 2;
        }
        render["toneMap"] = static_cast<int>(op);
    }
    if (!o.filter.empty()) {
        PixelFilterType type{};
        if (!parsePixelFilter(o.filter.c_str(), type)) {
            std::cerr << "Bilinmeyen filtre: " << o.filter << std::endl;
            return 2;
        }
        render["pixelFilter"] = o.filter;
    }
    if (!o.sampler.empty()) {
        SamplingPattern pattern{};
        if (!parseSamplingPattern(o.sampler.c_str(), pattern)) {
            std::cerr << "Bilinmeyen örnekleme deseni: " << o.sampler << " (sobol | blue-noise)" << std::endl;
            return 2;
        }
        render["sampler"] = o.sampler;
    }
    if (o.fNumber > 0.0f || o.iso > 0.0f || !o.shutterSpeed.empty()) {
        nlohmann::json& photo = render["photoExposure"];
        if (!photo.is_object()) photo = nlohmann::json::object();
        photo["enabled"] = true;
        if (o.fNumber > 0.0f) photo["fNumber"] = o.fNumber;
        if (o.iso > 0.0f) photo["iso"] = o.iso;
        if (float seconds = 0.0f; !o.shutterSpeed.empty()) {
            if (!parseShutterSeconds(o.shutterSpeed, seconds)) {
                std::cerr << "Geçersiz enstantane: " << o.shutterSpeed << " (ör. 1/125 ya da 0.5)" << std::endl;
                return 2;
            }
            photo["shutter"] = seconds;
        }
    }

    const std::string path = isPackageFile(o.pack) ? o.pack : o.pack + ".photonpack";
    std::string err;
    std::vector<std::string> warnings;
    if (!savePackage(path, graph, data, &err, &warnings)) {
        std::cerr << err << std::endl;
        return 1;
    }
    std::cout << "Paket yazıldı: " << path << " (" << fileSizeText(path) << ")" << std::endl;
    missing.insert(missing.end(), warnings.begin(), warnings.end());
    if (missing.empty()) return 0;
    std::cerr << "Paket eksik, " << missing.size() << " sorun var:\n";
    for (const std::string& m : missing) std::cerr << "  - " << m << "\n";
    return 3;
}

/// --info: dosyayı açar, render etmeden özetler.
int printInfo(const Options& o, const SceneGraph& graph, const ProjectData& data) {
    const SceneInfo info = sceneInfo(graph, data);
    const ProjectOutput out = projectOutput(data);
    if (!o.input.empty())
        std::cout << "Dosya     : " << o.input << " (" << fileSizeText(o.input) << ")\n";
    const bool project = !o.cornell && !isSupportedModelFile(o.input);
    if (project) std::cout << "Yazan     : " << (data.writer.empty() ? "PhotonEngine 0.5.1 ya da öncesi" : data.writer) << "\n";
    std::cout << "Sahne     : " << info.nodes << " düğüm, " << info.meshes << " mesh (" << info.geometries
              << " ayrı geometri), " << info.triangles << " üçgen, " << data.lights.size() << " ışık\n"
              << "Dosyalar  : " << info.textures << " doku, " << info.otherFiles << " ortam/IES/hacim\n"
              << "Çıktı     : " << out.width << "x" << out.height << ", " << out.spp << " spp"
              << (out.saved ? "" : " (projede kayıtlı değil, varsayılan)") << ", gürültü giderme "
              << (out.denoise ? "açık" : "kapalı");
    if (out.noise > 0.0f) std::cout << ", gürültü eşiği " << out.noise;
    if (out.timeLimit > 0.0f) std::cout << ", süre sınırı " << out.timeLimit << " sn";
    std::cout << "\n";
    if (const CameraTrack* track = activeTrack(data))
        std::cout << "Animasyon : 0-" << track->frameCount() - 1 << " (" << track->frameCount() << " kare, " << track->fps
                  << " fps, kare başına " << out.frameSpp << " spp, \"" << track->name << "\")\n";
    else
        std::cout << "Animasyon : yok\n";
    for (const std::string& m : info.missing) std::cout << "Eksik     : " << m << "\n";
    return 0;
}

/// Çıktı klasörü (gerekirse oluşturulur) yazılabilir mi? Saatler süren render'dan önce denenir.
bool canWrite(const std::string& path) {
    std::error_code ec;
    const std::filesystem::path part = pathFromUtf8(path + ".part");
    if (part.has_parent_path()) std::filesystem::create_directories(part.parent_path(), ec);
    const bool ok = static_cast<bool>(std::ofstream(part, std::ios::binary));
    std::filesystem::remove(part, ec);
    return ok;
}

bool isNonEmptyFile(const std::string& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(pathFromUtf8(path), ec);
    return !ec && size > 0;
}

int writeVideo(const std::vector<std::string>& frames, const std::string& path, float fps) {
    if (!canWrite(path)) {
        std::cerr << "Video buraya yazılamıyor: " << path << std::endl;
        return 1;
    }
    VideoOptions options;
    options.fps = fps;
    std::string error;
    if (!encodeVideoMp4(frames, path, options, &error)) {
        std::cerr << "Video yazılamadı: " << error << std::endl;
        return 1;
    }
    std::error_code ec;
    std::cout << "Video: " << frames.size() << " kare, " << fps << " fps → "
              << pathToUtf8(std::filesystem::absolute(pathFromUtf8(path), ec)) << std::endl;
    return 0;
}

int run(const std::vector<std::string>& args) {
    if (args.size() >= 4 && args[1] == "--vol-to-vdb") return volToVdb(args[2], args[3], args.size() >= 5 ? args[4] : "density");
    Options o;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto next = [&]() -> std::string { return i + 1 < args.size() ? args[++i] : ""; };
        if (a == "--out") o.out = next();
        else if (a == "--spp") o.spp = std::max(1, std::atoi(next().c_str()));
        else if (a == "--res") {
            const std::string res = next();
            int w = 0, h = 0;
            if (std::sscanf(res.c_str(), "%dx%d", &w, &h) != 2 || w < 1 || h < 1) {
                std::cerr << "Geçersiz çözünürlük: " << res << " (ör. 1920x1080)" << std::endl;
                return 2;
            }
            o.width = w;
            o.height = h;
        }
        else if (a == "--threads") o.threads = std::atoi(next().c_str());
        else if (a == "--bounces") o.bounces = std::atoi(next().c_str());
        else if (a == "--denoise") o.denoise = true;
        else if (a == "--no-denoise") o.denoise = false;
        else if (a == "--stats") o.stats = next();
        else if (a == "--cornell") o.cornell = true;
        else if (a == "--noise") o.noise = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--min-spp") o.minSpp = std::max(2, std::atoi(next().c_str()));
        else if (a == "--clamp") o.clamp = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--time") o.timeLimit = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--filter") o.filter = next();
        else if (a == "--sampler") o.sampler = next();
        else if (a == "--seed") o.seed = std::max(0ll, std::atoll(next().c_str()));
        else if (a == "--fnumber") o.fNumber = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--iso") o.iso = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--shutter-speed") o.shutterSpeed = next();
        else if (a == "--passes") o.passes = true;
        else if (a == "--filter-width") o.filterWidth = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--device") o.device = next();
        else if (a == "--list-devices") o.listDevices = true;
        else if (a == "--motion-blur") o.motionBlur = true;
        else if (a == "--shutter") o.shutterAngle = static_cast<float>(std::atof(next().c_str()));
        else if (a == "--guiding") o.guiding = true;
        else if (a == "--caustics") o.caustics = true;
        else if (a == "--gpu-mode") o.gpuMode = next();
        else if (a == "--tonemap") o.tonemap = next();
        else if (a == "--ocio-config") { o.ocio.config = next(); o.ocioSet = true; }
        else if (a == "--ocio-display") { o.ocio.display = next(); o.ocioSet = true; }
        else if (a == "--ocio-view") { o.ocio.view = next(); o.ocioSet = true; }
        else if (a == "--ocio-look") { o.ocio.look = next(); o.ocioSet = true; }
        else if (a == "--hydra") o.hydra = true;
        else if (a == "--camera") o.camera = next();
        else if (a == "--profile") o.profile = true;
        else if (a == "--profile-json") { o.profile = true; o.profileJson = next(); }
        else if (a == "--pack") {
            o.pack = next();
            if (o.pack.empty() || o.pack[0] == '-') { usage(); return 2; }
        }
        else if (a == "--info") o.info = true;
        else if (a == "--frames") {
            const std::string frames = next();
            o.sequence = true;
            if (!parseFrameRange(frames, o.frames)) {
                std::cerr << "Geçersiz kare aralığı: " << frames << " (ör. 0-119, 0-119x2, 37, all)" << std::endl;
                return 2;
            }
        }
        else if (a == "--resume") o.resume = true;
        else if (a == "--video") {
            o.video = next();
            if (o.video.empty() || o.video[0] == '-') { usage(); return 2; }
            if (!pathFromUtf8(o.video).has_extension()) o.video += ".mp4";
        }
        else if (a == "--fps") o.fps = static_cast<float>(std::atof(next().c_str()));
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (!a.empty() && a[0] != '-') o.input = a;
        else { usage(); return 2; }
    }
    if (o.profile) {
        Profiler::reset();
        Profiler::setEnabled(true);
    }
    if (o.listDevices) {
        printDevices();
        return 0;
    }
    if (o.input.empty() && !o.cornell) { usage(); return 2; }
    if (o.hydra) return renderHydra(o);
    if (std::error_code ec; !o.video.empty() && std::filesystem::is_directory(pathFromUtf8(o.input), ec))
        return writeVideo(listVideoFrames(o.input), o.video, o.fps > 0.0f ? o.fps : 30.0f);
    if (!o.video.empty() && !o.sequence) {
        std::cerr << "--video: kare dizisi gerekir (--frames all ya da içinde kareler olan bir klasör)" << std::endl;
        return 2;
    }

    const auto t0 = std::chrono::steady_clock::now();
    SceneGraph graph;
    ProjectData data;
    std::vector<std::string> missing;
    std::unique_ptr<RenderDevice> device;
    std::string deviceError;
    if (o.pack.empty() && !o.info && !(device = createDevice(o.device, &deviceError))) {
        std::cerr << deviceError << std::endl;
        return 2;
    }
    if (!loadInput(o, graph, data, missing)) return 1;
    if (!o.pack.empty()) return writePackage(o, graph, data, std::move(missing));
    if (o.info) return printInfo(o, graph, data);

    // Komut satırı, yoksa projede kayıtlı çıktı ayarı, yoksa varsayılan.
    const ProjectOutput saved = projectOutput(data);
    const int width = o.width.value_or(saved.width), height = o.height.value_or(saved.height);
    const int spp = o.spp.value_or(o.sequence ? saved.frameSpp : saved.spp);
    const bool denoise = o.denoise.value_or(saved.denoise);
    const float noise = o.noise.value_or(saved.noise);
    const float timeLimit = o.timeLimit.value_or(o.sequence ? 0.0f : saved.timeLimit);

    const bool fromProject = !o.cornell && !isSupportedModelFile(o.input);
    std::string outPath = o.out;
    if (outPath.empty()) {
        outPath = fromProject ? defaultOutputName(o.input, saved.format) : "render.png";
        // exe'nin üstüne bırakılan paket salt okunur bir klasörde çalışabilir (ör. C:\Windows): paketin yanına yaz.
        if (fromProject && !canWrite(outPath)) outPath = pathToUtf8(pathFromUtf8(o.input).parent_path() / pathFromUtf8(outPath));
    }
    const std::string ext = pathToUtf8(pathFromUtf8(outPath).extension());
    if (o.passes && ext != ".exr") {
        std::cerr << "--passes yalnız .exr çıktıyla kullanılabilir (çok katmanlı EXR)" << std::endl;
        return 2;
    }
    const bool passes = ext == ".exr" && (o.passes || saved.passes);
    if (!canWrite(outPath)) {
        std::cerr << "Çıktı buraya yazılamıyor: " << outPath << std::endl;
        return 1;
    }

    struct Job {
        int frame;
        std::string path;
    };
    std::vector<Job> jobs;
    const CameraTrack* track = nullptr;
    if (o.sequence) {
        track = activeTrack(data);
        if (!track) {
            std::cerr << "--frames: projede kamera animasyonu yok (zaman çizelgesinde en az iki anahtarlı bir iz gerekir)" << std::endl;
            return 1;
        }
        const int count = track->frameCount();
        for (const int f : framesInRange(o.frames, count)) jobs.push_back({f, framePath(outPath, f)});
        if (jobs.empty() || o.frames.last >= count)
            std::cerr << (jobs.empty() ? "Hata: " : "Uyarı: ") << "animasyonda 0-" << count - 1
                      << " kareleri var (ilk kare 0); aralığın dışındakiler atlandı" << std::endl;
        if (jobs.empty()) return 2;
    } else {
        jobs.push_back({0, outPath});
    }
    const size_t wanted = jobs.size();
    std::vector<std::string> videoFrames;
    if (!o.video.empty()) {
        if (ext == ".exr") {
            std::cerr << "--video: kareler PNG ya da JPG olmalı (EXR ton eşlenmemiştir)" << std::endl;
            return 2;
        }
        if (!canWrite(o.video)) { // saatler süren render'dan önce
            std::cerr << "Video buraya yazılamıyor: " << o.video << std::endl;
            return 1;
        }
        for (const Job& j : jobs) videoFrames.push_back(j.path);
    }
    const auto finishVideo = [&] { // adımlı aralıkta (0-119x2) süre aynı kalsın diye hız da bölünür
        if (videoFrames.empty()) return 0;
        const float fps = o.fps > 0.0f ? o.fps : track->fps / static_cast<float>(o.frames.step);
        return writeVideo(videoFrames, o.video, std::max(1.0f, fps));
    };
    if (o.resume) std::erase_if(jobs, [](const Job& j) { return isNonEmptyFile(j.path); });
    if (jobs.size() < wanted) std::cout << wanted - jobs.size() << " görüntü zaten var, atlandı (--resume)" << std::endl;
    if (jobs.empty()) return finishVideo();

    EnvironmentCache cache;
    auto scene = buildRenderScene(graph, data.lights, data.environment, cache, false);
    for (const std::string& w : scene->warnings()) std::cerr << "Uyarı: " << w << std::endl;
    const auto tLoad = std::chrono::steady_clock::now();

    RenderSettings rs;
    rs.width = width;
    rs.height = height;
    rs.samplesPerPixel = spp;
    rs.numThreads = o.threads;
    rs.maxBounces = o.bounces > 0 ? o.bounces : saved.maxBounces;
    rs.denoiseEnabled = denoise;
    rs.tmo = static_cast<ToneMapOperator>(
        std::clamp(data.render.value("toneMap", static_cast<int>(ToneMapOperator::PBRNeutral)), 0, kToneMapOperatorMax));
    rs.ocio = ocioViewFromJson(data.render.value("ocio", nlohmann::json::object()));
    if (o.ocioSet) {
        rs.ocio = o.ocio;
        rs.tmo = ToneMapOperator::Ocio;
    }
    if (!o.tonemap.empty() && !toneMapFromId(o.tonemap, rs.tmo)) {
        std::cerr << "Bilinmeyen ton eşleme: " << o.tonemap << std::endl;
        return 1;
    }
    if (rs.tmo == ToneMapOperator::Ocio) {
        std::string ocioError;
        if (!setOcioView(rs.ocio, &ocioError)) std::cerr << "Uyarı: " << ocioError << " (ACES 2.0 kullanılıyor)\n";
    }
    if (isOcioToneMap(rs.tmo) && !colorManagementAvailable())
        std::cerr << "Uyarı: bu derlemede OpenColorIO yok, ACES 1 eğrisi kullanılıyor\n";
    rs.exposure = std::clamp(data.render.value("exposure", 0.0f), -64.0f, 64.0f);
    if (auto pe = data.render.find("photoExposure"); pe != data.render.end() && pe->is_object()) {
        rs.photo.enabled = pe->value("enabled", false);
        rs.photo.fNumber = std::clamp(pe->value("fNumber", rs.photo.fNumber), 0.5f, 64.0f);
        rs.photo.shutterSeconds = std::clamp(pe->value("shutter", rs.photo.shutterSeconds), 1e-5f, 60.0f);
        rs.photo.iso = std::clamp(pe->value("iso", rs.photo.iso), 25.0f, 409600.0f);
    }
    // Komut satırındaki herhangi bir fotoğrafik ayar kipi açar; verilmeyenler projeden / referanstan.
    if (o.fNumber > 0.0f || o.iso > 0.0f || !o.shutterSpeed.empty()) {
        rs.photo.enabled = true;
        if (o.fNumber > 0.0f) rs.photo.fNumber = std::clamp(o.fNumber, 0.5f, 64.0f);
        if (o.iso > 0.0f) rs.photo.iso = std::clamp(o.iso, 25.0f, 409600.0f);
        if (!o.shutterSpeed.empty() && !parseShutterSeconds(o.shutterSpeed, rs.photo.shutterSeconds)) {
            std::cerr << "Geçersiz enstantane: " << o.shutterSpeed << " (ör. 1/125 ya da 0.5)" << std::endl;
            return 1;
        }
        std::cout << "Fotoğrafik pozlama: f/" << rs.photo.fNumber << ", " << formatShutterSeconds(rs.photo.shutterSeconds)
                  << " sn, ISO " << rs.photo.iso << " → " << (rs.photo.ev() >= 0.0f ? "+" : "") << rs.photo.ev() << " EV\n";
    }
    rs.adaptiveSampling = noise > 0.0f;
    if (noise > 0.0f) rs.noiseThreshold = noise;
    rs.minAdaptiveSamples = o.minSpp;
    rs.clampIndirect = o.clamp >= 0.0f ? o.clamp : std::max(0.0f, data.render.value("clampIndirect", 0.0f));
    rs.motionBlur = o.motionBlur || data.render.value("motionBlur", false);
    rs.shutterAngle = std::clamp(o.shutterAngle >= 0.0f ? o.shutterAngle : data.render.value("shutterAngle", 180.0f),
                                 0.0f, 360.0f);
    rs.seed = static_cast<uint32_t>(o.seed >= 0 ? o.seed : data.render.value("seed", 0ll));
    rs.pathGuiding = o.guiding || data.render.value("pathGuiding", false);
    rs.caustics = o.caustics || data.render.value("caustics", false);
    {
        const std::string sp = !o.sampler.empty() ? o.sampler : data.render.value("sampler", std::string("blue-noise"));
        if (!parseSamplingPattern(sp.c_str(), rs.samplingPattern)) {
            std::cerr << "Bilinmeyen örnekleme deseni: " << sp << " (sobol | blue-noise)" << std::endl;
            return 1;
        }
    }
    {
        const std::string gm = !o.gpuMode.empty() ? o.gpuMode : data.render.value("gpuMode", std::string("auto"));
        if (gm == "megakernel") rs.gpuMode = GpuMode::Megakernel;
        else if (gm == "wavefront") rs.gpuMode = GpuMode::Wavefront;
        else if (gm == "rt" || gm == "rayquery") rs.gpuMode = GpuMode::RayQuery;
        else rs.gpuMode = GpuMode::Auto;
    }
    {
        // Proje (yoksa kutu: eski projeler öyle render edildi; model/Cornell modunda Blackman–Harris).
        const std::string name = !o.filter.empty() ? o.filter
                                 : data.render.value("pixelFilter", std::string(fromProject ? "box" : "blackman-harris"));
        PixelFilter pf{PixelFilterType::Box, 1.0f};
        if (!parsePixelFilter(name.c_str(), pf.type)) {
            std::cerr << "Bilinmeyen filtre: " << name << std::endl;
            return 2;
        }
        pf.width = o.filterWidth > 0.0f
                       ? o.filterWidth
                       : std::clamp(data.render.value("filterWidth", pf.type == PixelFilterType::Box ? 1.0f : 1.5f), 0.1f, 16.0f);
        rs.filter = pf;
    }
    const ImagerSettings imager = imagerFromJson(data.render.value("imager", nlohmann::json::object()));
    OrbitCamera orbit;
    readCamera(data.camera, orbit);

    // Son render oturumu: hedef örnek, süre sınırı ya da (uyarlamalıda) yakınsama durdurur.
    // Süre sınırıyla biten render da gürültü giderilir (eskiden giderilmiyordu).
    // GPU'nun izlemediği bir özellik (Scene::cpuOnlyFeature) varsa GPU istense de CPU'da.
    if (std::string note; device->info().kind != DeviceKind::Cpu && deviceForScene(o.device, scene.get(), &note) == "cpu") {
        if (!note.empty()) std::cerr << note << std::endl;
        device = createDevice("cpu", &deviceError);
    }
    device->setScene(scene); // sahne bir kez yüklenir, kareler yalnız kamerayı değiştirir
    RenderSession session(*device);
    // Uygulamadaki gibi: şeffaf arka planlı projenin PNG'si alfa taşır.
    const bool alpha = data.environment.background.mode == Background::Mode::Transparent && ext != ".exr" && ext != ".jpg" && ext != ".jpeg";
    SessionConfig sc;
    sc.mode = RenderMode::Final;
    sc.targetSpp = spp;
    sc.timeLimit = timeLimit;
    sc.aovs = denoise || passes || alpha;
    sc.passes = passes;
    sc.batchSeconds = 2.0; // ekran önizlemesi yok: büyük partiler (karo önce, önbellek dostu)
    std::cout << width << "x" << height << ", " << spp << " spp, " << rs.maxBounces << " sekme, gürültü giderme "
              << (denoise ? "açık" : "kapalı");
    if (o.sequence) std::cout << ", " << jobs.size() << " kare (\"" << track->name << "\", " << track->fps << " fps)";
    std::cout << ", " << device->info().name << std::endl;

    Denoiser denoiser;
    double renderS = 0.0, samplesTotal = 0.0;
    for (size_t i = 0; i < jobs.size(); ++i) {
        const auto tRender = std::chrono::steady_clock::now();
        RenderSettings frameRs = rs;
        std::shared_ptr<const Camera> camera =
            track ? trackFrameCamera(*track, jobs[i].frame, orbit, rs, frameRs)
                  : makeCamera(cameraParamsFor(orbit), static_cast<float>(width) / static_cast<float>(height));
        session.begin(camera, frameRs, sc);
        if (i == 0)
            for (const std::string& w : session.warnings()) std::cerr << "Uyarı: " << w << std::endl;
        while (session.advance()) {
        }
        if (session.samples() == 0) {
            std::cerr << "Render tamamlanamadı: " << device->info().name << std::endl;
            return 1;
        }
        Image img = denoise ? session.resolveDenoised(denoiser, Denoiser::Quality::High) : session.resolve();
        // Görüntüleyici (bloom, glare, beyaz dengesi...) ekran çıktılarına uygulanır; EXR ham kalır.
        if (ext != ".exr") applyImager(img, imager, rs.displayEV());
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - tRender).count();
        renderS += seconds;
        samplesTotal += session.averageSamples();

        // Önce yan dosyaya: yarıda kesilen render --resume'un tam sanacağı bir dosya bırakmaz.
        const std::string& path = jobs[i].path;
        const std::string part = path + ".part";
        bool ok;
        if (passes) {
            std::vector<Image> storage;
            std::vector<CryptoRankImage> cryptoStorage;
            const std::vector<ExrLayer> layers = makeExrLayers(session.passes(), session.aovs(), storage, &cryptoStorage);
            const auto cryptoMeta = makeExrCryptoMetadata(session.passes());
            const Image coverage = session.resolveAlpha();
            ok = saveMultiLayerEXR(part, img, &coverage, layers, cryptoMeta);
        } else if (ext == ".exr") ok = saveImageEXR(img, part);
        else if (ext == ".jpg" || ext == ".jpeg") ok = saveImageJPG(img, part, rs.tmo, rs.displayEV());
        else if (alpha) ok = saveImagePNGAlpha(img, session.resolveAlpha(), part, rs.tmo, rs.displayEV());
        else ok = saveImagePNG(img, part, rs.tmo, rs.displayEV());
        std::error_code ec;
        if (ok) std::filesystem::rename(pathFromUtf8(part), pathFromUtf8(path), ec);
        if (!ok || ec) {
            std::filesystem::remove(pathFromUtf8(part), ec);
            std::cerr << "Çıktı yazılamadı: " << path << std::endl;
            return 1;
        }
        if (o.sequence)
            std::cout << "Kare " << jobs[i].frame << " (" << i + 1 << "/" << jobs.size() << "): " << seconds << " sn → " << path << std::endl;
    }
    const int sppDone = session.samples();
    if (session.converged() || rs.adaptiveSampling)
        std::cout << "Uyarlamalı: ortalama " << session.averageSamples() << " örnek/piksel (hedef " << spp << ")"
                  << (session.converged() ? ", tüm pikseller eşiğin altında" : "") << "\n";

    const double loadS = std::chrono::duration<double>(tLoad - t0).count();
    const double mrays = static_cast<double>(width) * height * samplesTotal / renderS / 1e6;
    std::cout << "Sahne: " << loadS << " sn, render: " << renderS << " sn, " << mrays << " M örnek/sn ("
              << width << "x" << height << " @ " << sppDone << " spp, " << rs.maxBounces << " sekme, "
              << device->info().name << ")\n";
    if (!o.sequence) {
        std::error_code ec;
        std::cout << "Görüntü: " << pathToUtf8(std::filesystem::absolute(pathFromUtf8(outPath), ec)) << std::endl;
    }
    if (!o.stats.empty()) {
        nlohmann::json s = {{"loadSeconds", loadS}, {"renderSeconds", renderS}, {"width", width},
                            {"height", height}, {"spp", sppDone}, {"averageSpp", session.averageSamples()},
                            {"device", device->info().id}, {"bounces", rs.maxBounces},
                            {"msamplesPerSecond", mrays}, {"threads", o.threads > 0 ? o.threads : static_cast<int>(std::thread::hardware_concurrency())},
                            {"denoise", denoise}, {"output", outPath}};
        if (o.sequence) s["frames"] = jobs.size();
        std::ofstream(pathFromUtf8(o.stats)) << s.dump(2) << "\n";
    }
    if (o.profile) {
        std::cout << Profiler::formatTable();
        if (!o.profileJson.empty()) {
            std::ofstream(pathFromUtf8(o.profileJson)) << Profiler::formatJson();
        }
    }
    return finishVideo();
}

int main(int argc, char** argv) {
    const std::vector<std::string> args = utf8Args(argc, argv);
#ifdef _WIN32
    const UINT codePage = GetConsoleOutputCP(); // 0: konsol yok (çıktı yönlendirilmiş olabilir)
    if (codePage) SetConsoleOutputCP(CP_UTF8);  // Türkçe iletiler bozulmasın; çıkarken geri alınır
#endif
    int code = 1;
    try {
        code = run(args);
    } catch (const std::exception& e) { // ör. paketteki bir render ayarı yanlış türde
        std::cerr << "Hata: " << e.what() << std::endl;
    }
#ifdef _WIN32
    // Dosya exe'nin üstüne bırakıldıysa (tek argüman, kendi açtığı konsol) pencere sonucu göstermeden kapanmasın.
    DWORD processes[2];
    if (args.size() == 2 && codePage && _isatty(_fileno(stdin)) && GetConsoleProcessList(processes, 2) == 1) {
        std::cout << "Kapatmak için Enter'a basın…" << std::flush;
        std::cin.get();
    }
    if (codePage) SetConsoleOutputCP(codePage);
#endif
    return code;
}
