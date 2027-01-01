// photon_c.cpp — PhotonEngine C99/C++ ABI uygulaması (bkz. photon_c.h).
#define PHOTON_C_EXPORTS
#include "python/photon_c.h"

#include "camera/perspective_camera.h"
#include "core/image/tone_mapping.h"
#include "core/image/image.h"
#include "core/image/image_io.h"
#include "core/math/constants.h"
#include "core/math/vec.h"
#include "engine/render_settings.h"
#include "engine/renderer.h"
#include "engine/scene.h"
#include "geometry/sphere.h"
#include "geometry/mesh.h"
#include "lights/area_light.h"
#include "lights/environment_light.h"
#include "materials/disney.h"
#include "scene/document.h"
#include "scene/model_import.h"
#include "scene/package.h"
#include "scene/project_io.h"
#include "scene/scene_graph.h"

#include <algorithm>
#include <cmath>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace photon;

namespace {

thread_local std::string gLastError;

void clearError() { gLastError.clear(); }

int fail(const std::string& msg) {
    gLastError = msg;
    return 0;
}

std::string lowerExtension(const std::string& path) {
    std::string ext = std::filesystem::path(path).extension().string();
    for (char& c : ext)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return ext;
}

} // namespace

struct PhotonScene {
    SceneGraph graph;
    ProjectData project;
    EnvironmentCache envCache;
    std::vector<std::shared_ptr<Shape>> extraShapes;
    std::vector<std::shared_ptr<const Material>> extraMaterials;
    std::vector<std::shared_ptr<Light>> extraLights;
    std::shared_ptr<EnvironmentLight> overrideEnv;

    Vec3f camEye{0.0f, 1.5f, 4.0f};
    Vec3f camTarget{0.0f, 0.5f, 0.0f};
    Vec3f camUp{0.0f, 1.0f, 0.0f};
    float camFovDeg = 45.0f;
    bool hasLoadedProject = false;

    std::shared_ptr<Scene> compileScene() {
        std::shared_ptr<Scene> scene;
        if (hasLoadedProject) {
            scene = buildRenderScene(graph, project.lights, project.environment, envCache, /*isolate=*/false);
        } else {
            scene = std::make_shared<Scene>();
            if (!graph.root()->children.empty()) {
                auto graphScene = buildRenderScene(graph, project.lights, project.environment, envCache, false);
                scene = std::move(graphScene);
            }
        }
        bool addedAny = false;
        for (const auto& mat : extraMaterials) scene->retainMaterial(mat);
        for (const auto& sh : extraShapes) {
            scene->addShape(sh);
            addedAny = true;
        }
        for (const auto& l : extraLights) {
            scene->addLight(l);
            addedAny = true;
        }
        if (overrideEnv) scene->setEnvironment(overrideEnv);
        if (addedAny || !hasLoadedProject) scene->buildAccelerator();
        return scene;
    }

    Image renderInternal(int width, int height, int spp, int maxBounces, int denoise) {
        auto scene = compileScene();
        const float aspect = static_cast<float>(width) / static_cast<float>(height);
        PerspectiveCamera camera(camEye, camTarget, camUp, camFovDeg, aspect);
        RenderSettings settings;
        settings.width = width;
        settings.height = height;
        settings.samplesPerPixel = std::max(1, spp);
        settings.maxBounces = std::max(1, maxBounces);
        settings.denoiseEnabled = (denoise != 0);
        Renderer renderer;
        return renderer.render(*scene, camera, settings);
    }
};

extern "C" {

PHOTON_C_API const char* photon_version(void) { return PHOTON_VERSION; }

PHOTON_C_API const char* photon_last_error(void) { return gLastError.c_str(); }

PHOTON_C_API PhotonScene* photon_scene_create(void) {
    clearError();
    try {
        return new PhotonScene();
    } catch (const std::exception& e) {
        gLastError = e.what();
        return nullptr;
    }
}

PHOTON_C_API void photon_scene_destroy(PhotonScene* scene) {
    clearError();
    delete scene;
}

PHOTON_C_API int photon_scene_load_file(PhotonScene* scene, const char* path) {
    clearError();
    if (!scene || !path || !path[0]) return fail("photon_scene_load_file: geçersiz argüman");
    try {
        const std::string p(path);
        const std::string ext = lowerExtension(p);
        std::string err;
        if (ext == ".photon") {
            if (!loadProject(p, scene->graph, scene->project, &err))
                return fail(err.empty() ? "Proje yüklenemedi: " + p : err);
            scene->hasLoadedProject = true;
            return 1;
        }
        if (ext == ".photonpack") {
            if (!loadPackage(p, scene->graph, scene->project, &err))
                return fail(err.empty() ? "Paket yüklenemedi: " + p : err);
            scene->hasLoadedProject = true;
            return 1;
        }
        ModelImportOptions opts;
        ImportExtras extras;
        auto node = importModelFile(p, &err, opts, nullptr, &extras);
        if (!node) return fail(err.empty() ? "Model yüklenemedi: " + p : err);
        scene->graph.root()->addChild(std::move(node));
        for (const auto& l : extras.lights) scene->project.lights.push_back(l);
        if (extras.environment) scene->project.environment = *extras.environment;
        scene->hasLoadedProject = true;
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

PHOTON_C_API int photon_scene_add_sphere(PhotonScene* scene,
                                         float cx, float cy, float cz, float radius,
                                         float r, float g, float b,
                                         float metallic, float roughness) {
    clearError();
    if (!scene || !(radius > 0.0f) || !std::isfinite(radius))
        return fail("photon_scene_add_sphere: geçersiz sahne veya yarıçap");
    try {
        auto mat = std::make_shared<DisneyMaterial>(
            Color3f(r, g, b).clamp(0.0f, 1.0f),
            std::clamp(metallic, 0.0f, 1.0f),
            std::clamp(roughness, 0.02f, 1.0f), 0.5f);
        auto sph = std::make_shared<Sphere>(Vec3f(cx, cy, cz), radius, mat.get());
        scene->extraMaterials.push_back(mat);
        scene->extraShapes.push_back(sph);
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

PHOTON_C_API int photon_scene_add_plane(PhotonScene* scene,
                                        float y, float halfSize,
                                        float r, float g, float b,
                                        float metallic, float roughness) {
    clearError();
    if (!scene || !(halfSize > 0.0f) || !std::isfinite(halfSize))
        return fail("photon_scene_add_plane: geçersiz sahne veya boyut");
    try {
        auto mat = std::make_shared<DisneyMaterial>(
            Color3f(r, g, b).clamp(0.0f, 1.0f),
            std::clamp(metallic, 0.0f, 1.0f),
            std::clamp(roughness, 0.02f, 1.0f), 0.5f);
        std::vector<Vec3f> pos = {
            {-halfSize, y, -halfSize},
            {-halfSize, y, halfSize},
            {halfSize, y, halfSize},
            {halfSize, y, -halfSize},
        };
        std::vector<Vec3f> nrm(4, Vec3f(0.0f, 1.0f, 0.0f));
        std::vector<Vec2f> uvs = {{0.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f}};
        std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
        auto mesh = std::make_shared<TriangleMesh>(std::move(pos), std::move(nrm), std::move(uvs), std::move(idx), mat.get());
        scene->extraMaterials.push_back(mat);
        scene->extraShapes.push_back(mesh);
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

PHOTON_C_API int photon_scene_add_area_light(PhotonScene* scene,
                                             float px, float py, float pz,
                                             float ux, float uy, float uz,
                                             float vx, float vy, float vz,
                                             float r, float g, float b,
                                             int twoSided) {
    clearError();
    if (!scene) return fail("photon_scene_add_area_light: NULL sahne");
    try {
        Vec3f u(ux, uy, uz), v(vx, vy, vz);
        if (u.cross(v).lengthSquared() < 1e-12f)
            return fail("photon_scene_add_area_light: sıfır alanlı dikdörtgen");
        auto light = std::make_shared<AreaLight>(
            Vec3f(px, py, pz), u, v,
            Color3f(std::max(0.0f, r), std::max(0.0f, g), std::max(0.0f, b)),
            twoSided != 0);
        scene->extraLights.push_back(light);
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

PHOTON_C_API int photon_scene_set_environment(PhotonScene* scene,
                                              float r, float g, float b, float intensity) {
    clearError();
    if (!scene) return fail("photon_scene_set_environment: NULL sahne");
    try {
        auto img = std::make_shared<Image>(4, 2);
        const Color3f col(std::max(0.0f, r), std::max(0.0f, g), std::max(0.0f, b));
        for (int y = 0; y < 2; ++y)
            for (int x = 0; x < 4; ++x) img->setPixel(x, y, col);
        scene->overrideEnv = std::make_shared<EnvironmentLight>(img, 0.0f, std::max(0.0f, intensity));
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

PHOTON_C_API int photon_scene_set_environment_hdr(PhotonScene* scene,
                                                  const char* hdrPath,
                                                  float rotationDeg,
                                                  float intensity) {
    clearError();
    if (!scene || !hdrPath || !hdrPath[0]) return fail("photon_scene_set_environment_hdr: geçersiz yol");
    try {
        auto img = scene->envCache.get(hdrPath, true);
        if (!img || img->width() <= 0 || img->height() <= 0) return fail(std::string("HDR ortam yüklenemedi: ") + hdrPath);
        scene->overrideEnv = std::make_shared<EnvironmentLight>(
            img, rotationDeg * DEG_TO_RAD, std::max(0.0f, intensity));
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

PHOTON_C_API int photon_scene_set_camera(PhotonScene* scene,
                                         float ex, float ey, float ez,
                                         float tx, float ty, float tz,
                                         float ux, float uy, float uz,
                                         float fovDeg) {
    clearError();
    if (!scene) return fail("photon_scene_set_camera: NULL sahne");
    scene->camEye = Vec3f(ex, ey, ez);
    scene->camTarget = Vec3f(tx, ty, tz);
    scene->camUp = Vec3f(ux, uy, uz);
    scene->camFovDeg = std::clamp(fovDeg, 1.0f, 175.0f);
    return 1;
}

PHOTON_C_API int photon_render_to_png(PhotonScene* scene, const char* path,
                                      int width, int height, int spp, int maxBounces,
                                      float exposure, int denoise) {
    clearError();
    if (!scene || !path || !path[0] || width <= 0 || height <= 0)
        return fail("photon_render_to_png: geçersiz parametre");
    try {
        const Image img = scene->renderInternal(width, height, spp, maxBounces, denoise);
        if (!saveImagePNG(img, path, ToneMapOperator::AgX, exposure))
            return fail(std::string("PNG yazılamadı: ") + path);
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

PHOTON_C_API int photon_render_to_exr(PhotonScene* scene, const char* path,
                                      int width, int height, int spp, int maxBounces,
                                      int denoise) {
    clearError();
    if (!scene || !path || !path[0] || width <= 0 || height <= 0)
        return fail("photon_render_to_exr: geçersiz parametre");
    try {
        const Image img = scene->renderInternal(width, height, spp, maxBounces, denoise);
        if (!saveImageEXR(img, path))
            return fail(std::string("EXR yazılamadı: ") + path);
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

PHOTON_C_API int photon_render_to_rgb_buffer(PhotonScene* scene,
                                             int width, int height, int spp, int maxBounces,
                                             float exposure, int denoise,
                                             float* outRgb) {
    clearError();
    if (!scene || !outRgb || width <= 0 || height <= 0)
        return fail("photon_render_to_rgb_buffer: geçersiz parametre");
    try {
        const Image img = scene->renderInternal(width, height, spp, maxBounces, denoise);
        const float scale = std::pow(2.0f, exposure);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const Color3f c = img.getPixel(x, y) * scale;
                const size_t idx = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 3;
                outRgb[idx + 0] = c.r;
                outRgb[idx + 1] = c.g;
                outRgb[idx + 2] = c.b;
            }
        }
        return 1;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

} // extern "C"
