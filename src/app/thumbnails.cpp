// thumbnails.cpp — Küçük resimlerin arka planda render edilmesi ve GL'ye yüklenmesi.
#include "app/thumbnails.h"
#include "app/material_preview.h"
#include "app/render_controller.h"
#include "engine/renderer.h"
#include "geometry/mesh.h"
#include "geometry/sphere.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/color/transfer.h"
#include "core/math/constants.h"
#include "core/platform/path.h"
#include "scene/material_graph.h"
#include "scene/material_starters.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <unordered_set>
#include <iostream>

namespace photon {

namespace {

// Önbellek anahtarı: parametrelerden kararlı bir özet. Preset değişirse dosya adı
// değişir ve küçük resim yeniden render edilir. Sürüm numarası motor değiştikçe artar.
// Stüdyonun yalnız dosya adı, uygulama dokularının da assets'e göre yolu girer: program başka klasöre
// kurulsa da birlikte gelen küçük resimler bulunur.
std::string materialHash(MaterialPreset p, const std::string& studio, const std::string& assetsRoot) {
    std::string root = assetsRoot;
    std::replace(root.begin(), root.end(), '\\', '/');
    for (auto& [key, map] : presetMapSlots(p)) {
        std::replace(map->begin(), map->end(), '\\', '/');
        if (!root.empty() && map->rfind(root, 0) == 0) map->erase(0, root.size());
    }
    const std::string text = "v8|" + pathToUtf8(pathFromUtf8(studio).filename()) + '|' + presetSignature(p);
    uint64_t h = 14695981039346656037ull; // FNV-1a: her derleyicide aynı sonuç
    for (const char c : text) h = (h ^ static_cast<uint8_t>(c)) * 1099511628211ull;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
    return buf;
}

unsigned int uploadRGBA(const std::vector<uint8_t>& rgba, int w, int h) {
    unsigned int tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    return tex;
}

std::vector<uint8_t> toRGBA(const Image& img, ToneMapOperator tmo, float exposure) {
    std::vector<uint8_t> out(static_cast<size_t>(img.width()) * static_cast<size_t>(img.height()) * 4);
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const Color3f d = toneMap(img.getPixel(x, y), tmo, exposure);
            const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(img.width()) + static_cast<size_t>(x)) * 4;
            out[i] = quantizeUnorm8(d.r, tpdfDither(x, y, 0));
            out[i + 1] = quantizeUnorm8(d.g, tpdfDither(x, y, 1));
            out[i + 2] = quantizeUnorm8(d.b, tpdfDither(x, y, 2));
            out[i + 3] = 255;
        }
    }
    return out;
}

} // namespace

ThumbnailBaker::~ThumbnailBaker() {
    stop();
    // GL dokuları uygulama kapanırken bağlam yok edilmeden önce temizlenir
    // (Application yıkıcısı stop() çağırır; burada yalnız kayıtlar bırakılır).
}

void ThumbnailBaker::start(const std::string& cacheDir, const std::string& bundledDir, const std::string& studioHdr, EnvironmentCache* cache) {
    m_cacheDir = cacheDir;
    m_bundledDir = bundledDir;
    m_assetsRoot = pathToUtf8(pathFromUtf8(bundledDir).parent_path());
    m_studioHdr = studioHdr;
    m_envCache = cache;
    std::error_code ec;
    std::filesystem::create_directories(pathFromUtf8(cacheDir), ec);
    m_quit = false;
    m_thread = std::thread([this] { threadMain(); });
}

void ThumbnailBaker::stop() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
        m_jobs.clear();
    }
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void ThumbnailBaker::requestMaterial(const std::string& key, const MaterialPreset& preset, bool force) {
    Job j;
    j.key = key;
    j.isMaterial = true;
    j.preset = preset;
    j.force = force;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        // Aynı anahtar için bekleyen eski iş varsa (ör. kaydırıcı sürüklenirken) yenisiyle değiştir.
        auto it = std::find_if(m_jobs.begin(), m_jobs.end(), [&](const Job& q) { return q.key == key; });
        if (it != m_jobs.end()) *it = j;
        else {
            // Zorla istenen (seçili malzemenin önizlemesi) kuyruğun başına: kullanıcı bekliyor.
            if (force) m_jobs.push_front(j);
            else m_jobs.push_back(j);
            ++m_pending;
        }
    }
    m_cv.notify_one();
}

void ThumbnailBaker::requestEnvironment(const std::string& key, const std::string& hdrPath,
                                        const Color3f& zenith, const Color3f& horizon) {
    Job j;
    j.key = key;
    j.isMaterial = false;
    j.hdrPath = hdrPath;
    j.zenith = zenith;
    j.horizon = horizon;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        // Ortamlar önce: hızlılar ve kütüphanenin ilk sekmesinde görünürler.
        m_jobs.push_front(j);
        ++m_pending;
    }
    m_cv.notify_one();
}

void ThumbnailBaker::requestSky(const std::string& key, const SkyParams& params) {
    Job j;
    j.key = key;
    j.isMaterial = false;
    j.isSky = true;
    j.sky = params;
    j.sky.width = 256;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_jobs.push_front(j);
        ++m_pending;
    }
    m_cv.notify_one();
}

void ThumbnailBaker::requestImage(const std::string& key, const std::string& path) {
    if (!m_imagesRequested.insert(key).second) return;
    Job j;
    j.key = key;
    j.isMaterial = false;
    j.imagePath = path;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_jobs.push_front(j);
        ++m_pending;
    }
    m_cv.notify_one();
}

bool ThumbnailBaker::uploadReady() {
    std::vector<Result> done;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        done.swap(m_done);
    }
    for (auto& r : done) {
        if (r.rgba.empty()) continue;
        auto it = m_textures.find(r.key);
        if (it != m_textures.end() && it->second) glDeleteTextures(1, &it->second);
        m_textures[r.key] = uploadRGBA(r.rgba, r.w, r.h);
    }
    return !done.empty();
}

void ThumbnailBaker::clearTextures() {
    for (auto& [k, tex] : m_textures) {
        if (tex) glDeleteTextures(1, &tex);
    }
    m_textures.clear();
}

unsigned int ThumbnailBaker::texture(const std::string& key) const {
    auto it = m_textures.find(key);
    return it == m_textures.end() ? 0u : it->second;
}

void ThumbnailBaker::threadMain() {
    while (true) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(m_mutex);
            m_cv.wait(lk, [&] { return m_quit || !m_jobs.empty(); });
            if (m_quit) return;
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
        }
        Result r;
        try {
            r = !job.imagePath.empty() ? bakeImage(job) : job.isMaterial ? bakeMaterial(job) : bakeEnvironment(job);
        } catch (const std::exception&) {
            r.key = job.key;
        }
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_done.push_back(std::move(r));
        }
        --m_pending;
    }
}

// Malzeme küresi, önizleme stüdyosunda (material_preview.h). Fon HDRI'ı kapattığı için bütün kartlar aynı zeminde durur.
// Kuyruktakiler 2 iş parçacığıyla render edilir ki viewport'u yavaşlatmasın.
ThumbnailBaker::Result ThumbnailBaker::bakeMaterial(const Job& job) {
    namespace fs = std::filesystem;
    Result r;
    r.key = job.key;
    const std::string name = "mat_" + materialHash(job.preset, m_studioHdr, m_assetsRoot);
    const fs::path file = pathFromUtf8(m_cacheDir) / pathFromUtf8(name + ".png");
    if (!job.force) {
        const fs::path bundled = pathFromUtf8(m_bundledDir) / pathFromUtf8(name + ".jpg"); // uygulamayla gelen
        for (const fs::path& f : {bundled, file})
            if (fs::exists(f) && loadRGBA8(pathToUtf8(f), r.rgba, r.w, r.h)) return r;
    }

    std::shared_ptr<const Image> env;
    if (!m_studioHdr.empty() && m_envCache) env = m_envCache->get(m_studioHdr);
    const std::shared_ptr<Material> material = MaterialLibrary::createMaterial(job.preset);
    if (auto* d = dynamic_cast<DisneyMaterial*>(material.get())) ensureGraphMaps(*d, 512); // hazır grafikler pişmemiş gelir
    const auto scene = makeMaterialStage(material, PreviewShape::Sphere, env);
    const auto camera = makeCamera(materialStageCamera(PreviewShape::Sphere), 1.0f);

    RenderSettings rs;
    rs.width = kMaterialSize;
    rs.height = kMaterialSize;
    rs.samplesPerPixel = 64;
    rs.maxBounces = 10;
    rs.denoiseEnabled = true;
    rs.numThreads = m_writeJpg || !job.force ? 2 : std::max(2, static_cast<int>(std::thread::hardware_concurrency()) / 3); // zorla istenen: kullanıcı bekliyor
    Renderer renderer;
    Image img = renderer.render(*scene, *camera, rs);
    r.w = img.width();
    r.h = img.height();
    if (m_writeJpg) {
        if (!saveImageJPG(img, pathToUtf8(pathFromUtf8(m_cacheDir) / pathFromUtf8(name + ".jpg")), ToneMapOperator::PBRNeutral, 0.0f, 90)) r.w = 0;
        return r;
    }
    r.rgba = toRGBA(img, ToneMapOperator::PBRNeutral, 0.0f);
    saveRGBA8PNG(r.rgba.data(), r.w, r.h, pathToUtf8(file), false);
    return r;
}

int ThumbnailBaker::bakeLibrary(const std::string& assetsRoot, const std::string& outDir) {
    namespace fs = std::filesystem;
    MaterialLibrary library;
    library.loadFromDirectory(pathToUtf8(pathFromUtf8(assetsRoot) / "materials"));
    ThumbnailBaker baker;
    baker.m_cacheDir = outDir;
    baker.m_assetsRoot = assetsRoot;
    baker.m_writeJpg = true;
    std::error_code ec;
    fs::create_directories(pathFromUtf8(outDir), ec);
    for (const auto& e : fs::directory_iterator(pathFromUtf8(assetsRoot) / "environments", ec)) {
        const std::string stem = pathToUtf8(e.path().stem());
        if (stem.rfind("studio_small_09", 0) == 0) baker.m_studioHdr = pathToUtf8(e.path());
    }
    EnvironmentCache cache;
    baker.m_envCache = &cache;
    if (!baker.m_studioHdr.empty()) cache.get(baker.m_studioHdr); // iş parçacıkları hazır bulsun
    std::vector<MaterialPreset> presets;
    for (const MaterialPreset& p : library.presets()) presets.push_back(libraryThumbnailPreset(p));
    for (const MaterialStarter& s : materialStarters(pathToUtf8(pathFromUtf8(assetsRoot) / "textures"))) presets.push_back(s.preset); // atölyenin başlangıç ekranı
    for (const MaterialStarter& s : materialGraphTemplates()) presets.push_back(s.preset);
    // Var olan küreler yeniden render edilmez; artık hiçbir malzemeye karşılık gelmeyenler silinir.
    std::unordered_set<std::string> names;
    for (const MaterialPreset& p : presets) names.insert("mat_" + materialHash(p, baker.m_studioHdr, assetsRoot) + ".jpg");
    std::vector<fs::path> stale;
    for (const auto& e : fs::directory_iterator(pathFromUtf8(outDir), ec)) {
        const std::string name = pathToUtf8(e.path().filename());
        if (name.size() == 24 && name.rfind("mat_", 0) == 0 && name.ends_with(".jpg") && !names.count(name)) stale.push_back(e.path());
    }
    for (const fs::path& f : stale) fs::remove(f, ec);
    std::atomic<size_t> next{0};
    std::atomic<int> written{0};
    auto work = [&] {
        for (size_t i = next++; i < presets.size(); i = next++) {
            Job j;
            j.preset = presets[i];
            j.force = true;
            std::error_code gone;
            if (fs::exists(pathFromUtf8(outDir) / pathFromUtf8("mat_" + materialHash(j.preset, baker.m_studioHdr, assetsRoot) + ".jpg"), gone)) {
                ++written;
                continue;
            }
            if (baker.bakeMaterial(j).w > 0) ++written;
        }
    };
    std::vector<std::thread> pool;
    const unsigned n = std::max(1u, std::thread::hardware_concurrency() / 4); // her render 2 iş parçacığı: makinenin yarısı
    for (unsigned i = 0; i < n; ++i) pool.emplace_back(work);
    for (auto& t : pool) t.join();
    std::cout << written.load() << " / " << presets.size() << " küçük resim: " << outDir << std::endl;
    return written.load();
}

// HDRI önizlemesi: 2:1 küçültme (kutu filtresi) ve otomatik pozlama
// (ortalama parlaklık ~0.2'ye çekilir) — çok parlak ve çok karanlık HDRI'lar da okunur.
ThumbnailBaker::Result ThumbnailBaker::bakeEnvironment(const Job& job) {
    Result r;
    r.key = job.key;
    std::shared_ptr<const Image> src;
    if (job.isSky) src = buildPhysicalSky(job.sky).image;
    else if (!job.hdrPath.empty() && m_envCache) src = m_envCache->get(job.hdrPath);
    if (!src) src = makeProceduralSky(job.zenith, job.horizon);
    const int W = 224, H = 112;
    Image small(W, H);
    double lumSum = 0.0;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const int x0 = x * src->width() / W, x1 = std::max(x0 + 1, (x + 1) * src->width() / W);
            const int y0 = y * src->height() / H, y1 = std::max(y0 + 1, (y + 1) * src->height() / H);
            Color3f sum(0.0f);
            int n = 0;
            for (int yy = y0; yy < y1; yy += std::max(1, (y1 - y0) / 4))
                for (int xx = x0; xx < x1; xx += std::max(1, (x1 - x0) / 4)) {
                    sum += src->getPixel(xx, yy);
                    ++n;
                }
            const Color3f c = sum / static_cast<float>(std::max(1, n));
            small.setPixel(x, y, c);
            lumSum += std::min(c.luminance(), 50.0f);
        }
    }
    const double mean = std::max(1e-4, lumSum / (W * H));
    const float ev = static_cast<float>(std::log2(0.22 / mean));
    r.w = W;
    r.h = H;
    r.rgba = toRGBA(small, ToneMapOperator::AgX, std::clamp(ev, -8.0f, 8.0f));
    return r;
}

// Ortadan kare kırpılmış, kutu filtresiyle küçültülmüş resim.
ThumbnailBaker::Result ThumbnailBaker::bakeImage(const Job& job) {
    Result r;
    r.key = job.key;
    std::vector<uint8_t> src;
    int sw = 0, sh = 0;
    const std::vector<std::string> files = textureFiles(job.imagePath); // UDIM setinde ilk karo
    if (files.empty() || !loadRGBA8(files.front(), src, sw, sh) || sw <= 0 || sh <= 0) return r;
    const int side = std::min(sw, sh), ox = (sw - side) / 2, oy = (sh - side) / 2, n = std::min(kMaterialSize, side);
    r.w = r.h = n;
    r.rgba.resize(static_cast<size_t>(n) * static_cast<size_t>(n) * 4);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const int x0 = ox + x * side / n, x1 = std::max(x0 + 1, ox + (x + 1) * side / n);
            const int y0 = oy + y * side / n, y1 = std::max(y0 + 1, oy + (y + 1) * side / n);
            uint32_t sum[4] = {0, 0, 0, 0}, count = 0;
            for (int yy = y0; yy < y1; ++yy)
                for (int xx = x0; xx < x1; ++xx, ++count)
                    for (int c = 0; c < 4; ++c)
                        sum[c] += src[(static_cast<size_t>(yy) * static_cast<size_t>(sw) + static_cast<size_t>(xx)) * 4 + static_cast<size_t>(c)];
            for (int c = 0; c < 4; ++c)
                r.rgba[(static_cast<size_t>(y) * static_cast<size_t>(n) + static_cast<size_t>(x)) * 4 + static_cast<size_t>(c)] =
                    static_cast<uint8_t>(sum[c] / count);
        }
    return r;
}

} // namespace photon
