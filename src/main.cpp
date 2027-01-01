// main.cpp — photon_render: arayüzsüz (komut satırı) renderer ve ölçüm aracı.
//
//   photon_render sahne.photon  [--out render.png] [--spp 256] [--res 1920x1080]
//   photon_render sahne.photonpack [...]          (kendi kendine yeten paket)
//   photon_render model.obj     [...]               (stüdyo ışığı + otomatik kadraj)
//   photon_render --cornell     [...]
// Ek seçenekler: --threads N, --no-denoise, --bounces N, --stats stats.json,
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
#include "scene/project_io.h"
#include "scene/package.h"
#include "scene/model_import.h"
#include "scene/cornell_box.h"
#include "scene/document.h"
#include "engine/render_session.h"
#include "camera/perspective_camera.h"
#include "camera/thin_lens_camera.h"
#include "camera/orthographic_camera.h"
#include "core/image/image_io.h"
#include "core/image/imager.h"
#include "core/math/constants.h"
#include "core/platform/path.h"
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
#include <string>
#include <thread>
#include <cstdint>
#include <functional>
#include <vector>

using namespace photon;

namespace {

struct Options {
    std::string input;
    bool cornell = false;
    std::string out = "render.png";
    std::string stats;
    int spp = 64;
    int width = 1280;
    int height = 720;
    int threads = 0;
    int bounces = -1;
    bool denoise = true;
    float noise = 0.0f;   ///< > 0 → uyarlamalı örnekleme
    int minSpp = 16;
    float clamp = -1.0f;  ///< < 0 → projedeki değer
    float timeLimit = 0.0f;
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
    std::cout << "photon_render <sahne.photon | model.obj | --cornell> [--out dosya.png|.jpg|.exr] [--spp N]\n"
                 "              [--res GxY] [--threads N] [--bounces N] [--no-denoise] [--stats stats.json]\n"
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

// Proje dosyasındaki orbit kamera alanlarından (hedef, yarıçap, θ, φ) kamera.
std::unique_ptr<Camera> cameraFromJson(const nlohmann::json& c, float aspect) {
    Vec3f target(0, 0.5f, 0);
    if (auto t = c.find("target"); t != c.end() && t->is_array() && t->size() == 3)
        target = Vec3f((*t)[0].get<float>(), (*t)[1].get<float>(), (*t)[2].get<float>());
    const float r = c.value("radius", 5.0f), th = c.value("theta", 1.15f), ph = c.value("phi", 0.45f);
    const float fov = c.value("fov", 35.0f);
    const Vec3f eye = target + Vec3f(std::sin(th) * std::cos(ph), std::cos(th), std::sin(th) * std::sin(ph)) * r;
    if (c.value("orthographic", false)) {
        const float h = 2.0f * std::tan(fov * DEG_TO_RAD * 0.5f) * r;
        return std::make_unique<OrthographicCamera>(eye, target, Vec3f(0, 1, 0), h, aspect);
    }
    const float aperture = c.value("aperture", 0.0f);
    if (aperture > 0.0f) {
        const float focus = c.value("focusExplicit", false) ? c.value("focusDistance", r) : r;
        auto cam = std::make_unique<ThinLensCamera>(eye, target, Vec3f(0, 1, 0), fov, aspect, aperture, focus);
        cam->setApertureShape(c.value("apertureBlades", 0), c.value("bladeRotation", 0.0f));
        cam->setShift(c.value("shiftX", 0.0f), c.value("shiftY", 0.0f));
        return cam;
    }
    auto cam = std::make_unique<PerspectiveCamera>(eye, target, Vec3f(0, 1, 0), fov, aspect);
    cam->setShift(c.value("shiftX", 0.0f), c.value("shiftY", 0.0f));
    return cam;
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
    hydra::HydraRenderOptions opt;
    opt.width = o.width;
    opt.height = o.height;
    opt.spp = o.spp;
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
    opt.timeLimit = o.timeLimit;
    const auto t0 = std::chrono::steady_clock::now();
    const hydra::HydraRenderResult r = hydra::renderUsdWithHydra(o.input, opt);
    for (const std::string& w : r.warnings) std::cerr << "Uyarı: " << w << std::endl;
    if (!r.image) {
        std::cerr << r.error << std::endl;
        return 1;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const std::string ext = pathToUtf8(pathFromUtf8(o.out).extension());
    bool ok;
    if (ext == ".exr") ok = saveImageEXR(*r.image, o.out);
    else if (ext == ".jpg" || ext == ".jpeg") ok = saveImageJPG(*r.image, o.out, tmo, 0.0f);
    else ok = saveImagePNG(*r.image, o.out, tmo, 0.0f);
    std::cout << "Hydra: " << seconds << " sn (" << o.width << "x" << o.height << " @ " << r.samples << " spp, "
              << r.device << ")\n";
    if (!o.stats.empty()) {
        nlohmann::json s = {{"renderSeconds", seconds}, {"width", o.width}, {"height", o.height},
                            {"spp", r.samples}, {"device", r.device}, {"hydra", true}, {"output", o.out}};
        std::ofstream(pathFromUtf8(o.stats)) << s.dump(2) << "\n";
    }
    if (!ok) {
        std::cerr << "Çıktı yazılamadı: " << o.out << std::endl;
        return 1;
    }
    return 0;
#else
    (void)o;
    std::cerr << "Bu derlemede Hydra desteği yok (OpenUSD görüntüleme modülleri bulunamadı)" << std::endl;
    return 2;
#endif
}

int main(int argc, char** argv) {
    if (argc >= 4 && std::string(argv[1]) == "--vol-to-vdb") return volToVdb(argv[2], argv[3], argc >= 5 ? argv[4] : "density");
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--out") o.out = next();
        else if (a == "--spp") o.spp = std::max(1, std::atoi(next().c_str()));
        else if (a == "--res") std::sscanf(next().c_str(), "%dx%d", &o.width, &o.height);
        else if (a == "--threads") o.threads = std::atoi(next().c_str());
        else if (a == "--bounces") o.bounces = std::atoi(next().c_str());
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
    std::string deviceError;
    std::unique_ptr<RenderDevice> device = createDevice(o.device, &deviceError);
    if (!device) {
        std::cerr << deviceError << std::endl;
        return 2;
    }

    const auto t0 = std::chrono::steady_clock::now();
    SceneGraph graph;
    ProjectData data;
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
    } else if (isSupportedModelFile(o.input)) {
        std::vector<std::string> importWarnings;
        auto node = importModelFile(o.input, &err, {}, &importWarnings);
        if (!node) { std::cerr << err << std::endl; return 1; }
        for (const std::string& w : importWarnings) std::cerr << "Uyarı: " << w << std::endl;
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
    } else if (isPackageFile(o.input) ? !loadPackage(o.input, graph, data, &err) : !loadProject(o.input, graph, data, &err)) {
        std::cerr << err << std::endl;
        return 1;
    }

    EnvironmentCache cache;
    auto scene = buildRenderScene(graph, data.lights, data.environment, cache, false);
    for (const std::string& w : scene->warnings()) std::cerr << "Uyarı: " << w << std::endl;
    const auto tLoad = std::chrono::steady_clock::now();

    RenderSettings rs;
    rs.width = o.width;
    rs.height = o.height;
    rs.samplesPerPixel = o.spp;
    rs.numThreads = o.threads;
    rs.maxBounces = o.bounces > 0 ? o.bounces : data.render.value("maxBounces", 8);
    rs.denoiseEnabled = o.denoise;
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
    rs.exposure = data.render.value("exposure", 0.0f);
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
    rs.adaptiveSampling = o.noise > 0.0f;
    if (o.noise > 0.0f) rs.noiseThreshold = o.noise;
    rs.minAdaptiveSamples = o.minSpp;
    rs.clampIndirect = o.clamp >= 0.0f ? o.clamp : data.render.value("clampIndirect", 0.0f);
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
        const bool fromProject = !o.cornell && !isSupportedModelFile(o.input);
        const std::string name = !o.filter.empty() ? o.filter
                                 : data.render.value("pixelFilter", std::string(fromProject ? "box" : "blackman-harris"));
        PixelFilter pf{PixelFilterType::Box, 1.0f};
        if (!parsePixelFilter(name.c_str(), pf.type)) {
            std::cerr << "Bilinmeyen filtre: " << name << std::endl;
            return 2;
        }
        pf.width = o.filterWidth > 0.0f ? o.filterWidth
                                        : data.render.value("filterWidth", pf.type == PixelFilterType::Box ? 1.0f : 1.5f);
        rs.filter = pf;
    }
    const ImagerSettings imager = imagerFromJson(data.render.value("imager", nlohmann::json::object()));
    std::shared_ptr<const Camera> camera = cameraFromJson(data.camera, static_cast<float>(o.width) / static_cast<float>(o.height));

    std::string ext = pathToUtf8(pathFromUtf8(o.out).extension());
    if (o.passes && ext != ".exr") {
        std::cerr << "--passes yalnız .exr çıktıyla kullanılabilir (çok katmanlı EXR)" << std::endl;
        return 2;
    }
    // Son render oturumu: hedef örnek, süre sınırı ya da (uyarlamalıda) yakınsama durdurur.
    // Süre sınırıyla biten render da gürültü giderilir (eskiden giderilmiyordu).
    // GPU'nun izlemediği bir özellik (Scene::cpuOnlyFeature) varsa GPU istense de CPU'da.
    if (std::string note; device->info().kind != DeviceKind::Cpu && deviceForScene(o.device, scene.get(), &note) == "cpu") {
        if (!note.empty()) std::cerr << note << std::endl;
        device = createDevice("cpu", &deviceError);
    }
    device->setScene(scene);
    RenderSession session(*device);
    SessionConfig sc;
    sc.mode = RenderMode::Final;
    sc.targetSpp = o.spp;
    sc.timeLimit = o.timeLimit;
    sc.aovs = o.denoise || o.passes;
    sc.passes = o.passes;
    sc.batchSeconds = 2.0; // ekran önizlemesi yok: büyük partiler (karo önce, önbellek dostu)
    const auto tRender = std::chrono::steady_clock::now();
    session.begin(camera, rs, sc);
    for (const std::string& w : session.warnings()) std::cerr << "Uyarı: " << w << std::endl;
    while (session.advance()) {
    }
    const int sppDone = session.samples();
    if (sppDone == 0) {
        std::cerr << "Render tamamlanamadı: " << device->info().name << std::endl;
        return 1;
    }
    Image img;
    if (o.denoise) {
        Denoiser denoiser;
        img = session.resolveDenoised(denoiser, Denoiser::Quality::High);
    } else {
        img = session.resolve();
    }
    const auto tDone = std::chrono::steady_clock::now();
    if (session.converged() || rs.adaptiveSampling)
        std::cout << "Uyarlamalı: ortalama " << session.averageSamples() << " örnek/piksel (hedef " << o.spp << ")"
                  << (session.converged() ? ", tüm pikseller eşiğin altında" : "") << "\n";

    // Görüntüleyici (bloom, glare, beyaz dengesi...) ekran çıktılarına uygulanır; EXR ham kalır.
    if (ext != ".exr") applyImager(img, imager, rs.displayEV());
    bool ok;
    if (ext == ".exr" && o.passes) {
        std::vector<Image> storage;
        std::vector<CryptoRankImage> cryptoStorage;
        const std::vector<ExrLayer> layers = makeExrLayers(session.passes(), session.aovs(), storage, &cryptoStorage);
        const auto cryptoMeta = makeExrCryptoMetadata(session.passes());
        const Image alpha = session.resolveAlpha();
        ok = saveMultiLayerEXR(o.out, img, &alpha, layers, cryptoMeta);
    } else if (ext == ".exr") ok = saveImageEXR(img, o.out);
    else if (ext == ".jpg" || ext == ".jpeg") ok = saveImageJPG(img, o.out, rs.tmo, rs.displayEV());
    else ok = saveImagePNG(img, o.out, rs.tmo, rs.displayEV());

    const double loadS = std::chrono::duration<double>(tLoad - t0).count();
    const double renderS = std::chrono::duration<double>(tDone - tRender).count();
    const double mrays = static_cast<double>(o.width) * o.height * session.averageSamples() / renderS / 1e6;
    std::cout << "Sahne: " << loadS << " sn, render: " << renderS << " sn, " << mrays << " M örnek/sn ("
              << o.width << "x" << o.height << " @ " << sppDone << " spp, " << rs.maxBounces << " sekme, "
              << device->info().name << ")\n";
    if (!o.stats.empty()) {
        nlohmann::json s = {{"loadSeconds", loadS}, {"renderSeconds", renderS}, {"width", o.width},
                            {"height", o.height}, {"spp", sppDone}, {"averageSpp", session.averageSamples()},
                            {"device", device->info().id}, {"bounces", rs.maxBounces},
                            {"msamplesPerSecond", mrays}, {"threads", o.threads > 0 ? o.threads : static_cast<int>(std::thread::hardware_concurrency())},
                            {"denoise", o.denoise}, {"output", o.out}};
        std::ofstream(pathFromUtf8(o.stats)) << s.dump(2) << "\n";
    }
    if (o.profile) {
        std::cout << Profiler::formatTable();
        if (!o.profileJson.empty()) {
            std::ofstream(pathFromUtf8(o.profileJson)) << Profiler::formatJson();
        }
    }
    if (!ok) {
        std::cerr << "Çıktı yazılamadı: " << o.out << std::endl;
        return 1;
    }
    return 0;
}
