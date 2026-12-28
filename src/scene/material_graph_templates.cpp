// material_graph_templates.cpp — Hazır düğüm grafikleri. Hepsi desenlerden kuruludur (dosya istemez), karoları
// dikişsizdir ve atölyede açılıp değiştirilebilir. Malzeme ayarları (metal, vernik) kaydırıcılardadır.
#include "scene/material_graph.h"

namespace photon {

namespace {

/// Grafiği kısa yazmak için: düğüm ekle, ayarla, bağla.
struct Maker {
    std::shared_ptr<MaterialGraph> g = emptyMaterialGraph();
    struct Set {
        const char* key;
        float value;
        Set(const char* k, double v) : key(k), value(static_cast<float>(v)) {}
    };

    int node(const char* type, std::initializer_list<Set> values = {}) {
        const int id = g->add(type);
        for (const Set& s : values) g->set(id, s.key, s.value);
        return id;
    }
    int solid(float r, float gr, float b) {
        const int id = g->add("color");
        g->set(id, "color", Color3f(r, gr, b));
        return id;
    }
    struct Stop {
        float at;
        Color3f color;
    };
    int ramp(int from, const char* out, std::initializer_list<Stop> stops, int interp = 0) {
        const int id = node("ramp", {{"count", static_cast<float>(stops.size())}, {"interp", static_cast<float>(interp)}});
        int i = 0;
        for (const Stop& s : stops) {
            g->set(id, "p" + std::to_string(i), s.at);
            g->set(id, "c" + std::to_string(i++), s.color);
        }
        g->connect(from, out, id, "t");
        return id;
    }
    /// Renk karışımı; @p mask değer çıktısı.
    int mix(int a, int b, int mask, const char* out, int mode = 0) {
        const int id = node("mix", {{"mode", static_cast<float>(mode)}});
        g->connect(a, first(a), id, "a");
        g->connect(b, first(b), id, "b");
        if (mask) g->connect(mask, out, id, "fac");
        return id;
    }
    int levels(int from, const char* out, float lo, float hi) {
        const int id = node("levels", {{"outLow", lo}, {"outHigh", hi}});
        g->connect(from, out, id, "in");
        return id;
    }
    /// a·wa + b·wb: kabartma katmanları.
    int sum(int a, const char* outA, float wa, int b, const char* outB, float wb) {
        const int x = node("math", {{"b", wa}}), y = node("math", {{"b", wb}}), s = node("math", {{"op", 0.0f}});
        g->connect(a, outA, x, "a");
        g->connect(b, outB, y, "a");
        g->connect(x, "value", s, "a");
        g->connect(y, "value", s, "b");
        return s;
    }
    const char* first(int id) const { return graphNodeDef(g->find(id)->type)->outputs.front().key; }
    void out(const char* slot, int from, const char* port = nullptr) { g->connect(from, port ? port : first(from), g->output(), slot); }
};

std::vector<MaterialStarter> makeTemplates() {
    std::vector<MaterialStarter> list;
    auto add = [&](const char* id, const char* name, const char* hint, const char* tags, auto&& build) {
        MaterialPreset p;
        p.baseColor = Color3f(0.8f);
        Maker m;
        build(m, p);
        layoutMaterialGraph(*m.g);
        // Yuvaların çarpanları nötr; sonra şablonun kendi güçleri.
        DisneyMaterial d(p.baseColor, p.metallic, p.roughness, p.specular);
        d.setClearCoat(p.clearCoat);
        d.setClearCoatRoughness(p.clearCoatRoughness);
        d.setAnisotropy(p.anisotropy);
        d.setSheen(p.sheen);
        d.setPbrMaps(p.pbr);
        for (const TextureSlot s : graphDrivenSlots(*m.g)) openGraphSlot(d, s);
        MaterialPreset r = MaterialLibrary::presetFromMaterial(d, name);
        r.id = std::string("graph_") + id;
        r.category = "Benim";
        r.tags = {tags};
        r.texScale = p.texScale;
        r.graph = m.g;
        list.push_back({hint, std::move(r)});
    };
    using C = Color3f;
    add("brick", "Tuğla duvar", "Derz, renk farkı, kabartma", "brick wall", [](Maker& m, MaterialPreset& p) {
        const int bend = m.node("warp", {{"amount", 0.012f}, {"scale", 8}});
        const int b = m.node("bricks", {{"cols", 4}, {"rows", 10}, {"gap", 0.12f}, {"soft", 0.16f}});
        m.g->connect(bend, "uv", b, "uv");
        const int grit = m.node("noise", {{"scale", 14}, {"detail", 7}, {"rough", 0.6f}});
        const int tone = m.ramp(b, "random", {{0.0f, C(0.20f, 0.045f, 0.025f)}, {0.5f, C(0.36f, 0.09f, 0.045f)}, {1.0f, C(0.46f, 0.15f, 0.08f)}});
        const int dirty = m.mix(tone, grit, 0, nullptr, 5);
        m.out("albedo", m.mix(m.solid(0.40f, 0.38f, 0.34f), dirty, b, "mask"));
        m.out("roughness", m.levels(grit, "value", 0.7f, 0.95f));
        m.out("bump", m.sum(b, "mask", 0.75f, grit, "value", 0.25f));
        p.pbr.bumpStrength = 1.4f;
    });
    add("tiles", "Fayans", "Sırlı karo, renk çeşitliliği", "ceramic tile bathroom", [](Maker& m, MaterialPreset& p) {
        const int b = m.node("bricks", {{"cols", 6}, {"rows", 6}, {"offset", 0.0f}, {"gap", 0.05f}, {"soft", 0.10f}});
        const int tone = m.ramp(b, "random", {{0.0f, C(0.02f, 0.13f, 0.15f)}, {0.6f, C(0.05f, 0.27f, 0.28f)}, {1.0f, C(0.16f, 0.42f, 0.40f)}});
        m.out("albedo", m.mix(m.solid(0.62f, 0.60f, 0.56f), tone, b, "mask"));
        m.out("roughness", m.levels(b, "mask", 0.85f, 0.07f));
        m.out("bump", b, "mask");
        p.pbr.bumpStrength = 0.8f;
    });
    add("parquet", "Ahşap parke", "Tahta tahta değişen damar", "wood plank floor", [](Maker& m, MaterialPreset& p) {
        const int b = m.node("bricks", {{"cols", 2}, {"rows", 8}, {"offset", 0.37f}, {"gap", 0.02f}, {"soft", 0.03f}});
        const int bend = m.node("warp", {{"amount", 0.05f}, {"scale", 2}});
        const int grain = m.node("noise", {{"scale", 10}, {"stretch", 40}, {"detail", 6}, {"rough", 0.62f}, {"warp", 0.5f}});
        m.g->connect(bend, "uv", grain, "uv");
        const int wood = m.ramp(grain, "value", {{0.15f, C(0.11f, 0.045f, 0.018f)}, {0.5f, C(0.27f, 0.13f, 0.055f)}, {0.9f, C(0.42f, 0.23f, 0.11f)}});
        const int plank = m.mix(wood, m.levels(b, "random", 0.45f, 1.0f), 0, nullptr, 1);
        m.g->set(plank, "fac", 1.0f);
        m.out("albedo", m.mix(m.solid(0.03f, 0.015f, 0.008f), plank, b, "mask"));
        m.out("roughness", m.levels(grain, "value", 0.52f, 0.34f));
        m.out("bump", m.sum(b, "mask", 0.85f, grain, "value", 0.15f));
        p.pbr.bumpStrength = 0.6f;
    });
    add("marble", "Mermer", "Cilalı, damarlı", "marble stone polished", [](Maker& m, MaterialPreset& p) {
        const int bend = m.node("warp", {{"amount", 0.32f}, {"scale", 2}, {"detail", 5}});
        const int vein = m.node("noise", {{"scale", 3}, {"detail", 6}, {"rough", 0.45f}, {"kind", 2}, {"seed", 4}});
        m.g->connect(bend, "uv", vein, "uv");
        const int cloud = m.node("noise", {{"scale", 4}, {"detail", 5}, {"seed", 11}});
        const int stone = m.ramp(vein, "value", {{0.0f, C(0.84f, 0.83f, 0.80f)}, {0.58f, C(0.76f, 0.75f, 0.73f)}, {0.80f, C(0.36f, 0.36f, 0.37f)}, {1.0f, C(0.10f, 0.10f, 0.12f)}});
        const int soft = m.mix(stone, m.levels(cloud, "value", 0.72f, 1.0f), 0, nullptr, 1);
        m.g->set(soft, "fac", 1.0f);
        m.out("albedo", soft);
        m.out("roughness", m.levels(vein, "value", 0.09f, 0.22f));
        p.clearCoat = 0.0f;
    });
    add("terrazzo", "Terrazzo", "Mozaik taneli zemin", "terrazzo chips floor", [](Maker& m, MaterialPreset&) {
        const int c = m.node("cells", {{"scale", 16}});
        const int chip = m.node("threshold", {{"level", 0.34f}, {"soft", 0.05f}});
        m.g->connect(c, "edge", chip, "in");
        const int tone = m.ramp(c, "random", {{0.0f, C(0.70f, 0.66f, 0.60f)}, {0.35f, C(0.42f, 0.16f, 0.09f)}, {0.55f, C(0.12f, 0.17f, 0.16f)}, {0.75f, C(0.55f, 0.42f, 0.24f)}, {0.9f, C(0.05f, 0.05f, 0.055f)}}, 2);
        m.out("albedo", m.mix(m.solid(0.74f, 0.72f, 0.67f), tone, chip, "value"));
        m.out("roughness", m.levels(chip, "value", 0.32f, 0.12f));
    });
    add("wornpaint", "Aşınmış boya", "Altından metal çıkan boya", "worn painted metal chipped", [](Maker& m, MaterialPreset& p) {
        const int wear = m.node("noise", {{"scale", 5}, {"detail", 9}, {"rough", 0.62f}, {"warp", 0.4f}});
        const int bare = m.node("threshold", {{"level", 0.66f}, {"soft", 0.03f}});
        m.g->connect(wear, "value", bare, "in");
        const int scratch = m.node("scratches", {{"density", 12}, {"width", 1.6f}});
        const int mask = m.node("math", {{"op", 6}});
        m.g->connect(bare, "value", mask, "a");
        m.g->connect(scratch, "value", mask, "b");
        m.out("albedo", m.mix(m.solid(0.03f, 0.17f, 0.20f), m.solid(0.56f, 0.55f, 0.53f), mask, "value"));
        m.out("metalness", mask);
        m.out("roughness", m.levels(wear, "value", 0.5f, 0.28f));
        const int height = m.node("invert");
        m.g->connect(mask, "value", height, "color");
        m.out("bump", height);
        p.pbr.bumpStrength = 0.5f;
    });
    add("rust", "Paslı metal", "Pas lekeleri, matlaşan yüzey", "rust corroded iron steel", [](Maker& m, MaterialPreset& p) {
        const int spread = m.node("noise", {{"scale", 4}, {"detail", 9}, {"rough", 0.6f}, {"warp", 0.7f}, {"seed", 3}});
        const int mask = m.node("threshold", {{"level", 0.5f}, {"soft", 0.18f}});
        m.g->connect(spread, "value", mask, "in");
        const int grain = m.node("noise", {{"scale", 24}, {"detail", 6}, {"rough", 0.7f}, {"seed", 8}});
        const int rust = m.ramp(grain, "value", {{0.2f, C(0.07f, 0.018f, 0.008f)}, {0.55f, C(0.26f, 0.075f, 0.02f)}, {0.9f, C(0.48f, 0.19f, 0.05f)}});
        m.out("albedo", m.mix(m.solid(0.42f, 0.41f, 0.40f), rust, mask, "value"));
        const int clean = m.node("invert");
        m.g->connect(mask, "value", clean, "color");
        m.out("metalness", clean);
        m.out("roughness", m.levels(mask, "value", 0.32f, 0.92f));
        const int height = m.node("math");
        m.g->connect(mask, "value", height, "a");
        m.g->connect(grain, "value", height, "b");
        m.out("bump", height);
        p.pbr.bumpStrength = 0.9f;
    });
    add("brushedsteel", "Fırçalı çelik", "Yönlü ince çizgiler", "brushed steel aluminium", [](Maker& m, MaterialPreset& p) {
        const int n = m.node("noise", {{"scale", 48}, {"stretch", 64}, {"detail", 4}, {"rough", 0.6f}});
        m.out("roughness", m.levels(n, "value", 0.2f, 0.46f));
        m.out("bump", n);
        p.baseColor = C(0.77f, 0.78f, 0.78f);
        p.metallic = 1.0f;
        p.anisotropy = 0.5f;
        p.pbr.bumpStrength = 0.08f;
    });
    add("carbon", "Karbon elyaf", "Dimi örgü, parlak vernik", "carbon fiber composite", [](Maker& m, MaterialPreset& p) {
        const int w = m.node("weave", {{"count", 32}, {"kind", 1}});
        const int tone = m.levels(w, "mask", 0.35f, 1.0f), shade = m.node("math");
        m.g->connect(w, "height", shade, "a");
        m.g->connect(tone, "value", shade, "b");
        m.out("albedo", m.ramp(shade, "value", {{0.0f, C(0.003f, 0.003f, 0.003f)}, {1.0f, C(0.075f, 0.077f, 0.08f)}}));
        m.out("roughness", m.levels(w, "mask", 0.42f, 0.28f));
        m.out("bump", w, "height");
        p.clearCoat = 1.0f;
        p.clearCoatRoughness = 0.02f;
        p.pbr.bumpStrength = 0.35f;
    });
    add("fabric", "Dokuma kumaş", "İki renk iplik", "woven cloth textile", [](Maker& m, MaterialPreset& p) {
        const int w = m.node("weave", {{"count", 48}});
        const int fuzz = m.node("noise", {{"scale", 60}, {"detail", 4}, {"rough", 0.7f}});
        const int yarn = m.mix(m.solid(0.055f, 0.085f, 0.16f), m.solid(0.42f, 0.40f, 0.35f), w, "mask");
        const int shade = m.mix(yarn, m.levels(w, "height", 0.25f, 1.0f), 0, nullptr, 1);
        m.g->set(shade, "fac", 1.0f);
        m.out("albedo", shade);
        m.out("bump", m.sum(w, "height", 0.8f, fuzz, "value", 0.2f));
        p.roughness = 0.9f;
        p.sheen = 0.45f;
        p.pbr.bumpStrength = 0.9f;
    });
    add("perforated", "Delikli sac", "Gerçek delikler", "perforated metal mesh grille speaker", [](Maker& m, MaterialPreset& p) {
        const int dots = m.node("dots", {{"cols", 14}, {"rows", 16}, {"offset", 0.5f}, {"size", 0.62f}, {"soft", 0.04f}});
        const int solid = m.node("invert");
        m.g->connect(dots, "mask", solid, "color");
        m.out("opacity", solid);
        p.baseColor = C(0.62f, 0.62f, 0.63f);
        p.metallic = 1.0f;
        p.roughness = 0.32f;
    });
    return list;
}

} // namespace

const std::vector<MaterialStarter>& materialGraphTemplates() {
    static const std::vector<MaterialStarter> list = makeTemplates();
    return list;
}

} // namespace photon
