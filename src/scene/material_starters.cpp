// material_starters.cpp — Başlangıç malzemeleri tablosu.
#include "scene/material_starters.h"

#include "core/platform/path.h"

#include <filesystem>

namespace photon {

std::vector<MaterialStarter> materialStarters(const std::string& textureDir) {
    std::vector<MaterialStarter> out;
    auto add = [&](const char* id, const char* name, const char* hint, auto&& setup) {
        MaterialStarter s;
        s.hint = hint;
        s.preset.id = std::string("start_") + id;
        s.preset.name = name;
        s.preset.category = "Benim";
        setup(s.preset);
        for (const auto& [key, map] : presetMapSlots(std::as_const(s.preset))) {
            std::error_code ec;
            if (!map.empty() && !std::filesystem::exists(pathFromUtf8(map), ec)) return;
        }
        out.push_back(std::move(s));
    };
    auto maps = [&](MaterialPreset& p, const std::string& stem) {
        const std::filesystem::path dir = pathFromUtf8(textureDir);
        p.albedoMap = pathToUtf8(dir / (stem + "_diff_1k.jpg"));
        p.normalMap = pathToUtf8(dir / (stem + "_nor_gl_1k.jpg"));
        p.roughnessMap = pathToUtf8(dir / (stem + "_rough_1k.jpg"));
    };
    add("plastic", "Plastik", "Kasa, düğme, oyuncak", [](MaterialPreset& p) { p.baseColor = Color3f(0.75f, 0.06f, 0.04f), p.roughness = 0.28f; });
    add("metal", "Metal", "Çelik, alüminyum, altın", [](MaterialPreset& p) { p.baseColor = Color3f(0.91f, 0.92f, 0.92f), p.metallic = 1.0f, p.roughness = 0.24f; });
    add("brushed", "Fırçalanmış metal", "Yönlü parlama", [](MaterialPreset& p) {
        p.baseColor = Color3f(0.80f, 0.62f, 0.42f), p.metallic = 1.0f, p.roughness = 0.34f, p.anisotropy = 0.8f;
    });
    add("paint", "Araç boyası", "Metalik pullu, vernikli", [](MaterialPreset& p) {
        p.baseColor = Color3f(0.02f, 0.09f, 0.32f), p.metallic = 0.4f, p.roughness = 0.4f, p.clearCoat = 1.0f, p.clearCoatRoughness = 0.02f;
        p.flakeDensity = 0.35f, p.flakeSize = 0.012f, p.flakeRoughness = 0.3f, p.flakeColor = Color3f(0.35f, 0.5f, 0.9f);
    });
    add("glass", "Cam", "Şişe, ekran, kristal", [](MaterialPreset& p) { p.kind = MaterialKind::Glass, p.baseColor = Color3f(1.0f), p.roughness = 0.0f, p.ior = 1.5f; });
    add("ceramic", "Seramik", "Porselen, sırlı yüzey", [](MaterialPreset& p) {
        p.baseColor = Color3f(0.86f, 0.84f, 0.80f), p.roughness = 0.45f, p.clearCoat = 1.0f, p.clearCoatRoughness = 0.04f;
    });
    add("rubber", "Kauçuk", "Lastik, tutamak", [](MaterialPreset& p) { p.baseColor = Color3f(0.022f), p.roughness = 0.72f, p.specular = 0.4f, p.diffuseRoughness = 0.5f; });
    add("wood", "Ahşap", "Doku haritalı", [&](MaterialPreset& p) { maps(p, "wood_table_001"), p.baseColor = Color3f(1.0f); });
    add("leather", "Deri", "Doku haritalı", [&](MaterialPreset& p) { maps(p, "leather_red_03"), p.baseColor = Color3f(1.0f), p.texScale = 2.0f, p.pbr.tint = Color3f(0.75f, 0.38f, 0.19f); });
    add("fabric", "Kumaş", "Doku haritalı, yumuşak kenar", [&](MaterialPreset& p) {
        maps(p, "fabric_pattern_07"), p.baseColor = Color3f(1.0f), p.texScale = 2.0f, p.sheen = 0.5f, p.diffuseRoughness = 0.6f;
    });
    add("wax", "Mum, sabun, jöle", "Işık içine işler", [](MaterialPreset& p) {
        p.baseColor = Color3f(0.90f, 0.70f, 0.42f), p.roughness = 0.38f, p.subsurface = 1.0f, p.subsurfaceRadius = Color3f(1.0f, 0.55f, 0.3f), p.subsurfaceScale = 0.12f;
    });
    add("pearl", "Yanardöner", "Sedef, oje, kaplama", [](MaterialPreset& p) {
        p.baseColor = Color3f(0.55f, 0.55f, 0.60f), p.metallic = 1.0f, p.roughness = 0.2f, p.thinFilmThickness = 420.0f, p.thinFilmIor = 1.8f;
    });
    add("light", "Işıklı", "Ekran, LED, neon", [](MaterialPreset& p) { p.baseColor = Color3f(1.0f, 0.62f, 0.28f), p.emissive = 3.0f; });
    add("blank", "Boş", "Nötr gri, her ayar sıfır", [](MaterialPreset& p) { p.baseColor = Color3f(0.5f), p.roughness = 0.5f; });
    return out;
}

} // namespace photon
