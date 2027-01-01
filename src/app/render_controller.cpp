// render_controller.cpp — Viewport render thread'inin döngüsü ve yayınlama mantığı.
#include "app/render_controller.h"
#include <cstring>
#include "camera/crop_camera.h"
#include "camera/perspective_camera.h"
#include "camera/thin_lens_camera.h"
#include "camera/orthographic_camera.h"
#include "core/color/transfer.h"
#include "core/threading/parallel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace photon {

namespace {

constexpr auto kSettleTime = std::chrono::milliseconds(220);  // hareketsizlik → tam çözünürlük
constexpr double kInteractiveBudgetMs = 28.0;                 // etkileşimli pass hedefi (~35 fps)
constexpr auto kPrepareGrace = std::chrono::milliseconds(1200); // GPU bu kadarda hazır olursa CPU'ya hiç geçilmez

bool isPowerOfTwo(int v) { return v > 0 && (v & (v - 1)) == 0; }

/// Bu istek bir ekran kartına mı gider? ("auto", kart yoksa işlemcidir.)
bool isGpuRequest(const std::string& id) {
    if (id.empty() || id == "auto") return autoDeviceInfo().kind != DeviceKind::Cpu;
    return id != "cpu";
}

/// Hangi cihaz, hangi hazırlıkla: GPU kipi değişince başka çekirdekler gerekir.
std::string deviceKey(const std::string& id, const RenderSettings& rs) {
    return isGpuRequest(id) ? id + "#" + std::to_string(static_cast<int>(rs.gpuMode)) : std::string("cpu");
}

} // namespace

std::unique_ptr<Camera> makeCamera(const CameraParams& p, float aspect) {
    const Vec3f up(0, 1, 0);
    if (p.orthographic)
        return std::make_unique<OrthographicCamera>(p.eye, p.target, up, p.orthoHeight, aspect);
    if (p.apertureRadius > 0.0f) {
        auto cam = std::make_unique<ThinLensCamera>(p.eye, p.target, up, p.fovDeg, aspect, p.apertureRadius,
                                                    std::max(1e-3f, p.focusDistance));
        cam->setApertureShape(p.apertureBlades, p.bladeRotationDeg);
        cam->setShift(p.shiftX, p.shiftY);
        return cam;
    }
    auto cam = std::make_unique<PerspectiveCamera>(p.eye, p.target, up, p.fovDeg, aspect);
    cam->setShift(p.shiftX, p.shiftY);
    return cam;
}

RenderController::RenderController() = default;

RenderController::~RenderController() {
    stop();
}

void RenderController::start() {
    if (m_thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = false;
    }
    m_thread = std::thread([this] { threadMain(); });
}

void RenderController::stop() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
        m_cancel = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void RenderController::restart(bool interactive) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_dirty = true;
        if (interactive) m_lastInteraction = Clock::now();
        // Kısa (etkileşimli) bir pass yarıda kesilmez: bitsin, ekrana gelsin, sonra
        // en son kamerayla yeniden başlansın. Aksi hâlde sürekli sürüklemede hiçbir
        // kare tamamlanamazdı. Uzun tam çözünürlüklü pass hemen iptal edilir.
        if (!m_passInteractive.load()) m_cancel = true;
    }
    m_cv.notify_all();
}

void RenderController::setScene(std::shared_ptr<const Scene> scene, bool interactive, SceneUpdateKind kind) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        const bool samePtr = (scene.get() == m_scene.get());
        m_scene = std::move(scene);
        const SceneUpdateKind cur = static_cast<SceneUpdateKind>(m_pendingUpdateKind.load());
        const SceneUpdateKind next = (!samePtr || kind == SceneUpdateKind::Full || cur == SceneUpdateKind::Full ||
                                      (cur != kind && m_uploadedVersion != m_sceneVersion.load()))
                                         ? SceneUpdateKind::Full
                                         : kind;
        m_pendingUpdateKind.store(static_cast<uint32_t>(next));
        ++m_sceneVersion;
    }
    restart(interactive);
}

void RenderController::setDevice(const std::string& id) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (id == m_deviceId) return;
        m_deviceId = id;
    }
    restart(false);
}

void RenderController::setCamera(const CameraParams& cam, bool interactive) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (cam == m_camera) return;
        m_camera = cam;
    }
    restart(interactive);
}

void RenderController::setSettings(const RenderSettings& rs) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        changed = rs.maxBounces != m_settings.maxBounces || rs.aoStrength != m_settings.aoStrength ||
                  rs.shadowQuality != m_settings.shadowQuality ||
                  rs.adaptiveSampling != m_settings.adaptiveSampling ||
                  rs.noiseThreshold != m_settings.noiseThreshold || rs.clampIndirect != m_settings.clampIndirect ||
                  rs.motionBlur != m_settings.motionBlur || rs.shutterAngle != m_settings.shutterAngle ||
                  rs.pathGuiding != m_settings.pathGuiding || rs.enableMnee != m_settings.enableMnee ||
                  rs.caustics != m_settings.caustics ||
                  rs.spectralMode != m_settings.spectralMode || rs.gpuMode != m_settings.gpuMode ||
                  rs.samplingPattern != m_settings.samplingPattern ||
                  !(rs.filter == m_settings.filter);
        m_settings = rs;
    }
    if (changed) restart(true);
}

void RenderController::setDisplay(ToneMapOperator tmo, float exposureEV) {
    // OCIO görünümü (yapılandırma, ekran, görünüm, look) değişince de ekran görüntüsü yenilenir.
    const uint64_t gen = tmo == ToneMapOperator::Ocio ? ocioViewGeneration() : 0;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (tmo == m_tmo && exposureEV == m_exposure && gen == m_ocioGeneration) return;
        m_tmo = tmo;
        m_exposure = exposureEV;
        m_ocioGeneration = gen;
        m_retonemap = true;
    }
    m_cv.notify_all();
}

void RenderController::setImager(const ImagerSettings& imager) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (std::memcmp(&imager, &m_imager, sizeof(ImagerSettings)) == 0) return;
        m_imager = imager;
        m_retonemap = true;
    }
    m_cv.notify_all();
}

void RenderController::setLightMix(bool enabled, const std::vector<Color3f>& gains) {
    bool toggled = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        toggled = enabled != m_lightMix;
        m_lightMix = enabled;
        const bool same = gains.size() == m_mixGains.size() &&
                          std::equal(gains.begin(), gains.end(), m_mixGains.begin(), [](const Color3f& a, const Color3f& b) {
                              return a.r == b.r && a.g == b.g && a.b == b.b;
                          });
        if (!same) {
            m_mixGains = gains;
            m_remix = m_remixFinal = enabled;
            m_lastRemix = Clock::now();
        }
        if (same && !toggled) return;
    }
    if (toggled) restart(false);
    else m_cv.notify_all();
}

void RenderController::setViewport(int width, int height, float resolutionScale) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (width == m_vpW && height == m_vpH && resolutionScale == m_resScale) return;
        m_vpW = width;
        m_vpH = height;
        m_resScale = resolutionScale;
    }
    restart(true);
}

void RenderController::setDenoise(bool enabled) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (enabled == m_denoise) return;
        m_denoise = enabled;
    }
    restart(false);
}

void RenderController::setTargetSpp(int spp) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_targetSpp = std::max(0, spp);
    }
    m_cv.notify_all();
}

void RenderController::setPaused(bool paused) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (paused == m_paused) return;
        m_paused = paused;
        if (paused) m_cancel = true;
        else m_dirty = true; // yarım kalan pass'in filmi atılır
    }
    m_cv.notify_all();
}

void RenderController::setTransparentPreview(bool transparent) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (transparent == m_transparent) return;
        m_transparent = transparent;
        m_retonemap = true;
    }
    m_cv.notify_all();
}

void RenderController::setGpuTonemap(bool enabled) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (enabled == m_gpuTonemap) return;
        m_gpuTonemap = enabled;
        m_retonemap = true;
    }
    m_cv.notify_all();
}

void RenderController::setRegion(const RenderRegion& region) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (region == m_region || (!region.on && !m_region.on)) return;
        m_region = region;
        m_regionDirty = true;
        m_cancel = true;
    }
    m_cv.notify_all();
}

void RenderController::setInspect(bool histogram, bool clipping) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (histogram == m_histogram && clipping == m_clipping) return;
        m_histogram = histogram;
        m_clipping = clipping;
        m_retonemap = true;
    }
    m_cv.notify_all();
}

std::shared_ptr<const Image> RenderController::compose(Image&& region, const Image* base) const {
    if (m_regionRect.empty() || !base) return std::make_shared<const Image>(std::move(region));
    auto full = std::make_shared<Image>(*base);
    pasteImage(*full, region, m_regionRect.x, m_regionRect.y);
    return full;
}

std::unique_lock<std::mutex> RenderController::lockScene(SceneUpdateKind kind) {
    if (!m_passInteractive.load()) m_cancel = true;
    std::unique_lock<std::mutex> lock(m_sceneMutex);
    const uint64_t ver = m_sceneVersion.load();
    if (m_uploadedVersion == ver) {
        m_pendingUpdateKind.store(static_cast<uint32_t>(kind));
    } else {
        const SceneUpdateKind cur = static_cast<SceneUpdateKind>(m_pendingUpdateKind.load());
        if (cur != kind) m_pendingUpdateKind.store(static_cast<uint32_t>(SceneUpdateKind::Full));
    }
    ++m_sceneVersion; // yerinde düzenleme: cihazdaki kopya (GPU) artımlı yenilenebilir
    return lock;
}

bool RenderController::fetchFrame(DisplayFrame& out) {
    std::lock_guard<std::mutex> lk(m_frameMutex);
    if (!m_frameNew) return false;
    out = std::move(m_frame);
    m_frame = DisplayFrame{};
    m_frameNew = false;
    return true;
}

ViewportStats RenderController::stats() const {
    std::lock_guard<std::mutex> lk(m_frameMutex);
    ViewportStats st = m_stats;
    if (st.devicePreparing) st.devicePreparingSeconds = std::chrono::duration<double>(Clock::now() - m_prepareStart).count();
    return st;
}

void RenderController::lastImages(std::shared_ptr<const Image>& hdr, std::shared_ptr<const Image>& alpha) const {
    std::lock_guard<std::mutex> lk(m_frameMutex);
    hdr = m_lastHdr;
    alpha = m_lastAlpha;
}

// HDR → ekran: pozlama, ton eğrisi, sRGB kodlama, titreşimli (dither) 8 bit.
// GPU ton eşleme etkinse ve analitik bir eğri seçiliyse doğrusal RGBA32F tamponu doğrudan GPU
// gölgelendiricisine gönderilir (F3.5); OCIO veya yazılımsal yedekte satırlar CPU'da paralel işlenir.
void RenderController::publish(const Image& hdrIn, const Image* alpha, bool denoised) {
    ToneMapOperator tmo;
    float exposure;
    bool transparent;
    bool gpuTonemap;
    bool histogram, clipping;
    ImagerSettings imager;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        tmo = m_tmo;
        exposure = m_exposure;
        transparent = m_transparent;
        gpuTonemap = m_gpuTonemap;
        histogram = m_histogram;
        clipping = m_clipping;
        imager = m_imager;
    }
    // Görüntüleyici HDR'nin kopyasına uygulanır (ham görüntü birikim ve dışa aktarım için kalır).
    Image imaged;
    const bool useImager = !imager.isIdentity();
    if (useImager) {
        imaged = hdrIn;
        applyImager(imaged, imager, exposure);
    }
    const Image& hdr = useImager ? imaged : hdrIn;
    DisplayFrame frame;
    frame.width = hdr.width();
    frame.height = hdr.height();
    frame.hasAlpha = transparent && alpha;
    frame.tmo = tmo;
    frame.exposure = exposure;
    frame.showClipping = clipping;
    if (histogram)
        frame.histogram = std::make_shared<const ImageHistogram>(computeHistogram(hdr, frame.hasAlpha ? alpha : nullptr, tmo, exposure));
    if (gpuTonemap && !isOcioToneMap(tmo)) {
        frame.hdrRgba.resize(static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height) * 4);
        parallelFor2D(frame.width, frame.height, [&](int x0, int x1, int y0, int y1) {
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    Color3f c = hdr.getPixel(x, y);
                    float a = 1.0f;
                    if (frame.hasAlpha) {
                        a = std::clamp(alpha->getPixel(x, y).r, 0.0f, 1.0f);
                        c = a > 1e-4f ? c / a : Color3f::black();
                    }
                    const size_t i =
                        (static_cast<size_t>(y) * static_cast<size_t>(frame.width) + static_cast<size_t>(x)) * 4;
                    frame.hdrRgba[i + 0] = c.r;
                    frame.hdrRgba[i + 1] = c.g;
                    frame.hdrRgba[i + 2] = c.b;
                    frame.hdrRgba[i + 3] = a;
                }
            }
        }, 64);
    } else {
        frame.rgba.resize(static_cast<size_t>(frame.width) * static_cast<size_t>(frame.height) * 4);
        parallelFor2D(frame.width, frame.height, [&](int x0, int x1, int y0, int y1) {
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    Color3f c = hdr.getPixel(x, y);
                    float a = 1.0f;
                    if (frame.hasAlpha) {
                        a = std::clamp(alpha->getPixel(x, y).r, 0.0f, 1.0f);
                        c = a > 1e-4f ? c / a : Color3f::black();  // önceden çarpılmış → düz alfa
                    }
                    Color3f d = toneMap(c, tmo, exposure);
                    if (clipping && a > 0.0f) {
                        const float peak = std::max({d.r, d.g, d.b});
                        if (peak >= kClipHigh) d = Color3f(1.0f, 0.1f, 0.1f);
                        else if (peak <= kClipLow) d = Color3f(0.15f, 0.35f, 1.0f);
                    }
                    const size_t i =
                        (static_cast<size_t>(y) * static_cast<size_t>(frame.width) + static_cast<size_t>(x)) * 4;
                    frame.rgba[i + 0] = quantizeUnorm8(d.r, tpdfDither(x, y, 0));
                    frame.rgba[i + 1] = quantizeUnorm8(d.g, tpdfDither(x, y, 1));
                    frame.rgba[i + 2] = quantizeUnorm8(d.b, tpdfDither(x, y, 2));
                    frame.rgba[i + 3] = quantizeUnorm8(a);
                }
            }
        }, 64);
    }

    std::lock_guard<std::mutex> lk(m_frameMutex);
    m_frame = std::move(frame);
    m_frameNew = true;
    m_stats.denoised = denoised;
}

bool RenderController::PendingDevice::wait(std::chrono::milliseconds budget) {
    std::unique_lock<std::mutex> lk(mutex);
    return cv.wait_for(lk, budget, [this] { return done; });
}

void RenderController::beginPrepare(const std::string& id, const RenderSettings& rs) {
    if (m_pending) return; // sürücüdeki derleme yarıda kesilemez: önce o bitsin
    m_pending = std::make_unique<PendingDevice>();
    PendingDevice* p = m_pending.get();
    p->key = deviceKey(id, rs);
    p->start = Clock::now();
    p->thread = std::thread([p, id, rs] {
        std::string err;
        std::unique_ptr<RenderDevice> dev;
        try {
            dev = createDevice(id, &err);
            if (dev) dev->prepare(rs);
        } catch (const std::exception& e) {
            dev.reset();
            err = e.what();
        }
        std::lock_guard<std::mutex> lk(p->mutex);
        p->device = std::move(dev);
        p->error = std::move(err);
        p->done = true;
        p->cv.notify_all();
    });
}

void RenderController::threadMain() {
    // Kullanıcı ilk sahneyi açana kadar ekran kartı hazır olsun.
    {
        std::unique_lock<std::mutex> lk(m_mutex);
        const std::string id = m_deviceId;
        const RenderSettings rs = m_settings;
        lk.unlock();
        if (isGpuRequest(id)) beginPrepare(id, rs);
    }

    std::shared_ptr<const Image> displayHdr;
    std::shared_ptr<const Image> displayAlpha;
    bool displayDenoised = false;
    bool displayFresh = false; // displayHdr şu anki sahne, kamera ve ayarlara ait

    while (true) {
        std::unique_lock<std::mutex> lk(m_mutex);
        auto workPending = [&] {
            if (m_quit || m_retonemap || m_remix) return true;
            if (m_paused || !m_scene || m_vpW <= 0 || m_vpH <= 0) return false;
            if (m_dirty || m_regionDirty) return true;
            if (m_awaitingGpu && m_pending && m_pending->wait(std::chrono::milliseconds(0))) return true;
            if (m_interactive) return true; // tam çözünürlüğe geçişi kontrol et / devam et
            return !m_converged && (m_targetSpp == 0 || m_spp < m_targetSpp);
        };
        m_cv.wait_for(lk, std::chrono::milliseconds(60), workPending);
        if (m_quit) break;

        if (m_retonemap) {
            m_retonemap = false;
            if (displayHdr && !m_dirty) {
                lk.unlock();
                publish(*displayHdr, displayAlpha.get(), displayDenoised);
                continue;
            }
        }
        const auto now = Clock::now();
        // Işık karışımı: kazanç değişince eldeki örnekler yeniden toplanır, render sürer. Sürüklerken hızlı
        // gürültü giderme, durunca bir kez tam kalite.
        const bool remixSettled = m_remixFinal && !m_remix && now - m_lastRemix > kSettleTime;
        if (m_remix || remixSettled) {
            m_remix = false;
            if (remixSettled) m_remixFinal = false;
            if (displayHdr && !m_dirty && !m_needBegin && !m_basePass && m_session && m_spp > 0) {
                m_session->setGroupGains(m_mixGains);
                const bool wantDenoise = m_denoise && denoiseAvailable();
                lk.unlock();
                const auto q = remixSettled ? Denoiser::Quality::High : Denoiser::Quality::Fast;
                displayHdr = compose(wantDenoise ? m_session->resolveDenoised(m_denoiser, q) : m_session->resolve(), m_base.get());
                displayDenoised = wantDenoise;
                {
                    std::lock_guard<std::mutex> flk(m_frameMutex);
                    m_lastHdr = displayHdr;
                }
                publish(*displayHdr, displayAlpha.get(), displayDenoised);
                continue;
            }
        }
        if (!workPending()) continue;

        // Beklenen ekran kartı hazır: görüntü onunla baştan birikir.
        if (m_awaitingGpu && m_pending && m_pending->wait(std::chrono::milliseconds(0))) m_dirty = true;

        // Etkileşim bitti mi? Düşük çözünürlükteyken yeterince beklendiyse tam çözünürlüğe geç.
        if (m_interactive && now - m_lastInteraction > kSettleTime) m_dirty = true;

        if (m_regionDirty) {
            m_regionDirty = false;
            const PixelRect rect = regionPixels(m_region, m_beginW, m_beginH);
            const bool keep = !m_dirty && !m_interactive && !rect.empty() && displayFresh && displayHdr && displayAlpha &&
                              displayHdr->width() == m_beginW && displayHdr->height() == m_beginH;
            if (keep) {
                m_cancel = false;
                m_base = displayHdr;
                m_baseAlpha = displayAlpha;
                m_regionRect = rect;
                m_basePass = false;
                m_needBegin = true;
                m_spp = 0;
                m_converged = false;
                m_startTime = now;
            } else {
                m_dirty = true;
            }
        }

        if (m_dirty) {
            m_dirty = false;
            m_cancel = false;
            displayFresh = false;
            m_interactive = now - m_lastInteraction < kSettleTime;
            const int div = m_interactive ? std::max(1, m_ladder) : 1;
            m_beginW = std::max(16, static_cast<int>(static_cast<float>(m_vpW) * m_resScale) / div);
            m_beginH = std::max(16, static_cast<int>(static_cast<float>(m_vpH) * m_resScale) / div);
            m_regionRect = m_interactive ? PixelRect{} : regionPixels(m_region, m_beginW, m_beginH);
            m_basePass = !m_regionRect.empty();
            m_needBegin = true;
            m_spp = 0;
            m_converged = false;
            m_startTime = now;
            displayDenoised = false;
        } else if (!m_interactive && (m_converged || (m_targetSpp > 0 && m_spp >= m_targetSpp))) {
            continue;
        }

        std::shared_ptr<const Scene> scene = m_scene;
        const CameraParams camParams = m_camera;
        RenderSettings rs = m_settings;
        const bool wantDenoise = m_denoise && denoiseAvailable();
        const int target = m_targetSpp;
        const bool interactive = m_interactive;
        const std::string deviceId = m_deviceId;
        const bool lightMix = m_lightMix;
        m_passInteractive = interactive;
        lk.unlock();

        // Cihaz: istek değiştiyse yeniden aç; açılamazsa CPU'ya düş (viewport hiç boş kalmasın).
        // Sahnenin desteklenmeyen bir özelliği varsa (GPU'da hacim) istek CPU'ya çevrilir.
        std::string deviceNote;
        const std::string wantId = deviceForScene(deviceId, scene.get(), &deviceNote);
        const std::string wantKey = deviceKey(wantId, rs);
        std::unique_ptr<RenderDevice> dev; // geçilecek cihaz (yoksa eldekiyle sürer)
        std::string openedKey = wantKey;
        bool awaiting = false;
        if (!m_device || wantKey != m_activeDeviceKey) {
            if (!isGpuRequest(wantId)) {
                std::string err;
                dev = createDevice(wantId, &err);
                if (!dev) deviceNote = err;
            } else {
                // Başka bir istek için hazırlanan cihaz bittiyse yer açılır (hazırlığı sürücüde saklı kalır).
                if (m_pending && m_pending->key != wantKey && m_pending->wait(std::chrono::milliseconds(0)))
                    m_pending.reset();
                beginPrepare(wantId, rs);
                const bool mine = m_pending->key == wantKey;
                if (mine && m_pending->wait(m_awaitingGpu ? std::chrono::milliseconds(0) : kPrepareGrace)) {
                    dev = std::move(m_pending->device);
                    if (!dev) deviceNote = m_pending->error;
                    m_pending.reset();
                } else {
                    awaiting = true;
                    openedKey = "cpu"; // wantKey'den farklı kaldığı için her turda yeniden bakılır
                }
            }
            if (!dev && !(awaiting && m_device && m_activeDeviceKey == "cpu")) dev = createDevice("cpu");
        }
        m_awaitingGpu = awaiting;
        {
            std::lock_guard<std::mutex> flk(m_frameMutex);
            m_stats.devicePreparing = awaiting;
            if (awaiting) m_prepareStart = m_pending->start;
        }
        if (dev) {
            m_session.reset(); // oturum eski cihaza başvurur: önce o bırakılır
            m_device = std::move(dev);
            m_activeDeviceKey = openedKey;
            m_session = std::make_unique<RenderSession>(*m_device);
            m_uploadedScene = nullptr;
            m_needBegin = true;
            std::lock_guard<std::mutex> flk(m_frameMutex);
            m_stats.device = m_device->info().name;
            m_stats.deviceKind = deviceKindName(m_device->info().kind);
            m_stats.deviceMemoryBytes = m_device->info().memoryBytes;
            m_stats.hardwareRayTracing = m_device->info().hardwareRayTracing;
            m_stats.deviceNote = deviceNote;
        }

        const int prevSpp = m_needBegin ? 0 : m_spp;
        const auto passStart = Clock::now();
        bool ok = false;
        try {
            std::lock_guard<std::mutex> sceneLock(m_sceneMutex);
            // Sahne yalnız değiştiğinde yüklenir; aynı sahnede malzeme/ışık/dönüşüm değiştiyse artımlı!
            const uint64_t version = m_sceneVersion.load();
            if (m_uploadedScene != scene.get() || m_uploadedVersion != version) {
                const SceneUpdateKind pendingKind = static_cast<SceneUpdateKind>(m_pendingUpdateKind.load());
                if (m_uploadedScene == scene.get() && pendingKind != SceneUpdateKind::Full) {
                    m_device->updateScene(scene, pendingKind);
                } else {
                    m_device->setScene(scene);
                }
                m_uploadedScene = scene.get();
                m_uploadedVersion = version;
                m_pendingUpdateKind.store(static_cast<uint32_t>(SceneUpdateKind::Full));
            }
            if (m_needBegin) {
                const float aspect = static_cast<float>(m_beginW) / static_cast<float>(std::max(1, m_beginH));
                std::shared_ptr<const Camera> camera = makeCamera(camParams, aspect);
                rs.width = m_beginW;
                rs.height = m_beginH;
                const bool fast = m_device->info().kind != DeviceKind::Cpu;
                if (m_basePass) {
                    // Ekran kartı tam boyu birkaç on milisaniyede çizer; işlemcide yarım boy tek örnek yeter.
                    rs.width = std::max(16, fast ? m_beginW : m_beginW / 2);
                    rs.height = std::max(16, fast ? m_beginH : m_beginH / 2);
                } else if (!m_regionRect.empty()) {
                    camera = std::make_shared<CropCamera>(camera, m_regionRect, m_beginW, m_beginH);
                    rs.width = m_regionRect.w;
                    rs.height = m_regionRect.h;
                }
                SessionConfig sc;
                sc.mode = RenderMode::Interactive;
                sc.targetSpp = !m_basePass ? target : fast ? 4 : 1;
                sc.aovs = true; // gürültü giderme kılavuzları ve şeffaf önizleme
                sc.lightGroups = lightMix;
                m_session->begin(camera, rs, sc);
                m_needBegin = false;
            } else if (!m_basePass) {
                m_session->setTargetSpp(target);
            }
            ok = m_session->advance(&m_cancel);
            while (m_basePass && ok && !m_session->finished()) ok = m_session->advance(&m_cancel);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "Viewport render hatası: %s\n", e.what());
            std::lock_guard<std::mutex> relk(m_mutex);
            m_dirty = false;
            m_passInteractive = false;
            m_spp = m_targetSpp > 0 ? m_targetSpp : m_spp;
            continue;
        }
        m_passInteractive = false;
        const double passMs = std::chrono::duration<double, std::milli>(Clock::now() - passStart).count();
        if (!ok) {
            if (m_session->finished()) m_converged = m_session->converged();
            continue;
        }

        if (m_basePass) {
            // Bölge dışında kalacak taslak hazır: tam kareye büyütülür, birikim bölgede başlar.
            {
                std::lock_guard<std::mutex> relk(m_mutex);
                m_session->setGroupGains(m_lightMix ? m_mixGains : std::vector<Color3f>{});
            }
            m_base = std::make_shared<Image>(resizeImage(wantDenoise ? m_session->resolveDenoised(m_denoiser, Denoiser::Quality::Fast)
                                                                     : m_session->resolve(), m_beginW, m_beginH));
            m_baseAlpha = std::make_shared<Image>(resizeImage(m_session->resolveAlpha(), m_beginW, m_beginH));
            displayHdr = m_base;
            displayAlpha = m_baseAlpha;
            displayDenoised = wantDenoise;
            {
                std::lock_guard<std::mutex> flk(m_frameMutex);
                m_lastHdr = m_base;
                m_lastAlpha = m_baseAlpha;
            }
            publish(*m_base, m_baseAlpha.get(), wantDenoise);
            displayFresh = true;
            m_basePass = false;
            m_needBegin = true;
            continue;
        }

        m_spp = m_session->samples();
        m_converged = m_session->converged();
        if (interactive) {
            if (passMs > kInteractiveBudgetMs * 1.4 && m_ladder < 8) ++m_ladder;
            else if (passMs < kInteractiveBudgetMs * 0.35 && m_ladder > 2) --m_ladder;
        }

        const bool reached = (target > 0 && m_spp >= target) || m_converged;
        const bool denoiseNow = wantDenoise && (interactive || isPowerOfTwo(m_spp) || reached);
        const bool publishNow = !wantDenoise || denoiseNow;

        if (publishNow) {
            const auto q = interactive ? Denoiser::Quality::Fast
                         : reached ? Denoiser::Quality::High : Denoiser::Quality::Balanced;
            {
                // Pass sürerken değişen kazançlar da bu kareye girsin.
                std::lock_guard<std::mutex> relk(m_mutex);
                m_session->setGroupGains(m_lightMix ? m_mixGains : std::vector<Color3f>{});
                m_remix = false;
            }
            auto hdr = compose(denoiseNow ? m_session->resolveDenoised(m_denoiser, q) : m_session->resolve(), m_base.get());
            auto alpha = compose(m_session->resolveAlpha(), m_baseAlpha.get());
            displayHdr = hdr;
            displayAlpha = alpha;
            displayDenoised = denoiseNow;
            displayFresh = true;
            {
                std::lock_guard<std::mutex> flk(m_frameMutex);
                m_lastHdr = hdr;
                m_lastAlpha = alpha;
            }
            publish(*hdr, alpha.get(), denoiseNow);
        }

        const int batchSpp = std::max(1, m_spp - prevSpp);
        const double totalSamples = static_cast<double>(m_session->width()) *
                                    static_cast<double>(m_session->height()) * static_cast<double>(batchSpp);
        const double msps = passMs > 0.01 ? (totalSamples / (passMs * 1000.0)) : 0.0;

        std::string modeLabel;
        if (m_device && m_device->info().kind == DeviceKind::Vulkan) {
            const bool rt = m_device->info().hardwareRayTracing;
            if (rs.gpuMode == GpuMode::Wavefront || rs.gpuMode == GpuMode::Auto) modeLabel = rt ? "RT" : "WF";
            else if (rs.gpuMode == GpuMode::Megakernel) modeLabel = "Compute";
            else if (rt) modeLabel = "RT";
            else modeLabel = "Compute";
        }

        std::lock_guard<std::mutex> flk(m_frameMutex);
        m_stats.spp = m_spp;
        m_stats.targetSpp = target;
        m_stats.width = m_session->width();
        m_stats.height = m_session->height();
        m_stats.seconds = std::chrono::duration<double>(Clock::now() - m_startTime).count();
        m_stats.passMs = passMs;
        m_stats.msamplesPerSec = m_stats.msamplesPerSec > 0.0 ? (0.65 * m_stats.msamplesPerSec + 0.35 * msps) : msps;
        m_stats.deviceMemoryBytes = m_device ? m_device->info().memoryBytes : 0;
        m_stats.hardwareRayTracing = m_device ? m_device->info().hardwareRayTracing : false;
        m_stats.pathGuiding = rs.pathGuiding;
        m_stats.motionBlur = rs.motionBlur;
        m_stats.gpuModeLabel = modeLabel;
        m_stats.interactive = interactive;
        m_stats.converged = reached;
    }
}

} // namespace photon
