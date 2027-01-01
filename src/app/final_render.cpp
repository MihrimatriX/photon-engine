// final_render.cpp — Dosyaya son render ve turntable (360° kare dizisi).
//
// Son render, viewport'tan bağımsız bir iş parçacığında, malzemeleri kopyalanmış
// (izole) bir sahneyle çalışır: kullanıcı render sürerken düzenleme yapsa bile
// çıktı etkilenmez. Viewport bu sırada duraklatılır ki tüm çekirdekler render'a
// gitsin. Örnek sayısı ya da süre sınırına ulaşınca OIDN (yüksek kalite) ile
// gürültü giderilir ve seçilen biçimde kaydedilir. Render, CLI ile aynı yoldan geçer:
// seçilen RenderDevice üzerinde Final modlu bir RenderSession.
#include "app/application.h"
#include "camera/crop_camera.h"
#include "engine/denoiser.h"
#include "engine/render_session.h"
#include "core/image/imager.h"
#include "core/io/video_mp4.h"
#include "core/image/image_io.h"
#include "core/math/constants.h"
#include "core/platform/path.h"
#include "ui/widgets.h"

#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <stdexcept>

#ifdef _WIN32
#include <cstdlib>
#endif

namespace photon {

namespace fs = std::filesystem;

// Varsayılan çıktı klasörü: Resimler/PhotonEngine.
std::string defaultRenderPath(int format) {
    fs::path base;
#ifdef _WIN32
    if (const wchar_t* home = _wgetenv(L"USERPROFILE")) base = fs::path(home) / "Pictures" / "PhotonEngine";
#else
    if (const char* home = std::getenv("HOME")) base = fs::path(home) / "Pictures" / "PhotonEngine";
#endif
    if (base.empty()) base = fs::current_path() / "renders";
    std::error_code ec;
    fs::create_directories(base, ec);
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char name[64];
    const char* ext = format == 1 ? "jpg" : format == 2 ? "exr" : "png";
    std::strftime(name, sizeof(name), "render_%Y%m%d_%H%M%S.", &tm);
    return pathToUtf8(base / (std::string(name) + ext));
}

namespace {

bool saveByFormat(const Image& img, const Image* alpha, const std::string& path, int format,
                  ToneMapOperator tmo, float ev, bool transparent) {
    if (format == 2) return saveImageEXR(img, path);
    if (format == 1) return saveImageJPG(img, path, tmo, ev);
    if (transparent && alpha) return saveImagePNGAlpha(img, *alpha, path, tmo, ev);
    return saveImagePNG(img, path, tmo, ev);
}

} // namespace

void Application::cancelFinalRender() {
    m_s.finalJob.cancel = true;
}

void Application::joinFinalRender() {
    if (m_s.finalJob.thread.joinable()) m_s.finalJob.thread.join();
}

void Application::startFinalRender() {
    FinalRenderJob& job = m_s.finalJob;
    if (job.active) return;
    joinFinalRender();

    OutputSettings out = m_s.output;
    out.width = std::clamp(out.width, 16, 16384);
    out.height = std::clamp(out.height, 16, 16384);
    out.spp = std::max(1, out.spp);
    // Boş yol her render'da yeni tarih-saatli ad üretir; ayara geri yazılmaz (eskiden yazılıyordu
    // ve ikinci render ilkinin üstüne kaydediyordu).
    if (out.path.empty()) out.path = defaultRenderPath(out.format);

    // Bölge: motor yalnız o dikdörtgen boyunda bir kare görür (crop_camera.h).
    const PixelRect region = out.regionOnly ? regionPixels(m_s.region, out.width, out.height) : PixelRect{};
    if (out.regionOnly && m_s.region.on && region.empty()) {
        setStatus("Bölge çıktı karesinin dışında kalıyor: bölgeyi taşıyın ya da \"Yalnız bölge\"yi kapatın", true);
        return;
    }

    auto scene = buildScene(true);
    const CameraParams cam = cameraParams();
    RenderSettings rs = m_s.settings;
    rs.width = region.empty() ? out.width : region.w;
    rs.height = region.empty() ? out.height : region.h;
    rs.samplesPerPixel = out.spp;
    rs.numThreads = 0;
    const bool transparent = m_s.environment.background.mode == Background::Mode::Transparent;
    const ToneMapOperator tmo = m_s.settings.tmo;
    const float ev = m_s.settings.displayEV();
    const ImagerSettings imager = m_s.imager;

    job.cancel = false;
    job.spp = 0;
    job.targetSpp = out.spp;
    job.frame = 0;
    job.frames = 0;
    {
        std::lock_guard<std::mutex> lk(job.mutex);
        job.status = "Render ediliyor…";
        job.outputPath = out.path;
        job.preview.reset();
        job.previewAlpha.reset();
        job.previewNew = false;
        job.seconds = 0.0;
        job.succeeded = false;
    }
    // Bitince geçmişe eklenir (ui_shots.cpp): toplu render'da işin adıyla, tek render'da saatle.
    {
        std::time_t t = std::time(nullptr);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char clock[16];
        std::strftime(clock, sizeof(clock), "%H:%M", &tm);
        m_finalPending = FinalPending{batchActive() ? m_s.batch.current : std::string("Render ") + clock, m_s.camera, tmo, ev};
    }
    job.active = true;

    job.thread = std::thread([this, scene, cam, rs, out, region, transparent, tmo, ev, imager]() {
        FinalRenderJob& j = m_s.finalJob;
        using Clock = std::chrono::steady_clock;
        const auto t0 = Clock::now();
        try {
            std::string deviceError;
            std::unique_ptr<RenderDevice> device = createDevice(deviceForScene(out.device, scene.get()), &deviceError);
            if (!device) throw std::runtime_error(deviceError);
            if (device->info().kind != DeviceKind::Cpu) {
                {
                    std::lock_guard<std::mutex> lk(j.mutex);
                    j.status = "Ekran kartı hazırlanıyor (yalnız ilk kullanımda uzun sürer)…";
                }
                device->prepare(rs);
                std::lock_guard<std::mutex> lk(j.mutex);
                j.status = "Render ediliyor…";
            }
            device->setScene(scene);
            RenderSession session(*device);
            SessionConfig sc;
            sc.mode = RenderMode::Final;
            sc.targetSpp = out.spp;
            sc.timeLimit = out.maxSeconds;
            sc.aovs = true; // alfa (şeffaf PNG) ve gürültü giderme kılavuzları
            sc.passes = out.format == 2 && out.passes;
            std::shared_ptr<const Camera> camera = makeCamera(cam, static_cast<float>(out.width) / static_cast<float>(out.height));
            if (!region.empty()) camera = std::make_shared<CropCamera>(camera, region, out.width, out.height);
            session.begin(camera, rs, sc);
            // Bölge tam kare dosyası olarak istendiyse dışı şeffaf bir kareye yerleştirilir.
            const bool pad = !region.empty() && out.regionFullFrame && !sc.passes;
            const auto place = [&](Image&& im) {
                if (!pad) return std::move(im);
                Image full(out.width, out.height);
                pasteImage(full, im, region.x, region.y);
                return full;
            };
            auto lastPreview = t0;
            bool first = true;
            while (!j.cancel && session.advance(&j.cancel)) {
                j.spp = session.samples();
                // Önizleme yarım saniyede bir; büyük görüntüde her partide çözmek pahalı.
                if (first || std::chrono::duration<double>(Clock::now() - lastPreview).count() > 0.5) {
                    auto prev = std::make_shared<Image>(session.resolve());
                    std::lock_guard<std::mutex> lk(j.mutex);
                    j.preview = prev;
                    j.previewNew = true;
                    j.seconds = session.seconds();
                    lastPreview = Clock::now();
                    first = false;
                }
            }
            const int spp = session.samples();
            const bool userCancelled = j.cancel.load() && spp == 0;
            if (userCancelled) {
                std::lock_guard<std::mutex> lk(j.mutex);
                j.status = "İptal edildi";
            } else {
                Image img;
                const Image alpha = place(session.resolveAlpha());
                if (out.denoise) {
                    {
                        std::lock_guard<std::mutex> lk(j.mutex);
                        j.status = "Gürültü gideriliyor (OIDN)…";
                    }
                    Denoiser denoiser;
                    img = session.resolveDenoised(denoiser, Denoiser::Quality::High);
                } else {
                    img = session.resolve();
                }
                // Görüntüleyici yalnız ekran çıktılarına (PNG/JPEG); EXR sahne-doğrusal ham kalır.
                Image shown = img;
                applyImager(shown, imager, ev);
                shown = place(std::move(shown));
                img = place(std::move(img));
                const bool writeAlpha = transparent || (pad && out.format != 1);
                bool ok;
                if (session.passes()) {
                    // Çok katmanlı EXR: beauty (gürültüsü giderilmiş) + ham ışık/veri geçişleri + Cryptomatte.
                    std::vector<Image> storage;
                    std::vector<CryptoRankImage> cryptoStorage;
                    const auto layers = makeExrLayers(session.passes(), session.aovs(), storage, &cryptoStorage);
                    const auto cryptoMeta = makeExrCryptoMetadata(session.passes());
                    ok = saveMultiLayerEXR(out.path, img, &alpha, layers, cryptoMeta);
                } else {
                    ok = saveByFormat(out.format == 2 ? img : shown, &alpha, out.path, out.format, tmo, ev, writeAlpha);
                }
                auto finalImg = std::make_shared<Image>(std::move(shown));
                std::lock_guard<std::mutex> lk(j.mutex);
                j.preview = finalImg;
                if (writeAlpha) j.previewAlpha = std::make_shared<Image>(alpha);
                j.previewNew = true;
                j.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
                j.succeeded = ok;
                const std::string how = j.cancel ? "Durduruldu ve kaydedildi (" : session.converged() ? "Yakınsadı (" : "Tamamlandı (";
                j.status = ok ? how + std::to_string(spp) + " örnek, " + ui::formatDuration(j.seconds) + ", " +
                                    device->info().name + ")"
                              : "Dosya yazılamadı: " + out.path;
            }
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> lk(j.mutex);
            j.status = std::string("Hata: ") + e.what();
        }
        j.active = false;
    });
}

std::string Application::writeFrameVideo(FinalRenderJob& job, const fs::path& dir, float fps) {
    if (job.cancel) return {};
    {
        std::lock_guard<std::mutex> lk(job.mutex);
        job.status = "Video yazılıyor…";
    }
    std::vector<std::string> frames;
    for (int i = 0; i < job.frames; ++i) { // klasörde önceki, daha uzun bir animasyonun kareleri kalmış olabilir
        char name[32];
        std::snprintf(name, sizeof(name), "frame_%04d.png", i);
        frames.push_back(pathToUtf8(dir / name));
    }
    VideoOptions options;
    options.fps = std::clamp(fps, 1.0f, 240.0f);
    std::string error;
    if (encodeVideoMp4(frames, pathToUtf8(dir / "video.mp4"), options, &error, &job.cancel)) return " + video.mp4";
    return job.cancel ? std::string() : " (video yazılamadı: " + error + ")";
}

// Turntable: kamera hedef etrafında eşit açılarla döner, her kare ayrı PNG; sonunda video.mp4.
void Application::startTurntable() {
    FinalRenderJob& job = m_s.finalJob;
    if (job.active) return;
    joinFinalRender();
    std::string dirPath = m_s.output.path.empty() ? defaultRenderPath(0) : m_s.output.path;
    fs::path dir = pathFromUtf8(dirPath);
    if (dir.has_extension()) dir = dir.parent_path() / (pathToUtf8(dir.stem()) + "_turntable");
    std::error_code ec;
    fs::create_directories(dir, ec);

    auto scene = buildScene(true);
    const OrbitCamera orbit = m_s.camera;
    RenderSettings rs = m_s.settings;
    rs.width = std::clamp(m_s.output.width, 16, 8192);
    rs.height = std::clamp(m_s.output.height, 16, 8192);
    rs.samplesPerPixel = std::max(1, m_s.output.turntableSpp);
    const bool denoise = m_s.output.denoise;
    const std::string deviceId = m_s.output.device;
    const int frames = std::max(4, m_s.output.turntableFrames);
    const ToneMapOperator tmo = m_s.settings.tmo;
    const float ev = m_s.settings.displayEV();
    const ImagerSettings imager = m_s.imager;
    const CameraParams base = cameraParams();

    job.cancel = false;
    job.spp = 0;
    job.targetSpp = rs.samplesPerPixel;
    job.frame = 0;
    job.frames = frames;
    {
        std::lock_guard<std::mutex> lk(job.mutex);
        job.status = "Turntable render ediliyor…";
        job.outputPath = pathToUtf8(dir);
        job.preview.reset();
        job.succeeded = false;
    }
    job.active = true;
    job.thread = std::thread([this, scene, orbit, rs, frames, tmo, ev, imager, base, dir, denoise, deviceId]() {
        FinalRenderJob& j = m_s.finalJob;
        const auto t0 = std::chrono::steady_clock::now();
        try {
            std::string deviceError;
            std::unique_ptr<RenderDevice> device = createDevice(deviceForScene(deviceId, scene.get()), &deviceError);
            if (!device) throw std::runtime_error(deviceError);
            device->setScene(scene); // sahne bir kez yüklenir, kareler yalnız kamerayı değiştirir
            RenderSession session(*device);
            SessionConfig sc;
            sc.mode = RenderMode::Final;
            sc.targetSpp = rs.samplesPerPixel;
            sc.aovs = denoise;
            Denoiser denoiser;
            for (int i = 0; i < frames && !j.cancel; ++i) {
                OrbitCamera c = orbit;
                c.phi = orbit.phi + TWO_PI * static_cast<float>(i) / static_cast<float>(frames);
                CameraParams p = base;
                p.eye = c.position();
                RenderSettings frameRs = rs;
                frameRs.frameSeed = static_cast<uint32_t>(i); // kare başına ayrı gürültü deseni (F5.16)
                session.begin(makeCamera(p, static_cast<float>(rs.width) / static_cast<float>(rs.height)), frameRs, sc);
                while (session.advance(&j.cancel)) {
                }
                if (j.cancel) break;
                Image img = denoise ? session.resolveDenoised(denoiser, Denoiser::Quality::High) : session.resolve();
                applyImager(img, imager, ev);
                char name[32];
                std::snprintf(name, sizeof(name), "frame_%04d.png", i);
                const std::string framePath = pathToUtf8(dir / name);
                if (!saveImagePNG(img, framePath, tmo, ev))
                    throw std::runtime_error("Turntable karesi yazılamadı: " + framePath);
                j.frame = i + 1;
                auto prev = std::make_shared<Image>(std::move(img));
                std::lock_guard<std::mutex> lk(j.mutex);
                j.preview = prev;
                j.previewNew = true;
                j.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            }
            const std::string video = writeFrameVideo(j, dir, 30.0f);
            std::lock_guard<std::mutex> lk(j.mutex);
            j.succeeded = !j.cancel;
            j.status = j.cancel ? "Turntable durduruldu (" + std::to_string(j.frame.load()) + " kare)"
                                : "Turntable tamamlandı: " + std::to_string(frames) + " kare" + video;
        } catch (const std::exception& e) {
            std::lock_guard<std::mutex> lk(j.mutex);
            j.status = std::string("Hata: ") + e.what();
        }
        j.active = false;
    });
}

} // namespace photon
