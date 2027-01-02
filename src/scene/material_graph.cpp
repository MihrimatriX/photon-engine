// material_graph.cpp — Düğüm tanımları, grafik işlemleri (bağ, silme, yerleşim, JSON) ve malzemeye uygulama.
// Hesap ve pişirme material_graph_bake.cpp'de, hazır grafikler material_graph_templates.cpp'dedir.
#include "scene/material_graph.h"

#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "core/platform/path.h"
#include "io/graph_functions.h"
#include "scene/texture_set.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <set>

namespace photon {

using json = nlohmann::json;
using mtlx::Value;

// ── Düğüm türleri ────────────────────────────────────────────────────────

namespace {

using Kind = GraphParam::Kind;

Value num(float v) { return Value::splat(v); }
Value rgb(float r, float g, float b) { return Value{{r, g, b, 0.0f}}; }

GraphParam uvPin() { return {"uv", "UV", Kind::Uv, {}, 0, 1, true, "Bağlanmazsa dokunun kendi UV'si kullanılır", {}}; }
GraphParam slider(const char* key, const char* name, float def, float lo, float hi, const char* tip = nullptr, bool pin = false) { return {key, name, Kind::Slider, num(def), lo, hi, pin, tip, {}}; }
GraphParam integer(const char* key, const char* name, int def, int lo, int hi, const char* tip = nullptr) {
    return {key, name, Kind::Integer, num(static_cast<float>(def)), static_cast<float>(lo), static_cast<float>(hi), false, tip, {}};
}
GraphParam choice(const char* key, const char* name, std::vector<const char*> options, const char* tip = nullptr, int def = 0) {
    const float last = static_cast<float>(options.size() - 1);
    return {key, name, Kind::Choice, num(static_cast<float>(def)), 0.0f, last, false, tip, std::move(options)};
}
GraphParam toggle(const char* key, const char* name, bool def, const char* tip = nullptr) { return {key, name, Kind::Toggle, num(def ? 1.0f : 0.0f), 0, 1, false, tip, {}}; }
GraphParam color(const char* key, const char* name, Value def, const char* tip = nullptr) { return {key, name, Kind::Color, def, 0, 1, true, tip, {}}; }
GraphParam seed() { return integer("seed", "Tohum", 0, 0, 999, "Aynı ayarlarla başka bir dağılım"); }

std::vector<GraphNodeDef> makeDefs() {
    std::vector<GraphNodeDef> d;
    {
        GraphNodeDef out{"output", "Malzeme", "", "Sonuç: bağlanan girişler malzemenin dokusu olur", "", {}, {}};
        for (const GraphSlotPin& s : graphSlotPins())
            out.params.push_back({s.key, textureSlotName(s.slot), s.type == PinType::Color ? Kind::Color : Kind::Slider, num(0.0f), 0, 1, true, nullptr, {}});
        out.params.push_back(toggle("all", "Bütün yuvalar", false, "Az kullanılan yuvaları da göster (yansıma, vernik, geçirgenlik, AO…)"));
        d.push_back(std::move(out));
    }
    // ── Kaynak ──
    d.push_back({"image", "Doku", "Kaynak", "Resim dosyası; kanalları ayrı ayrı", "image texture bitmap resim harita gorsel",
                 {uvPin(), choice("space", "Okunuş", {"Otomatik", "Renk (sRGB)", "Veri (doğrusal)"}, "Renk dokuları sRGB, pürüzlülük ve normal gibi veriler doğrusal okunur. Otomatik, dosya adından anlar")},
                 {{"color", "Renk", PinType::Color}, {"r", "R", PinType::Value}, {"g", "G", PinType::Value}, {"b", "B", PinType::Value}, {"a", "Alfa", PinType::Value}}});
    d.push_back({"color", "Renk", "Kaynak", "Tek renk", "color constant sabit solid", {[] { GraphParam p = color("color", "Renk", rgb(0.6f, 0.6f, 0.6f)); p.pin = false; return p; }()}, {{"color", "Renk", PinType::Color}}});
    d.push_back({"value", "Değer", "Kaynak", "Tek sayı", "value float constant sabit sayi", {slider("value", "Değer", 0.5f, 0.0f, 1.0f)}, {{"value", "Değer", PinType::Value}}});
    // ── Desen ──
    d.push_back({"noise", "Gürültü", "Desen", "Bulut, leke, kir, mermer damarı", "noise perlin fbm fractal cloud bulut leke kir",
                 {uvPin(), integer("scale", "Ölçek", 6, 1, 256, "Karodaki benek sayısı"),
                  integer("stretch", "Uzatma", 1, 1, 64, "Benekleri yatay uzatır: fırça izi, ahşap damarı"),
                  integer("detail", "Ayrıntı", 5, 1, 10, "Üst üste binen kat sayısı"), slider("rough", "Sertlik", 0.5f, 0.0f, 1.0f, "İnce katların gücü", true),
                  slider("warp", "Bükülme", 0.0f, 0.0f, 3.0f, "Desen kendi üstüne kıvrılır", true), choice("kind", "Tür", {"Yumuşak", "Kabarık", "Damarlı"}), seed()},
                 {{"value", "Değer", PinType::Value}}});
    d.push_back({"cells", "Hücre", "Desen", "Taş, çatlak, deri gözeneği, mozaik", "voronoi cellular worley cell crack catlak mozaik tas",
                 {uvPin(), integer("scale", "Ölçek", 8, 1, 256), slider("jitter", "Düzensizlik", 1.0f, 0.0f, 1.0f, "0'da kareler, 1'de rastgele", true), seed()},
                 {{"distance", "Merkeze uzaklık", PinType::Value}, {"edge", "Kenara uzaklık", PinType::Value}, {"random", "Rastgele", PinType::Value}}});
    d.push_back({"bricks", "Tuğla ve karo", "Desen", "Duvar, fayans, parke, kaldırım", "brick tile wall fayans parke kaldirim seramik derz",
                 {uvPin(), integer("cols", "Sütun", 4, 1, 128), integer("rows", "Satır", 8, 1, 128), slider("offset", "Kaydırma", 0.5f, 0.0f, 1.0f, "Her ikinci satırın kayması: 0 karo, 0,5 tuğla"),
                  slider("gap", "Derz", 0.08f, 0.0f, 0.5f, "Aralığın genişliği (tuğlanın kısa kenarına göre)", true), slider("soft", "Yumuşaklık", 0.05f, 0.0f, 1.0f, "Kenar geçişi", true), seed()},
                 {{"mask", "Tuğla", PinType::Value}, {"random", "Rastgele", PinType::Value}, {"height", "Pahlı yükseklik", PinType::Value}}});
    d.push_back({"checker", "Dama", "Desen", "İki değerli kareler", "checker checkerboard dama satranc kare",
                 {uvPin(), integer("cols", "Sütun", 8, 2, 256, "Tek sayılar bir üst çifte yuvarlanır (karo dikişsiz kalsın)"), integer("rows", "Satır", 8, 2, 256)}, {{"value", "Değer", PinType::Value}}});
    d.push_back({"stripes", "Çizgi", "Desen", "Şerit, oluk, tahta, dalga", "stripe line wave cizgi serit oluk tahta dalga plank",
                 {uvPin(), integer("count", "Adet", 8, 1, 512), slider("width", "Genişlik", 0.5f, 0.0f, 1.0f, nullptr, true), slider("soft", "Yumuşaklık", 0.05f, 0.0f, 1.0f, nullptr, true),
                  choice("dir", "Yön", {"Dikey", "Yatay"}), seed()},
                 {{"mask", "Çizgi", PinType::Value}, {"random", "Rastgele", PinType::Value}, {"wave", "Dalga", PinType::Value}}});
    d.push_back({"dots", "Nokta", "Desen", "Delikli sac, kabarcık, puantiye", "dot circle hole perforated delik daire sac puantiye izgara grid",
                 {uvPin(), integer("cols", "Sütun", 8, 1, 256), integer("rows", "Satır", 8, 1, 256), slider("size", "Boyut", 0.6f, 0.0f, 1.5f, "1'de noktalar birbirine değer", true),
                  slider("soft", "Yumuşaklık", 0.05f, 0.0f, 1.0f, nullptr, true), slider("offset", "Şaşırtma", 0.0f, 0.0f, 0.5f, "Her ikinci satırın kayması; 0,5 petek dizilimi"),
                  choice("shape", "Şekil", {"Daire", "Kare", "Baklava"}), seed()},
                 {{"mask", "Nokta", PinType::Value}, {"random", "Rastgele", PinType::Value}, {"distance", "Uzaklık", PinType::Value}}});
    d.push_back({"scratches", "Çizik", "Desen", "Kullanılmış yüzey, kılcal çizik", "scratch wear cizik asinma kullanilmis",
                 {uvPin(), integer("density", "Yoğunluk", 10, 1, 64), slider("length", "Uzunluk", 0.7f, 0.0f, 1.0f, nullptr, true),
                  slider("width", "Kalınlık", 1.5f, 0.2f, 20.0f, "Karonun binde biri cinsinden; 1024 pikselde yaklaşık 1 piksel", true), slider("angle", "Yön", 20.0f, -90.0f, 90.0f, "Derece"),
                  slider("spread", "Dağılım", 120.0f, 0.0f, 180.0f, "Yönlerin ne kadar farklı olduğu (derece)"), seed()},
                 {{"value", "Çizik", PinType::Value}}});
    d.push_back({"weave", "Örgü", "Desen", "Kumaş, karbon elyaf, hasır", "weave fabric carbon fiber twill kumas karbon dokuma hasir iplik",
                 {uvPin(), integer("count", "İplik", 24, 2, 512, "Karodaki iplik sayısı; örgünün tekrarına yuvarlanır"), choice("kind", "Tür", {"Düz", "Dimi", "Saten"}), seed()},
                 {{"height", "Yükseklik", PinType::Value}, {"mask", "Dikey iplik", PinType::Value}, {"random", "Rastgele", PinType::Value}}});
    d.push_back({"gradient", "Geçiş", "Desen", "Bir uçtan ötekine 0 → 1", "gradient linear radial gecis degrade",
                 {uvPin(), choice("kind", "Tür", {"Yatay", "Dikey", "Dairesel", "Açısal"})}, {{"value", "Değer", PinType::Value}}});
    // ── Renk ──
    d.push_back({"mix", "Karıştır", "Renk", "İki rengi maskeyle ya da oranla birleştirir", "mix blend lerp multiply overlay screen karistir carp katman maske layer",
                 {color("a", "Alt", rgb(0, 0, 0)), color("b", "Üst", rgb(1, 1, 1)), slider("fac", "Oran", 0.5f, 0.0f, 1.0f, "0'da alt, 1'de üst. Maske buraya bağlanır", true),
                  choice("mode", "Yöntem", {"Normal", "Çarp", "Ekle", "Çıkar", "Ekran", "Kaplama", "Koyulaştır", "Açıklaştır", "Fark"})},
                 {{"color", "Renk", PinType::Color}}});
    {
        GraphNodeDef r{"ramp", "Renk geçişi", "Renk", "Değeri renge çevirir (0 → sol, 1 → sağ)", "ramp color gradient map degrade gecis renk", {slider("t", "Değer", 0.5f, 0.0f, 1.0f, nullptr, true), choice("interp", "Geçiş", {"Doğrusal", "Yumuşak", "Basamak"}), integer("count", "Durak", 2, 2, mtlx::kMaxRampStops)}, {{"color", "Renk", PinType::Color}}};
        static const char* const kPos[] = {"p0", "p1", "p2", "p3", "p4", "p5", "p6", "p7"};
        static const char* const kCol[] = {"c0", "c1", "c2", "c3", "c4", "c5", "c6", "c7"};
        for (int i = 0; i < mtlx::kMaxRampStops; ++i) {
            r.params.push_back(slider(kPos[i], "", i == 0 ? 0.0f : 1.0f, 0.0f, 1.0f));
            GraphParam c = color(kCol[i], "", i == 0 ? rgb(0, 0, 0) : rgb(1, 1, 1));
            c.pin = false;
            r.params.push_back(c);
        }
        d.push_back(std::move(r));
    }
    d.push_back({"adjust", "Renk ayarı", "Renk", "Ton, doygunluk, parlaklık, karşıtlık", "hsv hue saturation brightness contrast ton doygunluk parlaklik karsitlik ayar",
                 {color("color", "Renk", rgb(0.5f, 0.5f, 0.5f)), slider("hue", "Ton", 0.0f, -180.0f, 180.0f, "Derece", true), slider("sat", "Doygunluk", 1.0f, 0.0f, 3.0f, nullptr, true),
                  slider("val", "Parlaklık", 1.0f, 0.0f, 3.0f, nullptr, true), slider("contrast", "Karşıtlık", 1.0f, 0.0f, 4.0f)},
                 {{"color", "Renk", PinType::Color}}});
    d.push_back({"invert", "Tersi", "Renk", "Açık ile koyu yer değişir (1 − x)", "invert negative ters negatif", {color("color", "Renk", rgb(0, 0, 0))}, {{"color", "Renk", PinType::Color}}});
    d.push_back({"split", "Kanallara ayır", "Renk", "R, G, B ayrı değerler", "separate split rgb channel kanal ayir orm paket", {color("color", "Renk", rgb(0.5f, 0.5f, 0.5f))},
                 {{"r", "R", PinType::Value}, {"g", "G", PinType::Value}, {"b", "B", PinType::Value}}});
    d.push_back({"combine", "Kanalları birleştir", "Renk", "Üç değerden renk", "combine merge rgb channel kanal birlestir",
                 {slider("r", "R", 0.0f, 0.0f, 1.0f, nullptr, true), slider("g", "G", 0.0f, 0.0f, 1.0f, nullptr, true), slider("b", "B", 0.0f, 0.0f, 1.0f, nullptr, true)}, {{"color", "Renk", PinType::Color}}});
    // ── Değer ──
    d.push_back({"levels", "Aralık", "Değer", "Değeri başka bir aralığa taşır", "levels range remap map aralik seviye esle",
                 {slider("in", "Değer", 0.5f, 0.0f, 1.0f, nullptr, true), slider("inLow", "Giriş alt", 0.0f, 0.0f, 1.0f), slider("inHigh", "Giriş üst", 1.0f, 0.0f, 1.0f),
                  slider("outLow", "Çıkış alt", 0.0f, 0.0f, 1.0f, nullptr, true), slider("outHigh", "Çıkış üst", 1.0f, 0.0f, 1.0f, nullptr, true)},
                 {{"value", "Değer", PinType::Value}}});
    d.push_back({"threshold", "Eşik", "Değer", "Eşiğin üstü 1, altı 0: maske yapar", "threshold step mask smoothstep esik maske",
                 {slider("in", "Değer", 0.5f, 0.0f, 1.0f, nullptr, true), slider("level", "Eşik", 0.5f, 0.0f, 1.0f, nullptr, true), slider("soft", "Yumuşaklık", 0.1f, 0.0f, 1.0f, nullptr, true)},
                 {{"value", "Maske", PinType::Value}}});
    d.push_back({"math", "Matematik", "Değer", "Topla, çarp, üs al…", "math add multiply power min max matematik topla carp cikar bol us",
                 {slider("a", "A", 0.5f, 0.0f, 1.0f, nullptr, true), slider("b", "B", 0.5f, 0.0f, 4.0f, nullptr, true),
                  choice("op", "İşlem", {"A + B", "A − B", "A × B", "A ÷ B", "A üssü B", "Küçük olan", "Büyük olan", "Fark"}, nullptr, 2), toggle("clamp", "0–1 arasında tut", true)},
                 {{"value", "Değer", PinType::Value}}});
    // ── Yerleşim ──
    d.push_back({"transform", "UV yerleşimi", "Yerleşim", "Bağlanan dokuyu tekrarlar, kaydırır, döndürür", "uv transform mapping tile repeat rotate offset tekrar dondur kaydir",
                 {uvPin(), slider("scaleU", "Tekrar U", 2.0f, 0.0f, 32.0f, "Tam sayılarda karo dikişsiz kalır"), slider("scaleV", "Tekrar V", 2.0f, 0.0f, 32.0f, "Tam sayılarda karo dikişsiz kalır"),
                  slider("angle", "Döndürme", 0.0f, -180.0f, 180.0f, "Derece. Karo yalnız 90'ın katlarında dikişsiz kalır"), slider("offsetU", "Kaydırma U", 0.0f, -1.0f, 1.0f), slider("offsetV", "Kaydırma V", 0.0f, -1.0f, 1.0f)},
                 {{"uv", "UV", PinType::Uv}}});
    d.push_back({"warp", "Bükme", "Yerleşim", "Düz çizgileri dalgalandırır: ahşap, mermer, eski duvar", "warp distort turbulence bukme dalgalandir bozma",
                 {uvPin(), slider("amount", "Miktar", 0.05f, 0.0f, 1.0f, "Karonun kenarına göre", true), integer("scale", "Ölçek", 3, 1, 64), integer("detail", "Ayrıntı", 3, 1, 8), seed()},
                 {{"uv", "UV", PinType::Uv}}});
    return d;
}

float clampParam(const GraphParam& p, float v) {
    if (!std::isfinite(v)) return p.def[0];
    // Kaydırıcının ucu öneridir (Ctrl+tık ile aşılabilir), sayım ve seçim sınırı kesindir.
    if (p.kind == Kind::Integer || p.kind == Kind::Choice || p.kind == Kind::Toggle) return std::clamp(std::round(v), p.lo, p.hi);
    return std::clamp(v, -1e4f, 1e4f);
}

} // namespace

const GraphParam* GraphNodeDef::param(std::string_view key) const {
    for (const GraphParam& p : params)
        if (key == p.key) return &p;
    return nullptr;
}

const std::vector<GraphSlotPin>& graphSlotPins() {
    using S = TextureSlot;
    static const std::vector<GraphSlotPin> pins = {
        {"albedo", S::Albedo, PinType::Color, true},          {"metalness", S::Metalness, PinType::Value, true},
        {"roughness", S::Roughness, PinType::Value, true},    {"bump", S::Bump, PinType::Value, true},
        {"normal", S::Normal, PinType::Color, true},          {"opacity", S::Opacity, PinType::Value, true},
        {"emission", S::Emission, PinType::Color, true},      {"specular", S::Specular, PinType::Value, false},
        {"ao", S::Ao, PinType::Value, false},                 {"coat", S::Coat, PinType::Value, false},
        {"coatRoughness", S::CoatRoughness, PinType::Value, false}, {"transmission", S::Transmission, PinType::Value, false},
        {"subsurface", S::Subsurface, PinType::Value, false}, {"anisotropy", S::Anisotropy, PinType::Value, false},
        {"sheenColor", S::SheenColor, PinType::Color, false}, {"displacement", S::Displacement, PinType::Value, false},
        {"dirtMask", S::DirtMask, PinType::Value, false}};
    return pins;
}

const std::vector<GraphNodeDef>& graphNodeDefs() {
    static const std::vector<GraphNodeDef> defs = makeDefs();
    return defs;
}

const GraphNodeDef* graphNodeDef(std::string_view type) {
    for (const GraphNodeDef& d : graphNodeDefs())
        if (type == d.type) return &d;
    return nullptr;
}

// ── Grafik ───────────────────────────────────────────────────────────────

const GraphNode* MaterialGraph::find(int id) const {
    for (const GraphNode& n : nodes)
        if (n.id == id) return &n;
    return nullptr;
}
GraphNode* MaterialGraph::find(int id) { return const_cast<GraphNode*>(std::as_const(*this).find(id)); }

int MaterialGraph::output() const {
    for (const GraphNode& n : nodes)
        if (n.type == "output") return n.id;
    return 0;
}

const GraphLink* MaterialGraph::linkTo(int node, std::string_view in) const {
    for (const GraphLink& l : links)
        if (l.to == node && l.in == in) return &l;
    return nullptr;
}

Value MaterialGraph::value(const GraphNode& n, std::string_view key) const {
    if (auto it = n.values.find(key); it != n.values.end()) return it->second;
    const GraphNodeDef* d = graphNodeDef(n.type);
    const GraphParam* p = d ? d->param(key) : nullptr;
    return p ? p->def : Value{};
}

int MaterialGraph::add(std::string_view type, Vec2f pos) {
    if (!graphNodeDef(type) || nodes.size() >= kMaxNodes || (type == "output" && output())) return 0;
    GraphNode n;
    for (const GraphNode& o : nodes) n.id = std::max(n.id, o.id);
    ++n.id;
    n.type = type;
    n.pos = pos;
    nodes.push_back(std::move(n));
    return nodes.back().id;
}

void MaterialGraph::set(int node, const std::string& key, const Value& v) {
    GraphNode* n = find(node);
    const GraphNodeDef* d = n ? graphNodeDef(n->type) : nullptr;
    const GraphParam* p = d ? d->param(key) : nullptr;
    if (!p || p->kind == Kind::Uv) return;
    Value c;
    bool same = true;
    for (int k = 0; k < (p->kind == Kind::Color ? 3 : 4); ++k) {
        c[k] = p->kind == Kind::Color ? std::clamp(std::isfinite(v[k]) ? v[k] : 0.0f, 0.0f, 1e4f) : clampParam(*p, v[0]);
        same &= c[k] == p->def[k];
    }
    if (same) n->values.erase(key);
    else n->values[key] = c;
}

bool MaterialGraph::dependsOn(int node, int on) const {
    std::vector<int> stack{node};
    std::set<int> seen;
    while (!stack.empty()) {
        const int i = stack.back();
        stack.pop_back();
        if (i == on) return true;
        if (!seen.insert(i).second) continue;
        for (const GraphLink& l : links)
            if (l.to == i) stack.push_back(l.from);
    }
    return false;
}

bool MaterialGraph::connect(int from, std::string_view out, int to, std::string_view in) {
    const GraphNode *a = find(from), *b = find(to);
    const GraphNodeDef *da = a ? graphNodeDef(a->type) : nullptr, *db = b ? graphNodeDef(b->type) : nullptr;
    if (!da || !db) return false;
    const GraphParam* p = db->param(in);
    if (!p || !p->pin || std::none_of(da->outputs.begin(), da->outputs.end(), [&](const GraphOutput& o) { return out == o.key; })) return false;
    if (dependsOn(from, to)) return false; // döngü
    disconnect(to, in);
    links.push_back({from, std::string(out), to, std::string(in)});
    return true;
}

void MaterialGraph::disconnect(int to, std::string_view in) {
    std::erase_if(links, [&](const GraphLink& l) { return l.to == to && l.in == in; });
}

void MaterialGraph::remove(int node) {
    const GraphNode* n = find(node);
    if (!n || n->type == "output") return;
    std::erase_if(links, [&](const GraphLink& l) { return l.from == node || l.to == node; });
    std::erase_if(nodes, [&](const GraphNode& o) { return o.id == node; });
}

std::vector<int> MaterialGraph::duplicate(const std::vector<int>& ids, Vec2f offset) {
    std::map<int, int> twin;
    std::vector<int> out;
    for (int id : ids) {
        const GraphNode* n = find(id);
        if (!n || n->type == "output") continue;
        GraphNode copy = *n;
        const int fresh = add(copy.type, Vec2f(copy.pos.x + offset.x, copy.pos.y + offset.y));
        if (!fresh) break;
        GraphNode* f = find(fresh);
        f->values = std::move(copy.values);
        f->file = std::move(copy.file);
        twin[id] = fresh;
        out.push_back(fresh);
    }
    const std::vector<GraphLink> old = links;
    for (const GraphLink& l : old)
        if (auto to = twin.find(l.to); to != twin.end()) {
            const auto from = twin.find(l.from);
            links.push_back({from != twin.end() ? from->second : l.from, l.out, to->second, l.in});
        }
    return out;
}

std::vector<TextureSlot> graphDrivenSlots(const MaterialGraph& g) {
    std::vector<TextureSlot> out;
    const int o = g.output();
    for (const GraphSlotPin& s : graphSlotPins())
        if (g.linkTo(o, s.key)) out.push_back(s.slot);
    return out;
}

bool graphDrives(const DisneyMaterial& d, TextureSlot slot) {
    if (!d.graph()) return false;
    const std::vector<TextureSlot> s = graphDrivenSlots(*d.graph());
    return std::find(s.begin(), s.end(), slot) != s.end();
}

std::shared_ptr<MaterialGraph> emptyMaterialGraph() {
    auto g = std::make_shared<MaterialGraph>();
    g->add("output");
    return g;
}

std::shared_ptr<MaterialGraph> graphFromMaterial(DisneyMaterial& d) {
    auto g = emptyMaterialGraph();
    const int out = g->output();
    std::map<std::pair<std::string, bool>, int> images; // aynı dosya bir düğüm (ORM)
    for (const GraphSlotPin& pin : graphSlotPins()) {
        const std::string path = textureSlotPath(d, pin.slot);
        if (path.empty()) continue;
        const bool isColor = pin.type == PinType::Color && pin.slot != TextureSlot::Normal;
        int& img = images[{path, isColor}];
        if (!img) {
            img = g->add("image");
            if (!img) break;
            g->find(img)->file = path;
            g->set(img, "space", isColor ? 1.0f : 2.0f);
        }
        int from = img;
        std::string port = "color";
        if (pin.type == PinType::Value && pin.slot != TextureSlot::Displacement) {
            MapChannel c = textureSlotChannel(d, pin.slot);
            if (c == MapChannel::Auto) {
                if (pin.slot == TextureSlot::Opacity) { // dosyanın alfası doluysa o, değilse gri
                    std::vector<uint8_t> px;
                    int w = 0, h = 0;
                    const auto files = textureFiles(path);
                    c = !files.empty() && loadRGBA8(files.front(), px, w, h) && alphaImageFromRGBA8(px.data(), w, h) ? MapChannel::A : MapChannel::Gray;
                } else {
                    c = pin.slot == TextureSlot::Roughness ? MapChannel::G : pin.slot == TextureSlot::Metalness ? MapChannel::B : MapChannel::R;
                }
            }
            port = c == MapChannel::R ? "r" : c == MapChannel::G ? "g" : c == MapChannel::B ? "b" : c == MapChannel::A ? "a" : "color";
        }
        PbrMaps m = d.pbrMaps();
        const bool rough = pin.slot == TextureSlot::Roughness, metal = pin.slot == TextureSlot::Metalness;
        if (rough || metal) {
            float &lo = rough ? m.roughnessMin : m.metalnessMin, &hi = rough ? m.roughnessMax : m.metalnessMax;
            if (lo != 0.0f || hi != 1.0f) {
                const int n = lo == 1.0f && hi == 0.0f ? g->add("invert") : g->add("levels");
                const bool inv = lo == 1.0f && hi == 0.0f;
                if (!inv) g->set(n, "outLow", lo), g->set(n, "outHigh", hi);
                g->connect(from, port, n, inv ? "color" : "in");
                from = n;
                port = inv ? "color" : "value";
                lo = 0.0f, hi = 1.0f;
            }
        } else if (textureSlotInverted(d, pin.slot)) {
            const int n = g->add("invert");
            g->connect(from, port, n, "color");
            from = n;
            port = "color";
        }
        d.setPbrMaps(m);
        g->connect(from, port, out, pin.key);
    }
    layoutMaterialGraph(*g);
    return g;
}

// ── JSON ─────────────────────────────────────────────────────────────────

std::string graphFileKey(int node) { return "graph" + std::to_string(node); }

json materialGraphToJson(const MaterialGraph& g) {
    json j;
    json nodes = json::array(), links = json::array();
    for (const GraphNode& n : g.nodes) {
        json o = {{"id", n.id}, {"type", n.type}, {"pos", {std::round(n.pos.x), std::round(n.pos.y)}}};
        const GraphNodeDef* d = graphNodeDef(n.type);
        json values = json::object();
        for (const auto& [key, v] : n.values) {
            const GraphParam* p = d ? d->param(key) : nullptr;
            if (!p) continue;
            if (p->kind == Kind::Color) values[key] = {v[0], v[1], v[2]};
            else values[key] = v[0];
        }
        if (!values.empty()) o["values"] = std::move(values);
        nodes.push_back(std::move(o));
    }
    for (const GraphLink& l : g.links) links.push_back({l.from, l.out, l.to, l.in});
    j["nodes"] = std::move(nodes);
    j["links"] = std::move(links);
    if (g.resolution > 0) j["resolution"] = g.resolution;
    return j;
}

std::shared_ptr<MaterialGraph> materialGraphFromJson(const json& j) {
    const auto nodes = j.is_object() ? j.find("nodes") : j.end();
    if (!j.is_object() || nodes == j.end() || !nodes->is_array()) return nullptr;
    auto g = std::make_shared<MaterialGraph>();
    auto number = [](const json& v, float def) {
        const float f = v.is_number() ? v.get<float>() : def;
        return std::isfinite(f) ? f : def;
    };
    if (auto r = j.find("resolution"); r != j.end() && r->is_number_integer()) {
        const auto v = r->get<int64_t>();
        g->resolution = v <= 0 ? 0 : static_cast<int>(std::clamp<int64_t>(v, 256, 8192));
    }
    for (const json& o : *nodes) {
        if (!o.is_object() || g->nodes.size() >= MaterialGraph::kMaxNodes) continue;
        const auto id = o.find("id"), type = o.find("type");
        if (id == o.end() || !id->is_number_integer() || type == o.end() || !type->is_string()) continue;
        const auto key = id->get<int64_t>();
        const std::string name = type->get<std::string>();
        if (key < 1 || key > 1000000 || g->find(static_cast<int>(key)) || !graphNodeDef(name) || (name == "output" && g->output())) continue;
        GraphNode n;
        n.id = static_cast<int>(key);
        n.type = name;
        if (auto p = o.find("pos"); p != o.end() && p->is_array() && p->size() == 2)
            n.pos = Vec2f(std::clamp(number((*p)[0], 0.0f), -1e5f, 1e5f), std::clamp(number((*p)[1], 0.0f), -1e5f, 1e5f));
        g->nodes.push_back(std::move(n));
        if (auto v = o.find("values"); v != o.end() && v->is_object())
            for (const auto& [k, x] : v->items()) {
                if (x.is_array() && x.size() == 3) g->set(static_cast<int>(key), k, Value{{number(x[0], 0.0f), number(x[1], 0.0f), number(x[2], 0.0f), 0.0f}});
                else if (x.is_number()) g->set(static_cast<int>(key), k, number(x, 0.0f));
            }
    }
    if (!g->output()) g->add("output");
    if (auto links = j.find("links"); links != j.end() && links->is_array())
        for (const json& l : *links)
            if (l.is_array() && l.size() == 4 && l[0].is_number_integer() && l[1].is_string() && l[2].is_number_integer() && l[3].is_string())
                g->connect(static_cast<int>(l[0].get<int64_t>()), l[1].get<std::string>(), static_cast<int>(l[2].get<int64_t>()), l[3].get<std::string>());
    return g;
}

// ── Yerleşim ─────────────────────────────────────────────────────────────

std::vector<const GraphParam*> graphVisibleInputs(const MaterialGraph& g, const GraphNode& n) {
    std::vector<const GraphParam*> out;
    const GraphNodeDef* d = graphNodeDef(n.type);
    if (!d) return out;
    const bool result = n.type == "output", all = result && g.value(n, "all")[0] > 0.5f;
    for (const GraphParam& p : d->params) {
        if (!p.pin) continue;
        if (result && !all && !g.linkTo(n.id, p.key)) {
            const auto& pins = graphSlotPins();
            const auto it = std::find_if(pins.begin(), pins.end(), [&](const GraphSlotPin& s) { return std::string_view(s.key) == p.key; });
            if (it != pins.end() && !it->common) continue;
        }
        out.push_back(&p);
    }
    return out;
}

float graphNodeHeight(const MaterialGraph& g, const GraphNode& n) {
    const GraphNodeDef* d = graphNodeDef(n.type);
    const size_t outs = d ? d->outputs.size() : 0;
    return kGraphHeader + (outs ? kGraphBand : 0.0f) + 2.0f * kGraphPad + kGraphRow * static_cast<float>(outs + graphVisibleInputs(g, n).size());
}

void layoutMaterialGraph(MaterialGraph& g) {
    constexpr float kGapX = 64.0f, kGapY = 26.0f;
    const int out = g.output();
    // Sütun: sonuca en uzun yol. Hiçbir yere bağlı olmayanlar en sola, ayrı.
    std::map<int, int> depth;
    std::function<void(int, int)> walk = [&](int id, int at) {
        if (auto it = depth.find(id); it != depth.end() && it->second >= at) return;
        depth[id] = at;
        for (const GraphLink& l : g.links)
            if (l.to == id) walk(l.from, at + 1);
    };
    if (out) walk(out, 0);
    int deepest = 0;
    for (const auto& [id, at] : depth) deepest = std::max(deepest, at);
    for (const GraphNode& n : g.nodes)
        if (std::none_of(g.links.begin(), g.links.end(), [&](const GraphLink& l) { return l.from == n.id; }) && !depth.count(n.id)) walk(n.id, deepest + 1);
    std::map<int, std::vector<GraphNode*>> columns;
    for (GraphNode& n : g.nodes) columns[depth.count(n.id) ? depth[n.id] : deepest + 1].push_back(&n);
    // Girişin düğüm içindeki yüksekliği: bağlar kısa ve çaprazsız kalsın.
    auto pinY = [&](const GraphNode& n, const std::string& in) {
        const GraphNodeDef* d = graphNodeDef(n.type);
        float y = n.pos.y + kGraphHeader + (d->outputs.empty() ? 0.0f : kGraphBand) + kGraphPad + kGraphRow * (static_cast<float>(d->outputs.size()) + 0.5f);
        for (const GraphParam* p : graphVisibleInputs(g, n)) {
            if (in == p->key) break;
            y += kGraphRow;
        }
        return y;
    };
    for (auto& [at, column] : columns) {
        std::map<int, float> want;
        for (const GraphNode* n : column) {
            float sum = 0.0f;
            int count = 0;
            for (const GraphLink& l : g.links)
                if (l.from == n->id)
                    if (const GraphNode* to = g.find(l.to)) sum += pinY(*to, l.in), ++count;
            want[n->id] = count ? sum / static_cast<float>(count) : 1e6f;
        }
        std::stable_sort(column.begin(), column.end(), [&](const GraphNode* a, const GraphNode* b) { return want[a->id] < want[b->id]; });
        float total = -kGapY, mean = 0.0f;
        int placed = 0;
        for (const GraphNode* n : column) {
            total += graphNodeHeight(g, *n) + kGapY;
            if (want[n->id] < 1e6f) mean += want[n->id], ++placed;
        }
        float y = at == 0 ? 0.0f : (placed ? mean / static_cast<float>(placed) : 0.0f) - 0.5f * total;
        for (GraphNode* n : column) {
            n->pos = Vec2f(-static_cast<float>(at) * (kGraphNodeWidth + kGapX), std::round(y));
            y += graphNodeHeight(g, *n) + kGapY;
        }
    }
}

// ── Malzeme ──────────────────────────────────────────────────────────────

void applyGraphMaps(DisneyMaterial& d, const GraphMaps& maps) {
    for (const auto& [slot, m] : maps) {
        if (!m.file.empty()) setTextureSlotFile(d, slot, m.file, m.channel);
        else setTextureSlotImage(d, slot, m.image);
    }
}

void openGraphSlot(DisneyMaterial& d, TextureSlot slot) {
    PbrMaps m = d.pbrMaps();
    switch (slot) {
        case TextureSlot::Albedo: m.tint = Color3f(1.0f); break;
        case TextureSlot::Metalness: m.metalnessMin = 0.0f, m.metalnessMax = 1.0f; break;
        case TextureSlot::Roughness: m.roughnessMin = 0.0f, m.roughnessMax = 1.0f; break;
        case TextureSlot::Normal:
            m.normalDirectX = false;
            if (m.normalStrength == 0.0f) m.normalStrength = 1.0f;
            break;
        case TextureSlot::Bump: if (m.bumpStrength == 0.0f) m.bumpStrength = 1.0f; break;
        case TextureSlot::Ao: m.aoStrength = 1.0f; break;
        case TextureSlot::DirtMask:
            if (m.dirt.amount == 0.0f) m.dirt.amount = 1.0f, m.dirt.radius = 0.0f;
            break;
        case TextureSlot::Specular: d.setSpecular(1.0f); break;
        case TextureSlot::Coat: d.setClearCoat(1.0f); break;
        case TextureSlot::CoatRoughness:
            if (d.clearCoat() <= 0.0f) d.setClearCoat(1.0f);
            d.setClearCoatRoughness(1.0f);
            break;
        case TextureSlot::Transmission: d.setSpecularTransmission(1.0f); break;
        case TextureSlot::Subsurface: d.setSubsurface(1.0f); break;
        case TextureSlot::Anisotropy: d.setAnisotropy(1.0f); break;
        case TextureSlot::SheenColor:
            if (d.sheen() <= 0.0f) d.setSheen(1.0f);
            d.clearCustomSheenColor();
            break;
        case TextureSlot::Opacity: d.setOpacity(1.0f); break;
        case TextureSlot::Emission: if (d.emission().isBlack()) d.setEmission(Color3f(1.0f)); break;
        case TextureSlot::Displacement: if (d.displacementScale() == 0.0f) d.setDisplacementScale(0.05f); break;
        default: break;
    }
    d.setPbrMaps(m);
}

void closeGraphSlot(DisneyMaterial& d, TextureSlot slot) {
    setTextureSlot(d, slot, {}); // aralık ve kanal da başa döner
    setTextureSlotImage(d, slot, nullptr);
    switch (slot) {
        case TextureSlot::Specular: d.setSpecular(0.5f); break;
        case TextureSlot::Coat: d.setClearCoat(0.0f); break;
        case TextureSlot::CoatRoughness: d.setClearCoatRoughness(0.03f); break;
        case TextureSlot::Transmission: d.setSpecularTransmission(0.0f); break;
        case TextureSlot::Subsurface: d.setSubsurface(0.0f); break;
        case TextureSlot::Anisotropy: d.setAnisotropy(0.0f); break;
        case TextureSlot::SheenColor: d.setSheen(0.0f); break;
        case TextureSlot::Emission: d.setEmission(Color3f::black()); break;
        case TextureSlot::Displacement: d.setDisplacementScale(0.0f); break;
        default: break;
    }
}

void ensureGraphMaps(DisneyMaterial& d, int size) {
    if (!d.graph()) return;
    const std::vector<TextureSlot> slots = graphDrivenSlots(*d.graph());
    const bool missing = std::any_of(slots.begin(), slots.end(), [&](TextureSlot s) { return !textureSlotImage(d, s) || (size == 0 && textureSlotPath(d, s).empty()); });
    if (!missing) return;
    GraphBaker baker;
    applyGraphMaps(d, size > 0 ? baker.images(*d.graph(), {size, 1, nullptr}) : baker.files(*d.graph()));
}

} // namespace photon
