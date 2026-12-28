// ui_material_graph.cpp — Malzeme atölyesinin düğüm görünümü: tuval (kaydırma, yakınlaştırma, bağ çekme, seçim),
// düğüm ekleme menüsü ve seçili düğümün ayarları. Grafik her değişiklikte arka planda hesaplanır (graph_worker);
// tuval hesabı hiç beklemez.
#include "app/application.h"
#include "app/ui_common.h"
#include "core/image/image_io.h"
#include "core/image/udim.h"
#include "io/graph_functions.h"
#include "materials/disney.h"
#include "scene/material_template.h"
#include "ui/drag_drop.h"
#include "ui/icons.h"
#include "ui/widgets.h"

#include <GLFW/glfw3.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>

namespace photon {

namespace {

constexpr int kAtlasCols = 16;
constexpr float kPinRadius = 4.5f;

ImTextureID texId(unsigned int t) { return static_cast<ImTextureID>(static_cast<intptr_t>(t)); }

const char* categoryIcon(std::string_view category) {
    return category == "Kaynak" ? ICON_IMAGE : category == "Desen" ? ICON_GRID_3X3 : category == "Renk" ? ICON_PALETTE : category == "Değer" ? ICON_SLIDERS_HORIZONTAL : category == "Yerleşim" ? ICON_MOVE : ICON_CIRCLE_DOT;
}

/// Uçların ve bağların rengi türü söyler; vurgu rengi seçime ayrıldığı için burada kullanılmaz.
ImU32 pinColor(PinType t, float alpha = 1.0f) {
    const ui::Palette& pal = ui::palette();
    const ImVec4 c = t == PinType::Value ? pal.textDim : t == PinType::Color ? (pal.light ? ImVec4(0.66f, 0.52f, 0.05f, 1) : ImVec4(0.90f, 0.79f, 0.38f, 1)) : (pal.light ? ImVec4(0.30f, 0.38f, 0.80f, 1) : ImVec4(0.55f, 0.65f, 0.98f, 1));
    return ui::col(c, alpha);
}

const GraphOutput* outputOf(const MaterialGraph& g, int node, std::string_view key) {
    const GraphNode* n = g.find(node);
    const GraphNodeDef* d = n ? graphNodeDef(n->type) : nullptr;
    if (!d) return nullptr;
    for (const GraphOutput& o : d->outputs)
        if (key == o.key) return &o;
    return nullptr;
}

std::string nodeTitle(const GraphNode& n) {
    if (n.type == "image" && !n.file.empty()) {
        const std::string name = ui::textureLabel(n.file); // uzantısız
        const size_t dot = name.rfind('.');
        return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
    }
    const GraphNodeDef* d = graphNodeDef(n.type);
    if (!d) return n.type;
    // İşlem seçilen düğümlerde ne yaptığı başlıktan okunur: "Matematik · A × B", "Büyük olan", "Karıştır · Çarp".
    for (const GraphParam& p : d->params)
        if (const auto it = n.values.find(p.key); p.kind == GraphParam::Kind::Choice && (n.type == "math" || (n.type == "mix" && it != n.values.end()))) {
            const std::string what = p.options[static_cast<size_t>(it != n.values.end() ? it->second[0] : p.def[0])];
            return n.type == "math" && what.rfind("A ", 0) != 0 ? what : std::string(d->name) + " · " + what;
        }
    return d->name;
}

/// Bir çıktının bu düğümde takılacağı giriş: önce aynı türde boş olan; UV yalnız UV çıktısından.
const GraphParam* inputFor(const MaterialGraph& g, const GraphNode& n, PinType from) {
    const GraphParam* any = nullptr;
    for (const GraphParam* p : graphVisibleInputs(g, n)) {
        if ((p->type() == PinType::Uv) != (from == PinType::Uv) || g.linkTo(n.id, p->key)) continue;
        if (p->type() == from) return p;
        if (!any) any = p;
    }
    return any;
}

struct Curve {
    ImVec2 a, b, c, d;
};
Curve curveOf(ImVec2 from, ImVec2 to, float z) {
    const float k = std::clamp(std::abs(to.x - from.x) * 0.5f, 24.0f * z, 140.0f * z);
    return {from, ImVec2(from.x + k, from.y), ImVec2(to.x - k, to.y), to};
}
float distanceTo(const Curve& c, ImVec2 p) {
    float best = 1e9f;
    ImVec2 last = c.a;
    for (int i = 1; i <= 24; ++i) {
        const float t = static_cast<float>(i) / 24.0f, s = 1.0f - t;
        const float w0 = s * s * s, w1 = 3 * s * s * t, w2 = 3 * s * t * t, w3 = t * t * t;
        const ImVec2 q(w0 * c.a.x + w1 * c.b.x + w2 * c.c.x + w3 * c.d.x, w0 * c.a.y + w1 * c.b.y + w2 * c.c.y + w3 * c.d.y);
        const float dx = q.x - last.x, dy = q.y - last.y, len = std::max(dx * dx + dy * dy, 1e-6f);
        const float u = std::clamp(((p.x - last.x) * dx + (p.y - last.y) * dy) / len, 0.0f, 1.0f);
        best = std::min(best, std::hypot(last.x + dx * u - p.x, last.y + dy * u - p.y));
        last = q;
    }
    return best;
}

} // namespace

// ── Değişiklik ve hesap ──────────────────────────────────────────────────

void Application::graphEdit(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, unsigned int key, const std::function<void(MaterialGraph&)>& fn, bool affects) {
    if (!d->graph()) return;
    materialUndo(e, key);
    auto g = std::make_shared<MaterialGraph>(*d->graph());
    fn(*g);
    if (!affects) { // yalnız yerleşim: doku ve önizleme aynı kalır
        if (m_graph.seen == d->graph()) m_graph.seen = g; // hesabı bekleyen başka değişiklik varsa o yine istenir
        d->setGraph(g);
        m_studio.dirty = true;
        return;
    }
    const std::vector<TextureSlot> before = graphDrivenSlots(*d->graph()), after = graphDrivenSlots(*g);
    materialLive(e, [&] {
        for (const TextureSlot s : before)
            if (std::find(after.begin(), after.end(), s) == after.end()) closeGraphSlot(*d, s);
        for (const TextureSlot s : after)
            if (std::find(before.begin(), before.end(), s) == before.end()) openGraphSlot(*d, s);
        d->setGraph(g);
    });
    // "Normal"e doğrudan takılan dokunun yeşil yönü: önce adından, yazmıyorsa haritanın kendisinden.
    auto source = [](const MaterialGraph& m) {
        const GraphLink* l = m.linkTo(m.output(), "normal");
        const GraphNode* n = l ? m.find(l->from) : nullptr;
        return n && n->type == "image" ? n->file : std::string();
    };
    const std::string file = source(*g);
    if (file.empty() || (m_graph.seen && source(*m_graph.seen) == file)) return;
    auto apply = [d](bool dx) {
        PbrMaps m = d->pbrMaps();
        m.normalDirectX = dx;
        d->setPbrMaps(m);
    };
    bool dx = false, gl = false;
    textureRoleFromName(file, nullptr, &dx, &gl);
    apply(dx);
    if (dx || gl) return;
    runAsync("Normal haritası inceleniyor", [this, d, file, source, apply]() -> std::function<void()> {
        const std::vector<std::string> files = textureFiles(file);
        const auto img = files.empty() ? std::nullopt : loadImageLDR(files.front(), TextureEncoding::Linear);
        if (!img || !detectDirectXNormal(*img)) return {};
        return [this, d, file, source, apply] {
            if (m_studio.mat != d || !d->graph() || source(*d->graph()) != file) return;
            apply(true);
            ++m_studio.rev;
        };
    });
}

void Application::pollGraph() {
    MaterialStudio& st = m_studio;
    GraphEditor& ge = m_graph;
    ge.fresh = false;
    const auto d = std::dynamic_pointer_cast<DisneyMaterial>(st.mat);
    const std::shared_ptr<const MaterialGraph> g = d ? d->graph() : nullptr;
    if (!g) {
        ge.seen.reset();
        ge.seenMat = nullptr;
        ge.shown = ge.rev;
        ge.finalShown = true;
        return;
    }
    if (g != ge.seen || d.get() != ge.seenMat) {
        if (ge.seenMat != d.get()) {
            std::erase_if(ge.sel, [&](int id) { return !g->find(id); });
            ge.base = ge.rev + 1; // önceki malzemenin yolda olan sonuçları buna yazılmaz
        }
        ge.seen = g;
        ge.seenMat = d.get();
        ge.finalShown = false;
        ge.worker.request(g, ++ge.rev);
    }
    GraphWorker::Result r;
    if (!ge.worker.take(r) || r.rev < ge.base) return;
    // Sürüklerken biraz eski sonuç da gösterilir; bağı bu arada kalkan yuvaya yazılmaz.
    const std::vector<TextureSlot> driven = graphDrivenSlots(*g);
    std::erase_if(r.maps, [&](const auto& m) { return std::find(driven.begin(), driven.end(), m.first) == driven.end(); });
    applyGraphMaps(*d, r.maps);
    ge.warm = r.warm;
    ge.problems = std::move(r.problems);
    ge.shown = r.rev;
    ge.finalShown = r.final;
    ge.fresh = true;
    ++st.rev;
    if (r.thumbs.empty()) return;
    const int rows = (static_cast<int>(r.thumbs.size()) + kAtlasCols - 1) / kAtlasCols, side = GraphWorker::kThumb;
    if (!ge.atlas) {
        glGenTextures(1, &ge.atlas);
        glBindTexture(GL_TEXTURE_2D, ge.atlas);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glBindTexture(GL_TEXTURE_2D, ge.atlas);
    if (ge.atlasRows != rows) glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kAtlasCols * side, rows * side, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    ge.atlasRows = rows;
    ge.thumbs.clear();
    for (size_t i = 0; i < r.thumbs.size(); ++i) {
        const int k = static_cast<int>(i);
        glTexSubImage2D(GL_TEXTURE_2D, 0, (k % kAtlasCols) * side, (k / kAtlasCols) * side, side, side, GL_RGBA, GL_UNSIGNED_BYTE, r.thumbs[i].second.data());
        ge.thumbs[r.thumbs[i].first] = k;
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

void Application::setGraphView(bool on) {
    GraphEditor& ge = m_graph;
    const auto d = std::dynamic_pointer_cast<DisneyMaterial>(m_studio.mat);
    ge.view = on;
    ge.widen = on;
    if (!d) return;
    if (on && !d->graph()) {
        // Malzemenin dokuları düğüm olarak gelir; dokusuzsa yalnız "Malzeme" düğümü.
        const MaterialEdit e{m_studio.mat, 0};
        const bool dirty = m_studio.dirty;
        materialUndo(e);
        const auto g = graphFromMaterial(*d);
        d->setGraph(g);
        m_studio.dirty = dirty;
        ge.sel.clear();
        ge.fit = true;
    } else if (!on && d->graph() && d->graph()->nodes.size() <= 1) {
        d->setGraph(nullptr); // hiçbir şey yapılmadan dönüldü
    }
}

int Application::addGraphNode(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, const char* type, Vec2f at, const std::string& file) {
    GraphEditor& ge = m_graph;
    int id = 0;
    graphEdit(e, d, 0, [&](MaterialGraph& g) {
        id = g.add(type, at);
        if (!id) return;
        const std::string set = udimPatternOf(file);
        g.find(id)->file = set.empty() ? file : set;
        const GraphNodeDef& def = *graphNodeDef(type);
        if (!ge.pending) return;
        if (ge.pinOut) { // çekilen çıktı yeni düğümün girişine
            const GraphOutput* o = outputOf(g, ge.pinNode, ge.pinKey);
            const GraphParam* p = o ? inputFor(g, *g.find(id), o->type) : nullptr;
            if (p) g.connect(ge.pinNode, ge.pinKey, id, p->key);
        } else if (!def.outputs.empty()) {
            g.connect(id, def.outputs.front().key, ge.pinNode, ge.pinKey);
        }
    });
    ge.pending = false;
    if (!id) setStatus("Grafik en çok " + std::to_string(MaterialGraph::kMaxNodes) + " düğüm alır", true);
    else ge.sel = {id};
    return id;
}

// ── Araç satırı ──────────────────────────────────────────────────────────

void Application::drawGraphToolbar(MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d) {
    GraphEditor& ge = m_graph;
    const float s = m_s.dpiScale;
    auto mark = [&](const char* name) {
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ge.widgets.emplace_back(name, ImVec4(a.x, a.y, b.x, b.y));
    };
    if (ui::GhostButton(ICON_PLUS "  Düğüm")) {
        ge.pending = false;
        ge.search.clear();
        ge.menuAt = Vec2f(-ge.pan.x / (ge.zoom * s) - kGraphNodeWidth * 0.5f, -ge.pan.y / (ge.zoom * s) - 60.0f); // tuvalin ortası
        ImGui::OpenPopup("addnode");
    }
    mark("add");
    ui::Tooltip("Düğüm ekle (tuvalde sağ tık, çift tık ya da Boşluk)");
    ImGui::SameLine(0, 4);
    if (ui::GhostButton(ICON_WAND_SPARKLES "  Hazır grafikler")) {
        for (const MaterialStarter& t : materialGraphTemplates()) m_s.thumbs.requestMaterial("mat:" + t.preset.id, t.preset);
        ImGui::OpenPopup("templates");
    }
    mark("templates");
    ImGui::SameLine(0, 4);
    if (ui::IconButton(ICON_MAXIMIZE, "Hepsini göster (F)")) ge.fit = true;
    ImGui::SameLine(0, 4);
    if (ui::IconButton(ICON_LIST_TREE, "Düğümleri diz")) {
        graphEdit(e, d, 0, [](MaterialGraph& g) { layoutMaterialGraph(g); }, false);
        ge.fit = true;
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, ImGui::GetMainViewport()->Size.y * 0.7f));
    if (ImGui::BeginPopup("templates")) {
        ui::Hint("Malzemenin yerine geçer; geri alınabilir.");
        const float cell = 104.0f * s;
        int i = 0;
        const MaterialStarter* chosen = nullptr;
        for (const MaterialStarter& t : materialGraphTemplates()) {
            if (i++ % 4 != 0) ImGui::SameLine(0, 8.0f * s);
            ImGui::PushID(t.preset.id.c_str());
            if (ui::ThumbCard("t", m_s.thumbs.texture("mat:" + t.preset.id), t.preset.name.c_str(), ImVec2(cell, cell), false, ui::palette().track)) chosen = &t;
            mark(("template:" + t.preset.id).c_str());
            ui::Tooltip(t.hint.c_str());
            ImGui::PopID();
        }
        if (chosen) {
            materialUndo(e);
            materialReplace(e, MaterialLibrary::createMaterial(chosen->preset));
            // Adı kullanıcı koymadıysa yeni grafiğinki olur.
            std::string& name = m_studio.info.name;
            auto stock = [&](const std::vector<MaterialStarter>& list) { return std::any_of(list.begin(), list.end(), [&](const MaterialStarter& t) { return t.preset.name == name; }); };
            if (m_studio.info.id.empty() && (name.empty() || stock(materialGraphTemplates()) || stock(m_studio.starters))) name = chosen->preset.name;
            ge.sel.clear();
            ge.fit = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

// ── Tuval ────────────────────────────────────────────────────────────────

void Application::drawGraphCanvas(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d) {
    GraphEditor& ge = m_graph;
    using Drag = GraphEditor::Drag;
    const ui::Palette& pal = ui::palette();
    const std::shared_ptr<const MaterialGraph> hold = d->graph(); // çizim boyunca aynı grafik
    const MaterialGraph& g = *hold;
    const float dpi = m_s.dpiScale;
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, 50.0f), std::max(ImGui::GetContentRegionAvail().y, 50.0f)), at = ImGui::GetCursorScreenPos();
    const ImVec2 end(at.x + size.x, at.y + size.y), mid(at.x + size.x * 0.5f, at.y + size.y * 0.5f), mouse = io.MousePos;
    ImGui::InvisibleButton("canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    ge.canvas = ImVec4(at.x, at.y, end.x, end.y);
    ge.widgets.emplace_back("canvas", ge.canvas);

    if (ge.fit) {
        ge.fit = false;
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        for (const GraphNode& n : g.nodes) x0 = std::min(x0, n.pos.x), y0 = std::min(y0, n.pos.y), x1 = std::max(x1, n.pos.x + kGraphNodeWidth), y1 = std::max(y1, n.pos.y + graphNodeHeight(g, n));
        const float pad = 36.0f;
        ge.zoom = std::clamp(std::min(size.x / dpi / (x1 - x0 + 2 * pad), size.y / dpi / (y1 - y0 + 2 * pad)), 0.3f, 1.15f);
        ge.pan = Vec2f(-(x0 + x1) * 0.5f, -(y0 + y1) * 0.5f) * (ge.zoom * dpi);
    }
    if (hovered && io.MouseWheel != 0.0f && ge.drag == Drag::None) {
        const float before = ge.zoom;
        ge.zoom = std::clamp(ge.zoom * std::pow(1.15f, io.MouseWheel), 0.2f, 2.5f);
        const float k = ge.zoom / before; // imlecin altındaki nokta yerinde kalır
        ge.pan = Vec2f((mouse.x - mid.x) * (1.0f - k) + ge.pan.x * k, (mouse.y - mid.y) * (1.0f - k) + ge.pan.y * k);
    }
    const float z = ge.zoom * dpi;
    const ImVec2 origin(mid.x + ge.pan.x, mid.y + ge.pan.y);
    auto toCanvas = [&](ImVec2 p) { return Vec2f((p.x - origin.x) / z, (p.y - origin.y) / z); };
    auto selected = [&](int id) { return std::find(ge.sel.begin(), ge.sel.end(), id) != ge.sel.end(); };
    const Vec2f shift = ge.drag == Drag::Move && ge.moved ? Vec2f((mouse.x - ge.from.x) / z, (mouse.y - ge.from.y) / z) : Vec2f(0.0f, 0.0f);

    struct View {
        const GraphNode* n;
        const GraphNodeDef* def;
        ImVec2 a, b;
        std::vector<const GraphParam*> ins;
    };
    std::vector<View> views;
    for (const GraphNode& n : g.nodes) {
        const Vec2f p = selected(n.id) ? Vec2f(n.pos.x + shift.x, n.pos.y + shift.y) : n.pos;
        const ImVec2 a(origin.x + p.x * z, origin.y + p.y * z);
        views.push_back({&n, graphNodeDef(n.type), a, ImVec2(a.x + kGraphNodeWidth * z, a.y + graphNodeHeight(g, n) * z), graphVisibleInputs(g, n)});
    }
    auto viewOf = [&](int id) -> const View* {
        for (const View& v : views)
            if (v.n->id == id) return &v;
        return nullptr;
    };
    auto rowY = [&](const View& v, size_t row) { return v.a.y + (kGraphHeader + (v.def->outputs.empty() ? 0.0f : kGraphBand) + kGraphPad + kGraphRow * (static_cast<float>(row) + 0.5f)) * z; };
    auto outPos = [&](const View& v, std::string_view key) {
        size_t i = 0;
        while (i + 1 < v.def->outputs.size() && key != v.def->outputs[i].key) ++i;
        return ImVec2(v.b.x, rowY(v, i));
    };
    auto inPos = [&](const View& v, std::string_view key) {
        size_t i = 0;
        while (i + 1 < v.ins.size() && key != v.ins[i]->key) ++i;
        return ImVec2(v.a.x, rowY(v, v.def->outputs.size() + i));
    };

    // ── İmlecin altında ne var? ──
    struct Pin {
        const View* v = nullptr;
        std::string key;
        bool out = false;
        PinType type = PinType::Value;
        ImVec2 at;
    };
    const bool linking = ge.drag == Drag::Link;
    auto pinNear = [&](float reach, int want) { // want: 0 hepsi, 1 çıktılar, 2 girişler
        Pin best;
        float dist = reach;
        auto test = [&](const View& v, const char* key, bool out, PinType type, ImVec2 p) {
            const float r = std::hypot(p.x - mouse.x, p.y - mouse.y);
            if (r < dist) dist = r, best = {&v, key, out, type, p};
        };
        for (const View& v : views) {
            if (want != 2)
                for (size_t i = 0; i < v.def->outputs.size(); ++i) test(v, v.def->outputs[i].key, true, v.def->outputs[i].type, ImVec2(v.b.x, rowY(v, i)));
            if (want != 1)
                for (size_t i = 0; i < v.ins.size(); ++i) test(v, v.ins[i]->key, false, v.ins[i]->type(), ImVec2(v.a.x, rowY(v, v.def->outputs.size() + i)));
        }
        return best;
    };
    const View* over = nullptr;
    for (const View& v : views)
        if (mouse.x >= v.a.x && mouse.y >= v.a.y && mouse.x < v.b.x && mouse.y < v.b.y) over = &v;
    const Pin hotPin = hovered && ge.drag == Drag::None ? pinNear(std::max(8.0f * z, 8.0f * dpi), 0) : Pin{};
    const GraphLink* hotLink = nullptr;
    if (hovered && ge.drag == Drag::None && !over && !hotPin.v) {
        float best = 7.0f * dpi;
        for (const GraphLink& l : g.links)
            if (const View *a = viewOf(l.from), *b = viewOf(l.to); a && b)
                if (const float r = distanceTo(curveOf(outPos(*a, l.out), inPos(*b, l.in), z), mouse); r < best) best = r, hotLink = &l;
    }
    // Bağ çekilirken bırakılacak yer: yakındaki uç, olmazsa imlecin altındaki düğümün uygun ucu.
    Pin target;
    if (linking) {
        auto fits = [&](const Pin& p) {
            if (!p.v || p.v->n->id == ge.pinNode) return false;
            return ge.pinOut ? !g.dependsOn(ge.pinNode, p.v->n->id) : !g.dependsOn(p.v->n->id, ge.pinNode);
        };
        target = pinNear(std::max(20.0f * z, 16.0f * dpi), ge.pinOut ? 2 : 1);
        if (!target.v && over) {
            if (ge.pinOut) {
                const GraphOutput* o = outputOf(g, ge.pinNode, ge.pinKey);
                if (const GraphParam* p = o ? inputFor(g, *over->n, o->type) : nullptr) target = {over, p->key, false, p->type(), inPos(*over, p->key)};
            } else if (!over->def->outputs.empty()) {
                const GraphOutput& o = over->def->outputs.front();
                target = {over, o.key, true, o.type, outPos(*over, o.key)};
            }
        }
        if (!fits(target)) target = {};
    }

    // ── Fare ──
    auto start = [&](Drag kind, int button) {
        ge.drag = kind;
        ge.button = button;
        ge.from = mouse;
        ge.moved = false;
    };
    auto openAdd = [&](ImVec2 p, bool pending) {
        ge.pending = pending;
        ge.search.clear();
        ge.menuAt = toCanvas(p);
        if (pending && !ge.pinOut) ge.menuAt.x -= kGraphNodeWidth;
        ge.menuAt.y -= pending ? kGraphHeader + kGraphBand + kGraphPad : 0.0f;
        ImGui::OpenPopup("addnode");
    };
    if (hovered && ge.drag == Drag::None) {
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hotPin.v) {
                start(Drag::Link, 0);
                ge.pinNode = hotPin.v->n->id;
                ge.pinKey = hotPin.key;
                ge.pinOut = hotPin.out;
                ge.detached = {};
                if (const GraphLink* l = hotPin.out ? nullptr : g.linkTo(ge.pinNode, hotPin.key)) { // dolu giriş: bağın ucu ele gelir
                    ge.detached = *l;
                    ge.pinNode = l->from;
                    ge.pinKey = l->out;
                    ge.pinOut = true;
                }
            } else if (over) {
                const int id = over->n->id;
                if (io.KeyCtrl || io.KeyShift) {
                    if (selected(id)) std::erase(ge.sel, id);
                    else ge.sel.push_back(id);
                } else if (!selected(id)) {
                    ge.sel = {id};
                }
                start(Drag::Move, 0);
            } else if (hotLink && io.KeyAlt) {
                const GraphLink cut = *hotLink;
                graphEdit(e, d, 0, [&](MaterialGraph& m) { m.disconnect(cut.to, cut.in); });
            } else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                openAdd(mouse, false);
            } else {
                if (!io.KeyCtrl && !io.KeyShift) ge.sel.clear();
                start(Drag::Box, 0);
            }
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
            start(Drag::Pan, 2);
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            start(Drag::Pan, 1);
            ge.menuNode = over ? over->n->id : 0;
            ge.menuLink = hotLink ? *hotLink : GraphLink{};
        }
    }
    if (ge.drag != Drag::None) {
        if (std::hypot(mouse.x - ge.from.x, mouse.y - ge.from.y) > 3.0f * dpi) ge.moved = true;
        if (ge.drag == Drag::Pan && ge.moved) {
            ge.pan = Vec2f(ge.pan.x + io.MouseDelta.x, ge.pan.y + io.MouseDelta.y);
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        }
        if (!ImGui::IsMouseDown(ge.button)) {
            const Drag kind = ge.drag;
            ge.drag = Drag::None;
            if (kind == Drag::Move && ge.moved) {
                const std::vector<int> moved = ge.sel;
                graphEdit(e, d, 0, [&](MaterialGraph& m) {
                    for (const int id : moved)
                        if (GraphNode* n = m.find(id)) n->pos = Vec2f(std::round(n->pos.x + shift.x), std::round(n->pos.y + shift.y));
                }, false);
            } else if (kind == Drag::Move && over && !io.KeyCtrl && !io.KeyShift) {
                ge.sel = {over->n->id}; // çoklu seçimde tek düğüme tıklandı
            } else if (kind == Drag::Box && ge.moved) {
                const ImVec2 lo(std::min(ge.from.x, mouse.x), std::min(ge.from.y, mouse.y)), hi(std::max(ge.from.x, mouse.x), std::max(ge.from.y, mouse.y));
                for (const View& v : views)
                    if (v.a.x < hi.x && v.b.x > lo.x && v.a.y < hi.y && v.b.y > lo.y && !selected(v.n->id)) ge.sel.push_back(v.n->id);
            } else if (kind == Drag::Link) {
                const GraphLink old = ge.detached;
                if (target.v) {
                    const GraphLink l = ge.pinOut ? GraphLink{ge.pinNode, ge.pinKey, target.v->n->id, target.key} : GraphLink{target.v->n->id, target.key, ge.pinNode, ge.pinKey};
                    if (!(old == l))
                        graphEdit(e, d, 0, [&](MaterialGraph& m) {
                            if (old.from) m.disconnect(old.to, old.in);
                            m.connect(l.from, l.out, l.to, l.in);
                        });
                } else if (old.from && ge.moved) {
                    graphEdit(e, d, 0, [&](MaterialGraph& m) { m.disconnect(old.to, old.in); });
                } else if (ge.moved && !over) {
                    openAdd(mouse, true); // boşa bırakılan bağ: takılacak düğüm sorulur
                }
            } else if (kind == Drag::Pan && ge.button == 1 && !ge.moved) {
                if (ge.menuNode) {
                    if (!selected(ge.menuNode)) ge.sel = {ge.menuNode};
                    ImGui::OpenPopup("nodemenu");
                } else if (ge.menuLink.from) {
                    ge.menuAt = toCanvas(mouse);
                    ImGui::OpenPopup("linkmenu");
                } else {
                    openAdd(mouse, false);
                }
            }
        }
    }
    // ── Klavye ──
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput && ge.drag == Drag::None && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        const std::vector<int> sel = ge.sel;
        if ((ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) && std::any_of(sel.begin(), sel.end(), [&](int id) { return id != g.output(); })) {
            graphEdit(e, d, 0, [&](MaterialGraph& m) { for (const int id : sel) m.remove(id); });
            ge.sel.clear();
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && !sel.empty()) {
            std::vector<int> twins;
            graphEdit(e, d, 0, [&](MaterialGraph& m) { twins = m.duplicate(sel, Vec2f(28.0f, 28.0f)); });
            ge.sel = twins;
        } else if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) {
            ge.sel.clear();
            for (const GraphNode& n : g.nodes) ge.sel.push_back(n.id);
        } else if (!io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) {
            ge.fit = true;
        } else if (hovered && ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
            openAdd(mouse, false);
        }
    }
    // Kütüphaneden sürüklenen doku tuvalde düğüm olur.
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadTexture)) {
            const std::string file = static_cast<const char*>(p->Data);
            ge.pending = false;
            const Vec2f c = toCanvas(mouse);
            addGraphNode(e, d, "image", Vec2f(c.x - kGraphNodeWidth * 0.5f, c.y - 30.0f), file);
        }
        ImGui::EndDragDropTarget();
    }

    // ── Çizim ──
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(at, end, true);
    dl->AddRectFilled(at, end, ui::col(pal.bg0), 8.0f);
    float step = 24.0f * z; // nokta ızgara; uzaklaşınca seyrelir
    while (step < 18.0f * dpi) step *= 2.0f;
    for (float y = at.y + std::fmod(std::fmod(origin.y - at.y, step) + step, step); y < end.y; y += step)
        for (float x = at.x + std::fmod(std::fmod(origin.x - at.x, step) + step, step); x < end.x; x += step) dl->AddRectFilled(ImVec2(x, y), ImVec2(x + 1.5f, y + 1.5f), ui::col(pal.border, 0.8f));
    const bool detail = ge.zoom > 0.42f; // çok uzaktan yalnız başlık ve küçük resim
    for (const GraphLink& l : g.links) {
        if (linking && ge.detached.from && l == ge.detached) continue;
        const View *a = viewOf(l.from), *b = viewOf(l.to);
        if (!a || !b) continue;
        const Curve c = curveOf(outPos(*a, l.out), inPos(*b, l.in), z);
        const bool hot = hotLink == &l || selected(l.from) || selected(l.to);
        const GraphOutput* o = outputOf(g, l.from, l.out);
        dl->AddBezierCubic(c.a, c.b, c.c, c.d, pinColor(o ? o->type : PinType::Value, hot ? 1.0f : 0.6f), (hotLink == &l ? 3.2f : 2.0f) * std::max(z, 0.6f));
    }
    ImFont* const font = ui::fonts().regular;
    ImFont* const bold = ui::fonts().semibold;
    const float base = ui::fonts().baseSize, fs = base * 0.92f * z, radius = 7.0f * z;
    auto label = [&](ImFont* f, float px, ImVec2 p, ImU32 color, const std::string& text, float width, bool right = false) {
        const float w = f->CalcTextSizeA(px, FLT_MAX, 0.0f, text.c_str()).x;
        const ImVec4 clip(p.x, p.y - 2.0f, p.x + width, p.y + px * 1.5f);
        dl->AddText(f, px, ImVec2(right ? std::max(p.x, p.x + width - w) : p.x, p.y), color, text.c_str(), nullptr, 0.0f, &clip);
    };
    for (const View& v : views) {
        const int id = v.n->id;
        ge.widgets.emplace_back("node:" + std::to_string(id), ImVec4(v.a.x, v.a.y, v.b.x, v.b.y));
        if (v.b.x < at.x || v.a.x > end.x || v.b.y < at.y || v.a.y > end.y) continue;
        const bool sel = selected(id), result = v.n->type == "output";
        dl->AddRectFilled(ImVec2(v.a.x + 2.0f * z, v.a.y + 3.0f * z), ImVec2(v.b.x + 2.0f * z, v.b.y + 4.0f * z), IM_COL32(0, 0, 0, pal.light ? 28 : 80), radius);
        dl->AddRectFilled(v.a, v.b, ui::col(pal.bg1), radius);
        dl->AddRectFilled(v.a, ImVec2(v.b.x, v.a.y + kGraphHeader * z), ui::col(over == &v && ge.drag == Drag::None ? pal.bg3 : pal.bg2), radius, ImDrawFlags_RoundCornersTop);
        const float hx = v.a.x + 8.0f * z, hy = v.a.y + (kGraphHeader * z - base * z) * 0.5f;
        dl->AddText(font, base * z, ImVec2(hx, hy), ui::col(pal.textDim), categoryIcon(v.def->category));
        const auto bad = std::find_if(ge.problems.begin(), ge.problems.end(), [&](const auto& p) { return p.first == id; });
        const float room = kGraphNodeWidth - 34.0f - (bad != ge.problems.end() ? 20.0f : 0.0f);
        label(bold, base * z, ImVec2(hx + base * 1.45f * z, hy), ui::col(pal.text), ui::Elide(nodeTitle(*v.n), room * 0.94f * ImGui::GetFontSize() / base), room * z);
        if (bad != ge.problems.end()) {
            dl->AddText(font, base * z, ImVec2(v.b.x - 22.0f * z, hy), ui::col(pal.warning), ICON_TRIANGLE_ALERT);
            if (over == &v && mouse.y < v.a.y + kGraphHeader * z) ImGui::SetTooltip("%s", bad->second.c_str());
        }
        if (!result) {
            // Küçük resim karonun orta şerididir: oranı bozulmaz.
            const ImVec2 ta(v.a.x + 7.0f * z, v.a.y + (kGraphHeader + 6.0f) * z), tb(v.b.x - 7.0f * z, v.a.y + (kGraphHeader + kGraphBand) * z);
            if (const auto it = ge.thumbs.find(id); it != ge.thumbs.end() && ge.atlas) {
                const float w = 1.0f / static_cast<float>(kAtlasCols), h = 1.0f / static_cast<float>(ge.atlasRows), ratio = (tb.y - ta.y) / (tb.x - ta.x);
                const float half = 0.5f / static_cast<float>(GraphWorker::kThumb); // komşu resim sızmasın
                const float u0 = (static_cast<float>(it->second % kAtlasCols) + half) * w, u1 = (static_cast<float>(it->second % kAtlasCols) + 1.0f - half) * w;
                const float v0 = (static_cast<float>(it->second / kAtlasCols) + 0.5f - ratio * 0.5f) * h, v1 = (static_cast<float>(it->second / kAtlasCols) + 0.5f + ratio * 0.5f) * h;
                dl->AddImageRounded(texId(ge.atlas), ta, tb, ImVec2(u0, v0), ImVec2(u1, v1), IM_COL32_WHITE, 4.0f * z);
            } else {
                dl->AddRectFilled(ta, tb, ui::col(pal.bg2), 4.0f * z);
            }
        }
        dl->AddRect(v.a, v.b, sel ? ui::col(pal.accent) : ui::col(pal.border), radius, 0, sel ? std::max(2.0f * z, 1.5f) : 1.0f);
        const float textY = -0.62f * fs;
        for (size_t i = 0; i < v.def->outputs.size(); ++i) {
            const GraphOutput& o = v.def->outputs[i];
            const ImVec2 p(v.b.x, rowY(v, i));
            if (detail) label(font, fs, ImVec2(v.a.x + 10.0f * z, p.y + textY), ui::col(pal.textDim), o.name, (kGraphNodeWidth - 20.0f) * z, true);
            dl->AddCircleFilled(p, kPinRadius * z, pinColor(o.type));
            dl->AddCircle(p, kPinRadius * z, ui::col(pal.bg0), 0, 1.5f * z);
            ge.widgets.emplace_back("out:" + std::to_string(id) + ":" + o.key, ImVec4(p.x - 3, p.y - 3, p.x + 3, p.y + 3));
        }
        for (size_t i = 0; i < v.ins.size(); ++i) {
            const GraphParam& in = *v.ins[i];
            const ImVec2 p(v.a.x, rowY(v, v.def->outputs.size() + i));
            const bool full = g.linkTo(id, in.key) != nullptr;
            if (detail) {
                label(font, fs, ImVec2(p.x + 10.0f * z, p.y + textY), ui::col(full ? pal.text : pal.textDim), in.name, (kGraphNodeWidth - 20.0f) * z);
                if (!full && !result && in.kind != GraphParam::Kind::Uv) {
                    const mtlx::Value value = g.value(*v.n, in.key);
                    if (in.kind == GraphParam::Kind::Color) {
                        const Color3f c = Color3f(value[0], value[1], value[2]).linearToSRGB();
                        dl->AddRectFilled(ImVec2(v.b.x - 28.0f * z, p.y - 5.0f * z), ImVec2(v.b.x - 10.0f * z, p.y + 5.0f * z), ImGui::GetColorU32(ImVec4(c.r, c.g, c.b, 1.0f)), 2.0f * z);
                    } else {
                        char num[24];
                        std::snprintf(num, sizeof(num), "%.2f", static_cast<double>(value[0]));
                        label(font, fs, ImVec2(p.x + 10.0f * z, p.y + textY), ui::col(pal.textFaint), num, (kGraphNodeWidth - 20.0f) * z, true);
                    }
                }
            }
            if (full) dl->AddCircleFilled(p, kPinRadius * z, pinColor(in.type()));
            else dl->AddCircleFilled(p, kPinRadius * z, ui::col(pal.bg2)), dl->AddCircle(p, (kPinRadius - 0.75f) * z, pinColor(in.type()), 0, 1.5f * z);
            ge.widgets.emplace_back("in:" + std::to_string(id) + ":" + in.key, ImVec4(p.x - 3, p.y - 3, p.x + 3, p.y + 3));
        }
    }
    if (const Pin& hot = linking ? target : hotPin; hot.v) dl->AddCircle(hot.at, (kPinRadius + 3.0f) * z, ui::col(pal.text), 0, 1.8f * z);
    if (linking) {
        if (const View* v = viewOf(ge.pinNode)) {
            const ImVec2 fixed = ge.pinOut ? outPos(*v, ge.pinKey) : inPos(*v, ge.pinKey), free = target.v ? target.at : mouse;
            const Curve c = ge.pinOut ? curveOf(fixed, free, z) : curveOf(free, fixed, z);
            const GraphOutput* o = ge.pinOut ? outputOf(g, ge.pinNode, ge.pinKey) : nullptr;
            dl->AddBezierCubic(c.a, c.b, c.c, c.d, o ? pinColor(o->type) : ui::col(pal.text), 2.4f * std::max(z, 0.6f));
        }
    }
    if (ge.drag == Drag::Box && ge.moved) {
        dl->AddRectFilled(ge.from, mouse, ui::col(pal.accentSoft));
        dl->AddRect(ge.from, mouse, ui::col(pal.accent));
    }
    if (g.nodes.size() <= 1) {
        const char* const text = "Sağ tıklayıp düğüm ekleyin ya da kütüphaneden buraya doku sürükleyin.";
        const float w = ImGui::CalcTextSize(text).x;
        dl->AddText(ImVec2(mid.x - w * 0.5f, end.y - 44.0f * dpi), ui::col(pal.textDim), text);
    }
    dl->AddRect(at, end, ui::col(pal.border), 8.0f);
    dl->PopClipRect();
    if (hovered && ge.drag == Drag::None && hotLink) ui::Tooltip("Alt + tık: bağı kes. Sağ tık: seçenekler");
    drawGraphMenus(e, d);
}

// ── Menüler ──────────────────────────────────────────────────────────────

void Application::drawGraphMenus(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d) {
    GraphEditor& ge = m_graph;
    const ui::Palette& pal = ui::palette();
    const float s = m_s.dpiScale;
    static GraphLink insertInto; // "araya ekle": seçilen düğüm bu bağın ortasına girer
    ImGui::SetNextWindowSize(ImVec2(360.0f * s, 0));
    if (ImGui::BeginPopup("addnode")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        const bool enter = ImGui::InputTextWithHint("##search", ICON_SEARCH "  Düğüm ara…", &ge.search, ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string q = foldName(ge.search);
        const GraphNodeDef* chosen = nullptr;
        const GraphNodeDef* first = nullptr;
        ImGui::BeginChild("nodelist", ImVec2(0, 380.0f * s));
        const char* category = "";
        const float row = ImGui::GetTextLineHeight() * 2.0f + 8.0f * s;
        for (const GraphNodeDef& def : graphNodeDefs()) {
            if (!*def.category) continue;
            if (!q.empty() && foldName(std::string(def.name) + " " + def.hint + " " + def.tags).find(q) == std::string::npos) continue;
            if (std::string_view(category) != def.category) {
                category = def.category;
                ImGui::Spacing();
                ImGui::TextColored(pal.textFaint, "%s", category);
            }
            if (!first) first = &def;
            ImGui::PushID(def.type);
            const ImVec2 a = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##n", !q.empty() && first == &def, ImGuiSelectableFlags_None, ImVec2(0, row))) chosen = &def;
            ge.widgets.emplace_back(std::string("menu:") + def.type, ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float line = ImGui::GetTextLineHeight();
            dl->AddText(ImVec2(a.x + 8.0f * s, a.y + (row - line) * 0.5f), ui::col(pal.textDim), categoryIcon(def.category));
            dl->AddText(ImVec2(a.x + 34.0f * s, a.y + 3.0f * s), ui::col(pal.text), def.name);
            dl->AddText(ui::fonts().regular, ImGui::GetFontSize() * 0.9f, ImVec2(a.x + 34.0f * s, a.y + 3.0f * s + line), ui::col(pal.textDim), ui::Elide(def.hint, (ImGui::GetContentRegionAvail().x - 40.0f * s) / 0.9f).c_str());
            ImGui::PopID();
        }
        if (!first) ui::Hint("Eşleşen düğüm yok.");
        ImGui::EndChild();
        if (enter) chosen = first;
        if (chosen) {
            const GraphLink between = insertInto;
            insertInto = {};
            const int id = addGraphNode(e, d, chosen->type, ge.menuAt);
            if (id && between.from) {
                // Aynı geri al adımında: eski bağ yeni düğümün içinden geçer.
                auto g = std::make_shared<MaterialGraph>(*d->graph());
                const GraphOutput* o = outputOf(*g, between.from, between.out);
                const GraphParam* p = o ? inputFor(*g, *g->find(id), o->type) : nullptr;
                if (p && g->connect(between.from, between.out, id, p->key) && g->connect(id, chosen->outputs.front().key, between.to, between.in)) materialLive(e, [&] { d->setGraph(g); });
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else {
        ge.pending = false;
        insertInto = {};
    }
    if (ImGui::BeginPopup("nodemenu")) {
        const std::vector<int> sel = ge.sel;
        const bool only = sel.size() == 1 && sel[0] == d->graph()->output();
        if (ImGui::MenuItem(ICON_COPY "  Çoğalt", "Ctrl+D", false, !only)) {
            std::vector<int> twins;
            graphEdit(e, d, 0, [&](MaterialGraph& m) { twins = m.duplicate(sel, Vec2f(28.0f, 28.0f)); });
            ge.sel = twins;
        }
        if (ImGui::MenuItem(ICON_X "  Bağlarını kopar"))
            graphEdit(e, d, 0, [&](MaterialGraph& m) {
                std::erase_if(m.links, [&](const GraphLink& l) { return std::find(sel.begin(), sel.end(), l.from) != sel.end() || std::find(sel.begin(), sel.end(), l.to) != sel.end(); });
            });
        ImGui::Separator();
        if (ImGui::MenuItem(ICON_TRASH_2 "  Sil", "Del", false, !only)) {
            graphEdit(e, d, 0, [&](MaterialGraph& m) { for (const int id : sel) m.remove(id); });
            ge.sel.clear();
        }
        ImGui::EndPopup();
    }
    bool insert = false;
    if (ImGui::BeginPopup("linkmenu")) {
        if (ImGui::MenuItem(ICON_PLUS "  Araya düğüm ekle…")) insert = true;
        ge.widgets.emplace_back("insert", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
        if (ImGui::MenuItem(ICON_X "  Bağı kaldır")) {
            const GraphLink l = ge.menuLink;
            graphEdit(e, d, 0, [&](MaterialGraph& m) { m.disconnect(l.to, l.in); });
        }
        ImGui::EndPopup();
    }
    if (insert) {
        insertInto = ge.menuLink;
        ge.search.clear();
        ge.menuAt = Vec2f(ge.menuAt.x - kGraphNodeWidth * 0.5f, ge.menuAt.y - 40.0f);
        ImGui::OpenPopup("addnode");
    }
}

// ── Düğüm ayarları ───────────────────────────────────────────────────────

bool Application::drawRampEditor(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d, int node) {
    GraphEditor& ge = m_graph;
    const ui::Palette& pal = ui::palette();
    const float s = m_s.dpiScale;
    const std::shared_ptr<const MaterialGraph> hold = d->graph();
    const GraphNode& n = *hold->find(node);
    struct Stop {
        float at;
        Color3f color;
    };
    std::vector<Stop> stops;
    const int count = static_cast<int>(hold->value(n, "count")[0]);
    for (int i = 0; i < count; ++i) {
        const mtlx::Value c = hold->value(n, "c" + std::to_string(i));
        stops.push_back({hold->value(n, "p" + std::to_string(i))[0], Color3f(c[0], c[1], c[2])});
    }
    ge.rampStop = std::clamp(ge.rampStop, 0, count - 1);
    auto colorAt = [&](float t) {
        std::vector<Stop> sorted = stops;
        std::stable_sort(sorted.begin(), sorted.end(), [](const Stop& a, const Stop& b) { return a.at < b.at; });
        std::vector<mtlx::Value> in{mtlx::Value::splat(t), hold->value(n, "interp"), mtlx::Value::splat(static_cast<float>(count))};
        for (const Stop& k : sorted) in.push_back(mtlx::Value::splat(k.at)), in.push_back(mtlx::Value{{k.color.r, k.color.g, k.color.b, 0.0f}});
        const mtlx::Value c = mtlx::evalFunction(mtlx::Fn::Ramp, in.data(), static_cast<int>(in.size()));
        return Color3f(c[0], c[1], c[2]);
    };
    auto store = [&](unsigned int key, const std::vector<Stop>& list) {
        graphEdit(e, d, key, [&](MaterialGraph& g) {
            g.set(node, "count", static_cast<float>(list.size()));
            for (size_t i = 0; i < list.size(); ++i) {
                g.set(node, "p" + std::to_string(i), std::clamp(list[i].at, 0.0f, 1.0f));
                g.set(node, "c" + std::to_string(i), list[i].color);
            }
        });
    };
    const float w = ImGui::GetContentRegionAvail().x, h = 26.0f * s, knob = 7.0f * s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("ramp", ImVec2(w, h + knob * 2.4f));
    ge.widgets.emplace_back("ramp", ImVec4(a.x, a.y, a.x + w, a.y + h));
    const float x0 = a.x + knob, x1 = a.x + w - knob;
    const float at = std::clamp((ImGui::GetIO().MousePos.x - x0) / (x1 - x0), 0.0f, 1.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    constexpr int kSteps = 64;
    for (int i = 0; i < kSteps; ++i) {
        const Color3f c = colorAt((static_cast<float>(i) + 0.5f) / kSteps).clamp(0.0f, 1.0f).linearToSRGB();
        dl->AddRectFilled(ImVec2(x0 + (x1 - x0) * static_cast<float>(i) / kSteps, a.y), ImVec2(x0 + (x1 - x0) * static_cast<float>(i + 1) / kSteps + 0.5f, a.y + h), ImGui::GetColorU32(ImVec4(c.r, c.g, c.b, 1.0f)));
    }
    dl->AddRect(ImVec2(x0, a.y), ImVec2(x1, a.y + h), ui::col(pal.border), 2.0f);
    bool changed = false;
    if (ImGui::IsItemActivated()) {
        int hit = -1;
        for (int i = 0; i < count; ++i)
            if (std::abs(x0 + (x1 - x0) * stops[static_cast<size_t>(i)].at - ImGui::GetIO().MousePos.x) < knob * 1.3f) hit = i;
        if (hit < 0 && count < mtlx::kMaxRampStops) { // boş yere tıklama: o renkte yeni durak
            std::vector<Stop> next = stops;
            next.push_back({at, colorAt(at)});
            store(0, next);
            hit = count;
            changed = true;
        }
        if (hit >= 0) ge.rampStop = hit;
    } else if (ImGui::IsItemActive() && ImGui::GetIO().MouseDelta.x != 0.0f) {
        std::vector<Stop> next = stops;
        next[static_cast<size_t>(ge.rampStop)].at = at;
        store(ImGui::GetID("rampdrag"), next);
        changed = true;
    }
    ui::Tooltip("Durağı sürükleyin; boş yere tıklayınca yeni durak eklenir");
    for (int i = 0; i < count; ++i) {
        const Stop& k = stops[static_cast<size_t>(i)];
        const float x = x0 + (x1 - x0) * k.at, y = a.y + h;
        const Color3f c = k.color.clamp(0.0f, 1.0f).linearToSRGB();
        const bool on = i == ge.rampStop;
        dl->AddTriangleFilled(ImVec2(x, y - 2.0f * s), ImVec2(x - knob, y + knob * 1.9f), ImVec2(x + knob, y + knob * 1.9f), ui::col(on ? pal.accent : pal.text));
        dl->AddRectFilled(ImVec2(x - knob * 0.45f, y + knob * 0.95f), ImVec2(x + knob * 0.45f, y + knob * 1.7f), ImGui::GetColorU32(ImVec4(c.r, c.g, c.b, 1.0f)));
    }
    if (changed) return true;
    const float btn = ImGui::GetFrameHeight();
    ImGui::SetNextItemWidth(w - btn - 4.0f);
    Color3f c = stops[static_cast<size_t>(ge.rampStop)].color;
    if (ui::ColorEdit("##stop", c)) {
        std::vector<Stop> next = stops;
        next[static_cast<size_t>(ge.rampStop)].color = c;
        store(ImGui::GetID("rampcolor"), next);
        return true;
    }
    ImGui::SameLine(0, 4);
    ImGui::BeginDisabled(count <= 2);
    if (ui::IconButton(ICON_TRASH_2, "Durağı sil")) {
        std::vector<Stop> next = stops;
        next.erase(next.begin() + ge.rampStop);
        ge.rampStop = std::max(0, ge.rampStop - 1);
        store(0, next);
        changed = true;
    }
    ImGui::EndDisabled();
    return changed;
}

void Application::drawGraphPanel(const MaterialEdit& e, const std::shared_ptr<DisneyMaterial>& d) {
    using Kind = GraphParam::Kind;
    GraphEditor& ge = m_graph;
    const ui::Palette& pal = ui::palette();
    const std::shared_ptr<const MaterialGraph> hold = d->graph();
    const MaterialGraph& g = *hold;
    const GraphNode* n = ge.sel.size() == 1 ? g.find(ge.sel[0]) : nullptr;
    auto heading = [&](const std::string& title, const char* hint) {
        ImGui::PushFont(ui::fonts().semibold, 0.0f);
        ImGui::TextUnformatted(title.c_str());
        ImGui::PopFont();
        if (hint && *hint) ui::Hint(hint);
    };
    if (ge.sel.size() > 1) {
        heading(std::to_string(ge.sel.size()) + " düğüm seçili", "Sürükleyerek birlikte taşınır. Ctrl+D çoğaltır, Del siler.");
        return;
    }
    if (!n || n->type == "output") {
        // Sonuç: malzemenin kendisi.
        heading("Malzeme", n ? "Bağlanan girişler malzemenin dokusu olur; bağlanmayanlar Ayarlar'daki değerde kalır." : "Bir düğüm seçince ayarları burada açılır.");
        drawStudioInfo();
        if (ui::BeginProps("graphout", 0.42f)) {
            ui::Prop("Çözünürlük", "Kaydedilen dokuların kenarı. Otomatik: bağlı görüntülerinki, yalnız desen varsa 1024");
            static constexpr int kSides[] = {0, 512, 1024, 2048, 4096};
            const std::string now = g.resolution ? std::to_string(g.resolution) : "Otomatik";
            if (ImGui::BeginCombo("##res", now.c_str())) {
                for (const int side : kSides)
                    if (ImGui::Selectable(side ? std::to_string(side).c_str() : "Otomatik", side == g.resolution)) graphEdit(e, d, 0, [&](MaterialGraph& m) { m.resolution = side; });
                ImGui::EndCombo();
            }
            float tiles = d->textureScale();
            ui::Prop("Tekrar", "Karo yüzeyde kaç kez tekrarlansın (Ayarlar'daki doku yerleşimi)");
            if (ui::SliderF("##tiles", &tiles, 0.1f, 20.0f, "%.2f", ImGuiSliderFlags_Logarithmic)) {
                materialUndo(e, ImGui::GetID("tiles"));
                materialLive(e, [&] { d->setTextureScale(tiles); });
            }
            auto strength = [&](TextureSlot slot, const char* name, float PbrMaps::*field) {
                if (!graphDrives(*d, slot)) return;
                PbrMaps m = d->pbrMaps();
                ui::Prop(name);
                if (ui::SliderF(name, &(m.*field), 0.0f, 4.0f)) {
                    materialUndo(e, ImGui::GetID(name));
                    materialLive(e, [&] { d->setPbrMaps(m); });
                }
            };
            strength(TextureSlot::Bump, "Kabartma gücü", &PbrMaps::bumpStrength);
            strength(TextureSlot::Normal, "Normal gücü", &PbrMaps::normalStrength);
            ui::Prop("Bütün yuvalar", "Az kullanılan yuvaları da göster (yansıma, vernik, geçirgenlik, AO…)");
            bool all = g.value(*g.find(g.output()), "all")[0] > 0.5f;
            if (ui::Toggle("all", &all)) graphEdit(e, d, 0, [&](MaterialGraph& m) { m.set(m.output(), "all", all ? 1.0f : 0.0f); }, false);
            ge.widgets.emplace_back("allslots", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
            ui::EndProps();
        }
        return;
    }
    const GraphNodeDef& def = *graphNodeDef(n->type);
    const int id = n->id;
    heading(def.name, def.hint);
    ImGui::Spacing();
    ImGui::PushID(id);
    if (n->type == "image") {
        const std::string text = n->file.empty() ? std::string(ICON_IMAGE_PLUS "  Doku seç…") : ICON_IMAGE "  " + ui::Elide(ui::textureLabel(n->file), ImGui::GetContentRegionAvail().x - 40.0f * m_s.dpiScale);
        if (ui::GhostButton(text.c_str(), ImVec2(-FLT_MIN, 0))) ImGui::OpenPopup("pick");
        if (!n->file.empty()) ui::Tooltip(n->file.c_str());
        ge.widgets.emplace_back("file", ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
        auto assign = [&](const std::string& file) {
            addTexture(file);
            const std::string set = udimPatternOf(file);
            graphEdit(e, d, 0, [&](MaterialGraph& m) { m.find(id)->file = set.empty() ? file : set; });
        };
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadTexture)) assign(static_cast<const char*>(p->Data));
            ImGui::EndDragDropTarget();
        }
        std::string chosen;
        bool remove = false;
        if (texturePicker("Doku", n->file, false, [](TextureRole) { return false; }, chosen, remove) && !chosen.empty()) assign(chosen);
        for (const auto& [node, why] : ge.problems)
            if (node == id) ImGui::TextColored(pal.warning, "%s", ui::Elide(why, ImGui::GetContentRegionAvail().x).c_str());
    }
    if (n->type == "ramp" && drawRampEditor(e, d, id)) {
        ImGui::PopID();
        return;
    }
    if (ui::BeginProps("node", 0.42f)) {
        const GraphNode& cur = *hold->find(id);
        for (const GraphParam& p : def.params) {
            const GraphLink* l = p.pin ? g.linkTo(id, p.key) : nullptr;
            if (p.kind == Kind::Uv && !l) continue;
            if (n->type == "ramp" && (std::string_view(p.key) == "count" || !*p.name)) continue; // duraklar yukarıdaki şeritte
            ui::Prop(p.name, p.tip);
            ImGui::PushID(p.key);
            const mtlx::Value now = g.value(cur, p.key);
            const unsigned int key = ImGui::GetID("v");
            auto set = [&](const mtlx::Value& v, unsigned int k) { graphEdit(e, d, k, [&](MaterialGraph& m) { m.set(id, p.key, v); }); };
            if (l) {
                // Değer bağdan geliyor: kaynağı ve koparma düğmesi.
                const GraphNode* from = g.find(l->from);
                const float btn = ImGui::GetFrameHeight();
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(pal.textDim, "%s", ui::Elide("← " + (from ? nodeTitle(*from) : std::string()), ImGui::GetContentRegionAvail().x - btn - 4.0f).c_str());
                ImGui::SameLine(0, 0);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, ImGui::GetContentRegionAvail().x - btn));
                if (ui::IconButton(ICON_X, "Bağı kaldır")) graphEdit(e, d, 0, [&](MaterialGraph& m) { m.disconnect(id, p.key); });
            } else if (p.kind == Kind::Color) {
                Color3f c(now[0], now[1], now[2]);
                if (ui::ColorEdit("##c", c)) set(mtlx::Value{{c.r, c.g, c.b, 0.0f}}, key);
            } else if (p.kind == Kind::Choice) {
                int i = static_cast<int>(now[0]);
                if (p.options.size() <= 3) {
                    if (ui::Segmented("##o", &i, p.options.data(), static_cast<int>(p.options.size()))) set(mtlx::Value::splat(static_cast<float>(i)), 0);
                } else if (ImGui::BeginCombo("##o", p.options[static_cast<size_t>(i)])) {
                    for (size_t k = 0; k < p.options.size(); ++k)
                        if (ImGui::Selectable(p.options[k], static_cast<int>(k) == i)) set(mtlx::Value::splat(static_cast<float>(k)), 0);
                    ImGui::EndCombo();
                }
            } else if (p.kind == Kind::Toggle) {
                bool on = now[0] > 0.5f;
                if (ui::Toggle("##t", &on)) set(mtlx::Value::splat(on ? 1.0f : 0.0f), 0);
            } else if (p.kind == Kind::Integer) {
                int v = static_cast<int>(now[0]);
                const bool wide = p.hi - p.lo > 60.0f && std::string_view(p.key) != "seed";
                if (ui::SliderI("##i", &v, static_cast<int>(p.lo), static_cast<int>(p.hi), "%d", wide ? ImGuiSliderFlags_Logarithmic : 0)) set(mtlx::Value::splat(static_cast<float>(v)), key);
            } else {
                float v = now[0];
                if (ui::SliderF("##f", &v, p.lo, p.hi, p.hi - p.lo > 50.0f ? "%.0f" : "%.2f")) set(mtlx::Value::splat(v), key);
            }
            ge.widgets.emplace_back(std::string("param:") + p.key, ImVec4(ImGui::GetItemRectMin().x, ImGui::GetItemRectMin().y, ImGui::GetItemRectMax().x, ImGui::GetItemRectMax().y));
            ImGui::PopID();
        }
        ui::EndProps();
    }
    ImGui::PopID();
}

} // namespace photon
