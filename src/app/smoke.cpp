// smoke.cpp — Etkileşim duman testleri (--screenshot … --ui <ad>): arayüzü kullanıcının yaptığı yoldan,
// ImGui'ye verilen gerçek fare ve tuş olaylarıyla dener; sonucu stdout'a "SMOKE <ad> OK/FAIL" yazar.
// Ekran görüntüsü adımlar bitince alınır. Olaylar GLFW arka ucundan SONRA verilir (aynı karede
// sonuncu geçerlidir).
#include "app/application.h"
#include "app/viewport_math.h"
#include "core/image/image_io.h"
#include "geometry/mesh.h"
#include "core/platform/path.h"
#include "materials/disney.h"
#include "scene/placement.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <tuple>
#include <unordered_set>
#include <vector>

namespace photon {

bool isSmokeUi(const std::string& ui) {
    for (const char* s : {"surfacedrag", "reimport", "pivot", "texdrag", "quickbar", "matdrag", "snapdrag", "lightmix", "shots",
                          "compare", "styles", "uvhandles", "shotbatch", "chrome", "snapmenu", "cammenu",
                          "studiomake", "studiosave", "texsetmake", "mappick", "mapdrop", "previewobj", "viewcube", "region", "history", "udim", "udimrt", "mtlx", "nodegraph", "nodemenus"})
        if (ui == s) return true;
    return false;
}

namespace {

/// Sırayla çalışan adımlar: true dönen adım biter, false dönen sonraki karede yeniden denenir.
struct Script {
    std::vector<std::function<bool()>> steps;
    size_t at = 0;

    void then(std::function<bool()> f) { steps.push_back(std::move(f)); }
    void run(std::function<void()> f) {
        steps.push_back([f = std::move(f)] {
            f();
            return true;
        });
    }
    void wait(int n) {
        for (int i = 0; i < n; ++i) steps.push_back([] { return true; });
    }
    void button(bool down, int which = 0) {
        run([=] { ImGui::GetIO().AddMouseButtonEvent(which, down); });
        wait(2);
    }
    /// @p where her çağrıda yeniden sorulur (panel kayabilir); bulunamazsa bekler.
    void moveTo(std::function<bool(ImVec2&)> where) {
        steps.push_back([where = std::move(where)] {
            ImVec2 p;
            if (!where(p)) return false;
            ImGui::GetIO().AddMousePosEvent(p.x, p.y);
            return true;
        });
        wait(2);
    }
    void click(const std::function<bool(ImVec2&)>& where) {
        moveTo(where);
        button(true);
        button(false);
    }
    void drag(const std::function<bool(ImVec2&)>& from, const std::function<bool(ImVec2&)>& to, int frames = 14) {
        moveTo(from);
        button(true);
        auto a = std::make_shared<ImVec2>(), b = std::make_shared<ImVec2>();
        run([=] {
            from(*a);
            to(*b);
        });
        for (int i = 1; i <= frames; ++i)
            run([=] {
                const float t = static_cast<float>(i) / static_cast<float>(frames);
                ImGui::GetIO().AddMousePosEvent(a->x + (b->x - a->x) * t, a->y + (b->y - a->y) * t);
            });
        wait(2);
        button(false);
    }
    void key(ImGuiKey k, ImGuiKey mod = ImGuiKey_None) {
        run([=] {
            if (mod != ImGuiKey_None) ImGui::GetIO().AddKeyEvent(mod, true);
            ImGui::GetIO().AddKeyEvent(k, true);
        });
        wait(2);
        run([=] {
            ImGui::GetIO().AddKeyEvent(k, false);
            if (mod != ImGuiKey_None) ImGui::GetIO().AddKeyEvent(mod, false);
        });
        wait(2);
    }
};

void check(const char* name, bool ok, const std::string& detail = {}) {
    std::printf("SMOKE %s %s%s%s\n", name, ok ? "OK" : "FAIL", detail.empty() ? "" : ": ", detail.c_str());
}

double meanLuma(const std::shared_ptr<const Image>& im) {
    if (!im || im->width() <= 0) return 0.0;
    double s = 0.0;
    for (int y = 0; y < im->height(); y += 2)
        for (int x = 0; x < im->width(); x += 2) {
            const Color3f c = im->getPixel(x, y);
            s += 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
        }
    return s / (static_cast<double>((im->width() + 1) / 2) * static_cast<double>((im->height() + 1) / 2));
}

template <typename... A>
std::string text(const char* fmt, A... a) {
    char buf[256];
    std::snprintf(buf, sizeof(buf), fmt, a...);
    return buf;
}

} // namespace

// Adım listesiyle yazılmış denemeler; @ref m_opts.uiState bunlardan biri değilse false.
bool Application::smokeScript() {
    static Script s;
    static struct {
        double luma = 0.0;
        int spp = 0;
        OrbitCamera cam;
        Vec2f v;
        float f = 0.0f;
    } mem;
    const std::string& ui = m_opts.uiState;
    using Widgets = std::vector<std::pair<std::string, ImVec4>>;
    auto widget = [](const Widgets& list, std::string id, float fx = 0.5f, float fy = 0.5f) {
        return [&list, id = std::move(id), fx, fy](ImVec2& p) {
            for (const auto& [name, r] : list)
                if (name == id) {
                    p = ImVec2(r.x + (r.z - r.x) * fx, r.y + (r.w - r.y) * fy);
                    return true;
                }
            return false;
        };
    };
    auto view = [this](float u, float v) {
        return [this, u, v](ImVec2& p) {
            p = ImVec2(m_vpOrigin.x + u * m_vpSize.x, m_vpOrigin.y + v * m_vpSize.y);
            return m_vpSize.x > 0.0f;
        };
    };
    auto luma = [this] {
        std::shared_ptr<const Image> hdr, alpha;
        m_s.viewport.lastImages(hdr, alpha);
        return meanLuma(hdr);
    };
    auto spp = [this] { return m_s.viewport.stats().interactive ? 0 : m_s.viewport.stats().spp; };
    auto ready = [this] { return m_smokeFrames > 12 && m_s.compiled && m_jobs.empty() && m_vpSize.x > 0.0f; };
    auto sameView = [](const OrbitCamera& a, const OrbitCamera& b) {
        return std::abs(a.theta - b.theta) < 1e-5f && std::abs(a.phi - b.phi) < 1e-5f && std::abs(a.radius - b.radius) < 1e-4f;
    };

    if (s.steps.empty()) {
        s.then(ready);
        if (ui == "lightmix") {
            // Karışım açılır, ortam kısılır: görüntü kararmalı, biriken örnekler silinmemeli.
            s.run([=, this] {
                m_s.rightTab = 3;
                m_mixReveal = true;
            });
            s.click(widget(m_mixWidgets, "toggle"));
            s.then([=, this] { return m_s.lightMix && spp() >= 16; });
            s.run([=] {
                mem.luma = luma();
                mem.spp = spp();
            });
            s.drag(widget(m_mixWidgets, "gain:Ortam", 0.62f), widget(m_mixWidgets, "gain:Ortam", 0.02f));
            s.wait(20);
            s.run([=, this] {
                const double now = luma();
                check("lightmix-gain", m_s.environment.mixGain < 0.2f && now < mem.luma * 0.9 && spp() >= mem.spp,
                      text("ortam ×%.2f, parlaklık %.3f → %.3f, örnek %d → %d", m_s.environment.mixGain, mem.luma, now, mem.spp, spp()));
                check("lightmix-undo", m_s.undo.canUndo());
                undo();
            });
            s.then([=, this] { return !m_s.sceneDirty && spp() >= 8 && luma() > mem.luma * 0.95; }); // geri alınan parlaklık geldi
            s.run([=, this] {
                check("lightmix-restore", m_s.environment.mixGain == 1.0f);
                mem.luma = luma();
                mem.spp = spp();
            });
            s.click(widget(m_mixWidgets, "solo:Ortam"));
            s.wait(20);
            s.run([=, this] {
                check("lightmix-solo", m_s.lightMixSolo == 0 && luma() < mem.luma && spp() >= mem.spp,
                      text("parlaklık %.3f → %.3f, örnek %d → %d", mem.luma, luma(), mem.spp, spp()));
            });
            s.click(widget(m_mixWidgets, "solo:Ortam"));
            s.click(widget(m_mixWidgets, "mute:Ortam"));
            s.wait(6);
            s.run([=, this] { check("lightmix-mute", m_s.environment.mixGain == 0.0f && m_s.lightMixSolo < 0); });
            s.click(widget(m_mixWidgets, "mute:Ortam"));
            s.wait(4);
            s.drag(widget(m_mixWidgets, "gain:Ortam", 0.62f), widget(m_mixWidgets, "gain:Ortam", 0.45f));
            s.run([=, this] { mem.f = m_s.environment.intensity * m_s.environment.mixGain; });
            s.click(widget(m_mixWidgets, "bake"));
            s.wait(4);
            s.run([=, this] {
                check("lightmix-bake", m_s.environment.mixGain == 1.0f && std::abs(m_s.environment.intensity - mem.f) < 1e-4f,
                      text("ortam şiddeti %.3f", m_s.environment.intensity));
            });
        } else if (ui == "shots") {
            // C şeridi açar, düğme ve Ctrl+2 çekim ekler, kart ve Shift+2 geri döner, sürükleme sıralar.
            s.key(ImGuiKey_C);
            s.click(widget(m_shotWidgets, "add"));
            s.run([=, this] {
                check("shots-add", m_s.savedCameras.size() == 1 && m_s.showShots);
                mem.cam = m_s.camera;
            });
            s.drag(view(0.3f, 0.2f), view(0.5f, 0.28f));
            s.key(ImGuiKey_2, ImGuiMod_Ctrl);
            s.run([=, this] {
                check("shots-ctrl", m_s.savedCameras.size() == 2 && !sameView(m_s.camera, mem.cam) && m_s.savedCameras.back().cam.phi == m_s.camera.phi);
            });
            s.then([=, this] { return m_s.savedCameras.size() == 2 && m_s.savedCameras[0].thumb && m_s.savedCameras[1].thumb; });
            s.click(widget(m_shotWidgets, "shot:0"));
            s.run([=, this] { check("shots-card", sameView(m_s.camera, mem.cam) && m_s.activeShot == 0); });
            s.key(ImGuiKey_2, ImGuiMod_Shift);
            s.run([=, this] {
                check("shots-shift", m_s.savedCameras.size() == 2 && sameView(m_s.camera, m_s.savedCameras[1].cam) && m_s.activeShot == 1);
            });
            s.drag(widget(m_shotWidgets, "shot:1"), widget(m_shotWidgets, "shot:0"));
            s.wait(3);
            s.run([=, this] {
                check("shots-reorder", m_s.savedCameras[0].name == "Çekim 2" && m_s.activeShot == 0, m_s.savedCameras[0].name + " başta");
            });
            // Sahne değişince küçük resim tazelenmeli.
            s.run([=, this] {
                mem.spp = static_cast<int>(m_s.savedCameras[0].thumbKey & 0x7fffffff);
                addPrimitive(PrimitiveKind::Torus);
            });
            s.then([=, this] { return static_cast<int>(m_s.savedCameras[0].thumbKey & 0x7fffffff) != mem.spp; });
            s.run([] { check("shots-refresh", true); });
            s.wait(4);
        } else if (ui == "compare") {
            // K saklar, malzeme değişir, X karşılaştırır, çizgi sürüklenir; sürükleme kamerayı oynatmamalı.
            s.then([=] { return spp() >= 32; });
            s.key(ImGuiKey_K);
            s.then([=, this] { return m_s.snapshots.size() == 1 && m_jobs.empty(); });
            s.run([=, this] {
                for (const auto& p : m_s.materials.presets())
                    if (p.id == "metallic_blue")
                        for (auto& c : m_s.graph.root()->children)
                            if (c->name == "Küp") applyMaterialPreset(c->uid, p);
                clearSelection();
                m_s.showShots = true;
                m_s.shotsTab = 1;
            });
            s.wait(4);
            s.key(ImGuiKey_X);
            s.run([=, this] {
                check("compare-on", m_s.compare.on && m_s.compare.a == m_s.snapshots.front().id);
                mem.cam = m_s.camera;
            });
            s.then([=] { return spp() >= 16; });
            s.drag(view(0.5f, 0.72f), view(0.33f, 0.72f));
            s.run([=, this] {
                check("compare-split", std::abs(m_s.compare.split - 0.33f) < 0.02f && sameView(m_s.camera, mem.cam),
                      text("çizgi %.3f, kamera %s", m_s.compare.split, sameView(m_s.camera, mem.cam) ? "yerinde" : "OYNADI"));
            });
            s.key(ImGuiKey_Escape);
            s.run([=, this] { check("compare-escape", !m_s.compare.on); });
            s.click(widget(m_shotWidgets, "snap:0"));
            s.run([=, this] { check("compare-card", m_s.compare.on); });
        } else if (ui == "styles") {
            s.run([=, this] { m_s.rightTab = 5; });
            s.then([=, this] { return spp() >= 32 && m_styleNext >= m_styles.size() && m_styleThumbs.back(); });
            s.run([=] { mem.spp = spp(); });
            s.click(widget(m_styleWidgets, "cinema"));
            s.wait(4);
            s.run([=, this] {
                check("styles-apply", m_s.settings.tmo == ToneMapOperator::AgX && m_s.imager.vignette > 0.0f && spp() >= mem.spp && m_s.documentDirty,
                      text("örnek %d → %d", mem.spp, spp()));
                m_s.imager.contrast = 1.4f; // kaydırıcıyla değiştirilmiş gibi: "özel"
            });
            s.wait(3);
            s.click(widget(m_styleWidgets, "mono"));
            s.run([=, this] {
                check("styles-custom", m_s.imager.saturation == 0.0f && m_styleCustom && m_styleCustom->imager.contrast == 1.4f);
            });
        } else if (ui == "uvhandles") {
            // UV penceresindeki tutamaçlar: içi taşır, köşe boyutlandırır, topuz döndürür.
            auto material = [this] {
                std::vector<SceneNode*> parts;
                return selectedTexturedParts(parts);
            };
            s.then([=, this] { return m_uvEditor.key.size() > 0 && !m_uvEditor.job.valid() && !m_uvEditor.fitPending && m_uvWidgets.size() == 3; });
            s.wait(4);
            auto offset = [this](const char* id, float dx, float dy) {
                return [this, id = std::string(id), dx, dy](ImVec2& p) {
                    for (const auto& [name, r] : m_uvWidgets)
                        if (name == id) {
                            p = ImVec2(r.x + dx, r.y + dy);
                            return true;
                        }
                    return false;
                };
            };
            s.run([=] {
                mem.v = material()->texturePlacement().offset;
                mem.f = material()->textureScale();
            });
            s.drag(offset("mid", 12, 12), offset("mid", 52, 32));
            s.run([=, this] {
                const Vec2f o = material()->texturePlacement().offset;
                check("uvhandles-move", o.x > mem.v.x + 0.02f && o.y > mem.v.y + 0.01f && material()->textureScale() == mem.f && m_s.undo.canUndo(),
                      text("kayma (%.3f, %.3f)", o.x - mem.v.x, o.y - mem.v.y));
            });
            s.drag(offset("corner", 0, 0), offset("corner", 40, 40));
            s.run([=] {
                check("uvhandles-scale", material()->textureScale() < mem.f * 0.97f, text("tekrar %.3f → %.3f", mem.f, material()->textureScale()));
            });
            s.drag(offset("knob", 0, 0), offset("knob", 60, 25));
            s.run([=] {
                const float r = material()->texturePlacement().rotation;
                check("uvhandles-rotate", r < -5.0f && r > -90.0f, text("%.1f derece (saat yönü eksi)", r));
            });
        } else if (ui == "studiomake" || ui == "studiosave") {
            // Atölye: tür seçilir, önizleme gelir ve döner, renk değişir, geri alınır, kütüphaneye kaydedilir.
            auto draft = [this] { return dynamic_cast<DisneyMaterial*>(m_studio.mat.get()); };
            if (ui == "studiomake") {
                s.then([=, this] { return !m_studio.starters.empty() && m_s.thumbs.texture("mat:" + m_studio.starters.back().preset.id) != 0; });
                s.click(widget(m_matWidgets, "start:start_metal"));
                s.run([=, this] { check("studio-start", draft() && !m_studio.starting && draft()->metallic() > 0.9f); });
            }
            s.run([] { mem.luma = ImGui::GetTime(); });
            s.then([this] { return m_studio.preview.texture() != 0; });
            s.run([] { mem.f = static_cast<float>(ImGui::GetTime() - mem.luma); });
            s.then([this] { return m_studio.preview.progress() >= 0.3f; }); // tam yakınsama yüklü bilgisayarda adım süresini aşar
            s.run([] { check("studio-preview", true, text("ilk görüntü %.2f sn, son %.1f sn", mem.f, ImGui::GetTime() - mem.luma)); });
            s.drag(widget(m_matWidgets, "preview", 0.3f), widget(m_matWidgets, "preview", 0.7f));
            s.run([=, this] { check("studio-orbit", m_studio.look.yaw > 40.0f && sameView(m_s.camera, m_s.camera), text("%.0f derece", m_studio.look.yaw)); });
            // Dokulu malzemede pürüzlülük aralıktır; orada normal haritasının gücü sürülür.
            const char* label = ui == "studiosave" ? "Normal" : "Pürüzlülük";
            auto value = [=, this] { return ui == "studiosave" ? draft()->pbrMaps().normalStrength : draft()->roughness(); };
            s.run([=, this] {
                mem.f = value();
                mem.spp = static_cast<int>(m_studio.rev);
            });
            s.drag(widget(m_matWidgets, label, 0.3f), widget(m_matWidgets, label, 0.8f));
            s.run([=, this] {
                check("studio-slider", value() != mem.f && static_cast<int>(m_studio.rev) > mem.spp && m_studio.dirty, text("%s %.2f → %.2f", label, mem.f, value()));
            });
            s.key(ImGuiKey_Z, ImGuiMod_Ctrl);
            s.run([=, this] { check("studio-undo", std::abs(value() - mem.f) < 1e-4f && !m_s.undo.canUndo(), text("%s %.2f", label, value())); });
            s.key(ImGuiKey_Y, ImGuiMod_Ctrl);
            s.run([=] { check("studio-redo", std::abs(value() - mem.f) > 0.05f); });
            s.run([=, this] {
                m_studio.info.name = "Duman testi malzemesi";
                mem.spp = static_cast<int>(m_s.materials.presets().size());
            });
            s.click(widget(m_matWidgets, "save"));
            s.wait(4);
            s.run([=, this] {
                const MaterialPreset* p = m_s.materials.findById(m_studio.info.id);
                std::error_code ec;
                const bool file = p && std::filesystem::exists(pathFromUtf8(p->file), ec);
                check("studio-save", p && p->user && file && !m_studio.dirty && static_cast<int>(m_s.materials.presets().size()) == mem.spp + 1, p ? p->file : "kütüphanede yok");
                if (ui == "studiosave" && p) {
                    const std::filesystem::path out = pathFromUtf8(p->file).parent_path() / "duman.mtlx";
                    exportMaterialX(*p, pathToUtf8(out));
                    check("studio-materialx", std::filesystem::file_size(out, ec) > 500 && !ec && std::filesystem::exists(out.parent_path() / "duman_dokular", ec), m_s.statusText);
                    std::filesystem::remove(out, ec);
                    std::filesystem::remove_all(out.parent_path() / "duman_dokular", ec);
                }
                if (ui == "studiosave") check("studio-delete", p && m_s.materials.removeUserPreset(std::string(p->id)) && !m_s.materials.findById(m_studio.info.id));
            });
            s.wait(6);
        } else if (ui == "nodegraph") {
            // Düğüm grafiği yalnız fareyle ve klavyeyle kurulur: ekle, bağla, ayarla, geri al, kaydet, uygula, sil.
            auto draft = [this] { return dynamic_cast<DisneyMaterial*>(m_studio.mat.get()); };
            auto graph = [=] { return draft() && draft()->graph() ? draft()->graph() : emptyMaterialGraph(); };
            auto idOf = [=](const std::string& type) {
                for (const GraphNode& n : graph()->nodes)
                    if (n.type == type) return n.id;
                return 0;
            };
            // Kimlikler adım çalışırken bulunur: düğüm o ana dek eklenmiş olur.
            auto pin = [=, this](const char* side, const char* type, const char* key) {
                return [=, this](ImVec2& p) { return widget(m_graph.widgets, std::string(side) + ":" + std::to_string(idOf(type)) + ":" + key)(p); };
            };
            auto nodeAt = [=, this](const char* type, float fx, float fy) {
                return [=, this](ImVec2& p) { return widget(m_graph.widgets, "node:" + std::to_string(idOf(type)), fx, fy)(p); };
            };
            auto linked = [=](const char* from, const char* to, const char* in) {
                const auto g = graph();
                const GraphLink* l = g->linkTo(idOf(to), in);
                return l && l->from == idOf(from);
            };
            auto baked = [this] { return !m_graph.busy(); };
            s.then([this] { return m_studio.preview.texture() != 0; });
            s.run([=, this] { check("nodes-open", m_graph.view && graph()->nodes.size() == 1); });
            // Boşluk: menü; yazınca süzülür, Enter ilkini ekler.
            s.click(widget(m_graph.widgets, "canvas", 0.12f, 0.2f));
            s.key(ImGuiKey_Space);
            s.wait(4);
            s.run([] { ImGui::GetIO().AddInputCharactersUTF8("tugla"); });
            s.wait(4);
            s.key(ImGuiKey_Enter);
            s.wait(4);
            s.run([=, this] { check("nodes-add", idOf("bricks") != 0 && graph()->nodes.size() == 2 && m_graph.sel == std::vector<int>{idOf("bricks")}); });
            s.drag(pin("out", "bricks", "height"), pin("in", "output", "bump"));
            s.then(baked);
            s.run([=] { check("nodes-link", linked("bricks", "output", "bump") && textureSlotImage(*draft(), TextureSlot::Bump) != nullptr); });
            // Boşa bırakılan bağ menüyü açar; seçilen düğüm o bağa takılır.
            s.drag(pin("out", "bricks", "random"), widget(m_graph.widgets, "canvas", 0.3f, 0.75f));
            s.wait(4);
            s.run([] { ImGui::GetIO().AddInputCharactersUTF8("renk gec"); });
            s.wait(4);
            s.click(widget(m_graph.widgets, "menu:ramp"));
            s.wait(4);
            s.run([=] { check("nodes-dropadd", linked("bricks", "ramp", "t"), text("%zu düğüm, %zu bağ", graph()->nodes.size(), graph()->links.size())); });
            // Bağ düğümün gövdesine bırakılınca ilk uygun girişe (taban rengi) gider.
            s.drag(pin("out", "ramp", "color"), nodeAt("output", 0.5f, 0.06f));
            s.then(baked);
            s.run([=] { check("nodes-body", linked("ramp", "output", "albedo") && graphDrives(*draft(), TextureSlot::Albedo)); });
            // Renk geçişinin orta durağı eklenir ve sürüklenir.
            s.drag(widget(m_graph.widgets, "ramp", 0.4f), widget(m_graph.widgets, "ramp", 0.7f));
            s.run([=] {
                const auto g = graph();
                const GraphNode* n = g->find(idOf("ramp"));
                const float at = n ? g->value(*n, "p2")[0] : 0.0f;
                check("nodes-ramp", n && g->value(*n, "count")[0] == 3.0f && at > 0.6f && at < 0.8f, text("durak %.2f", at));
            });
            // Ayar kaydırıcısı ve geri alma.
            s.click(nodeAt("bricks", 0.5f, 0.05f));
            s.wait(3);
            s.drag(widget(m_graph.widgets, "param:gap", 0.2f), widget(m_graph.widgets, "param:gap", 0.8f));
            s.run([=] {
                const auto g = graph();
                mem.f = g->value(*g->find(idOf("bricks")), "gap")[0];
            });
            s.key(ImGuiKey_Z, ImGuiMod_Ctrl);
            s.run([=] {
                const auto g = graph();
                const float gap = g->value(*g->find(idOf("bricks")), "gap")[0];
                check("nodes-param", mem.f > 0.3f && std::abs(gap - 0.08f) < 1e-4f, text("derz %.2f, geri alınca %.2f", mem.f, gap));
            });
            // Taşıma geri alınabilir ama dokular yeniden hesaplanmaz.
            s.then(baked);
            s.run([=, this] {
                mem.v = graph()->find(idOf("ramp"))->pos;
                mem.spp = static_cast<int>(m_graph.rev);
            });
            s.drag(nodeAt("ramp", 0.5f, 0.05f), widget(m_graph.widgets, "canvas", 0.4f, 0.12f));
            s.run([=, this] {
                const Vec2f p = graph()->find(idOf("ramp"))->pos;
                check("nodes-move", std::hypot(p.x - mem.v.x, p.y - mem.v.y) > 30.0f && static_cast<int>(m_graph.rev) == mem.spp, text("(%.0f, %.0f) → (%.0f, %.0f)", mem.v.x, mem.v.y, p.x, p.y));
            });
            // Kaydet: dokular dosyaya pişer, grafik malzemeyle birlikte durur.
            s.run([this] {
                m_studio.info.name = "Duman testi grafiği";
                mem.luma = ImGui::GetTime();
            });
            s.click(widget(m_matWidgets, "save"));
            s.wait(2);
            s.then([this] { return m_jobs.empty(); });
            s.run([=, this] {
                const MaterialPreset* p = m_s.materials.findById(m_studio.info.id);
                std::error_code ec;
                const auto fresh = p ? std::dynamic_pointer_cast<DisneyMaterial>(MaterialLibrary::createMaterial(*p)) : nullptr;
                const bool maps = fresh && fresh->graph() && fresh->graph()->nodes.size() == 3 && std::filesystem::exists(pathFromUtf8(fresh->albedoMap()), ec) && !textureSlotPath(*fresh, TextureSlot::Bump).empty();
                check("nodes-save", p && p->user && maps && !m_studio.dirty, text("%.1f sn, %s", ImGui::GetTime() - mem.luma, fresh ? fresh->albedoMap().c_str() : "yok"));
            });
            s.click(widget(m_matWidgets, "apply"));
            s.wait(2);
            s.then([this] { return m_jobs.empty(); });
            s.run([=, this] {
                const DisneyMaterial* d = nullptr;
                std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
                    if (!d) d = dynamic_cast<const DisneyMaterial*>(n.material.get());
                    for (const auto& c : n.children) walk(*c);
                };
                if (selectedNode()) walk(*selectedNode());
                check("nodes-apply", d && d->graph() && d->albedoImage() && m_studio.applied,
                      text("grafik %d, doku %d, viewport sürüyor %d", d && d->graph() ? 1 : 0, d && d->albedoImage() ? 1 : 0, m_studio.applied ? 1 : 0));
            });
            // Sil: düğüm bağlarıyla gider, boşalan yuva kapanır; geri alınınca hepsi döner.
            s.click(nodeAt("ramp", 0.5f, 0.05f));
            s.key(ImGuiKey_Delete);
            s.run([=] { check("nodes-delete", idOf("ramp") == 0 && !graphDrives(*draft(), TextureSlot::Albedo) && !textureSlotUsed(*draft(), TextureSlot::Albedo)); });
            s.key(ImGuiKey_Z, ImGuiMod_Ctrl);
            s.then(baked);
            s.run([=, this] {
                check("nodes-restore", linked("ramp", "output", "albedo") && draft()->albedoImage() != nullptr);
                m_s.materials.removeUserPreset(std::string(m_studio.info.id));
            });
            s.wait(6);
        } else if (ui == "nodemenus") {
            // Hazır tuğla grafiğinde: yakınlaştırma, bağa sağ tık, bağın ucunu çekip koparma, çoğaltma, hazır grafikler.
            auto graph = [this] {
                const auto* d = dynamic_cast<const DisneyMaterial*>(m_studio.mat.get());
                return d && d->graph() ? d->graph() : emptyMaterialGraph();
            };
            // Malzemenin kabartmasına giden bağ: iki ucu ve ortası (eğri simetriktir).
            auto end = [=, this](bool source) {
                return [=, this](ImVec2& p) {
                    const auto g = graph();
                    const GraphLink* l = g->linkTo(g->output(), "bump");
                    return l && widget(m_graph.widgets, source ? "out:" + std::to_string(l->from) + ":" + l->out : "in:" + std::to_string(l->to) + ":" + l->in)(p);
                };
            };
            auto middle = [=](ImVec2& p) {
                ImVec2 a, b;
                if (!end(true)(a) || !end(false)(b)) return false;
                p = ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
                return true;
            };
            s.then([this] { return m_studio.preview.texture() != 0 && !m_graph.busy(); });
            s.moveTo(widget(m_graph.widgets, "canvas", 0.75f, 0.5f));
            s.run([=, this] {
                mem.f = m_graph.zoom;
                mem.spp = static_cast<int>(graph()->nodes.size());
                ImGui::GetIO().AddMouseWheelEvent(0.0f, 1.0f);
            });
            s.wait(3);
            s.run([this] { check("nodes-zoom", m_graph.zoom > mem.f * 1.1f, text("%.2f → %.2f", mem.f, m_graph.zoom)); });
            s.click(widget(m_graph.widgets, "canvas", 0.75f, 0.03f));
            s.key(ImGuiKey_F);
            s.moveTo(middle);
            s.button(true, 1);
            s.button(false, 1);
            s.wait(3);
            s.click(widget(m_graph.widgets, "insert"));
            s.wait(4);
            s.run([] { ImGui::GetIO().AddInputCharactersUTF8("esik"); });
            s.wait(4);
            s.key(ImGuiKey_Enter);
            s.wait(4);
            s.run([=] {
                const auto g = graph();
                const GraphLink* l = g->linkTo(g->output(), "bump");
                const GraphNode* n = l ? g->find(l->from) : nullptr;
                check("nodes-insert", n && n->type == "threshold" && g->linkTo(n->id, "in") && static_cast<int>(g->nodes.size()) == mem.spp + 1);
            });
            s.key(ImGuiKey_Z, ImGuiMod_Ctrl);
            s.run([=] { check("nodes-insert-undo", static_cast<int>(graph()->nodes.size()) == mem.spp && graph()->linkTo(graph()->output(), "bump")); });
            s.drag(end(false), widget(m_graph.widgets, "canvas", 0.9f, 0.9f));
            s.run([=] { check("nodes-detach", !graph()->linkTo(graph()->output(), "bump")); });
            s.click(widget(m_graph.widgets, "canvas", 0.75f, 0.03f));
            s.key(ImGuiKey_A, ImGuiMod_Ctrl);
            s.key(ImGuiKey_D, ImGuiMod_Ctrl);
            s.run([=, this] { check("nodes-duplicate", static_cast<int>(graph()->nodes.size()) == mem.spp * 2 - 1, text("%zu düğüm, %zu seçili", graph()->nodes.size(), m_graph.sel.size())); });
            // Kütüphanenin Doku sekmesinden tuvale sürükleme: yeni "Doku" düğümü. Pencere kütüphaneyi açacak kadar kayar.
            s.run([this] {
                m_s.showLibrary = true;
                m_s.leftTab = 4;
                ImGui::SetWindowPos("###matstudio", ImVec2(420.0f * m_s.dpiScale, 60.0f * m_s.dpiScale));
            });
            s.wait(20);
            s.drag([this](ImVec2& p) {
                p = ImVec2(116.0f * m_s.dpiScale, 180.0f * m_s.dpiScale);
                return true;
            }, widget(m_graph.widgets, "canvas", 0.2f, 0.85f));
            s.wait(4);
            s.then([this] { return !m_graph.busy(); });
            s.run([=, this] {
                const auto g = graph();
                const auto n = std::find_if(g->nodes.begin(), g->nodes.end(), [](const GraphNode& k) { return k.type == "image"; });
                check("nodes-texdrop", n != g->nodes.end() && !n->file.empty() && m_graph.problems.empty(), n != g->nodes.end() ? n->file : "düğüm yok");
            });
            s.click(widget(m_graph.widgets, "templates"));
            s.wait(4);
            s.click(widget(m_graph.widgets, "template:graph_carbon"));
            s.wait(4);
            s.then([this] { return !m_graph.busy(); });
            s.run([=, this] {
                const auto g = graph();
                check("nodes-template", std::any_of(g->nodes.begin(), g->nodes.end(), [](const GraphNode& n) { return n.type == "weave"; }) && !m_studio.undo.empty());
            });
            s.click(widget(m_graph.widgets, "canvas", 0.4f, 0.1f));
            s.key(ImGuiKey_Space);
            s.wait(8);
            s.run([] { check("nodes-menu", ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)); });
        } else if (ui == "mappick") {
            // Boş yuvanın kütüphane düğmesi seçiciyi açar; listeden seçilen doku yuvaya girer. Dolu yuvaya tıklayınca da
            // seçici açılır ve sonunda açık kalır (görüntü).
            auto draft = [this] { return dynamic_cast<DisneyMaterial*>(m_studio.mat.get()); };
            s.then([this] { return m_studio.preview.texture() != 0; });
            s.click(widget(m_matWidgets, std::string("maplib:") + textureSlotName(TextureSlot::Metalness)));
            s.wait(4);
            s.run([] { check("mappick-open", ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)); });
            s.click(widget(m_matWidgets, "pick:0"));
            s.then([=, this] { return m_jobs.empty() && !draft()->metalnessMap().empty(); });
            s.run([=] { check("mappick-set", draft()->metalnessImage() != nullptr, draft()->metalnessMap()); });
            s.click(widget(m_matWidgets, std::string("map:") + textureSlotName(TextureSlot::Metalness)));
            s.wait(8);
        } else if (ui == "mapdrop") {
            // Kendi haritalarından malzeme: dosyalar Gezgin'in verdiği nesneyle (CF_HDROP) pencereye bırakılır.
            namespace stdfs = std::filesystem;
            const stdfs::path textures = pathFromUtf8(m_s.assetsRoot) / "textures", dir = stdfs::temp_directory_path() / "photon_maps_smoke";
            auto draft = [this] { return dynamic_cast<DisneyMaterial*>(m_studio.mat.get()); };
            auto asset = [=](const char* name) { return pathToUtf8(textures / name); };
            auto has = [](const std::string& path, const char* part) { return path.find(part) != std::string::npos; };
            auto slotAt = [this](TextureSlot slot, bool inStudio) {
                return [=, this](ImVec2& p) {
                    for (const MapTarget& t : m_mapTargets)
                        if (t.slot == slot && t.edit.draft() == inStudio) {
                            p = ImVec2((t.rect.x + t.rect.z) * 0.5f, (t.rect.y + t.rect.w) * 0.5f);
                            return true;
                        }
                    return false;
                };
            };
            // Önce üstünde gezdirir, iki kare sonra @p hover yanan yeri görür, sonra bırakır.
            auto dropAt = [this](const std::function<bool(ImVec2&)>& where, std::vector<std::string> files, std::function<void()> hover) {
                auto at = std::make_shared<ImVec2>();
                s.then([=] { return where(*at); });
                s.run([=, this] {
                    if (!FileDrag::simulate(m_window, files, at->x, at->y, false)) check("mapdrop-drag", false, "sürükleme hedefi yok");
                });
                s.wait(2);
                s.run(hover);
                s.run([=, this] { FileDrag::simulate(m_window, files, at->x, at->y, true); });
                s.wait(3);
                s.then([this] { return m_jobs.empty(); });
                s.wait(2);
            };
            auto inStudioAt = [this](float u, float v) {
                return [=, this](ImVec2& p) {
                    const ImVec4& r = m_studio.rect;
                    p = ImVec2(r.x + (r.z - r.x) * u, r.y + (r.w - r.y) * v);
                    return r.z > r.x;
                };
            };
            // 1. Başlangıç ekranına üç dosya: yeni malzeme, her harita kendi yuvasında.
            dropAt(inStudioAt(0.5f, 0.5f), {asset("fabric_pattern_07_diff_1k.jpg"), asset("fabric_pattern_07_nor_gl_1k.jpg"), asset("fabric_pattern_07_rough_1k.jpg")},
                   [=, this] { check("mapdrop-hover", m_fileHover.active && m_fileHover.images && m_fileHover.count == 3); });
            s.run([=, this] {
                const auto* d = draft();
                check("mapdrop-set", d && !m_studio.starting && !m_texSets.open && has(d->albedoMap(), "_diff_") && has(d->normalMap(), "_nor_gl_") && has(d->roughnessMap(), "_rough_") && d->albedoImage() && d->normalImage(),
                      m_studio.info.name + ": " + m_s.statusText);
            });
            // 2. Bir yuvanın üstüne: adı "rough" olsa da o yuvaya girer, ötekiler değişmez.
            dropAt(slotAt(TextureSlot::Metalness, true), {asset("metal_plate_rough_1k.jpg")}, [this] { check("mapdrop-target", m_fileHover.slot == TextureSlot::Metalness && m_fileHover.draft); });
            s.run([=] { check("mapdrop-slot", has(draft()->metalnessMap(), "metal_plate_rough") && has(draft()->roughnessMap(), "fabric") && has(draft()->albedoMap(), "fabric"), draft()->metalnessMap()); });
            // 3. Önizlemenin üstüne: yeri adından bulunur.
            dropAt(widget(m_matWidgets, "preview"), {asset("rubber_tiles_nor_gl_1k.jpg")}, [this] { check("mapdrop-preview", m_fileHover.slot == TextureSlot::Count); });
            s.run([=] { check("mapdrop-name", has(draft()->normalMap(), "rubber_tiles_nor") && has(draft()->albedoMap(), "fabric"), draft()->normalMap()); });
            // 4. Adı bir şey söylemeyen dosya: sorulur, seçilen yuvaya girer.
            s.run([=] {
                std::error_code ec;
                stdfs::create_directories(dir / "ahşap", ec);
                stdfs::copy_file(textures / "metal_plate_diff_1k.jpg", dir / "resim 1.jpg", stdfs::copy_options::overwrite_existing, ec);
                for (const char* f : {"wood_table_001_diff_1k.jpg", "wood_table_001_nor_gl_1k.jpg", "wood_table_001_rough_1k.jpg"}) stdfs::copy_file(textures / f, dir / "ahşap" / f, stdfs::copy_options::overwrite_existing, ec);
            });
            dropAt(widget(m_matWidgets, "preview"), {pathToUtf8(dir / "resim 1.jpg")}, [] {});
            s.run([this] { check("mapdrop-ask", m_unplaced.items.size() == 1 && ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)); });
            s.wait(4);
            s.click(widget(m_unplacedWidgets, "combo:0"));
            s.wait(4);
            s.click(widget(m_unplacedWidgets, std::string("slot:") + textureSlotName(TextureSlot::Emission)));
            s.wait(4);
            s.click(widget(m_unplacedWidgets, "ok"));
            s.wait(3);
            s.then([this] { return m_jobs.empty(); });
            s.run([=, this] { check("mapdrop-answer", has(draft()->emissionMap(), "resim 1") && m_unplaced.items.empty(), draft()->emissionMap()); });
            // 5. Atölyenin dışına klasör: kaydedilmemiş taslak silinmez, önce sorulur.
            dropAt(view(0.02f, 0.97f), {pathToUtf8(dir / "ahşap")}, [] {});
            s.wait(3);
            s.run([=, this] { check("mapdrop-unsaved", m_studio.next && has(draft()->albedoMap(), "fabric") && ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)); });
            s.click(widget(m_matWidgets, "close:discard"));
            s.wait(4);
            s.then([this] { return m_jobs.empty(); });
            s.run([=, this] { check("mapdrop-folder", m_studio.open && has(draft()->albedoMap(), "wood_table_001_diff") && has(draft()->normalMap(), "wood_table_001_nor") && has(draft()->roughnessMap(), "wood_table_001_rough"), m_studio.info.name); });
            // 6. Sağ paneldeki yuva: seçili parçanın malzemesi (eskiden her dosya taban rengine giderdi).
            s.run([this] {
                m_studio.dirty = false;
                m_studio.open = false;
                m_s.rightTab = 1;
                std::function<SceneNode*(SceneNode&)> first = [&](SceneNode& n) -> SceneNode* {
                    if (n.material && std::dynamic_pointer_cast<DisneyMaterial>(n.material)) return &n;
                    for (auto& k : n.children)
                        if (SceneNode* f = first(*k)) return f;
                    return nullptr;
                };
                if (SceneNode* n = first(*m_s.graph.root())) selectNode(n->uid);
            });
            s.wait(6);
            auto part = [this] { return selectedNode() ? dynamic_cast<const DisneyMaterial*>(selectedNode()->material.get()) : nullptr; };
            s.run([=] { mem.f = part() && part()->albedoMap().empty() ? 1.0f : 0.0f; });
            dropAt(slotAt(TextureSlot::Roughness, false), {asset("rubber_tiles_rough_1k.jpg")}, [this] { check("mapdrop-panel-target", m_fileHover.slot == TextureSlot::Roughness && !m_fileHover.draft); });
            s.run([=, this] { check("mapdrop-panel", part() && has(part()->roughnessMap(), "rubber_tiles_rough") && part()->albedoMap().empty() == (mem.f > 0.5f) && m_s.undo.canUndo(), part() ? part()->roughnessMap() : "parça yok"); });
            // Görüntü: atölyede bir harita yuvanın üstünde sürükleniyor.
            s.run([=, this] {
                std::error_code ec;
                stdfs::remove_all(dir, ec);
                m_studio.open = true;
            });
            s.wait(4);
            auto last = std::make_shared<ImVec2>();
            s.then([=] { return slotAt(TextureSlot::Metalness, true)(*last); });
            s.run([=, this] { FileDrag::simulate(m_window, {asset("metal_plate_rough_1k.jpg")}, last->x, last->y, false); });
            s.wait(4);
        } else if (ui == "previewobj") {
            // Önizleme nesnesi: döndür, yakınlaş, ışığı çevir, şekil değiştir, kendi modeli ve sahnedeki parça.
            auto shown = [this] { return m_studio.preview.texture() != 0 && m_studio.preview.progress() > 0.0f && m_studio.shown == m_studio.rev; }; // ilk görüntü yeter
            s.run([] { mem.luma = ImGui::GetTime(); });
            s.then([=, this] { return shown() && m_gpuViewTex + m_viewTex != 0; }); // viewport ilk karesini verdikten sonra durur
            s.run([this] { check("previewobj-default", m_studio.look.shape == PreviewShape::Tester && studioHoldsViewport(), text("%.1f sn", ImGui::GetTime() - mem.luma)); });
            s.drag(widget(m_matWidgets, "preview", 0.35f), widget(m_matWidgets, "preview", 0.65f, 0.4f));
            s.run([=, this] {
                const PreviewView& v = m_studio.look;
                check("previewobj-orbit", std::abs(v.yaw) > 30.0f && v.pitch != 0.0f && v.light == 0.0f, text("%.0f, %.0f derece", v.yaw, v.pitch));
                mem.f = v.yaw;
                ImGui::GetIO().AddMouseWheelEvent(0.0f, 3.0f);
            });
            s.wait(3);
            s.run([=, this] { check("previewobj-zoom", m_studio.look.zoom > 1.3f, text("%.2f kat", m_studio.look.zoom)); });
            s.moveTo(widget(m_matWidgets, "preview", 0.3f));
            s.button(true, 1);
            s.moveTo(widget(m_matWidgets, "preview", 0.6f));
            s.button(false, 1);
            s.run([=, this] { check("previewobj-light", std::abs(m_studio.look.light) > 30.0f && m_studio.look.yaw == mem.f, text("%.0f derece", m_studio.look.light)); });
            s.click(widget(m_matWidgets, "preview"));
            s.click(widget(m_matWidgets, "preview"));
            s.run([=, this] { check("previewobj-reset", m_studio.look.zoom == 1.0f && m_studio.look.yaw == 0.0f && m_studio.look.light == 0.0f); });
            s.click(widget(m_matWidgets, "shape", 2.5f / 6.0f));
            s.then(shown);
            s.run([this] { check("previewobj-shape", m_studio.look.shape == PreviewShape::Cube); });
            // Kendi modeli önizlemenin üstüne bırakılır: sahneye aktarılmaz, önizleme nesnesi olur.
            s.run([this] { mem.spp = static_cast<int>(m_s.graph.root()->children.size()); });
            auto at = std::make_shared<ImVec2>();
            s.then([=, this] { return widget(m_matWidgets, "preview")(*at); });
            s.run([=, this] { FileDrag::simulate(m_window, {pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "models" / "perfume_bottle.obj")}, at->x, at->y, true); });
            s.wait(3);
            s.then([=, this] { return m_jobs.empty() && shown(); });
            s.run([this] {
                check("previewobj-model", m_studio.look.shape == PreviewShape::Model && m_studio.look.model && m_studio.look.model->mesh && static_cast<int>(m_s.graph.root()->children.size()) == mem.spp && !m_studio.modelPath.empty(),
                      m_studio.look.model ? m_studio.look.model->name : m_s.statusText);
            });
            s.click(widget(m_matWidgets, "shapemenu"));
            s.wait(4);
            s.click(widget(m_matWidgets, "usepart"));
            s.then(shown);
            s.run([this] { check("previewobj-part", m_studio.look.model && selectedNode() && m_studio.look.model->name == selectedNode()->name, m_studio.look.model ? m_studio.look.model->name : "yok"); });
            s.click(widget(m_matWidgets, "shape", 0.5f / 6.0f));
            s.then(shown);
            s.run([this] { check("previewobj-back", m_studio.look.shape == PreviewShape::Tester); });
            s.moveTo(view(0.02f, 0.97f));
            s.wait(4);
        } else if (ui == "texsetmake") {
            // Doku setleri: paketli dokular 5 malzeme eder; ada göre eşleşen parçaya atanır, kütüphaneye yazılır.
            s.run([=, this] {
                int full = 0;
                for (const TextureSet& t : m_texSets.sets) full += t.find(TextureRole::BaseColor) && t.find(TextureRole::Normal) && t.find(TextureRole::Roughness);
                check("texsets-found", full == 5, text("%d tam set", full));
                for (auto& c : m_s.graph.root()->children)
                    if (c->name == "Küp") {
                        std::function<void(SceneNode&)> mark = [&](SceneNode& n) {
                            if (n.material) n.name = "Leather Red";
                            for (auto& k : n.children) mark(*k);
                        };
                        mark(*c);
                    }
                mem.spp = static_cast<int>(m_s.materials.presets().size());
            });
            s.wait(4);
            s.click([this](ImVec2& p) {
                p = m_texSets.create;
                return p.x > 0.0f;
            });
            s.wait(4);
            s.run([=, this] {
                const int made = static_cast<int>(m_s.materials.presets().size()) - mem.spp;
                int assigned = 0;
                std::function<void(SceneNode&)> walk = [&](SceneNode& n) {
                    const auto* d = dynamic_cast<const DisneyMaterial*>(n.material.get());
                    if (n.name == "Leather Red" && d && d->albedoMap().find("leather") != std::string::npos) ++assigned;
                    for (auto& k : n.children) walk(*k);
                };
                walk(*m_s.graph.root());
                check("texsets-create", made == 5 && !m_texSets.open, text("%d malzeme", made));
                check("texsets-assign", assigned == 1 && m_s.undo.canUndo(), text("%d parça", assigned));
                std::vector<std::string> mine;
                for (const MaterialPreset& p : m_s.materials.presets())
                    if (p.user) mine.push_back(p.id);
                bool gone = true;
                for (const std::string& id : mine) gone = m_s.materials.removeUserPreset(id) && gone;
                check("texsets-remove", gone && static_cast<int>(mine.size()) >= made);
            });
            s.wait(6);
        } else if (ui == "chrome" || ui == "snapmenu" || ui == "cammenu") {
            // Pencerenin iskeleti: Tab panelleri gizler, yan şerit sekme değiştirir, araç şeridi ve menüler çalışır.
            auto overlay = [this](const char* name) {
                return [this, name = std::string(name)](ImVec2& p) {
                    for (const auto& [n, at] : m_overlayButtons)
                        if (n == name) {
                            p = at;
                            return true;
                        }
                    return false;
                };
            };
            auto tab = [](const std::vector<ImVec4>& rects, size_t i) {
                return [&rects, i](ImVec2& p) {
                    if (i >= rects.size()) return false;
                    p = ImVec2((rects[i].x + rects[i].z) * 0.5f, (rects[i].y + rects[i].w) * 0.5f);
                    return true;
                };
            };
            if (ui != "chrome") {
                s.click(overlay(ui == "snapmenu" ? "#yapışma" : "#kamera"));
                s.wait(4);
                s.run([ui] { check(ui.c_str(), ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)); });
                return true;
            }
            s.run([=, this] {
                mem.f = m_vpSize.x;
                mem.cam = m_s.camera;
            });
            s.key(ImGuiKey_Tab);
            s.wait(4);
            s.run([=, this] {
                check("chrome-hide", !m_s.showLibrary && !m_s.showInspector && m_vpSize.x > mem.f * 1.5f, text("görüntü %.0f → %.0f piksel", mem.f, m_vpSize.x));
            });
            s.key(ImGuiKey_Tab);
            s.wait(4);
            s.run([=, this] { check("chrome-show", m_s.showLibrary && m_s.showInspector && std::abs(m_vpSize.x - mem.f) < 1.5f, text("%.0f piksel", m_vpSize.x)); });
            s.click(tab(m_libraryTabs, 4));
            s.run([=, this] { check("chrome-left", m_s.leftTab == 4); });
            s.click(tab(m_propsTabs, 2));
            s.run([=, this] {
                check("chrome-right", m_s.rightTab == 2);
                for (auto& c : m_s.graph.root()->children)
                    if (c->name == "Küp") selectNode(c->uid);
            });
            s.wait(3);
            s.click(overlay("Döndür"));
            s.run([=, this] { check("chrome-tool", m_s.gizmoOp == 2 && m_s.selNodes.size() == 1); });
            s.click(overlay("Doku"));
            s.run([=, this] { check("chrome-texture", m_s.textureTool); });
            s.click(overlay("Taşı"));
            s.run([=, this] { check("chrome-exclusive", m_s.gizmoOp == 1 && !m_s.textureTool); });
            // Düğmelerin arasındaki boşluğa tıklamak sahneye geçmemeli (seçim ve kamera yerinde kalır).
            s.click([=, this](ImVec2& p) {
                ImVec2 a, b;
                if (!overlay("Ölçekle")(a) || !overlay("Doku")(b)) return false;
                p = ImVec2(a.x, a.y + 23.5f * m_s.dpiScale);
                return b.y > a.y;
            });
            s.run([=, this] {
                check("chrome-gap", m_s.selNodes.size() == 1 && sameView(m_s.camera, mem.cam) && m_s.gizmoOp == 1);
                m_s.gizmoOp = 0;
            });
            s.click(overlay("#durum"));
            s.wait(4);
            s.run([] { check("chrome-stats", ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)); });
        } else if (ui == "viewcube") {
            // Yüze tıklamak o yönden baktırır (uzaklık sabit), sürüklemek döndürür, seçim bozulmaz.
            auto face = [this](const char* name) {
                return [this, name = std::string("#küp:") + name](ImVec2& p) {
                    for (const auto& [n, at] : m_overlayButtons)
                        if (n == name) {
                            p = at;
                            return true;
                        }
                    return false;
                };
            };
            s.run([=, this] {
                for (auto& c : m_s.graph.root()->children)
                    if (c->name == "Küp") selectNode(c->uid);
                m_s.camera.theta = 1.0f;
                m_s.camera.phi = 1.0f;
                mem.cam = m_s.camera;
            });
            s.wait(4);
            for (const auto& [name, theta, phi] : {std::tuple{"Ön", PI * 0.5f, PI * 0.5f}, std::tuple{"Üst", 0.02f, PI * 0.5f}}) {
                s.click(face(name));
                s.steps.push_back([=, this] { return m_cameraTurn.t >= 1.0f; });
                s.run([=, this] {
                    const OrbitCamera& c = m_s.camera;
                    check("viewcube-face", std::abs(c.theta - theta) < 0.02f && std::abs(c.phi - phi) < 0.02f && c.radius == mem.cam.radius && m_s.selNodes.size() == 1,
                          text("%s: %.2f %.2f", name, c.theta, c.phi));
                    if (std::string(name) == "Ön") m_s.camera.theta = 1.0f, m_s.camera.phi = 1.0f;
                });
                s.wait(4);
            }
            s.run([=, this] {
                m_s.camera.theta = 1.0f;
                m_s.camera.phi = 1.0f;
            });
            s.wait(3);
            s.drag(face("Ön"), [=](ImVec2& p) {
                if (!face("Ön")(p)) return false;
                p.x += 60.0f;
                return true;
            });
            s.run([=, this] { check("viewcube-drag", std::abs(m_s.camera.phi - 1.0f) > 0.1f && m_s.selNodes.size() == 1, text("%.2f", m_s.camera.phi)); });
            s.wait(6);
        } else if (ui == "mtlx") {
            // Dokulu malzeme .mtlx'e yazılıp geri açılır: kütüphaneye kaydedilir, seçili parçaya gelir, geri alınır, silinir.
            const std::filesystem::path dir = std::filesystem::temp_directory_path() / "photon_mtlx_smoke";
            auto uid = [this] { return m_s.selNodes.empty() ? uint64_t{0} : m_s.selNodes.back(); };
            auto material = [=, this] {
                const SceneNode* n = m_s.graph.findByUid(uid());
                return n ? std::dynamic_pointer_cast<DisneyMaterial>(n->material) : nullptr;
            };
            auto added = [this]() -> const MaterialPreset* {
                for (const MaterialPreset& p : m_s.materials.presets())
                    if (p.user && p.category == "MaterialX") return &p;
                return nullptr;
            };
            s.run([=, this] {
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                std::function<SceneNode*(SceneNode&)> first = [&](SceneNode& n) -> SceneNode* {
                    if (n.material && std::dynamic_pointer_cast<DisneyMaterial>(n.material)) return &n;
                    for (auto& k : n.children)
                        if (SceneNode* f = first(*k)) return f;
                    return nullptr;
                };
                if (SceneNode* n = first(*m_s.graph.root())) selectNode(n->uid);
                mem.f = material() ? material()->roughness() : -1.0f;
                mem.spp = static_cast<int>(m_s.materials.presets().size());
                if (const MaterialPreset* p = m_s.materials.findById("red_leather")) exportMaterialX(*p, pathToUtf8(dir / "deri.mtlx"));
                check("mtlx-export", std::filesystem::exists(dir / "deri.mtlx", ec), m_s.statusText);
                onDrop({pathToUtf8(dir / "deri.mtlx")}, -1.0f, -1.0f);
            });
            s.wait(2);
            s.then([=, this] { return m_jobs.empty() && static_cast<int>(m_s.materials.presets().size()) > mem.spp; });
            s.run([=, this] {
                std::error_code ec;
                const MaterialPreset* p = added();
                const MaterialPreset* from = m_s.materials.findById("red_leather");
                check("mtlx-library", p && from && p->name == from->name && std::filesystem::exists(pathFromUtf8(p->file), ec) && !p->albedoMap.empty() && p->albedoMap != from->albedoMap && !m_s.statusError, m_s.statusText);
                check("mtlx-values", p && from && std::abs(p->texScale - from->texScale) < 1e-3f && std::abs(p->clearCoat - from->clearCoat) < 1e-3f && std::abs(p->ior - from->ior) < 1e-3f && p->normalMap.empty() == from->normalMap.empty());
                check("mtlx-apply", p && material() && material()->albedoMap() == p->albedoMap && m_s.undo.canUndo());
            });
            s.wait(4);
            s.then([=, this] { return m_jobs.empty() && added() && m_s.thumbs.texture("mat:" + added()->id) != 0; });
            s.then([=] { return spp() >= 16; });
            s.run([=, this] {
                std::error_code ec; // yalnız bu denemenin yazdıkları
                const std::string id = added()->id, own = pathToUtf8(pathFromUtf8(added()->albedoMap).parent_path());
                std::filesystem::remove_all(dir, ec);
                undo();
                check("mtlx-undo", !material() || material()->albedoMap().empty() || material()->albedoMap().find(id) == std::string::npos);
                check("mtlx-delete", m_s.materials.removeUserPreset(id) && !added());
                std::filesystem::remove_all(pathFromUtf8(own), ec);
            });
            s.wait(4);
        } else if (ui == "udim" || ui == "udimrt") {
            // Her yüzü ayrı karoda olan kutu: tek karo seçilince set gelir, pürüzlülük seti bağlanır, tek dosyaya dönülür.
            const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("photon_" + ui + "_smoke");
            auto uid = [this] { return m_s.selNodes.empty() ? uint64_t{0} : m_s.selNodes.back(); };
            auto material = [=, this] {
                const SceneNode* n = m_s.graph.findByUid(uid());
                return n ? std::dynamic_pointer_cast<DisneyMaterial>(n->material) : nullptr;
            };
            auto tiles = [](const std::shared_ptr<const Image>& img) {
                return !img || !img->udim() ? 0 : static_cast<int>(std::count_if(img->udim()->tiles.begin(), img->udim()->tiles.end(), [](const auto& t) { return t != nullptr; }));
            };
            s.run([=, this] {
                std::error_code ec;
                std::filesystem::create_directories(dir, ec);
                const int numbers[6] = {1001, 1002, 1003, 1011, 1012, 1013};
                const Color3f colors[6] = {{0.72f, 0.20f, 0.14f}, {0.86f, 0.55f, 0.16f}, {0.20f, 0.42f, 0.30f}, {0.16f, 0.32f, 0.55f}, {0.80f, 0.76f, 0.68f}, {0.35f, 0.20f, 0.42f}};
                constexpr int N = 256;
                std::vector<uint8_t> px(static_cast<size_t>(N) * N * 4, 255);
                for (int k = 0; k < 6; ++k)
                    for (const bool rough : {false, true}) {
                        for (int y = 0; y < N; ++y)
                            for (int x = 0; x < N; ++x) {
                                const bool edge = std::min({x, y, N - 1 - x, N - 1 - y}) < 10, dot = (x - 64) * (x - 64) + (y - 64) * (y - 64) < 900; // nokta: sol üst
                                const Color3f c = rough ? Color3f(edge ? 0.9f : 0.15f + 0.1f * static_cast<float>(k)) : edge ? Color3f(0.95f) : dot ? Color3f(0.05f) : colors[k];
                                for (int i = 0; i < 3; ++i) px[(static_cast<size_t>(y) * N + static_cast<size_t>(x)) * 4 + static_cast<size_t>(i)] = static_cast<uint8_t>((i == 0 ? c.r : i == 1 ? c.g : c.b) * 255.0f);
                            }
                        saveRGBA8PNG(px.data(), N, N, pathToUtf8(dir / ((rough ? "kutu_Roughness_" : "kutu_BaseColor_") + std::to_string(numbers[k]) + ".png")), false);
                    }
                std::vector<Vec3f> pos, nrm;
                std::vector<Vec2f> uv;
                std::vector<uint32_t> idx;
                const Vec3f face[6][3] = {{{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},  {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}}, {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}},
                                          {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}}, {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}};
                for (int k = 0; k < 6; ++k) {
                    const auto base = static_cast<uint32_t>(pos.size());
                    for (const auto& [a, b] : {std::pair{0.0f, 0.0f}, std::pair{1.0f, 0.0f}, std::pair{1.0f, 1.0f}, std::pair{0.0f, 1.0f}}) {
                        pos.push_back((face[k][0] + face[k][1] * (2.0f * a - 1.0f) + face[k][2] * (2.0f * b - 1.0f)) * 0.5f);
                        nrm.push_back(face[k][0]);
                        uv.push_back(Vec2f(static_cast<float>(k % 3) + a, 1.0f - b - static_cast<float>(k / 3)));
                    }
                    for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(base + i);
                }
                for (auto& c : m_s.graph.root()->children) {
                    if (c->name != "Küp") continue;
                    std::function<SceneNode*(SceneNode&)> first = [&](SceneNode& n) -> SceneNode* {
                        if (n.mesh) return &n;
                        for (auto& k : n.children)
                            if (SceneNode* f = first(*k)) return f;
                        return nullptr;
                    };
                    SceneNode* n = first(*c);
                    const Vec3f size = n->mesh->bounds().diagonal();
                    for (Vec3f& v : pos) v = Vec3f(v.x * size.x, v.y * size.y, v.z * size.z) + n->mesh->bounds().centroid();
                    n->mesh = std::make_shared<TriangleMesh>(pos, nrm, uv, idx, nullptr);
                    n->material = std::make_shared<DisneyMaterial>(Color3f(0.8f), 0.0f, 0.4f, 0.5f);
                    selectNode(n->uid);
                }
                m_s.camera.phi += 0.5f;
                rebuildScene();
                m_s.rightTab = 1;
                setMaterialMap(MaterialEdit{material(), uid()}, TextureSlot::Albedo, pathToUtf8(dir / "kutu_BaseColor_1002.png"));
            });
            s.then([=, this] { return m_jobs.empty() && material() && material()->albedoImage(); });
            s.run([=, this] {
                check("udim-set", tiles(material()->albedoImage()) == 6 && m_s.statusText.find("6 karo") != std::string::npos, m_s.statusText);
                connectTextureSet(MaterialEdit{material(), uid()}, material()->albedoMap());
            });
            s.then([=, this] { return m_jobs.empty() && material() && material()->roughnessImage(); });
            s.run([=, this] {
                check("udim-connect", tiles(material()->roughnessImage()) == 6 && tiles(material()->albedoImage()) == 6, material()->roughnessMap());
                setMaterialMap(MaterialEdit{material(), uid()}, TextureSlot::Albedo, pathToUtf8(dir / "kutu_BaseColor_1003.png"), false);
            });
            s.then([=, this] { return m_jobs.empty() && material() && material()->albedoImage() && !material()->albedoImage()->udim(); });
            s.run([=, this] {
                check("udim-single", material()->albedoMap().find("1003") != std::string::npos, material()->albedoMap());
                undo();
                check("udim-undo", tiles(material()->albedoImage()) == 6);
                if (ui == "udimrt") setViewMode(ViewMode::Realtime);
                m_s.showUvEditor = ui == "udim";
            });
            s.wait(20);
            s.then([=] { return ui == "udimrt" || spp() >= 16; });
            s.run([=] {
                std::error_code ec; // yalnız bu denemenin yazdığı on iki dosya
                for (const int n : {1001, 1002, 1003, 1011, 1012, 1013})
                    for (const char* k : {"kutu_BaseColor_", "kutu_Roughness_"}) std::filesystem::remove(dir / (k + std::to_string(n) + ".png"), ec);
                std::filesystem::remove(dir, ec);
            });
        } else if (ui == "region") {
            // B ile bölge çizilir, kenarından büyütülür, başlığından taşınır; histogram ve kırpılma; bölge dosyası.
            auto handle = [this](const char* id, float dx = 0.0f, float dy = 0.0f) {
                return [this, id = std::string(id), dx, dy](ImVec2& p) {
                    for (const auto& [name, at] : m_viewWidgets)
                        if (name == id) {
                            p = ImVec2(at.x + dx * m_vpSize.x, at.y + dy * m_vpSize.y);
                            return true;
                        }
                    return false;
                };
            };
            auto shown = [this] {
                std::shared_ptr<const Image> hdr, alpha;
                m_s.viewport.lastImages(hdr, alpha);
                return hdr;
            };
            s.then([=] { return spp() >= 8; });
            s.key(ImGuiKey_B);
            s.run([=, this] {
                check("region-draw", m_s.regionDraw && !m_s.region.on);
                mem.cam = m_s.camera;
                mem.spp = m_s.viewport.stats().width;
            });
            s.drag(view(0.35f, 0.40f), view(0.65f, 0.80f));
            s.run([=, this] {
                const RenderRegion& r = m_s.region;
                const float aspect = m_vpSize.x / m_vpSize.y;
                check("region-rect", r.on && !m_s.regionDraw && std::abs(r.y0 - 0.40f) < 0.01f && std::abs(r.y1 - 0.80f) < 0.01f &&
                                         std::abs(r.x0 + 0.15f * aspect) < 0.01f && std::abs(r.x1 - 0.15f * aspect) < 0.01f && sameView(m_s.camera, mem.cam),
                      text("%.3f %.3f %.3f %.3f", r.x0, r.y0, r.x1, r.y1));
            });
            s.then([=, this] { return spp() >= 16 && m_s.viewport.stats().width < mem.spp; });
            s.run([=, this] {
                const ViewportStats st = m_s.viewport.stats();
                const auto full = shown();
                check("region-size", std::abs(st.width - 0.30f * static_cast<float>(mem.spp)) < 3.0f && full && full->width() == mem.spp && meanLuma(full) > 0.02,
                      text("bölge %d, kare %d piksel", st.width, full ? full->width() : 0));
                mem.f = m_s.region.x1;
            });
            s.drag(handle("e"), handle("e", 0.10f, 0.0f));
            s.run([=, this] {
                const float grown = m_s.region.x1 - mem.f, want = 0.10f * m_vpSize.x / m_vpSize.y;
                check("region-resize", std::abs(grown - want) < 0.02f && sameView(m_s.camera, mem.cam), text("%.3f, beklenen %.3f", grown, want));
                mem.f = m_s.region.y0;
            });
            s.drag(handle("move"), handle("move", 0.0f, 0.08f));
            s.run([=, this] {
                check("region-move", std::abs(m_s.region.y0 - mem.f - 0.08f) < 0.01f && std::abs(m_s.region.y1 - m_s.region.y0 - 0.40f) < 0.01f &&
                                         sameView(m_s.camera, mem.cam), text("%.3f", m_s.region.y0 - mem.f));
            });
            s.key(ImGuiKey_J);
            s.then([=, this] { return m_histogram && m_histogram->pixels > 1000; });
            s.click([this](ImVec2& p) {
                p = m_histogramWidget;
                return p.x > 0.0f;
            });
            s.run([=, this] {
                const ImageHistogram& h = *m_histogram;
                uint64_t sum = 0;
                for (const uint32_t n : h.luma) sum += n;
                check("histogram", m_s.showHistogram && m_s.showClipping && sum == h.pixels,
                      text("%.0f piksel, ortanca %d", static_cast<double>(h.pixels), h.percentile(0.5f)));
            });
            // Son render: bölge, tam kare boyunda ve dışı şeffaf.
            s.run([=, this] {
                m_s.output.width = 320;
                m_s.output.height = 180;
                m_s.output.spp = 4;
                m_s.output.format = 0;
                m_s.output.regionOnly = m_s.output.regionFullFrame = true;
                m_s.output.path = pathToUtf8(std::filesystem::temp_directory_path() / "photon_region_smoke.png");
                startFinalRender();
            });
            s.then([=, this] { return !m_s.finalJob.active && !m_finalPending && m_jobs.empty(); });
            s.run([=, this] {
                std::vector<uint8_t> px;
                int w = 0, h = 0;
                const bool ok = loadRGBA8(m_s.output.path, px, w, h);
                const PixelRect r = regionPixels(m_s.region, 320, 180);
                size_t inside = 0, outside = 0;
                for (int y = 0; ok && y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        if (px[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4 + 3] == 0) continue;
                        const bool in = x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
                        ++(in ? inside : outside);
                    }
                std::error_code ec;
                std::filesystem::remove(pathFromUtf8(m_s.output.path), ec);
                check("region-final", ok && w == 320 && h == 180 && outside == 0 && inside == static_cast<size_t>(r.w) * static_cast<size_t>(r.h),
                      text("%zu dolu piksel, dışarıda %zu", inside, outside));
                mem.f = 0.0f;
            });
            s.wait(20);
        } else if (ui == "history") {
            // Saklanan görüntü diske yazılır; liste boşaltılıp yeniden okununca (program yeniden açılmış gibi) geri gelir.
            s.then([=, this] { return m_jobs.empty() && spp() >= 8; });
            s.run([=, this] {
                std::vector<int> all;
                for (const auto& o : m_s.snapshots) all.push_back(o.id);
                removeSnapshots(all); // önceki koşudan kalanlar
            });
            for (int i = 0; i < 3; ++i) {
                s.run([=, this] { m_s.camera.phi += 0.5f; });
                s.wait(10);
                s.then([=] { return spp() >= 4; });
                s.key(ImGuiKey_K);
                s.then([=, this] { return m_s.snapshots.size() == static_cast<size_t>(i + 1) && m_jobs.empty() && !m_s.snapshots.front().disk.id.empty(); });
            }
            s.run([=, this] {
                mem.cam = m_s.snapshots.back().cam;
                m_s.snapshots.back().name = "İlk görüntü";
                saveSnapshotName(m_s.snapshots.back());
                m_s.snapshots.clear();
                loadHistory();
            });
            s.then([=, this] { return m_jobs.empty(); });
            s.run([=, this] {
                const bool ok = m_s.snapshots.size() == 3 && m_s.snapshots.back().name == "İlk görüntü" && sameView(m_s.snapshots.back().cam, mem.cam) &&
                                m_s.snapshots.back().thumb && !m_s.snapshots.back().tex;
                check("history-reload", ok, text("%zu görüntü", m_s.snapshots.size()));
                m_s.showShots = true;
                m_s.shotsTab = 1;
            });
            s.wait(4);
            s.key(ImGuiKey_X);
            s.wait(2);
            s.click([this](ImVec2& p) {
                for (const auto& [name, at] : m_viewWidgets)
                    if (name == "quad") {
                        p = at;
                        return true;
                    }
                return false;
            });
            s.run([=, this] {
                const auto& c = m_s.compare;
                const AppState::Snapshot* a = findSnapshot(c.a);
                check("compare-quad", c.on && c.quad && c.d == 0 && inCompare(c.b) && inCompare(c.c) && c.a != c.b && c.b != c.c && c.a != c.c && a && a->tex &&
                                          a->tex->w > a->thumb->w,
                      text("A %d, B %d, C %d, D %d", c.a, c.b, c.c, c.d));
            });
            s.drag(view(0.5f, 0.5f), view(0.62f, 0.4f));
            s.run([=, this] {
                check("compare-cross", std::abs(m_s.compare.split - 0.62f) < 0.02f && std::abs(m_s.compare.splitY - 0.4f) < 0.02f,
                      text("%.3f, %.3f", m_s.compare.split, m_s.compare.splitY));
            });
            s.wait(10);
        } else if (ui == "shotbatch") {
            // 2 varyasyon × 2 çekim = 4 dosya; hepsi geçmişe düşmeli, sahne ve kamera değişmemeli.
            s.run([=, this] {
                m_s.showRenderDialog = true;
                m_s.output.width = 192;
                m_s.output.height = 108;
                m_s.output.spp = 4;
                m_s.output.format = 0;
                m_s.output.path = pathToUtf8(std::filesystem::temp_directory_path() / "photon_shots_smoke.png");
                storeShot(-1);
                m_s.camera.phi += 0.8f;
                storeShot(-1);
                addLook();
                addLook();
                m_s.camera.phi += 0.3f;
                mem.cam = m_s.camera;
                startBatch({0, 1}, {0, 1});
            });
            s.then([=, this] { return !batchActive() && !m_finalPending && m_jobs.empty(); });
            s.run([=, this] {
                size_t files = 0;
                const auto dir = std::filesystem::temp_directory_path();
                for (const char* l : {"Varyasyon 1", "Varyasyon 2"})
                    for (const char* c : {"Çekim 1", "Çekim 2"}) {
                        const auto f = lookOutputPaths(m_s.output.path, {std::string(l) + " " + c}).front();
                        std::error_code ec;
                        if (std::filesystem::remove(pathFromUtf8(f), ec)) ++files;
                    }
                check("shotbatch", files == 4 && m_s.snapshots.size() == 4 && sameView(m_s.camera, mem.cam) && m_s.batch.done == 4,
                      text("%zu dosya, geçmişte %zu görüntü, %d / %d", files, m_s.snapshots.size(), m_s.batch.done, m_s.batch.total));
            });
        } else {
            s.steps.clear();
            return false;
        }
    }
    // Beklenen durum hiç gelmezse deneme takılıp kalmasın.
    static double since = 0.0;
    if (s.at < s.steps.size()) {
        if (since == 0.0) since = ImGui::GetTime();
        if (s.steps[s.at]()) {
            ++s.at;
            since = 0.0;
        } else if (ImGui::GetTime() - since > 25.0) {
            check(ui.c_str(), false, text("adım %zu / %zu beklemede kaldı", s.at, s.steps.size()));
            m_smokeStep = 100;
        }
    } else {
        m_smokeStep = 100;
    }
    return true;
}

// Eski, numaralı adımlı denemeler.
void Application::smokeInput() {
    const std::string& ui = m_opts.uiState;
    if (!isSmokeUi(ui) || m_smokeStep >= 100) return;
    // Adımlar kareye değil süreye bağlı: hızlı bilgisayarda da insan hızında.
    static double lastStep = 0.0;
    if (ImGui::GetTime() - lastStep < 0.012) return;
    lastStep = ImGui::GetTime();
    ++m_smokeFrames;
    if (smokeScript()) return;
    ImGuiIO& io = ImGui::GetIO();
    auto ownUids = [](const SceneNode& root) {
        std::unordered_set<uint64_t> s;
        std::function<void(const SceneNode&)> walk = [&](const SceneNode& n) {
            s.insert(n.uid);
            for (const auto& c : n.children) walk(*c);
        };
        walk(root);
        return s;
    };
    auto eachMesh = [](SceneNode& root, const std::function<void(SceneNode&)>& fn) {
        std::function<void(SceneNode&)> walk = [&](SceneNode& n) {
            if (n.mesh) fn(n);
            for (auto& c : n.children) walk(*c);
        };
        walk(root);
    };
    auto findTop = [this](const char* name) -> SceneNode* {
        for (auto& c : m_s.graph.root()->children)
            if (c->name == name) return c.get();
        return nullptr;
    };
    // Bir düğümün ekrandaki piksellerinin ortası (viewport [0,1] koordinatı); @p topOnly: yalnız yukarı bakan yüzler.
    auto screenCentroid = [this](const std::unordered_set<uint64_t>& ids, bool topOnly, float& cu, float& cv) {
        float su = 0, sv = 0, n = 0;
        for (int y = 0; y < 90; ++y)
            for (int x = 0; x < 120; ++x) {
                const float u = (x + 0.5f) / 120.0f, v = (y + 0.5f) / 90.0f;
                Vec3f p, nn;
                if (!ids.count(pickAt(u, v, &p, &nn)) || (topOnly && nn.y < 0.9f)) continue;
                su += u, sv += v, n += 1;
            }
        if (n <= 0) return false;
        cu = su / n, cv = sv / n;
        return true;
    };
    auto toScreen = [this](float u, float v) { return ImVec2(m_vpOrigin.x + u * m_vpSize.x, m_vpOrigin.y + v * m_vpSize.y); };

    if (ui == "surfacedrag") {
        SceneNode* ball = findTop("Altın Küre");
        SceneNode* cube = findTop("Küp");
        if (!ball || !cube) { m_smokeStep = 100; return; }
        if (m_smokeStep == 0) {
            if (m_smokeFrames < 10 || !m_s.compiled || !m_jobs.empty() || m_vpSize.x <= 0) return;
            float u0 = 0.0f, v0 = 0.0f, u1 = 0.0f, v1 = 0.0f;
            if (!screenCentroid(ownUids(*ball), false, u0, v0) || !screenCentroid(ownUids(*cube), true, u1, v1)) {
                std::printf("SMOKE surfacedrag FAIL: küre ya da küpün üst yüzü ekranda bulunamadı\n");
                m_smokeStep = 100;
                return;
            }
            m_smokeFrom = toScreen(u0, v0);
            m_smokeTo = toScreen(u1, v1);
            io.AddMousePosEvent(m_smokeFrom.x, m_smokeFrom.y);
            m_smokeStep = 1;
        } else if (m_smokeStep == 1) {
            io.AddMouseButtonEvent(0, true);
            m_smokeStep = 2;
        } else if (m_smokeStep <= 21) {
            // Sürüklemenin başındaki tutma farkı korunur (nesne tutulduğu yerden kayar): kürenin
            // tabanı hedefe gelsin diye imleç hedefin tutma farkı kadar yanına götürülür.
            const float t = static_cast<float>(m_smokeStep - 1) / 20.0f;
            const ImVec2 to(m_smokeTo.x + m_surfaceDrag.grabOffset.x, m_smokeTo.y + m_surfaceDrag.grabOffset.y);
            io.AddMousePosEvent(m_smokeFrom.x + (to.x - m_smokeFrom.x) * t, m_smokeFrom.y + (to.y - m_smokeFrom.y) * t);
            ++m_smokeStep;
        } else if (m_smokeStep == 22) {
            io.AddMouseButtonEvent(0, false);
            m_smokeStep = 23;
        } else if (m_smokeStep == 23) {
            const AABB b = SceneGraph::nodeWorldBounds(*ball), c = SceneGraph::nodeWorldBounds(*cube);
            const Vec3f bc = b.centroid();
            const bool onTop = std::abs(b.pMin.y - c.pMax.y) < 1e-3f * std::max(1.0f, c.pMax.y);
            const bool inside = bc.x > c.pMin.x && bc.x < c.pMax.x && bc.z > c.pMin.z && bc.z < c.pMax.z;
            std::printf("SMOKE surfacedrag %s: küre tabanı y=%.4f, küp üstü y=%.4f, küre merkezi (%.3f, %.3f), küp x[%.3f, %.3f] z[%.3f, %.3f], geri al %s\n",
                        onTop && inside ? "OK" : "FAIL", b.pMin.y, c.pMax.y, bc.x, bc.z, c.pMin.x, c.pMax.x, c.pMin.z, c.pMax.z,
                        m_s.undo.canUndo() ? "var" : "YOK");
            m_smokeStep = 100;
        }
        return;
    }
    if (ui == "quickbar") {
        // Hızlı çubuktaki "Çoğalt" ve "90° çevir" düğmelerine gerçek tıklama, ok tuşu ve damlalık.
        SceneNode* cube = findTop("Küp");
        if (!cube) { m_smokeStep = 100; return; }
        auto aim = [&](const char* caption) {
            for (const auto& [name, at] : m_overlayButtons)
                if (name == caption) { io.AddMousePosEvent(at.x, at.y); return true; }
            std::printf("SMOKE quickbar FAIL: %s düğmesi yok\n", caption);
            m_smokeStep = 99;
            return false;
        };
        const size_t count = m_s.graph.root()->children.size();
        switch (m_smokeStep) {
            case 0:
                if (m_smokeFrames < 10 || !m_s.compiled || !m_jobs.empty() || m_vpSize.x <= 0) return;
                selectNode(cube->uid);
                m_smokeUid = count;
                break;
            case 2: aim("Çoğalt"); break;
            case 5: io.AddMouseButtonEvent(0, true); break;
            case 7: io.AddMouseButtonEvent(0, false); break;
            case 10:
                std::printf("SMOKE quickbar-duplicate %s: %zu → %zu nesne\n", count == m_smokeUid + 1 ? "OK" : "FAIL",
                            static_cast<size_t>(m_smokeUid), count);
                if (!selectedNode()) {
                    std::printf("SMOKE quickbar FAIL: tıklama düğmeye değil sahneye gitti (seçim kalktı)\n");
                    m_smokeStep = 99;
                    break;
                }
                m_smokeMatrix = selectedNode()->worldTransform().matrix();
                aim("90° çevir");
                break;
            case 13: io.AddMouseButtonEvent(0, true); break;
            case 15: io.AddMouseButtonEvent(0, false); break;
            case 18: {
                const Mat4f d = selectedNode()->worldTransform().matrix() * m_smokeMatrix.inverse();
                std::printf("SMOKE quickbar-rotate %s: cos %.3f, sin %.3f\n",
                            std::abs(d(0, 0)) < 1e-3f && std::abs(std::abs(d(0, 2)) - 1.0f) < 1e-3f ? "OK" : "FAIL", d(0, 0), d(0, 2));
                m_smokeMatrix = selectedNode()->worldTransform().matrix();
                io.AddKeyEvent(ImGuiKey_RightArrow, true);
                break;
            }
            case 20: io.AddKeyEvent(ImGuiKey_RightArrow, false); break;
            case 22: {
                const Mat4f w = selectedNode()->worldTransform().matrix();
                const float dx = w(0, 3) - m_smokeMatrix(0, 3), dz = w(2, 3) - m_smokeMatrix(2, 3);
                std::printf("SMOKE quickbar-nudge %s: kayma (%.3f, %.3f), adım %.3f\n",
                            std::abs(std::hypot(dx, dz) - moveStep()) < 1e-3f ? "OK" : "FAIL", dx, dz, moveStep());
                aim("Damlalık");
                break;
            }
            case 24: io.AddMouseButtonEvent(0, true); break;
            case 26: io.AddMouseButtonEvent(0, false); break;
            case 28: { // krom küreden al
                float u = 0.0f, v = 0.0f;
                SceneNode* ball = findTop("Krom Küre");
                if (m_s.materialPick != 1 || !ball || !screenCentroid(ownUids(*ball), false, u, v)) {
                    std::printf("SMOKE quickbar-picker FAIL: damlalık açılmadı\n");
                    m_smokeStep = 99;
                    break;
                }
                const ImVec2 p = toScreen(u, v);
                io.AddMousePosEvent(p.x, p.y);
                break;
            }
            case 30: io.AddMouseButtonEvent(0, true); break;
            case 32: io.AddMouseButtonEvent(0, false); break;
            case 34: { // altın küreye sür
                float u = 0.0f, v = 0.0f;
                if (screenCentroid(ownUids(*findTop("Altın Küre")), false, u, v)) {
                    const ImVec2 p = toScreen(u, v);
                    io.AddMousePosEvent(p.x, p.y);
                }
                break;
            }
            case 36: io.AddMouseButtonEvent(0, true); break;
            case 38: io.AddMouseButtonEvent(0, false); break;
            case 41: {
                std::shared_ptr<Material> a, b;
                eachMesh(*findTop("Krom Küre"), [&](SceneNode& n) { a = n.material; });
                eachMesh(*findTop("Altın Küre"), [&](SceneNode& n) { b = n.material; });
                std::printf("SMOKE quickbar-picker %s: altın küre %s\n", a && a == b ? "OK" : "FAIL", a == b ? "krom oldu" : "değişmedi");
                m_smokeStep = 99;
                break;
            }
            default: break;
        }
        ++m_smokeStep;
        return;
    }
    if (ui == "matdrag") {
        // Kütüphanedeki ilk malzeme küpün üstüne sürüklenir: bırakmadan görünmeli, uzaklaşınca eski
        // malzeme dönmeli, bırakınca kalmalı ve tek geri al adımı olmalı.
        SceneNode* cube = findTop("Küp");
        if (!cube) { m_smokeStep = 100; return; }
        std::shared_ptr<Material> now;
        eachMesh(*cube, [&](SceneNode& n) { now = n.material; });
        if (m_smokeStep == 0) {
            if (m_smokeFrames < 10 || !m_s.compiled || !m_jobs.empty() || m_vpSize.x <= 0) return;
            float u = 0.0f, v = 0.0f;
            if (m_libraryCard.x <= 0.0f || !screenCentroid(ownUids(*cube), false, u, v)) {
                std::printf("SMOKE matdrag FAIL: malzeme kartı ya da küp ekranda bulunamadı\n");
                m_smokeStep = 100;
                return;
            }
            m_smokeFrom = m_libraryCard;
            m_smokeTo = toScreen(u, v);
            m_smokeMaterial = now;
            io.AddMousePosEvent(m_smokeFrom.x, m_smokeFrom.y);
        } else if (m_smokeStep == 3) {
            io.AddMouseButtonEvent(0, true);
        } else if (m_smokeStep > 3 && m_smokeStep <= 13) {
            const float t = static_cast<float>(m_smokeStep - 3) / 10.0f;
            io.AddMousePosEvent(m_smokeFrom.x + (m_smokeTo.x - m_smokeFrom.x) * t, m_smokeFrom.y + (m_smokeTo.y - m_smokeFrom.y) * t);
        } else if (m_smokeStep == 60) {
            const uint64_t under = pickAt((m_smokeTo.x - m_vpOrigin.x) / m_vpSize.x, (m_smokeTo.y - m_vpOrigin.y) / m_vpSize.y);
            std::printf("SMOKE matdrag-preview %s: belge %s, sürükleme %s, (%.0f, %.0f) → (%.0f, %.0f), imlecin altında %s, önizleme uid %llu bekleyen %llu %.3f sn\n",
                        now != m_smokeMaterial && !m_s.undo.canUndo() ? "OK" : "FAIL", m_s.documentDirty ? "değişmiş sayılıyor" : "temiz",
                        ImGui::GetDragDropPayload() ? "sürüyor" : "YOK", m_smokeFrom.x, m_smokeFrom.y, m_smokeTo.x, m_smokeTo.y,
                        ownUids(*cube).count(under) ? "küp" : under ? "başka parça" : "hiçbir şey",
                        static_cast<unsigned long long>(m_matPreview.uid), static_cast<unsigned long long>(m_matPreview.pendingUid), m_matPreview.pendingTime);
            io.AddMousePosEvent(m_vpOrigin.x + m_vpSize.x * 0.5f, m_vpOrigin.y + 80.0f);
        } else if (m_smokeStep == 66) {
            std::printf("SMOKE matdrag-restore %s\n", now == m_smokeMaterial ? "OK" : "FAIL");
            io.AddMousePosEvent(m_smokeTo.x, m_smokeTo.y);
        } else if (m_smokeStep == 100 - 1) {
            m_smokeStep = 98; // bırakma adımı aşağıda
            io.AddMouseButtonEvent(0, false);
            m_smokeUid = 1;
        }
        if (m_smokeUid == 1 && m_smokeFrames > 0 && !ImGui::GetDragDropPayload() && !ImGui::IsMouseDown(0)) {
            std::printf("SMOKE matdrag-drop %s: geri al %s\n", now != m_smokeMaterial && m_s.undo.canUndo() && !m_matPreview.uid ? "OK" : "FAIL",
                        m_s.undo.canUndo() ? "var" : "YOK");
            m_smokeStep = 100;
            return;
        }
        ++m_smokeStep;
        return;
    }
    if (ui == "snapdrag") {
        // Taşıma tutamacının X oku sürüklenir: küp, altın küreyle hizalanınca oraya yapışmalı.
        SceneNode* cube = findTop("Küp");
        SceneNode* ball = findTop("Altın Küre");
        if (!cube || !ball) { m_smokeStep = 100; return; }
        const ViewProj vp = viewProj(m_s.camera, m_vpSize.x / m_vpSize.y);
        if (m_smokeStep == 0) {
            if (m_smokeFrames < 10 || !m_s.compiled || !m_jobs.empty() || m_vpSize.x <= 0) return;
            selectNode(cube->uid);
            m_s.gizmoOp = 1;
        } else if (m_smokeStep == 3) {
            const Vec3f c = nodePivotWorld(*cube, static_cast<PivotMode>(m_s.pivotMode));
            const float px = worldPerPixel(m_s.camera, c, m_vpSize.y);
            // Hedef: küpün ortası kürenin ortasına 4 px kalacak kadar.
            const float want = SceneGraph::nodeWorldBounds(*ball).centroid().x - SceneGraph::nodeWorldBounds(*cube).centroid().x;
            const Vec3f grab = c + Vec3f(45.0f * px, 0, 0), drop = grab + Vec3f(want + 4.0f * px, 0, 0);
            project(vp, grab, m_vpOrigin, m_vpSize, m_smokeFrom);
            project(vp, drop, m_vpOrigin, m_vpSize, m_smokeTo);
            io.AddMousePosEvent(m_smokeFrom.x, m_smokeFrom.y);
        } else if (m_smokeStep == 6) {
            io.AddMouseButtonEvent(0, true);
        } else if (m_smokeStep > 6 && m_smokeStep <= 26) {
            const float t = static_cast<float>(m_smokeStep - 6) / 20.0f;
            io.AddMousePosEvent(m_smokeFrom.x + (m_smokeTo.x - m_smokeFrom.x) * t, m_smokeFrom.y + (m_smokeTo.y - m_smokeFrom.y) * t);
        } else if (m_smokeStep == 30) {
            const float dx = SceneGraph::nodeWorldBounds(*cube).centroid().x - SceneGraph::nodeWorldBounds(*ball).centroid().x;
            std::printf("SMOKE snapdrag %s: merkez farkı %.5f, %zu kılavuz\n", std::abs(dx) < 1e-3f && !m_snapLines.empty() ? "OK" : "FAIL",
                        dx, m_snapLines.size());
            m_smokeStep = 99; // fare basılı kalır: ekran görüntüsünde kılavuz görünsün
        }
        ++m_smokeStep;
        return;
    }
    if (ui == "texdrag") {
        // Doku sürükleme: küpün üstünde tutulan doku noktası imleçle gitmeli; Ctrl + tekerlek o
        // noktayı yerinde tutarak boyutlandırmalı. Ölçüt: imlecin altındaki doku koordinatı değişmez.
        SceneNode* cube = findTop("Küp");
        if (!cube) { m_smokeStep = 100; return; }
        auto texAt = [&](const ImVec2& s, Vec2f& out) {
            TexturePoint p;
            if (!pickTexturePoint((s.x - m_vpOrigin.x) / m_vpSize.x, (s.y - m_vpOrigin.y) / m_vpSize.y, p)) return false;
            const SceneNode* n = m_s.graph.findByUid(p.uid);
            out = static_cast<const DisneyMaterial*>(n->material.get())->textureTransform().apply(p.uv);
            return true;
        };
        if (m_smokeStep == 0) {
            if (m_smokeFrames < 10 || !m_s.compiled || !m_jobs.empty() || m_vpSize.x <= 0) return;
            float u = 0.0f, v = 0.0f;
            if (!screenCentroid(ownUids(*cube), true, u, v)) { std::printf("SMOKE texdrag FAIL: küp bulunamadı\n"); m_smokeStep = 100; return; }
            const ImVec2 at = toScreen(u, v);
            m_smokeFrom = ImVec2(std::floor(at.x), std::floor(at.y)); // ImGui fareyi tam piksele yuvarlar
            m_smokeTo = ImVec2(m_smokeFrom.x + 30.0f, m_smokeFrom.y + 8.0f);
            io.AddMousePosEvent(m_smokeFrom.x, m_smokeFrom.y);
            m_smokeStep = 1;
        } else if (m_smokeStep == 1) {
            texAt(m_smokeFrom, m_smokeTex);
            io.AddMouseButtonEvent(0, true);
            m_smokeStep = 2;
        } else if (m_smokeStep <= 12) {
            const float t = static_cast<float>(m_smokeStep - 1) / 11.0f;
            io.AddMousePosEvent(m_smokeFrom.x + (m_smokeTo.x - m_smokeFrom.x) * t, m_smokeFrom.y + (m_smokeTo.y - m_smokeFrom.y) * t);
            ++m_smokeStep;
        } else if (m_smokeStep == 13) {
            io.AddMouseButtonEvent(0, false);
            m_smokeStep = 14;
        } else if (m_smokeStep == 14) {
            Vec2f now;
            const bool hit = texAt(m_smokeTo, now);
            const float err = std::hypot(now.x - m_smokeTex.x, now.y - m_smokeTex.y);
            std::printf("SMOKE texdrag %s: taşıma sapması %.5f doku birimi, geri al %s\n", hit && err < 2e-3f ? "OK" : "FAIL", err,
                        m_s.undo.canUndo() ? "var" : "YOK");
            m_smokeTex = now;
            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddMouseWheelEvent(0.0f, 5.0f);
            m_smokeStep = 15;
        } else if (m_smokeStep < 18) {
            if (m_smokeStep == 16) io.AddKeyEvent(ImGuiMod_Ctrl, false);
            else io.AddKeyEvent(ImGuiMod_Ctrl, true);
            ++m_smokeStep;
        } else {
            Vec2f now;
            const bool hit = texAt(m_smokeTo, now);
            const float err = std::hypot(now.x - m_smokeTex.x, now.y - m_smokeTex.y);
            TexturePoint p;
            pickTexturePoint((m_smokeTo.x - m_vpOrigin.x) / m_vpSize.x, (m_smokeTo.y - m_vpOrigin.y) / m_vpSize.y, p);
            const SceneNode* n = m_s.graph.findByUid(p.uid);
            const float rep = n ? static_cast<const DisneyMaterial*>(n->material.get())->textureScale() : 0.0f;
            std::printf("SMOKE texscale %s: tekrar %.3f, sapma %.5f\n", hit && err < 2e-3f && rep < 0.99f * m_smokeRepeat ? "OK" : "FAIL", rep, err);
            m_smokeStep = 100;
        }
        return;
    }
    if (ui == "pivot") {
        // Küpün üst yüzüne "Modelde seç" ile pivot konur (tıklama gerçek yoldan).
        SceneNode* cube = findTop("Küp");
        if (!cube) { m_smokeStep = 100; return; }
        if (m_smokeStep == 0) {
            if (m_smokeFrames < 10 || !m_s.compiled || !m_jobs.empty() || m_vpSize.x <= 0) return;
            float u = 0.0f, v = 0.0f;
            if (!screenCentroid(ownUids(*cube), true, u, v)) { std::printf("SMOKE pivot FAIL: küp bulunamadı\n"); m_smokeStep = 100; return; }
            selectNode(cube->uid);
            m_s.gizmoOp = 2;
            m_s.pickPivot = true;
            m_smokeTo = toScreen(u, v);
            io.AddMousePosEvent(m_smokeTo.x, m_smokeTo.y);
            m_smokeStep = 1;
        } else if (m_smokeStep == 1) {
            io.AddMouseButtonEvent(0, true);
            m_smokeStep = 2;
        } else if (m_smokeStep == 2) {
            io.AddMouseButtonEvent(0, false);
            m_smokeStep = 3;
        } else if (m_smokeStep < 6) {
            ++m_smokeStep;
        } else {
            const AABB c = SceneGraph::nodeWorldBounds(*cube);
            const Vec3f p = nodePivotWorld(*cube, PivotMode::Center);
            const bool ok = cube->hasPivot && std::abs(p.y - c.pMax.y) < 1e-3f * std::max(1.0f, c.pMax.y) && !m_s.pickPivot;
            std::printf("SMOKE pivot %s: özel pivot %s, dünya (%.3f, %.3f, %.3f), küp üstü y=%.3f\n", ok ? "OK" : "FAIL",
                        cube->hasPivot ? "var" : "yok", p.x, p.y, p.z, c.pMax.y);
            m_smokeStep = 100;
        }
        return;
    }
    // reimport: komut satırındaki model içe aktarılır, parçaya malzeme ve dönüşüm verilir,
    // kaynaktan yenilenir; malzeme ve dönüşüm korunmalı.
    SceneNode* src = nullptr;
    for (auto& c : m_s.graph.root()->children)
        if (!c->sourcePath.empty()) src = c.get();
    if (m_smokeStep == 0) {
        if (m_smokeFrames < 10 || !m_jobs.empty() || !src) {
            if (m_smokeFrames > 600) { std::printf("SMOKE reimport FAIL: kaynaklı model yok\n"); m_smokeStep = 100; }
            return;
        }
        m_smokeMaterial = std::make_shared<DisneyMaterial>(Color3f(0.1f, 0.8f, 0.2f), 0.0f, 0.4f, 0.5f);
        eachMesh(*src, [&](SceneNode& n) { n.material = m_smokeMaterial; });
        src->localTransform = Transform::translate(Vec3f(0.3f, 0.0f, -0.2f)) * Transform::scale(Vec3f(0.002f));
        m_smokeMatrix = src->localTransform.matrix();
        m_smokeUid = src->uid;
        reimportSource(src->uid);
        m_smokeStep = 1;
    } else if (m_smokeStep == 1) {
        if (!m_jobs.empty() || !src || src->uid == m_smokeUid) {
            if (m_smokeFrames > 900) { std::printf("SMOKE reimport FAIL: yenileme tamamlanmadı\n"); m_smokeStep = 100; }
            return;
        }
        size_t parts = 0, kept = 0;
        eachMesh(*src, [&](SceneNode& n) { ++parts; kept += n.material == m_smokeMaterial ? 1 : 0; });
        bool sameXf = true;
        const Mat4f m = src->localTransform.matrix();
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c) sameXf = sameXf && std::abs(m(r, c) - m_smokeMatrix(r, c)) < 1e-6f;
        const bool ok = parts > 0 && kept == parts && sameXf && m_s.selUid == src->uid;
        std::printf("SMOKE reimport %s: %zu parça, %zu malzeme korundu, dönüşüm %s, seçim %s\n", ok ? "OK" : "FAIL", parts, kept,
                    sameXf ? "aynı" : "FARKLI", m_s.selUid == src->uid ? "yeni düğümde" : "KAYIP");
        m_smokeStep = 100;
    }
}


} // namespace photon
