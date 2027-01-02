// color_management.cpp — OCIO görünümleri, 3B LUT ve doku renk uzayı dönüşümü.
#include "core/color/color_management.h"
#include "core/color/transfer.h"
#include "core/image/tone_mapping.h"
#include "core/platform/path.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <unordered_map>

#ifdef PHOTON_HAS_OCIO
#include <OpenColorIO/OpenColorIO.h>
namespace OCIO = OCIO_NAMESPACE;
#endif

namespace photon {

namespace {

constexpr const char* kBuiltinConfig = "ocio://cg-config-v5.0.0_aces-v2.1_ocio-v2.6";
constexpr const char* kAces2Display = "sRGB - Display";
constexpr const char* kAces2View = "ACES 2.0 - SDR 100 nits (Rec.709)";
constexpr const char* kWorking = "Linear Rec.709 (sRGB)"; ///< yerleşik yapılandırmadaki adı

/// Ekran dönüşümü LUT'u: kanal başına log2 eksen (karanlıkta sıkı, parlakta seyrek), dört yüzlü
/// aradeğerleme. 97³: ortalama hata 0.07/255; en büyük hata ACES 2'nin gamut sınırına yakın çok doygun
/// renklerde (~12/255), bu yüzden dosyaya kayıt LUT'u değil OCIO'yu kullanır.
struct DisplayLut {
    static constexpr int kSize = 97;
    static constexpr float kEps = 1.0f / 16384.0f; ///< 2^-14: sıfır girdinin ekseni
    static constexpr float kMax = 4096.0f;         ///< 2^12: ACES 2 SDR'de bunun üstü beyaz
    float lo = std::log2(kEps), hi = std::log2(kMax + kEps);
    std::vector<float> data; ///< kSize³ × 3, r en hızlı

    float axis(float x) const { return (std::log2(std::max(x, 0.0f) + kEps) - lo) / (hi - lo); }
    float value(float s) const { return std::exp2(lo + s * (hi - lo)) - kEps; }

    Color3f sample(const Color3f& c) const {
        constexpr int n = kSize;
        int i[3];
        float t[3];
        const float in[3] = {c.r, c.g, c.b};
        for (int k = 0; k < 3; ++k) {
            const float s = std::clamp(axis(in[k]), 0.0f, 1.0f) * static_cast<float>(n - 1);
            i[k] = std::min(static_cast<int>(s), n - 2);
            t[k] = s - static_cast<float>(i[k]);
        }
        const size_t sr = 3, sg = sr * n, sb = sg * n;
        const float* p = data.data() + static_cast<size_t>(i[0]) * sr + static_cast<size_t>(i[1]) * sg +
                         static_cast<size_t>(i[2]) * sb;
        const float fr = t[0], fg = t[1], fb = t[2];
        // Dört yüzlü: birim küp altı dört yüzlüye bölünür; köşeler (0,0,0) → ... → (1,1,1).
        size_t a, b;
        float w0, w1, w2, w3;
        if (fr > fg) {
            if (fg > fb) { a = sr; b = sr + sg; w0 = 1 - fr; w1 = fr - fg; w2 = fg - fb; w3 = fb; }
            else if (fr > fb) { a = sr; b = sr + sb; w0 = 1 - fr; w1 = fr - fb; w2 = fb - fg; w3 = fg; }
            else { a = sb; b = sr + sb; w0 = 1 - fb; w1 = fb - fr; w2 = fr - fg; w3 = fg; }
        } else {
            if (fb > fg) { a = sb; b = sg + sb; w0 = 1 - fb; w1 = fb - fg; w2 = fg - fr; w3 = fr; }
            else if (fb > fr) { a = sg; b = sg + sb; w0 = 1 - fg; w1 = fg - fb; w2 = fb - fr; w3 = fr; }
            else { a = sg; b = sr + sg; w0 = 1 - fg; w1 = fg - fr; w2 = fr - fb; w3 = fb; }
        }
        const size_t last = sr + sg + sb;
        float o[3];
        for (int k = 0; k < 3; ++k)
            o[k] = w0 * p[k] + w1 * p[a + static_cast<size_t>(k)] + w2 * p[b + static_cast<size_t>(k)] +
                   w3 * p[last + static_cast<size_t>(k)];
        return Color3f(o[0], o[1], o[2]);
    }
};

/// Hazır bir görünüm: OCIO işlemcisi (dosyaya kayıt) + LUT (viewport).
struct ViewState {
#ifdef PHOTON_HAS_OCIO
    OCIO::ConstCPUProcessorRcPtr cpu;
#endif
    DisplayLut lut;

    void exact(float* rgb, size_t count) const {
#ifdef PHOTON_HAS_OCIO
        if (cpu && count > 0) {
            OCIO::PackedImageDesc img(rgb, static_cast<long>(count), 1, 3);
            cpu->apply(img);
            return;
        }
#endif
        for (size_t i = 0; i < count; ++i) {
            const Color3f c = toneMap(Color3f(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]), ToneMapOperator::ACES, 0.0f);
            rgb[i * 3] = c.r;
            rgb[i * 3 + 1] = c.g;
            rgb[i * 3 + 2] = c.b;
        }
    }
};

#ifdef PHOTON_HAS_OCIO

OCIO::ConstConfigRcPtr builtinConfig() {
    static OCIO::ConstConfigRcPtr cfg = [] {
        try {
            return OCIO::Config::CreateFromFile(kBuiltinConfig);
        } catch (const OCIO::Exception&) {
            return OCIO::ConstConfigRcPtr();
        }
    }();
    return cfg;
}

/// LUT'u OCIO ile doldurur (ayrı iş parçacıklarıyla: ortak havuzdaki bir işin içinden çağrılabilir).
void fillLut(DisplayLut& lut, const OCIO::ConstCPUProcessorRcPtr& cpu) {
    constexpr int n = DisplayLut::kSize;
    lut.data.resize(static_cast<size_t>(n) * n * n * 3);
    std::vector<float> axis(n);
    for (int i = 0; i < n; ++i) axis[static_cast<size_t>(i)] = lut.value(static_cast<float>(i) / static_cast<float>(n - 1));
    const unsigned threads = std::clamp(std::thread::hardware_concurrency(), 1u, 16u);
    std::atomic<int> next{0};
    auto work = [&] {
        for (int b; (b = next.fetch_add(1)) < n;) {
            float* row = lut.data.data() + static_cast<size_t>(b) * n * n * 3;
            for (int g = 0; g < n; ++g)
                for (int r = 0; r < n; ++r) {
                    float* p = row + (static_cast<size_t>(g) * n + static_cast<size_t>(r)) * 3;
                    p[0] = axis[static_cast<size_t>(r)];
                    p[1] = axis[static_cast<size_t>(g)];
                    p[2] = axis[static_cast<size_t>(b)];
                }
            OCIO::PackedImageDesc img(row, static_cast<long>(n) * n, 1, 3);
            cpu->apply(img);
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < threads; ++t) pool.emplace_back(work);
    work();
    for (std::thread& t : pool) t.join();
}

/// Yapılandırmada motorun çalışma uzayı (doğrusal Rec.709) hangi adla geçiyor?
std::string workingSpaceIn(const OCIO::ConstConfigRcPtr& cfg) {
    for (const char* name : {"lin_rec709", "lin_rec709_scene", kWorking, "Utility - Linear - sRGB", "lin_srgb"})
        if (OCIO::ConstColorSpaceRcPtr cs = cfg->getColorSpace(name)) return cs->getName();
    const OCIO::ConstConfigRcPtr builtin = builtinConfig();
    if (!builtin) return {};
    try {
        const char* found = OCIO::Config::IdentifyBuiltinColorSpace(cfg, builtin, kWorking);
        return found ? found : "";
    } catch (const OCIO::Exception&) {
        return {};
    }
}

/// Paketle gelen yapılandırmanın dosya erişimi: LUT'lar yalnız paketin klasöründen okunur. Yapılandırma başka bir
/// diski ya da ağ paylaşımını gösterebilir (Windows paylaşıma bağlanırken kullanıcının kimliğini gönderir).
/// Dışarıyı gösteren yolda boş dönmek yetmez, OCIO mutlak yolu o zaman diskte arar; istisna işlemi keser. OCIO
/// istisnayı yutup "dosya bulunamadı" diyebilir; asıl neden denied()'dadır.
class ConfinedFiles final : public OCIO::ConfigIOProxy {
public:
    ConfinedFiles(std::filesystem::path root, OCIO::ConfigIOProxyRcPtr archive) : m_root(std::move(root)), m_archive(std::move(archive)) {}

    std::vector<uint8_t> getLutData(const char* path) const override {
        const std::filesystem::path file = checked(path);
        if (m_archive) return m_archive->getLutData(path);
        std::ifstream in(file, std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
    }
    std::string getConfigData() const override { return m_archive ? m_archive->getConfigData() : std::string(); }
    std::string getFastLutFileHash(const char* path) const override {
        const std::filesystem::path file = checked(path);
        if (m_archive) return m_archive->getFastLutFileHash(path);
        std::error_code ec;
        if (!std::filesystem::is_regular_file(file, ec)) return {};
        return pathToUtf8(file) + "|" + std::to_string(std::filesystem::file_size(file, ec));
    }
    /// Açılması reddedilen ilk dosyanın açıklaması; yoksa boş.
    std::string denied() const {
        const std::lock_guard lock(m_mutex);
        return m_denied;
    }

private:
    std::filesystem::path checked(const char* path) const {
        const std::filesystem::path p = pathFromUtf8(path).lexically_normal();
        const std::filesystem::path file = p.has_root_path() ? p : (m_root / p).lexically_normal();
        const std::filesystem::path rel = file.lexically_relative(m_root);
        if (rel.empty() || *rel.begin() == "..") {
            const std::string why = std::string("paketin dışındaki dosya açılmadı: ") + path;
            const std::lock_guard lock(m_mutex);
            if (m_denied.empty()) m_denied = why;
            throw OCIO::Exception(why.c_str());
        }
        return file;
    }
    std::filesystem::path m_root;
    OCIO::ConfigIOProxyRcPtr m_archive; ///< .ocioz kendi arşivinden okur
    mutable std::mutex m_mutex;
    mutable std::string m_denied;
};

OCIO::ConstConfigRcPtr openConfig(const std::string& config, std::string& source, std::string& error) {
    std::string path = config;
    if (path.empty()) {
        const char* env = std::getenv("OCIO");
        path = env && *env ? env : kBuiltinConfig;
    }
    source = path;
    try {
        OCIO::ConstConfigRcPtr cfg = OCIO::Config::CreateFromFile(path.c_str());
        if (path.rfind("ocio://", 0) == 0) return cfg;
        std::error_code ec;
        const std::filesystem::path file = std::filesystem::absolute(pathFromUtf8(path), ec).lexically_normal();
        if (packageRootOf(file).empty()) return cfg;
        OCIO::ConfigRcPtr confined = cfg->createEditableCopy();
        if (!cfg->getConfigIOProxy()) confined->setWorkingDir(pathToUtf8(file.parent_path()).c_str());
        confined->setConfigIOProxy(std::make_shared<ConfinedFiles>(file.parent_path(), cfg->getConfigIOProxy()));
        return confined;
    } catch (const OCIO::Exception& e) {
        error = std::string("OCIO yapılandırması okunamadı: ") + e.what();
        return {};
    }
}

std::shared_ptr<const ViewState> buildView(const OCIO::ConstConfigRcPtr& cfg, const std::string& src, std::string display,
                                           std::string view, const std::string& look, std::string& error) {
    if (display.empty()) display = cfg->getDefaultDisplay();
    bool displayFound = false;
    for (int i = 0; i < cfg->getNumDisplays(); ++i) displayFound |= display == cfg->getDisplay(i);
    if (!displayFound) {
        error = "OCIO ekranı yok: " + display;
        return nullptr;
    }
    if (view.empty()) view = cfg->getDefaultView(display.c_str());
    bool viewFound = false;
    for (int i = 0; i < cfg->getNumViews(display.c_str()); ++i) viewFound |= view == cfg->getView(display.c_str(), i);
    if (!viewFound) {
        error = "OCIO görünümü yok: " + display + " / " + view;
        return nullptr;
    }
    try {
        OCIO::DisplayViewTransformRcPtr dvt = OCIO::DisplayViewTransform::Create();
        dvt->setSrc(src.c_str());
        dvt->setDisplay(display.c_str());
        dvt->setView(view.c_str());
        OCIO::LegacyViewingPipelineRcPtr pipe = OCIO::LegacyViewingPipeline::Create();
        pipe->setDisplayViewTransform(dvt);
        if (!look.empty()) {
            pipe->setLooksOverrideEnabled(true);
            pipe->setLooksOverride(look.c_str());
        }
        auto st = std::make_shared<ViewState>();
        st->cpu = pipe->getProcessor(cfg)->getOptimizedCPUProcessor(OCIO::BIT_DEPTH_F32, OCIO::BIT_DEPTH_F32,
                                                                    OCIO::OPTIMIZATION_DEFAULT);
        fillLut(st->lut, st->cpu);
        return st;
    } catch (const OCIO::Exception& e) {
        const auto confined = std::dynamic_pointer_cast<const ConfinedFiles>(cfg->getConfigIOProxy());
        const std::string denied = confined ? confined->denied() : std::string();
        error = "OCIO görünümü kurulamadı: " + (denied.empty() ? std::string(e.what()) : denied);
        return nullptr;
    }
}

#endif // PHOTON_HAS_OCIO

/// Yerleşik ACES 2 görünümü (bir kez kurulur).
std::shared_ptr<const ViewState> aces2State() {
    static std::shared_ptr<const ViewState> st = [] {
        std::shared_ptr<const ViewState> s;
#ifdef PHOTON_HAS_OCIO
        if (OCIO::ConstConfigRcPtr cfg = builtinConfig()) {
            std::string err;
            s = buildView(cfg, kWorking, kAces2Display, kAces2View, "", err);
        }
#endif
        if (!s) s = std::make_shared<ViewState>(); // OCIO yok: yaklaşık ACES (exact) ve LUT'suz
        return s;
    }();
    return st;
}

std::mutex g_mutex;
OcioView g_view;
std::string g_error;
std::shared_ptr<const ViewState> g_ocio; ///< null: ACES 2'ye düş
std::atomic<uint64_t> g_generation{1};
std::atomic<bool> g_viewSet{false}; ///< setOcioView hiç çağrılmadıysa ilk kullanımda varsayılan kurulur

std::shared_ptr<const ViewState> stateFor(ToneMapOperator op) {
    if (op == ToneMapOperator::Ocio) {
        if (!g_viewSet.load(std::memory_order_acquire)) setOcioView(OcioView{});
        thread_local uint64_t gen = 0;
        thread_local std::shared_ptr<const ViewState> cached;
        const uint64_t now = g_generation.load(std::memory_order_acquire);
        if (gen != now) {
            std::lock_guard<std::mutex> lock(g_mutex);
            cached = g_ocio;
            gen = now;
        }
        if (cached) return cached;
    }
    return aces2State();
}

} // namespace

bool colorManagementAvailable() {
#ifdef PHOTON_HAS_OCIO
    return true;
#else
    return false;
#endif
}

const char* builtinOcioConfig() { return kBuiltinConfig; }

bool setOcioView(const OcioView& view, std::string* error) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_viewSet.load(std::memory_order_relaxed) && view == g_view) {
            if (error) *error = g_error;
            return g_error.empty();
        }
    }
    std::string err;
    std::shared_ptr<const ViewState> st;
#ifdef PHOTON_HAS_OCIO
    std::string source;
    if (OCIO::ConstConfigRcPtr cfg = openConfig(view.config, source, err)) {
        const std::string src = workingSpaceIn(cfg);
        if (src.empty()) err = "OCIO yapılandırmasında doğrusal Rec.709 (motorun çalışma uzayı) bulunamadı: " + source;
        else st = buildView(cfg, src, view.display, view.view, view.look, err);
    }
#else
    err = "Bu derlemede OpenColorIO yok";
#endif
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_view = view;
        g_error = err;
        g_ocio = st;
        g_viewSet.store(true, std::memory_order_release);
        g_generation.fetch_add(1, std::memory_order_acq_rel);
    }
    if (error) *error = err;
    return err.empty();
}

OcioView ocioView() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_view;
}

std::string ocioViewError() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_error;
}

uint64_t ocioViewGeneration() { return g_generation.load(std::memory_order_acquire); }

OcioConfigInfo inspectOcioConfig(const std::string& config) {
    OcioConfigInfo info;
#ifdef PHOTON_HAS_OCIO
    OCIO::ConstConfigRcPtr cfg = openConfig(config, info.source, info.error);
    if (!cfg) return info;
    info.description = cfg->getDescription() ? cfg->getDescription() : "";
    info.defaultDisplay = cfg->getDefaultDisplay();
    for (int i = 0; i < cfg->getNumDisplays(); ++i) {
        const char* d = cfg->getDisplay(i);
        info.displays.emplace_back(d);
        std::vector<std::string> views;
        for (int v = 0; v < cfg->getNumViews(d); ++v) views.emplace_back(cfg->getView(d, v));
        info.views.push_back(std::move(views));
    }
    for (int i = 0; i < cfg->getNumLooks(); ++i) info.looks.emplace_back(cfg->getLookNameByIndex(i));
#else
    info.source = config;
    info.error = "Bu derlemede OpenColorIO yok";
#endif
    return info;
}

namespace color_detail {

Color3f displayViewFast(ToneMapOperator op, const Color3f& exposed) {
    const std::shared_ptr<const ViewState> st = stateFor(op);
    if (!st->lut.data.empty()) return st->lut.sample(exposed).clamp(0.0f, 1.0f);
    return toneMap(exposed, ToneMapOperator::ACES, 0.0f);
}

void displayViewExact(ToneMapOperator op, float* rgb, size_t count) {
    stateFor(op)->exact(rgb, count);
    for (size_t i = 0; i < count * 3; ++i) rgb[i] = std::isfinite(rgb[i]) ? std::clamp(rgb[i], 0.0f, 1.0f) : 0.0f;
}

} // namespace color_detail

namespace {

std::atomic<int> g_workingSpace{static_cast<int>(WorkingColorSpace::LinearRec709)};

Color3f mul3x3(const float m[9], const Color3f& c) {
    return Color3f(m[0] * c.r + m[1] * c.g + m[2] * c.b,
                   m[3] * c.r + m[4] * c.g + m[5] * c.b,
                   m[6] * c.r + m[7] * c.g + m[8] * c.b);
}

std::string lowerAscii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return s;
}

class BuiltinColorConverter final : public ColorConverter {
public:
    enum class Kind { Acescg, LinearP3, SrgbP3, Linear2020, Pq2020 };
    BuiltinColorConverter(Kind k, std::string name) : m_kind(k), m_name(std::move(name)) {}
    void apply(float* rgb, size_t count) const override {
        for (size_t i = 0; i < count; ++i) {
            Color3f c(rgb[i * 3 + 0], rgb[i * 3 + 1], rgb[i * 3 + 2]);
            switch (m_kind) {
                case Kind::Acescg:
                    c = acescgToRec709(c);
                    break;
                case Kind::LinearP3:
                    c = displayP3ToRec709(c);
                    break;
                case Kind::SrgbP3:
                    c = displayP3ToRec709(Color3f(srgbDecode(c.r), srgbDecode(c.g), srgbDecode(c.b)));
                    break;
                case Kind::Linear2020:
                    c = rec2020ToRec709(c);
                    break;
                case Kind::Pq2020:
                    // 100 nit = 1.0 sahne-doğrusal referans beyaz
                    c = rec2020ToRec709(Color3f(pqDecode(c.r), pqDecode(c.g), pqDecode(c.b)) * (1.0f / 100.0f));
                    break;
            }
            rgb[i * 3 + 0] = c.r;
            rgb[i * 3 + 1] = c.g;
            rgb[i * 3 + 2] = c.b;
        }
    }
    const std::string& name() const override { return m_name; }

private:
    Kind m_kind;
    std::string m_name;
};

} // namespace

WorkingColorSpace workingColorSpace() {
    return static_cast<WorkingColorSpace>(g_workingSpace.load(std::memory_order_acquire));
}

void setWorkingColorSpace(WorkingColorSpace space) {
    g_workingSpace.store(static_cast<int>(space), std::memory_order_release);
}

const char* workingColorSpaceName(WorkingColorSpace space) {
    return space == WorkingColorSpace::ACEScg ? "ACEScg (AP1)" : "Linear Rec.709 (sRGB)";
}

Color3f rec709ToAcescg(const Color3f& c) {
    static constexpr float m[9] = {
        0.61309740f, 0.33952315f, 0.04737945f,
        0.07019372f, 0.91635388f, 0.01345240f,
        0.02061559f, 0.10956977f, 0.86981464f,
    };
    return mul3x3(m, c);
}

Color3f acescgToRec709(const Color3f& c) {
    static constexpr float m[9] = {
         1.70505099f, -0.62179212f, -0.08325887f,
        -0.13025642f,  1.14080474f, -0.01054832f,
        -0.02400336f, -0.12896898f,  1.15297233f,
    };
    return mul3x3(m, c);
}

Color3f rec709ToDisplayP3(const Color3f& c) {
    static constexpr float m[9] = {
        0.82246197f, 0.17753803f, 0.00000000f,
        0.03319420f, 0.96680580f, 0.00000000f,
        0.01708263f, 0.07239744f, 0.91051993f,
    };
    return mul3x3(m, c);
}

Color3f displayP3ToRec709(const Color3f& c) {
    static constexpr float m[9] = {
         1.22494018f, -0.22494018f,  0.00000000f,
        -0.04205695f,  1.04205695f,  0.00000000f,
        -0.01963755f, -0.07863605f,  1.09827360f,
    };
    return mul3x3(m, c);
}

Color3f rec709ToRec2020(const Color3f& c) {
    static constexpr float m[9] = {
        0.62740390f, 0.32928304f, 0.04331307f,
        0.06909729f, 0.91954040f, 0.01136232f,
        0.01639144f, 0.08801331f, 0.89559525f,
    };
    return mul3x3(m, c);
}

Color3f rec2020ToRec709(const Color3f& c) {
    static constexpr float m[9] = {
         1.66049100f, -0.58764114f, -0.07284986f,
        -0.12455047f,  1.13289990f, -0.00834942f,
        -0.01815076f, -0.10057890f,  1.11872966f,
    };
    return mul3x3(m, c);
}

ColorSpaceKind classifyColorSpace(const std::string& name) {
    if (name.empty()) return ColorSpaceKind::Unknown;
#ifdef PHOTON_HAS_OCIO
    const OCIO::ConstConfigRcPtr cfg = builtinConfig();
    if (cfg) {
        if (const OCIO::ConstColorSpaceRcPtr cs = cfg->getColorSpace(name.c_str())) {
            if (cs->isData()) return ColorSpaceKind::Data;
            const std::string canonical = cs->getName();
            if (canonical == kWorking) return ColorSpaceKind::LinearRec709;
            if (canonical == "sRGB Encoded Rec.709 (sRGB)") return ColorSpaceKind::SrgbRec709;
            return ColorSpaceKind::Other;
        }
    }
#endif
    const std::string l = lowerAscii(name);
    if (l == "raw" || l == "data" || l == "non-color" || l == "none") return ColorSpaceKind::Data;
    if (l == "lin_rec709" || l == "lin_srgb" || l == "linear" || l == "linear rec.709 (srgb)")
        return ColorSpaceKind::LinearRec709;
    if (l == "srgb" || l == "srgb_texture" || l == "srgb_rec709" || l == "srgb - texture")
        return ColorSpaceKind::SrgbRec709;
    if (l == "acescg" || l == "lin_ap1" || l == "lin_displayp3" || l == "displayp3" ||
        l == "srgb_p3" || l == "srgb_displayp3" || l == "lin_rec2020" || l == "rec2020" ||
        l == "pq_rec2020" || l == "rec2100_pq")
        return ColorSpaceKind::Other;
    return ColorSpaceKind::Unknown;
}

#ifdef PHOTON_HAS_OCIO
namespace {
class OcioConverter final : public ColorConverter {
public:
    OcioConverter(OCIO::ConstCPUProcessorRcPtr cpu, std::string name) : m_cpu(std::move(cpu)), m_name(std::move(name)) {}
    void apply(float* rgb, size_t count) const override {
        if (count == 0) return;
        OCIO::PackedImageDesc img(rgb, static_cast<long>(count), 1, 3);
        m_cpu->apply(img);
    }
    const std::string& name() const override { return m_name; }

private:
    OCIO::ConstCPUProcessorRcPtr m_cpu;
    std::string m_name;
};
} // namespace
#endif

std::shared_ptr<const ColorConverter> colorSpaceToWorking(const std::string& name) {
    if (classifyColorSpace(name) != ColorSpaceKind::Other) return nullptr;
    static std::mutex mutex;
    static std::unordered_map<std::string, std::shared_ptr<const ColorConverter>> cache;
    std::lock_guard<std::mutex> lock(mutex);
    if (auto it = cache.find(name); it != cache.end()) return it->second;
    std::shared_ptr<const ColorConverter> conv;
#ifdef PHOTON_HAS_OCIO
    try {
        const OCIO::ConstConfigRcPtr cfg = builtinConfig();
        if (cfg) {
            if (const OCIO::ConstColorSpaceRcPtr cs = cfg->getColorSpace(name.c_str())) {
                const std::string canonical = cs->getName();
                OCIO::ConstCPUProcessorRcPtr cpu =
                    cfg->getProcessor(canonical.c_str(), kWorking)->getOptimizedCPUProcessor(OCIO::OPTIMIZATION_DEFAULT);
                conv = std::make_shared<OcioConverter>(std::move(cpu), canonical);
            }
        }
    } catch (const OCIO::Exception&) {
        conv = nullptr;
    }
#endif
    if (!conv) {
        const std::string l = lowerAscii(name);
        if (l == "acescg" || l == "lin_ap1")
            conv = std::make_shared<BuiltinColorConverter>(BuiltinColorConverter::Kind::Acescg, "ACEScg");
        else if (l == "lin_displayp3")
            conv = std::make_shared<BuiltinColorConverter>(BuiltinColorConverter::Kind::LinearP3, "Linear Display P3");
        else if (l == "displayp3" || l == "srgb_p3" || l == "srgb_displayp3")
            conv = std::make_shared<BuiltinColorConverter>(BuiltinColorConverter::Kind::SrgbP3, "Display P3");
        else if (l == "lin_rec2020" || l == "rec2020")
            conv = std::make_shared<BuiltinColorConverter>(BuiltinColorConverter::Kind::Linear2020, "Linear Rec.2020");
        else if (l == "pq_rec2020" || l == "rec2100_pq")
            conv = std::make_shared<BuiltinColorConverter>(BuiltinColorConverter::Kind::Pq2020, "Rec.2100 PQ");
    }
    cache.emplace(name, conv);
    return conv;
}

} // namespace photon
