// material_preview.cpp — Önizleme stüdyosu, önizleme nesneleri ve adım adım render.
#include "app/material_preview.h"

#include "core/color/transfer.h"
#include "core/math/constants.h"
#include "engine/denoiser.h"
#include "engine/renderer.h"
#include "geometry/displacement.h"
#include "geometry/mesh.h"
#include "geometry/sphere.h"
#include "materials/disney.h"
#include "scene/primitives.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>

namespace photon {

namespace {

struct Verts {
    std::vector<Vec3f> p, n;
    std::vector<Vec2f> uv;
    std::vector<uint32_t> idx;
    /// (nu+1) × (nv+1) nokta; f(u, v) konumu, normali ve UV'yi verir. Yüzler verilen normale bakar.
    template <typename F>
    void grid(int nu, int nv, F&& f) {
        const auto base = static_cast<uint32_t>(p.size());
        for (int j = 0; j <= nv; ++j)
            for (int i = 0; i <= nu; ++i) {
                Vec3f a, b;
                Vec2f t;
                f(static_cast<float>(i) / static_cast<float>(nu), static_cast<float>(j) / static_cast<float>(nv), a, b, t);
                p.push_back(a);
                n.push_back(b);
                uv.push_back(t);
            }
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                const uint32_t a = base + static_cast<uint32_t>(j * (nu + 1) + i), b = a + 1, c = a + static_cast<uint32_t>(nu + 1), d = c + 1;
                const Vec3f face = (p[d] - p[a]).cross(p[c] - p[b]);
                const bool flip = face.dot(n[a] + n[b] + n[c] + n[d]) < 0.0f;
                const uint32_t quad[6] = {a, b, d, a, d, c}, back[6] = {a, d, b, a, c, d};
                for (const uint32_t k : flip ? back : quad) idx.push_back(k);
            }
    }
    std::shared_ptr<TriangleMesh> mesh(const Material* m) { return std::make_shared<TriangleMesh>(std::move(p), std::move(n), std::move(uv), std::move(idx), m); }
};

/// Yarıçap–yükseklik eğrisinin döndürülmesi. Doku, küre çevresinde dört kez döner ve her yerde kare kalır.
void lathe(Verts& out, const std::vector<Vec2f>& profile, int around, float& run) {
    constexpr float kRepeat = 4.0f, kRadius = 0.92f;
    std::vector<float> at{run};
    for (size_t i = 1; i < profile.size(); ++i) at.push_back(at.back() + (profile[i] - profile[i - 1]).length() * kRepeat / (TWO_PI * kRadius));
    const int segments = static_cast<int>(profile.size()) - 1;
    out.grid(around, segments, [&](float u, float v, Vec3f& p, Vec3f& n, Vec2f& t) {
        const auto k = static_cast<size_t>(std::lround(v * static_cast<float>(segments)));
        const Vec2f a = profile[k > 0 ? k - 1 : 0], b = profile[std::min(k + 1, profile.size() - 1)];
        const Vec2f d = b - a; // profil aşağıdan yukarı: dış normal (dy, −dr)
        const float phi = TWO_PI * u, c = std::cos(phi), s = -std::sin(phi);
        p = Vec3f(profile[k].x * c, profile[k].y, profile[k].x * s);
        n = Vec3f(d.y * c, -d.x, d.y * s).normalized();
        t = Vec2f(u * kRepeat, -at[k]); // v aşağı artar
    });
    run = at.back();
}

std::shared_ptr<TriangleMesh> previewMesh(PreviewShape shape, const Material* m, float yaw) {
    Verts v;
    switch (shape) {
        case PreviewShape::Ball: {
            // Kaideli küre: düz, keskin ve içbükey yüzeyler tek nesnede; kenar parlaması ve gölge de görünür.
            constexpr float R = 0.92f, cy = 1.10f;
            float run = 0.0f;
            lathe(v, {{0.66f, 0.0f}, {0.72f, 0.02f}, {0.75f, 0.06f}, {0.75f, 0.12f}, {0.73f, 0.155f}, {0.69f, 0.17f}}, 128, run);
            lathe(v, {{0.69f, 0.17f}, {0.56f, 0.175f}, {0.47f, 0.195f}, {0.42f, 0.235f}, {0.40f, 0.29f}}, 128, run);
            const float start = std::asin(0.40f / R);
            std::vector<Vec2f> ball;
            for (int i = 0; i <= 72; ++i) {
                const float a = start + (PI - start) * static_cast<float>(i) / 72.0f; // güney kutbundan açı
                ball.emplace_back(std::max(R * std::sin(a), 0.0f), cy - R * std::cos(a));
            }
            lathe(v, ball, 128, run);
            break;
        }
        case PreviewShape::Sheet:
            // Öne doğru kıvrılan levha: doku düz okunur, kıvrımda yansıma kayar.
            v.grid(96, 64, [](float u, float t, Vec3f& p, Vec3f& n, Vec2f& uv) {
                const float a = (t - 0.5f) * 1.5f, r = 1.5f, w = 2.1f;
                const float lift = 0.05f * std::sin(u * TWO_PI);
                p = Vec3f((u - 0.5f) * w, 1.02f + r * std::sin(a), -0.35f + r * (1.0f - std::cos(a)) * 0.9f + lift);
                n = Vec3f(-0.05f * TWO_PI * std::cos(u * TWO_PI) / w, -std::sin(a) * 0.9f, std::cos(a)).normalized();
                uv = Vec2f(u * 2.0f, (1.0f - t) * 2.0f * 1.5f * r / w);
            });
            break;
        case PreviewShape::Ring:
        case PreviewShape::Cube:
        case PreviewShape::Sphere: {
            const bool ring = shape == PreviewShape::Ring;
            auto src = makePrimitiveMesh(ring ? PrimitiveKind::Torus : shape == PreviewShape::Cube ? PrimitiveKind::Cube : PrimitiveKind::Sphere);
            const float s = ring ? 1.75f : shape == PreviewShape::Cube ? 1.35f : 2.0f;
            v.p = src->positions();
            v.n = src->normals();
            v.uv = src->uvs();
            v.idx = src->indices();
            const float tilt = ring ? 62.0f * DEG_TO_RAD : 0.0f, turn = shape == PreviewShape::Cube ? 32.0f * DEG_TO_RAD : 0.0f;
            auto rot = [&](Vec3f q) {
                q = Vec3f(q.x, q.y * std::cos(tilt) - q.z * std::sin(tilt), q.y * std::sin(tilt) + q.z * std::cos(tilt));
                return Vec3f(q.x * std::cos(turn) + q.z * std::sin(turn), q.y, -q.x * std::sin(turn) + q.z * std::cos(turn));
            };
            float low = 1e9f;
            for (auto& q : v.p) q = rot(q * s), low = std::min(low, q.y);
            for (auto& q : v.p) q.y -= low;
            for (auto& q : v.n) q = rot(q);
            if (ring)
                for (auto& t : v.uv) t = Vec2f(t.x * 6.0f, t.y * 3.0f);
            break;
        }
    }
    if (yaw != 0.0f) {
        const float c = std::cos(yaw * DEG_TO_RAD), s = std::sin(yaw * DEG_TO_RAD);
        for (auto* list : {&v.p, &v.n})
            for (auto& q : *list) q = Vec3f(q.x * c + q.z * s, q.y, -q.x * s + q.z * c);
    }
    return v.mesh(m);
}

} // namespace

std::shared_ptr<Scene> makeMaterialStage(const std::shared_ptr<Material>& mat, PreviewShape shape, const std::shared_ptr<const Image>& envImage, float yaw) {
    auto scene = std::make_shared<Scene>();
    auto groundMat = std::make_shared<DisneyMaterial>(Color3f(0.2f), 0.0f, 0.85f, 0.2f);
    scene->retainMaterial(mat);
    scene->retainMaterial(groundMat);
    if (shape == PreviewShape::Sphere) {
        scene->addShape(std::make_shared<Sphere>(Vec3f(0.0f, 1.0f, 0.0f), 1.0f, mat.get()));
    } else {
        std::shared_ptr<TriangleMesh> mesh = previewMesh(shape, mat.get(), yaw);
        const auto* d = dynamic_cast<const DisneyMaterial*>(mat.get());
        if (d && d->displacementImage() && d->displacementScale() != 0.0f) {
            DisplacementParams dp;
            dp.map = d->displacementImage();
            dp.scale = d->displacementScale();
            dp.midlevel = d->displacementMidlevel();
            dp.subdivLevel = std::min(d->displacementSubdivLevel(), 2);
            dp.vectorDisplacement = d->displacementVector();
            dp.tex = d->textureTransform();
            dp.boxMapping = d->textureMapping() == DisneyMaterial::TextureMapping::Box;
            mesh = applyDisplacement(*mesh, dp, mat.get());
        }
        scene->addShape(mesh);
    }
    {
        // Dikişsiz fon: düz zemin, çeyrek daire, duvar.
        std::vector<Vec3f> v, n;
        std::vector<uint32_t> idx;
        constexpr float kHalf = 14.0f, kBack = -3.4f, kSweep = 2.6f;
        auto row = [&](float z, float y, float ny, float nz) {
            const auto base = static_cast<uint32_t>(v.size());
            for (const float x : {-kHalf, kHalf}) {
                v.emplace_back(x, y, z);
                n.emplace_back(0.0f, ny, nz);
            }
            if (base >= 2) idx.insert(idx.end(), {base - 2, base - 1, base + 1, base - 2, base + 1, base});
        };
        row(9.0f, 0.0f, 1.0f, 0.0f);
        for (int k = 0; k <= 16; ++k) {
            const float a = PI * 0.5f * static_cast<float>(k) / 16.0f;
            row(kBack + kSweep * (1.0f - std::sin(a)), kSweep * (1.0f - std::cos(a)), std::cos(a), std::sin(a));
        }
        row(kBack, 9.0f, 0.0f, 1.0f);
        scene->addShape(std::make_shared<TriangleMesh>(std::move(v), std::move(n), std::vector<Vec2f>{}, std::move(idx), groundMat.get()));
    }
    auto softbox = [](const Vec3f& at, float w, float h, float power) {
        LightDesc l;
        l.type = LightDesc::Type::Area;
        l.position = at;
        l.target = Vec3f(0.0f, 1.0f, 0.0f);
        l.width = w;
        l.height = h;
        l.intensity = power;
        return l;
    };
    for (auto& l : buildLights({softbox(Vec3f(-3.4f, 4.6f, 3.4f), 2.6f, 2.6f, 7.0f), softbox(Vec3f(3.6f, 2.0f, -1.2f), 0.7f, 3.4f, 7.0f)})) scene->addLight(std::move(l));
    std::shared_ptr<const Image> env = envImage;
    if (!env) env = makeProceduralSky(Color3f(0.8f, 0.82f, 0.9f), Color3f(0.5f));
    scene->setEnvironment(std::make_shared<EnvironmentLight>(env, 0.8f, 1.0f));
    scene->buildAccelerator();
    return scene;
}

CameraParams materialStageCamera(PreviewShape shape, float pitch) {
    CameraParams cam;
    cam.target = Vec3f(0.0f, shape == PreviewShape::Cube ? 0.68f : 0.97f, 0.0f);
    cam.fovDeg = 25.5f;
    const float dist = 5.456f, a = std::clamp(8.22f + pitch, -6.0f, 75.0f) * DEG_TO_RAD;
    cam.eye = cam.target + Vec3f(0.0f, std::sin(a), std::cos(a)) * dist;
    return cam;
}

void StudioPreview::start(const std::string& studioHdr, EnvironmentCache* cache) {
    if (m_thread.joinable()) return;
    m_studioHdr = studioHdr;
    m_envCache = cache;
    m_quit = false;
    m_thread = std::thread([this] { threadMain(); });
}

void StudioPreview::stop() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
        m_hasNext = false;
    }
    m_cancel = true;
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void StudioPreview::request(std::shared_ptr<Material> material, PreviewShape shape, float yaw, float pitch, int size, int spp) {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_next = {std::move(material), shape, yaw, pitch, std::clamp(size, 64, 1024), std::max(spp, 2)};
        m_hasNext = true;
        // Kilit altında: iş parçacığı isteği aldıktan sonra gelen bir iptal yeni render'ı yarıda bırakırdı.
        m_progress = 0.0f;
        m_cancel = true;
    }
    m_cv.notify_one();
}

bool StudioPreview::upload() {
    std::vector<uint8_t> px;
    int w = 0;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (!m_pixNew) return false;
        px.swap(m_pixels);
        w = m_pixW;
        m_pixNew = false;
    }
    if (!m_tex) {
        glGenTextures(1, &m_tex);
        glBindTexture(GL_TEXTURE_2D, m_tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        m_texW = 0;
    }
    glBindTexture(GL_TEXTURE_2D, m_tex);
    if (m_texW == w) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, w, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    else glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, w, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    m_texW = w;
    return true;
}

void StudioPreview::clearTexture() {
    if (m_tex) glDeleteTextures(1, &m_tex);
    m_tex = 0;
    m_texW = 0;
}

void StudioPreview::threadMain() {
    while (true) {
        Request r;
        {
            std::unique_lock<std::mutex> lk(m_mutex);
            m_cv.wait(lk, [&] { return m_quit || m_hasNext; });
            if (m_quit) return;
            r = std::move(m_next);
            m_hasNext = false;
            m_cancel = false;
        }
        try {
            render(r);
        } catch (const std::exception&) {
            m_progress = 1.0f;
        }
    }
}

void StudioPreview::render(const Request& r) {
    std::shared_ptr<const Image> env;
    if (!m_studioHdr.empty() && m_envCache) env = m_envCache->get(m_studioHdr);
    const std::shared_ptr<Scene> scene = makeMaterialStage(r.material, r.shape, env, r.yaw);
    const auto camera = makeCamera(materialStageCamera(r.shape, r.pitch), 1.0f);
    RenderSettings rs;
    rs.width = rs.height = r.size;
    rs.samplesPerPixel = r.spp;
    rs.maxBounces = 10;
    rs.numThreads = std::max(2, static_cast<int>(std::thread::hardware_concurrency()) * 3 / 4); // atölye odaktayken viewport durur; arayüze yer kalsın
    Renderer renderer;
    Denoiser denoiser;
    Film film(r.size, r.size);
    AovFilms aovs;
    aovs.resize(r.size, r.size);
    int done = 0, batch = 2;
    while (done < r.spp) {
        const int count = std::min(batch, r.spp - done);
        // İlk parti her zaman biter: sürüklerken de görüntü akar. Sonrası yeni istek gelince bırakılır.
        const SampleBatchResult res = renderer.renderSamples(*scene, *camera, rs, film, done, count, done == 0 ? nullptr : &m_cancel, &aovs);
        if (!res.completed) return;
        done += count;
        batch = std::min(batch * 2, 32);
        Image img = film.resolve();
        const Image albedo = aovs.albedo.resolve(), normal = aovs.normal.resolve();
        denoiser.run(img, &albedo, &normal, Denoiser::Quality::Balanced);
        std::vector<uint8_t> px(static_cast<size_t>(r.size) * static_cast<size_t>(r.size) * 4);
        for (int y = 0; y < r.size; ++y)
            for (int x = 0; x < r.size; ++x) {
                const Color3f d = toneMap(img.getPixel(x, y), ToneMapOperator::PBRNeutral, 0.0f);
                const size_t i = (static_cast<size_t>(y) * static_cast<size_t>(r.size) + static_cast<size_t>(x)) * 4;
                px[i] = quantizeUnorm8(d.r, tpdfDither(x, y, 0));
                px[i + 1] = quantizeUnorm8(d.g, tpdfDither(x, y, 1));
                px[i + 2] = quantizeUnorm8(d.b, tpdfDither(x, y, 2));
                px[i + 3] = 255;
            }
        std::lock_guard<std::mutex> lk(m_mutex);
        m_pixels = std::move(px);
        m_pixW = r.size;
        m_pixNew = true;
        if (m_hasNext) return;
        m_progress = static_cast<float>(done) / static_cast<float>(r.spp);
    }
}

} // namespace photon
