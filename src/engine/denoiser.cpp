// denoiser.cpp — OIDN sarmalayıcısı ve OIDN yoksa kullanılan yumuşatma yedeği.
#include "engine/denoiser.h"
#include "core/profiling/profiler.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

#if defined(PHOTON_ENABLE_OIDN)
#include <OpenImageDenoise/oidn.hpp>
#endif

namespace photon {

namespace {

// OIDN yokken: 3×3 komşulukta parlaklığa ters ağırlıklı ortalama. Ateş böceği
// (firefly) denilen tek parlak pikselleri bastırır ama ayrıntıyı da bulanıklaştırır.
bool softBlurDenoise(Image& color) {
    const int w = color.width();
    const int h = color.height();
    if (w <= 0 || h <= 0) return false;

    Image src = color;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            Color3f sum(0.0f);
            float wsum = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    int nx = std::clamp(x + dx, 0, w - 1);
                    int ny = std::clamp(y + dy, 0, h - 1);
                    Color3f c = src.getPixel(nx, ny);
                    float lum = 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
                    float weight = 1.0f / (1.0f + lum * lum);
                    sum += c * weight;
                    wsum += weight;
                }
            }
            color.setPixel(x, y, sum / std::max(wsum, 1e-6f));
        }
    }
    return true;
}

} // namespace

#if defined(PHOTON_ENABLE_OIDN)
namespace {

/// OIDN'in kullanabileceği ekran kartı (yoksa -1). Modül ya da uygun sürücü yoksa OIDN kartı listelemez.
/// Yalnız CUDA: dağıtılan ve sınanan GPU modülü o.
int findGpu() {
    static const int id = [] {
        char* env = nullptr;
#ifdef _MSC_VER
        size_t len = 0;
        _dupenv_s(&env, &len, "PHOTON_OIDN_DEVICE");
        const std::string forced = env ? env : "";
        std::free(env);
#else
        env = std::getenv("PHOTON_OIDN_DEVICE");
        const std::string forced = env ? env : "";
#endif
        if (forced == "cpu") return -1;
        const int n = oidn::getNumPhysicalDevices();
        for (int i = 0; i < n; ++i)
            if (oidn::PhysicalDeviceRef(i).get<oidn::DeviceType>("type") == oidn::DeviceType::CUDA) return i;
        return -1;
    }();
    return id;
}

} // namespace

struct Denoiser::Impl {
    oidn::DeviceRef device;
    oidn::FilterRef filter;
    // Ekran kartı sistem belleğini okuyamaz: görüntüler cihaz belleğine kopyalanır. Tamponlar ve
    // süzgeç (ağ kurulumu pahalıdır) aynı boyut ve ayarlar sürdükçe saklanır.
    oidn::BufferRef color, albedo, normal, output;
    int w = 0, h = 0;
    bool hasAlbedo = false, hasNormal = false;
    Quality quality = Quality::High;
    bool ok = false;
    bool gpu = false;

    explicit Impl(Backend backend) {
        if (backend == Backend::Auto && findGpu() >= 0 && open(true)) return;
        open(false);
    }

    bool open(bool onGpu) {
        release();
        try {
            device = onGpu ? oidn::PhysicalDeviceRef(findGpu()).newDevice() : oidn::newDevice(oidn::DeviceType::CPU);
            device.commit();
            ok = checkError("device");
        } catch (const std::exception& e) {
            std::cerr << "OIDN init failed: " << e.what() << std::endl;
            ok = false;
        }
        gpu = ok && onGpu;
        return ok;
    }

    void release() {
        filter = oidn::FilterRef();
        color = albedo = normal = output = oidn::BufferRef();
        w = h = 0;
    }

    bool checkError(const char* what) {
        const char* msg = nullptr;
        if (device.getError(msg) == oidn::Error::None) return true;
        std::cerr << "OIDN " << what << " error (" << (gpu ? "GPU" : "CPU") << "): " << (msg ? msg : "?") << std::endl;
        return false;
    }

    static void setQuality(oidn::FilterRef& f, Quality q) {
        switch (q) {
            case Quality::Fast: f.set("quality", oidn::Quality::Fast); break;
            case Quality::Balanced: f.set("quality", oidn::Quality::Balanced); break;
            case Quality::High: f.set("quality", oidn::Quality::High); break;
        }
    }

    /// CPU: OIDN, Image'ın sıkı paketlenmiş float RGB belleğini doğrudan okur. Çıktı ayrı tampondadır
    /// ki hata durumunda girdi bozulmasın.
    bool runCpu(Image& img, const Image* alb, const Image* nrm, Quality q) {
        const auto iw = static_cast<size_t>(img.width()), ih = static_cast<size_t>(img.height());
        std::vector<float> outBuf(iw * ih * 3);
        oidn::FilterRef f = device.newFilter("RT");
        f.setImage("color", img.data(), oidn::Format::Float3, iw, ih);
        f.setImage("output", outBuf.data(), oidn::Format::Float3, iw, ih);
        if (alb) f.setImage("albedo", const_cast<float*>(alb->data()), oidn::Format::Float3, iw, ih);
        if (nrm) f.setImage("normal", const_cast<float*>(nrm->data()), oidn::Format::Float3, iw, ih);
        f.set("hdr", true);
        setQuality(f, q);
        f.commit();
        f.execute();
        if (!checkError("filter")) return false;
        std::copy(outBuf.begin(), outBuf.end(), img.data());
        return true;
    }

    bool runGpu(Image& img, const Image* alb, const Image* nrm, Quality q) {
        const auto iw = static_cast<size_t>(img.width()), ih = static_cast<size_t>(img.height());
        const size_t bytes = iw * ih * 3 * sizeof(float);
        if (w != img.width() || h != img.height() || hasAlbedo != (alb != nullptr) || hasNormal != (nrm != nullptr)) {
            release();
            auto make = [&] { return device.newBuffer(bytes, oidn::Storage::Device); };
            color = make();
            output = make();
            if (alb) albedo = make();
            if (nrm) normal = make();
            if (!checkError("buffer")) return false;
            filter = device.newFilter("RT");
            filter.setImage("color", color, oidn::Format::Float3, iw, ih);
            filter.setImage("output", output, oidn::Format::Float3, iw, ih);
            if (alb) filter.setImage("albedo", albedo, oidn::Format::Float3, iw, ih);
            if (nrm) filter.setImage("normal", normal, oidn::Format::Float3, iw, ih);
            filter.set("hdr", true);
            setQuality(filter, q);
            filter.commit();
            if (!checkError("filter")) return false;
            w = img.width();
            h = img.height();
            hasAlbedo = alb != nullptr;
            hasNormal = nrm != nullptr;
            quality = q;
        } else if (quality != q) {
            setQuality(filter, q);
            filter.commit();
            quality = q;
        }
        color.writeAsync(0, bytes, img.data());
        if (alb) albedo.writeAsync(0, bytes, alb->data());
        if (nrm) normal.writeAsync(0, bytes, nrm->data());
        filter.executeAsync();
        device.sync();
        if (!checkError("filter")) return false; // girdi henüz bozulmadı: CPU'da yinelenebilir
        output.read(0, bytes, img.data());
        return checkError("read");
    }

    bool run(Image& img, const Image* alb, const Image* nrm, Quality q) {
        if (gpu) {
            try {
                if (runGpu(img, alb, nrm, q)) return true;
            } catch (const std::exception& e) {
                std::cerr << "OIDN exception (GPU): " << e.what() << std::endl;
            }
            std::cerr << "OIDN: ekran kartında çalışmadı, CPU kullanılıyor" << std::endl;
            if (!open(false)) return false;
        }
        return runCpu(img, alb, nrm, q);
    }
};
#else
struct Denoiser::Impl {
    explicit Impl(Backend) {}
};
#endif

Denoiser::Denoiser(Backend backend) : m_impl(std::make_unique<Impl>(backend)) {}
Denoiser::~Denoiser() = default;

bool Denoiser::onGpu() const {
#if defined(PHOTON_ENABLE_OIDN)
    return m_impl->gpu;
#else
    return false;
#endif
}

const std::string& denoiseDeviceName() {
    static const std::string name = [] {
#if defined(PHOTON_ENABLE_OIDN)
        const int id = findGpu();
        return id >= 0 ? oidn::PhysicalDeviceRef(id).get<std::string>("name") : std::string("CPU");
#else
        return std::string();
#endif
    }();
    return name;
}

bool Denoiser::run(Image& color, const Image* albedo, const Image* normal, Quality quality) {
    PHOTON_PROFILE_SCOPE("Denoiser::run");
    std::lock_guard<std::mutex> lock(m_mutex);
#if !defined(PHOTON_ENABLE_OIDN)
    (void)albedo;
    (void)normal;
    (void)quality;
    softBlurDenoise(color);
    return false;
#else
    const int w = color.width();
    const int h = color.height();
    if (w <= 0 || h <= 0) return false;
    const bool hasAlbedo = albedo && albedo->width() == w && albedo->height() == h;
    // OIDN normal kanalını yalnız albedo ile birlikte kabul eder.
    const bool hasNormal = hasAlbedo && normal && normal->width() == w && normal->height() == h;
    try {
        if (m_impl->ok && m_impl->run(color, hasAlbedo ? albedo : nullptr, hasNormal ? normal : nullptr, quality))
            return true;
    } catch (const std::exception& e) {
        std::cerr << "OIDN exception: " << e.what() << std::endl;
    }
    softBlurDenoise(color);
    return false;
#endif
}

namespace {
Denoiser& sharedDenoiser() {
    static Denoiser d;
    return d;
}
} // namespace

bool denoiseImage(Image& color, const Image* albedo, const Image* normal) {
    if (!denoiseAvailable()) return softBlurDenoise(color);
    return sharedDenoiser().run(color, albedo, normal, Denoiser::Quality::High);
}

Image denoiseCopy(const Image& color) {
    Image out = color;
    denoiseImage(out);
    return out;
}

bool denoiseAvailable() {
#if defined(PHOTON_ENABLE_OIDN)
    return true;
#else
    return false;
#endif
}

} // namespace photon
