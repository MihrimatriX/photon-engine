// document.cpp — Işık/ortam tanımlarından render nesneleri ve stüdyo preset'leri.
#include "scene/document.h"
#include "lights/area_light.h"
#include "lights/directional_light.h"
#include "lights/point_light.h"
#include "lights/shape_lights.h"
#include "lights/spot_light.h"
#include "core/image/image_io.h"
#include "core/image/imager.h"
#include "core/math/constants.h"
#include "core/platform/path.h"
#include "geometry/mesh.h"
#include "materials/disney.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace photon {

namespace {

// (azimut, yükseklik) → birim yön. Yükseklik ufuktan yukarı, azimut +X'ten +Z'ye.
Vec3f sphericalDir(float azimuthDeg, float elevationDeg) {
    const float az = azimuthDeg * DEG_TO_RAD;
    const float el = elevationDeg * DEG_TO_RAD;
    return Vec3f(std::cos(el) * std::cos(az), std::sin(el), std::cos(el) * std::sin(az));
}

} // namespace

Vec3f sphericalDirection(float azimuthDeg, float elevationDeg) { return sphericalDir(azimuthDeg, elevationDeg); }

Vec3f placeLightForHighlight(LightDesc& d, const Vec3f& eye, const Vec3f& point, const Vec3f& normal,
                             float fallbackDistance) {
    const Vec3f v = (point - eye).normalized();
    Vec3f n = normal.normalized();
    if (n.dot(v) > 0.0f) n = -n; // bakana dönük yüz
    const Vec3f r = (v - n * (2.0f * v.dot(n))).normalized();
    if (d.type == LightDesc::Type::Directional) {
        d.elevationDeg = std::clamp(std::asin(std::clamp(r.y, -1.0f, 1.0f)) * RAD_TO_DEG, 1.0f, 90.0f);
        d.azimuthDeg = std::atan2(r.z, r.x) * RAD_TO_DEG;
    } else {
        float dist = (d.position - point).length();
        if (!(dist > 1e-3f)) dist = std::max(1e-3f, fallbackDistance);
        d.position = point + r * dist;
        d.target = point;
    }
    return r;
}

Color3f lightEmission(const LightDesc& d) {
    return (d.temperatureK > 0.0f ? temperatureColor(d.temperatureK) : d.color) * d.mixTint * (d.intensity * d.mixGain);
}

Vec3f directionalTravelDir(const LightDesc& d) {
    return -sphericalDir(d.azimuthDeg, d.elevationDeg);
}

// Alan ışığı dörtgeni: merkez c, hedefe bakan normal n. Dörtgenin kenarları
// n'ye dik iki vektör (u, v) olarak kurulur; AreaLight köşe + iki kenar ister. Disk aynı tabanda
// yarı eksenler (u/2, v/2) ile kurulur; tüpün ekseni konumdan hedefe uzanır.
std::vector<std::shared_ptr<Light>> buildLights(const std::vector<LightDesc>& descs) {
    std::vector<std::shared_ptr<Light>> out;
    for (const LightDesc& d : descs) {
        if (!d.enabled || d.intensity * d.mixGain <= 0.0f) continue;
        const Color3f L = lightEmission(d);
        std::shared_ptr<Light> created;
        switch (d.type) {
            case LightDesc::Type::Area: {
                Vec3f n = d.target - d.position;
                if (n.lengthSquared() < 1e-12f) n = Vec3f(0, -1, 0);
                n = n.normalized();
                if (d.areaShape == LightDesc::AreaShape::Tube) {
                    // Boy = genişlik, çap = yükseklik; yan yüzey dışa ışır, uçlar ışımaz.
                    auto tube = std::make_shared<CylinderLight>(d.position, n * (0.5f * std::max(1e-4f, d.width)),
                                                                0.5f * std::max(1e-4f, d.height), L);
                    tube->setVisibleToCamera(d.visibleToCamera);
                    created = std::move(tube);
                    break;
                }
                Vec3f up = std::abs(n.y) > 0.95f ? Vec3f(1, 0, 0) : Vec3f(0, 1, 0);
                Vec3f u = up.cross(n).normalized();
                Vec3f v = n.cross(u).normalized();
                u = u * std::max(1e-4f, d.width);
                v = v * std::max(1e-4f, d.height);
                if (d.areaShape == LightDesc::AreaShape::Disk) {
                    auto disk = std::make_shared<DiskLight>(d.position, u * 0.5f, v * 0.5f, L, d.twoSided);
                    disk->setVisibleToCamera(d.visibleToCamera);
                    created = std::move(disk);
                    break;
                }
                const Vec3f corner = d.position - u * 0.5f - v * 0.5f;
                auto area = std::make_shared<AreaLight>(corner, u, v, L, d.twoSided);
                area->setVisibleToCamera(d.visibleToCamera);
                created = std::move(area);
                break;
            }
            case LightDesc::Type::Spot: {
                std::shared_ptr<const IesProfile> ies;
                if (!d.iesPath.empty()) {
                    std::string err;
                    ies = loadIes(d.iesPath, &err);
                    if (!ies) std::cerr << err << std::endl;
                }
                created = std::make_shared<SpotLight>(d.position, d.target - d.position, L, d.coneAngleDeg,
                                                      d.coneBlend, std::move(ies));
                break;
            }
            case LightDesc::Type::Directional:
                created = std::make_shared<DirectionalLight>(directionalTravelDir(d), L);
                break;
            case LightDesc::Type::Point:
                if (d.radius > 0.0f) {
                    // Aynı şiddet I: radyans L = I / (π r²) (uzaktan görülen disk π r²).
                    auto sphere = std::make_shared<SphereLight>(d.position, d.radius, L / (PI * d.radius * d.radius));
                    sphere->setVisibleToCamera(d.visibleToCamera);
                    created = std::move(sphere);
                } else {
                    created = std::make_shared<PointLight>(d.position, L);
                }
                break;
        }
        if (created) {
            if (!d.lightGroup.empty()) created->setLightGroup(d.lightGroup);
            if (!d.lightLink.isDefault()) created->setLightLink(d.lightLink);
            out.push_back(std::move(created));
        }
    }
    return out;
}

// Dikey gradyan (zenit → ufuk → zemin) ve iki parlak dikdörtgen "pencere".
// Gerçek HDRI olmadan bile krom/cam yüzeylerde okunaklı yansımalar verir.
std::shared_ptr<const Image> makeProceduralSky(const Color3f& zenith, const Color3f& horizon) {
    constexpr int W = 512, H = 256;
    auto img = std::make_shared<Image>(W, H);
    for (int y = 0; y < H; ++y) {
        const float t = static_cast<float>(y) / static_cast<float>(H - 1);
        Color3f c;
        if (t < 0.5f) {
            const float k = t * 2.0f;
            c = zenith * (1.0f - k) + horizon * k;
        } else {
            const float k = (t - 0.5f) * 2.0f;
            c = horizon * (1.0f - 0.65f * k);
        }
        for (int x = 0; x < W; ++x) img->setPixel(x, y, c);
    }
    auto stamp = [&](int x0, int y0, int x1, int y1, const Color3f& c) {
        for (int y = std::max(0, y0); y < std::min(H, y1); ++y)
            for (int x = std::max(0, x0); x < std::min(W, x1); ++x) img->setPixel(x, y, c);
    };
    stamp(W * 40 / 100, H * 14 / 100, W * 56 / 100, H * 34 / 100, Color3f(26.0f, 25.0f, 23.0f));
    stamp(W * 6 / 100, H * 22 / 100, W * 14 / 100, H * 40 / 100, Color3f(9.0f, 10.0f, 12.0f));
    return img;
}

std::shared_ptr<const Image> EnvironmentCache::get(const std::string& path, bool flipX) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const std::string key = flipX ? path + "|flipX" : path;
    auto it = m_images.find(key);
    if (it != m_images.end()) return it->second;
    // Uzantıya göre doğru yükleyici önce denenir; aksi halde .exr için HDR yükleyicisi sahte
    // bir "HDR Load Error" basıyordu. Uzantısı yanlış dosyalar için diğeri yedek kalır.
    std::string ext = pathToUtf8(pathFromUtf8(path).extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::optional<Image> img = ext == ".exr" ? loadImageEXR(path) : loadImageHDR(path);
    if (!img) img = ext == ".exr" ? loadImageHDR(path) : loadImageEXR(path);
    if (!img) return nullptr;
    if (flipX) {
        const int w = img->width();
        for (int y = 0; y < img->height(); ++y)
            for (int x = 0; x < w / 2; ++x) {
                const Color3f left = img->getPixel(x, y);
                img->setPixel(x, y, img->getPixel(w - 1 - x, y));
                img->setPixel(w - 1 - x, y, left);
            }
    }
    auto shared = std::make_shared<const Image>(std::move(*img));
    m_images[key] = shared;
    return shared;
}

std::shared_ptr<const SkyResult> EnvironmentCache::sky(const SkyParams& p) {
    char key[256];
    std::snprintf(key, sizeof(key), "%.4f|%.4f|%.4f|%.4f|%.4f|%.4f|%.4f|%d", p.sunElevationDeg, p.sunAzimuthDeg,
                  p.turbidity, p.ozone, p.groundAlbedo, p.sunSizeDeg, p.sunStrength, p.width);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (const auto& [k, v] : m_skies)
            if (k == key) return v;
    }
    // Hesap kilit dışında (~0.1 s); aynı anda iki iş parçacığı hesaplarsa biri boşa gider.
    auto result = std::make_shared<const SkyResult>(buildPhysicalSky(p));
    std::lock_guard<std::mutex> lock(m_mutex);
    m_skies.emplace_back(key, result);
    if (m_skies.size() > 4) m_skies.erase(m_skies.begin());
    return result;
}

void EnvironmentCache::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_images.clear();
    m_skies.clear();
}

nlohmann::json imagerToJson(const ImagerSettings& s) {
    return {{"bloom", s.bloomIntensity}, {"bloomRadius", s.bloomRadius}, {"bloomThreshold", s.bloomThreshold},
            {"glare", s.glareIntensity}, {"glareBlades", s.glareBlades}, {"glareAngle", s.glareAngleDeg},
            {"glareLength", s.glareLength}, {"whiteBalance", s.whiteBalanceK}, {"tint", s.tint},
            {"saturation", s.saturation}, {"contrast", s.contrast}, {"vignette", s.vignette},
            {"chromaticAberration", s.chromaticAberration}};
}

ImagerSettings imagerFromJson(const nlohmann::json& j) {
    ImagerSettings s;
    if (!j.is_object()) return s;
    s.bloomIntensity = j.value("bloom", s.bloomIntensity);
    s.bloomRadius = std::clamp(j.value("bloomRadius", s.bloomRadius), 0.0f, 1.0f); // dosya başkasından gelebilir
    s.bloomThreshold = j.value("bloomThreshold", s.bloomThreshold);
    s.glareIntensity = j.value("glare", s.glareIntensity);
    s.glareBlades = std::clamp(j.value("glareBlades", s.glareBlades), 0, 64);
    s.glareAngleDeg = j.value("glareAngle", s.glareAngleDeg);
    s.glareLength = std::clamp(j.value("glareLength", s.glareLength), 0.0f, 2.0f);
    s.whiteBalanceK = j.value("whiteBalance", s.whiteBalanceK);
    s.tint = j.value("tint", s.tint);
    s.saturation = j.value("saturation", s.saturation);
    s.contrast = j.value("contrast", s.contrast);
    s.vignette = j.value("vignette", s.vignette);
    s.chromaticAberration = j.value("chromaticAberration", s.chromaticAberration);
    return s;
}

void resolveSunPosition(EnvironmentDesc& env) {
    if (!env.skyFromLocation) return;
    float el = 0.0f, compass = 0.0f;
    solarPosition(env.latitude, env.longitude, env.dayOfYear, env.hour, env.utcOffset, el, compass);
    env.sky.sunElevationDeg = el;
    env.sky.sunAzimuthDeg = compassToSceneAzimuth(compass, env.northOffsetDeg);
}

std::shared_ptr<EnvironmentLight> buildEnvironment(const EnvironmentDesc& descIn, EnvironmentCache& cache) {
    if (descIn.kind == EnvironmentDesc::Kind::Sky) {
        EnvironmentDesc desc = descIn;
        resolveSunPosition(desc);
        auto sky = cache.sky(desc.sky);
        // Gök dünya uzayında kurulur (güneş azimutu mutlak): döndürme uygulanmaz.
        auto light = std::make_shared<EnvironmentLight>(sky->image, 0.0f, desc.intensity * desc.mixGain);
        if (desc.sky.sunElevationDeg > -1.0f) light->setSun(sky->sunDirection, sky->sunCosMax, sky->sunRadiance);
        return light;
    }
    const EnvironmentDesc& desc = descIn;
    std::shared_ptr<const Image> image;
    if (!desc.hdrPath.empty()) image = cache.get(desc.hdrPath, !desc.mirrored);
    if (!image) image = makeProceduralSky(desc.zenith, desc.horizon);
    return std::make_shared<EnvironmentLight>(image, desc.rotationDeg * DEG_TO_RAD, desc.intensity * desc.mixGain);
}

std::vector<StudioPreset> loadStudioPresets(const std::string& dir) {
    namespace fs = std::filesystem;
    using json = nlohmann::json;
    std::vector<StudioPreset> out;
    std::error_code ec;
    std::vector<fs::path> files;
    for (const auto& e : fs::directory_iterator(pathFromUtf8(dir), ec)) {
        if (e.path().extension() == ".json") files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        std::ifstream in(f);
        json j = json::parse(in, nullptr, false);
        if (j.is_discarded() || !j.is_object()) {
            std::cerr << "Studio preset: invalid JSON " << pathToUtf8(f) << std::endl;
            continue;
        }
        StudioPreset p;
        p.id = j.value("id", pathToUtf8(f.stem()));
        p.name = j.value("name", p.id);
        p.description = j.value("description", std::string());
        p.environment = j.value("environment", std::string());
        p.rotationDeg = j.value("rotation", 0.0f);
        p.intensity = j.value("intensity", 1.0f);
        if (j.contains("exposure")) {
            p.exposure = j.value("exposure", 0.0f);
            p.hasExposure = true;
        }
        for (const auto& l : j.value("lights", json::array())) {
            StudioPreset::Rig r;
            const std::string type = l.value("type", std::string("area"));
            r.type = type == "directional" ? LightDesc::Type::Directional
                   : type == "point"       ? LightDesc::Type::Point
                   : type == "spot"        ? LightDesc::Type::Spot
                                           : LightDesc::Type::Area;
            r.name = l.value("name", std::string("Işık"));
            r.azimuthDeg = l.value("azimuth", 0.0f);
            r.elevationDeg = l.value("elevation", 45.0f);
            r.distance = l.value("distance", 2.5f);
            r.size = l.value("size", 1.0f);
            r.intensity = l.value("intensity", 10.0f);
            if (l.contains("color") && l["color"].is_array() && l["color"].size() >= 3)
                r.color = Color3f(l["color"][0].get<float>(), l["color"][1].get<float>(), l["color"][2].get<float>());
            p.lights.push_back(r);
        }
        out.push_back(std::move(p));
    }
    return out;
}

// Işıklar sahnenin sınır küresine göre yerleşir: konum = merkez + R·mesafe·yön,
// boyut = R·size. Mesafe ve boyut birlikte ölçeklendiği için ışığın konudan
// görünen katı açısı (dolayısıyla aydınlatma) sahne ölçeğinden bağımsızdır.
std::vector<LightDesc> placeStudioLights(const StudioPreset& preset, const AABB& sceneBounds,
                                         float azimuthOffsetDeg) {
    Vec3f center(0.0f, 0.5f, 0.0f);
    float radius = 1.0f;
    if (sceneBounds.pMin.x <= sceneBounds.pMax.x) {
        center = sceneBounds.centroid();
        radius = std::max(1e-3f, (sceneBounds.pMax - sceneBounds.pMin).length() * 0.5f);
    }
    std::vector<LightDesc> out;
    for (const auto& r : preset.lights) {
        LightDesc d;
        d.type = r.type;
        d.name = r.name;
        d.color = r.color;
        d.intensity = r.intensity;
        d.azimuthDeg = r.azimuthDeg + azimuthOffsetDeg;
        d.elevationDeg = r.elevationDeg;
        d.position = center + sphericalDir(d.azimuthDeg, r.elevationDeg) * (radius * r.distance);
        d.target = center;
        d.width = d.height = radius * r.size;
        out.push_back(d);
    }
    return out;
}

} // namespace photon

namespace photon {

std::shared_ptr<Scene> buildRenderScene(const SceneGraph& graph, const std::vector<LightDesc>& lights,
                                        const EnvironmentDesc& env, EnvironmentCache& cache, bool isolate,
                                        bool clay, bool hasShutter, float shutterT0, float shutterT1,
                                        const std::vector<std::string>& lightGroups) {
    auto scene = std::make_shared<Scene>();
    // Kil: %60 yansıtan mat açık gri — gölgeler ve yüzey eğrilikleri okunur,
    // renkler/yansımalar dikkati dağıtmaz (stüdyo "clay render" alışkanlığı).
    std::shared_ptr<Material> clayMat;
    if (clay) {
        clayMat = std::make_shared<DisneyMaterial>(Color3f(0.6f), 0.0f, 0.6f, 0.5f);
        scene->retainMaterial(clayMat);
    }
    graph.compileInto(*scene, isolate, clayMat, hasShutter, shutterT0, shutterT1);
    // Otomatik zemin: modellerin altına, sahne boyutunun çok katı genişlikte bir dörtgen.
    if (env.groundEnabled && !graph.empty()) {
        const AABB box = graph.worldBounds();
        if (box.pMin.x <= box.pMax.x) {
            const GroundQuad g = placeGroundUnder(box);
            auto mat = std::make_shared<DisneyMaterial>(env.groundColor, 0.0f, env.groundRoughness, 0.5f);
            const Vec3f p0 = g.corner, p1 = g.corner + g.edgeU, p2 = p1 + g.edgeV, p3 = g.corner + g.edgeV;
            auto mesh = std::make_shared<TriangleMesh>(
                std::vector<Vec3f>{p0, p1, p2, p3}, std::vector<Vec3f>{}, std::vector<Vec2f>{},
                std::vector<uint32_t>{0, 2, 1, 0, 3, 2}, mat.get());
            scene->retainMaterial(mat);
            scene->tagShape(mesh.get(), kGroundNodeUid);
            scene->setShapeName(mesh.get(), "Zemin");
            if (env.groundShadowOnly) scene->setShadowCatcher(mesh.get());
            scene->addShape(mesh);
        }
    }
    for (const auto& l : buildLights(lights)) scene->addLight(l);
    // Yoğunluğu 0 olan ortam hiç ışık vermez ve görünmez (eval · 0): sahneye eklenmez. Eklenirse
    // ışık seçicideki düzgün pay yüzünden NEE örneklerinin bir kısmı boşa gider ve kaçan her ışın
    // siyah bir harita için atan2/acos + çift doğrusal okuma öder (Cornell tipi kapalı sahneler).
    scene->reserveLightGroups(lightGroups);
    if (env.intensity * env.mixGain > 0.0f) scene->setEnvironment(buildEnvironment(env, cache));
    scene->setBackground(env.background);
    scene->buildAccelerator();
    return scene;
}

} // namespace photon
