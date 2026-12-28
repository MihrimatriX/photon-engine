// uv_editor.cpp — Dokuyu parçaya yerleştirme: UV penceresi (açılım + üstünde kayan doku), Özellikler'deki
// "Yerleşim" kontrolleri, viewport'ta dokuyu elle sürükleme (D) ve UV'siz parçaya UV üretme.
// Açılım (tel) sabittir, hareket eden dokudur: kullanıcı görüntüyü parçanın üstüne oturtur.
// Bütün yollar aynı iki şeyi değiştirir: malzemenin TexturePlacement'ı ve düğümün UvProjection'ı.
#include "app/application.h"
#include "app/ui_common.h"
#include "core/image/uv_checker.h"
#include "materials/disney.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <future>
#include <unordered_map>
#include <unordered_set>

namespace photon {

namespace {

constexpr size_t kMaxUvLines = 40000;      ///< pencerede çizilen kenar sınırı
constexpr size_t kAsyncTriangles = 200000; ///< daha büyük parçada UV arka planda üretilir

Vec3f worldScaleOf(const SceneNode& n) {
    const Transform w = n.worldTransform();
    return Vec3f(w.transformVector(Vec3f(1, 0, 0)).length(), w.transformVector(Vec3f(0, 1, 0)).length(),
                 w.transformVector(Vec3f(0, 0, 1)).length());
}

/// @p n altındaki, @p mat malzemesini kullanan (nullptr: herhangi bir Disney malzemesi) mesh'ler.
void collectTextured(SceneNode& n, const Material* mat, std::vector<SceneNode*>& out) {
    if (n.type == SceneNodeType::Mesh && n.mesh && n.material &&
        (mat ? n.material.get() == mat : dynamic_cast<DisneyMaterial*>(n.material.get()) != nullptr))
        out.push_back(&n);
    for (auto& c : n.children) collectTextured(*c, mat, out);
}

/// hasUsableUvs'ün mesh başına bir kez hesaplanan sonucu (paneller her karede sorar).
bool usableUvs(const std::shared_ptr<TriangleMesh>& mesh) {
    struct Entry {
        std::weak_ptr<TriangleMesh> mesh;
        bool ok;
    };
    static std::unordered_map<const TriangleMesh*, Entry> cache;
    auto it = cache.find(mesh.get());
    if (it != cache.end() && it->second.mesh.lock() == mesh) return it->second.ok;
    if (cache.size() > 4096) cache.clear();
    const bool ok = hasUsableUvs(*mesh);
    cache[mesh.get()] = {mesh, ok};
    return ok;
}

UvEditorState::Layout buildLayout(const std::vector<std::shared_ptr<TriangleMesh>>& meshes) {
    UvEditorState::Layout out;
    out.stats.present = !meshes.empty();
    out.stats.min = Vec2f(1e30f, 1e30f);
    out.stats.max = Vec2f(-1e30f, -1e30f);
    size_t tris = 0;
    for (const auto& m : meshes) {
        const UvStats s = analyzeUvs(*m);
        tris += s.triangles;
        out.stats.triangles += s.triangles;
        out.stats.degenerate += s.present ? s.degenerate : s.triangles;
        out.stats.islands += s.islands;
        if (!s.present) continue;
        out.stats.min = Vec2f(std::min(out.stats.min.x, s.min.x), std::min(out.stats.min.y, s.min.y));
        out.stats.max = Vec2f(std::max(out.stats.max.x, s.max.x), std::max(out.stats.max.y, s.max.y));
    }
    auto gather = [&](bool boundary) {
        out.lines.clear();
        for (const auto& m : meshes) {
            const std::vector<Vec2f> e = uvEdges(*m, boundary);
            out.lines.insert(out.lines.end(), e.begin(), e.end());
        }
    };
    out.boundaryOnly = tris > 400000;
    gather(out.boundaryOnly);
    if (!out.boundaryOnly && out.lines.size() / 2 > kMaxUvLines) {
        out.boundaryOnly = true;
        gather(true);
    }
    if (const size_t n = out.lines.size() / 2; n > kMaxUvLines) {
        const size_t step = (n + kMaxUvLines - 1) / kMaxUvLines;
        size_t w = 0;
        for (size_t i = 0; i < n; i += step, ++w) {
            out.lines[w * 2] = out.lines[i * 2];
            out.lines[w * 2 + 1] = out.lines[i * 2 + 1];
        }
        out.lines.resize(w * 2);
        out.truncated = true;
    }
    return out;
}

float wrapDegrees(float d) {
    d = std::fmod(d + 180.0f, 360.0f);
    if (d < 0.0f) d += 360.0f;
    return d - 180.0f;
}

} // namespace

std::shared_ptr<DisneyMaterial> Application::selectedTexturedParts(std::vector<SceneNode*>& parts) {
    parts.clear();
    if (m_s.selKind != SelectionKind::Node) return nullptr;
    std::vector<SceneNode*> all;
    if (SceneNode* first = selectedNode()) collectTextured(*first, nullptr, all);
    if (all.empty()) return nullptr;
    auto mat = std::dynamic_pointer_cast<DisneyMaterial>(all.front()->material);
    for (SceneNode* n : selectedNodes()) collectTextured(*n, mat.get(), parts);
    return mat;
}

void Application::applyUvProjection(const std::vector<SceneNode*>& nodes, const UvProjection& projection) {
    struct Target {
        uint64_t uid;
        std::shared_ptr<TriangleMesh> mesh;
        UvProjection projection;
    };
    std::vector<Target> targets;
    size_t tris = 0;
    for (SceneNode* n : nodes) {
        if (!n->mesh) continue;
        UvProjection p = projection;
        if (p.active()) p.scale = worldScaleOf(*n);
        targets.push_back({n->uid, n->sourceMesh(), p});
        if (p.active()) tris += targets.back().mesh->numTriangles();
    }
    if (targets.empty()) return;
    auto commit = [this](const std::vector<Target>& ts) {
        for (const Target& t : ts)
            if (SceneNode* n = m_s.graph.findByUid(t.uid)) n->setUvProjection(t.projection);
        markDocumentChanged(true);
    };
    if (tris <= kAsyncTriangles) {
        commit(targets);
        return;
    }
    // Büyük parça: sonuç önce arka planda üretilir, UI thread'indeki uygulama onu önbellekten alır.
    runAsync("UV üretiliyor", [targets, commit]() -> std::function<void()> {
        std::vector<std::shared_ptr<TriangleMesh>> keep;
        for (const Target& t : targets) keep.push_back(projectUvsShared(t.mesh, t.projection));
        return [targets, keep, commit] { commit(targets); };
    });
}

size_t Application::ensureUvsFor(const Material* mat) {
    const auto* d = dynamic_cast<const DisneyMaterial*>(mat);
    if (!d || d->textureMapping() == DisneyMaterial::TextureMapping::Box) return 0;
    std::vector<SceneNode*> users, bad;
    collectTextured(*m_s.graph.root(), mat, users);
    for (SceneNode* n : users)
        if (!usableUvs(n->mesh)) bad.push_back(n);
    if (bad.empty()) return 0;
    UvProjection p;
    p.mode = UvProjection::Mode::Box;
    applyUvProjection(bad, p);
    return bad.size();
}

// Özellikler → Malzeme → Yerleşim ve UV penceresinin sağ sütunu.
void Application::drawTexturePlacement(const std::vector<SceneNode*>& parts, const std::shared_ptr<DisneyMaterial>& d) {
    const ui::Palette& pal = ui::palette();
    const bool worldBox = d->textureMapping() == DisneyMaterial::TextureMapping::Box;
    const UvProjection current = parts.empty() ? UvProjection{} : parts.front()->uvProjection;
    ImGui::PushID("placement");

    // Sahne uzayındaki kutudan çıkılırken malzemeyi kullanan öteki parçalar da aynı yolu alır;
    // yoksa onların dokusu bir anda UV'ye (belki hiç yok) düşerdi.
    auto setSource = [&](int index) {
        pushUndo();
        if (index == 5) {
            editLive([&] { d->setTextureMapping(DisneyMaterial::TextureMapping::Box); });
            return;
        }
        std::vector<SceneNode*> targets = parts;
        if (worldBox) {
            targets.clear();
            collectTextured(*m_s.graph.root(), d.get(), targets);
            editLive([&] { d->setTextureMapping(DisneyMaterial::TextureMapping::UV); });
        }
        UvProjection p = current;
        p.mode = static_cast<UvProjection::Mode>(index);
        if (worldBox && index != 0) p.tile = 1.0f; // sahne kutusunda "1 birimde N tekrar": boy aynı kalsın
        applyUvProjection(targets, p);
    };

    if (!worldBox && !parts.empty() && !usableUvs(parts.front()->mesh)) {
        ImGui::PushStyleColor(ImGuiCol_Text, pal.warning);
        ImGui::TextWrapped(ICON_TRIANGLE_ALERT "  Bu parçanın UV'si yok ya da bozuk: doku tek renk görünür.");
        ImGui::PopStyleColor();
        if (ui::PrimaryButton(ICON_BOX "  Kutu UV üret", ImVec2(-1, 0))) setSource(1);
        ui::Tooltip("Parçaya altı yönden UV verir; doku nesneyle birlikte hareket eder");
        ImGui::Spacing();
    }

    if (ui::BeginProps("uvsrc", 0.34f)) {
        ui::Prop("Eşleme", "Dokunun parçaya nasıl sarılacağı");
        static const char* kNames[] = {ICON_VECTOR_SQUARE "  Modelin UV'si", ICON_BOX "  Kutu", ICON_SQUARE "  Düzlem",
                                       ICON_CYLINDER "  Silindir", ICON_CIRCLE "  Küre", ICON_GLOBE "  Kutu (sahneye sabit)"};
        static const char* kHints[] = {"Dosyadan gelen UV açılımı",
                                       "Altı yönden izdüşüm: kutu biçimli parçalar, CAD modelleri",
                                       "Tek yönden izdüşüm: ön yüz, tabela, zemin",
                                       "Çevresine sarar: şişe, kutu içecek, boru",
                                       "Enlem–boylam: top, küre",
                                       "Sahne koordinatlarıyla: yan yana parçalarda desen kesintisiz sürer ama nesne taşınınca "
                                       "doku kayar"};
        int src = worldBox ? 5 : static_cast<int>(current.mode);
        ImGui::BeginDisabled(parts.empty());
        if (ImGui::BeginCombo("##src", kNames[src])) {
            for (int i = 0; i < 6; ++i) {
                if (ImGui::Selectable(kNames[i], i == src) && i != src) setSource(i);
                ui::Tooltip(kHints[i]);
            }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ui::Tooltip(kHints[src]);
        if (!worldBox && current.active()) {
            if (current.mode != UvProjection::Mode::Box) {
                ui::Prop("Eksen", "Düzlemde bakış yönü, silindir ve kürede dönme ekseni (nesnenin kendi eksenleri)");
                int axis = current.axis;
                static const char* kAxes[] = {"X", "Y", "Z"};
                if (ui::Segmented("axis", &axis, kAxes, 3)) {
                    pushUndo();
                    UvProjection p = current;
                    p.axis = axis;
                    applyUvProjection(parts, p);
                }
            }
            ui::Prop("Karo boyu", "Sığdır: bir karo parçayı kaplar. Gerçek ölçü: bir karonun sahnedeki boyu (metre); farklı "
                                  "boydaki parçalarda desen aynı büyüklükte kalır");
            int real = current.tile > 0.0f ? 1 : 0;
            static const char* kTile[] = {"Sığdır", "Gerçek ölçü"};
            if (ui::Segmented("tile", &real, kTile, 2)) {
                pushUndo();
                UvProjection p = current;
                const AABB b = SceneGraph::nodeWorldBounds(*parts.front());
                const Vec3f e = b.pMax - b.pMin;
                p.tile = real ? std::max({e.x, e.y, e.z, 1e-4f}) : 0.0f;
                applyUvProjection(parts, p);
            }
            if (current.tile > 0.0f) {
                ui::Prop("Boy", "Bir karonun sahnedeki boyu");
                // Sürüklerken yalnız kutudaki sayı değişir; büyük parçada UV bırakınca üretilir.
                static float edited = 0.0f;
                static bool editing = false;
                float v = editing ? edited : current.tile;
                if (ui::SliderF("##tilesize", &v, 0.001f, 10.0f, "%.3f", ImGuiSliderFlags_Logarithmic)) {
                    size_t tris = 0;
                    for (const SceneNode* n : parts) tris += n->sourceMesh()->numTriangles();
                    edited = v;
                    editing = true;
                    if (tris <= 20000) {
                        coalescedUndo(ImGui::GetID("tilesize"));
                        UvProjection p = current;
                        p.tile = v;
                        applyUvProjection(parts, p);
                    }
                }
                if (editing && !ImGui::IsItemActive()) {
                    editing = false;
                    if (edited > 0.0f && edited != current.tile) {
                        coalescedUndo(ImGui::GetID("tilesize"));
                        UvProjection p = current;
                        p.tile = edited;
                        applyUvProjection(parts, p);
                    }
                }
            }
        }

        // ── Dokunun yeri ──
        const TexturePlacement place = d->texturePlacement();
        const float gap = ImGui::GetStyle().ItemInnerSpacing.x;
        const auto edit = [&](const char* key, const std::function<void(DisneyMaterial&)>& fn) {
            coalescedUndo(ImGui::GetID(key));
            editLive([&] { fn(*d); });
            if (d->displacementImage()) markDocumentChanged(true); // yer değiştirme geometriyi de değiştirir
        };
        ui::Prop("Tekrar", worldBox ? "Sahnede 1 birimde kaç tekrar" : "Doku kaç kez tekrarlansın");
        {
            const float link = ImGui::GetFrameHeight();
            const float w = ImGui::GetContentRegionAvail().x - link - gap;
            float s = d->textureScale(), sv = s * place.stretch;
            const bool split = m_uvEditor.splitRepeat || place.stretch != 1.0f;
            ImGui::SetNextItemWidth(split ? (w - gap) * 0.5f : w);
            if (ui::SliderF("##ts", &s, 0.01f, 100.0f, split ? "U %.2f" : "%.2f", ImGuiSliderFlags_Logarithmic))
                edit("ts", [&](DisneyMaterial& m) {
                    TexturePlacement p = place;
                    if (split) p.stretch = sv / std::max(s, 1e-4f);
                    m.setTextureScale(s);
                    m.setTexturePlacement(p);
                });
            if (split) {
                ImGui::SameLine(0, gap);
                ImGui::SetNextItemWidth((w - gap) * 0.5f);
                if (ui::SliderF("##tsv", &sv, 0.01f, 100.0f, "V %.2f", ImGuiSliderFlags_Logarithmic))
                    edit("tsv", [&](DisneyMaterial& m) {
                        TexturePlacement p = place;
                        p.stretch = sv / std::max(m.textureScale(), 1e-4f);
                        m.setTexturePlacement(p);
                    });
            }
            ImGui::SameLine(0, gap);
            if (ui::IconButton(ICON_RATIO, split ? "U ve V birlikte (oran 1'e döner)" : "U ve V'yi ayrı ayarla", split, link)) {
                m_uvEditor.splitRepeat = !split;
                if (split && place.stretch != 1.0f)
                    edit("tslink", [&](DisneyMaterial& m) {
                        TexturePlacement p = place;
                        p.stretch = 1.0f;
                        m.setTexturePlacement(p);
                    });
            }
        }
        ui::Prop("Kaydır", "Görüntüyü yüzeyde kaydırır: U sağa, V aşağı");
        {
            const float w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
            Vec2f o = place.offset;
            ImGui::SetNextItemWidth(w);
            bool ch = ui::SliderF("##ou", &o.x, -1.0f, 1.0f, "U %.3f");
            ImGui::SameLine(0, gap);
            ImGui::SetNextItemWidth(w);
            ch |= ui::SliderF("##ov", &o.y, -1.0f, 1.0f, "V %.3f");
            if (ch)
                edit("off", [&](DisneyMaterial& m) {
                    TexturePlacement p = place;
                    p.offset = o;
                    m.setTexturePlacement(p);
                });
        }
        ui::Prop("Döndür", "Saat yönünün tersine derece");
        {
            const float b = ImGui::CalcTextSize("90°").x + 16.0f;
            float r = place.rotation;
            const auto turn = [&](float deg) {
                edit("rot", [&](DisneyMaterial& m) {
                    TexturePlacement p = place;
                    p.rotation = deg;
                    m.setTexturePlacement(p);
                });
            };
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - b - gap);
            if (ui::SliderF("##rot", &r, -180.0f, 180.0f, "%.1f°")) turn(r);
            ImGui::SameLine(0, gap);
            if (ui::GhostButton("90°", ImVec2(b, 0))) turn(wrapDegrees(place.rotation + 90.0f));
        }
        ui::EndProps();
    }
    ImGui::Spacing();
    {
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float w = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
        if (!m_s.showUvEditor) {
            if (ui::GhostButton(ICON_VECTOR_SQUARE "  UV penceresi", ImVec2(w, 0))) m_s.showUvEditor = true;
            ui::Tooltip("UV açılımını ve üstündeki dokuyu gösterir; dokuyu fareyle taşı, döndür, boyutlandır (U)");
            ImGui::SameLine();
        }
        if (ui::GhostButton(m_s.textureTool ? ICON_CHECK "  Sürükleme açık" : ICON_HAND "  Modelde sürükle",
                            ImVec2(m_s.showUvEditor ? w : -1.0f, 0)))
            m_s.textureTool = !m_s.textureTool;
        ui::Tooltip("Dokuyu viewport'ta parçanın üstünde tutup kaydırın (D). Ctrl + tekerlek boyutlandırır, Shift + tekerlek döndürür");
        if (m_s.showUvEditor) ImGui::SameLine();
        const bool changed = !d->texturePlacement().isIdentity() || d->textureScale() != 1.0f;
        ImGui::BeginDisabled(!changed);
        if (ui::GhostButton(ICON_UNDO_2 "  Yerleşimi sıfırla", ImVec2(-1.0f, 0))) {
            pushUndo();
            editLive([&] {
                d->setTextureScale(1.0f);
                d->setTexturePlacement(TexturePlacement{});
            });
            if (d->displacementImage()) markDocumentChanged(true);
        }
        ImGui::EndDisabled();
    }
    ImGui::PopID();
}

// ── Viewport'ta dokuyu sürükleme ─────────────────────────────────────────

bool Application::pickTexturePoint(float u, float v, TexturePoint& out) {
    if (!m_s.compiled) return false;
    const float aspect = m_s.viewportPxH > 0 ? static_cast<float>(m_s.viewportPxW) / m_s.viewportPxH : 1.0f;
    CameraParams cp = cameraParams();
    cp.apertureRadius = 0.0f;
    Ray ray = makeCamera(cp, aspect)->generateRay(u, 1.0f - v, Vec2f(0.5f, 0.5f));
    SurfaceInteraction si;
    if (!m_s.compiled->intersect(ray, si)) return false;
    out.uid = m_s.compiled->nodeUidOf(si);
    SceneNode* n = m_s.graph.findByUid(out.uid);
    const auto* d = n ? dynamic_cast<const DisneyMaterial*>(n->material.get()) : nullptr;
    if (!d) return false;
    out.point = si.point;
    out.density = si.uvDensity;
    out.uv = si.uv;
    out.axis = -1;
    if (d->textureMapping() == DisneyMaterial::TextureMapping::Box) {
        const Vec3f g = si.ng.lengthSquared() > 0.0f ? si.ng : si.normal;
        const float ax = std::abs(g.x), ay = std::abs(g.y), az = std::abs(g.z);
        out.axis = (ax >= ay && ax >= az) ? 0 : (ay >= az ? 1 : 2);
        out.uv = boxMapCoord(si.point, g);
        out.density = 1.0f;
    }
    return true;
}

bool Application::handleTextureDrag(const ImVec2& origin, const ImVec2& size, bool hovered, bool gizmoBusy) {
    ImGuiIO& io = ImGui::GetIO();
    auto finish = [&] {
        if (!m_textureDrag.active) return;
        const auto* d = dynamic_cast<const DisneyMaterial*>(m_textureDrag.material.get());
        if (m_textureDrag.undoPushed && d && d->displacementImage()) markDocumentChanged();
        m_textureDrag = TextureDrag{};
    };
    const bool toolOn = m_s.textureTool && !m_s.pickFocus && !m_s.pickHighlight && !m_s.pickPivot && m_s.placingLabel < 0;
    const auto at = [&] { return ImVec2((io.MousePos.x - origin.x) / size.x, (io.MousePos.y - origin.y) / size.y); };

    // UV penceresi açıkken imlecin altındaki noktanın açılımdaki yeri orada işaretlenir.
    m_uvEditor.cursorValid = false;
    if (hovered && (m_s.showUvEditor || toolOn) && !ImGui::IsMouseDown(ImGuiMouseButton_Right) &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        TexturePoint p;
        if (pickTexturePoint(at().x, at().y, p)) {
            m_uvEditor.cursorValid = p.axis < 0 && isNodeSelected(p.uid);
            m_uvEditor.cursor = p.uv;
            if (toolOn && !gizmoBusy) {
                SceneNode* n = m_s.graph.findByUid(p.uid);
                auto d = std::dynamic_pointer_cast<DisneyMaterial>(n->material);
                if (!m_textureDrag.active && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    bool inSelection = false;
                    for (const SceneNode* a = n; a; a = a->parent) inSelection = inSelection || isNodeSelected(a->uid);
                    if (!inSelection) selectNode(p.uid);
                    m_textureDrag = TextureDrag{};
                    m_textureDrag.active = true;
                    m_textureDrag.last = p;
                    m_textureDrag.material = d;
                } else if (io.MouseWheel != 0.0f && (io.KeyCtrl || io.KeyShift)) {
                    // İmlecin altındaki doku noktası yerinde kalır; doku onun çevresinde büyür ya da döner.
                    const Vec2f tex = d->textureTransform().apply(p.uv);
                    TexturePlacement place = d->texturePlacement();
                    float repeat = d->textureScale();
                    if (io.KeyCtrl) repeat = std::clamp(repeat * std::exp(-io.MouseWheel * 0.08f), 0.01f, 100.0f);
                    else place.rotation = wrapDegrees(place.rotation + io.MouseWheel * 5.0f);
                    place.offset = textureOffsetFor(place, repeat, p.axis < 0, p.uv, tex);
                    coalescedUndo(ImGui::GetID("texwheel"));
                    editLive([&] {
                        d->setTextureScale(repeat);
                        d->setTexturePlacement(place);
                    });
                    if (d->displacementImage()) markDocumentChanged(true);
                    return true;
                }
            }
        }
    }
    if (!m_textureDrag.active) return false;
    if (!toolOn || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        finish();
        return false;
    }
    TexturePoint p;
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f) && pickTexturePoint(at().x, at().y, p)) {
        const TexturePoint& q = m_textureDrag.last;
        const Vec2f duv = p.uv - q.uv;
        // Açılım dikişini aşınca UV sıçrar: o adım atlanır, sürükleme yeni yüzden sürer.
        const float expected = std::max(p.density, q.density) * (p.point - q.point).length();
        const bool continuous = p.uid == q.uid && p.axis == q.axis &&
                                std::sqrt(duv.x * duv.x + duv.y * duv.y) <= 4.0f * expected + 1e-4f;
        auto d = std::dynamic_pointer_cast<DisneyMaterial>(m_textureDrag.material);
        if (continuous && d && (duv.x != 0.0f || duv.y != 0.0f)) {
            if (!m_textureDrag.undoPushed) {
                pushUndo();
                m_textureDrag.undoPushed = true;
            }
            TexturePlacement place = d->texturePlacement();
            place.offset = place.offset + duv;
            editLive([&] { d->setTexturePlacement(place); });
        }
        m_textureDrag.last = p;
    }
    return true;
}

// ── UV penceresi ─────────────────────────────────────────────────────────

void Application::drawUvEditor() {
    if (!m_s.showUvEditor || !m_uvDocked) return; // ilk açılışta önce yeri hazırlanır (drawDockspace)
    const ui::Palette& pal = ui::palette();
    UvEditorState& ed = m_uvEditor;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(860.0f, vp->WorkSize.x * 0.7f), std::min(560.0f, vp->WorkSize.y * 0.7f)),
                             ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.55f),
                            ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
    if (!ImGui::Begin(ICON_VECTOR_SQUARE "  UV ve doku###uv", &m_s.showUvEditor, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    std::vector<SceneNode*> parts;
    const std::shared_ptr<DisneyMaterial> d = selectedTexturedParts(parts);
    if (!d || parts.empty()) {
        ui::Hint(m_s.selKind == SelectionKind::Node
                     ? "Seçimde dokulanabilen bir parça yok. Cam malzemesinin dokusu olmaz; bir yüzey malzemesi seçin."
                     : "Bir parça seçin: UV açılımı ve üstündeki doku burada görünür.");
        ImGui::End();
        return;
    }
    const bool worldBox = d->textureMapping() == DisneyMaterial::TextureMapping::Box;

    // Açılımın çizgileri arka planda çıkarılır (milyonluk modelde pencere takılmasın).
    {
        std::vector<std::shared_ptr<TriangleMesh>> meshes;
        std::unordered_set<const TriangleMesh*> seen;
        std::vector<const TriangleMesh*> key;
        for (const SceneNode* n : parts)
            if (meshes.size() < 256 && seen.insert(n->mesh.get()).second) {
                meshes.push_back(n->mesh);
                key.push_back(n->mesh.get());
            }
        if (key != ed.key && !ed.job.valid()) {
            ed.key = key;
            ed.held = meshes; // adresler yeniden kullanılmasın
            ed.job = std::async(std::launch::async, [meshes] { return buildLayout(meshes); });
        }
        if (ed.job.valid() && ed.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) ed.layout = ed.job.get();
    }

    const float sideW = std::clamp(ImGui::GetContentRegionAvail().x * 0.36f, 250.0f, 340.0f);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 canvas(std::max(120.0f, avail.x - sideW - 12.0f), std::max(120.0f, avail.y));
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + canvas.x, p0.y + canvas.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::InvisibleButton("##uvcanvas", canvas,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    ImGuiIO& io = ImGui::GetIO();
    const float base = std::min(canvas.x, canvas.y) * 0.72f;
    const auto toScreen = [&](const Vec2f& uv) {
        return ImVec2(p0.x + canvas.x * 0.5f + (uv.x - ed.center.x) * base * ed.zoom,
                      p0.y + canvas.y * 0.5f + (uv.y - ed.center.y) * base * ed.zoom);
    };
    const auto toUv = [&](const ImVec2& s) {
        return Vec2f(ed.center.x + (s.x - p0.x - canvas.x * 0.5f) / (base * ed.zoom),
                     ed.center.y + (s.y - p0.y - canvas.y * 0.5f) / (base * ed.zoom));
    };
    const auto fit = [&] {
        Vec2f lo(0.0f, 0.0f), hi(1.0f, 1.0f);
        if (const UvStats& s = ed.layout.stats; !worldBox && s.present && s.min.x <= s.max.x) {
            lo = Vec2f(std::min(lo.x, s.min.x), std::min(lo.y, s.min.y));
            hi = Vec2f(std::max(hi.x, s.max.x), std::max(hi.y, s.max.y));
        }
        ed.center = (lo + hi) * 0.5f;
        ed.zoom = std::clamp(1.0f / std::max({hi.x - lo.x, hi.y - lo.y, 1e-3f}), 1e-3f, 1e3f);
    };

    dl->PushClipRect(p0, p1, true);
    dl->AddRectFilled(p0, p1, ui::col(pal.bg0));

    // Doku: tuvalin köşeleri doku koordinatına çevrilir, tekrar GL sarmasıyla gelir. Dönüşüm
    // doğrusal olduğu için tek dörtgen tam sonuç verir.
    struct MapChoice {
        const char* name;
        std::shared_ptr<const Image> image;
        bool srgb;
    };
    static const std::shared_ptr<const Image> checker = makeUvChecker();
    const MapChoice maps[] = {{"Taban rengi", d->albedoImage(), true},   {"Normal", d->normalImage(), false},
                              {"Pürüzlülük", d->roughnessImage(), false}, {"Metalik", d->metalnessImage(), false},
                              {"Opaklık", d->opacityImage(), false},      {"Işıma", d->emissionImage(), true},
                              {"Kontrol deseni", checker, true}};
    constexpr int kMaps = static_cast<int>(std::size(maps));
    int shown = std::clamp(ed.map, 0, kMaps - 1);
    if (!maps[shown].image) {
        shown = kMaps - 1;
        for (int i = 0; i < kMaps - 1; ++i)
            if (maps[i].image) {
                shown = i;
                break;
            }
    }
    const TextureMatrix tm = d->textureTransform();
    const Image::UdimGrid* udim = maps[shown].image ? maps[shown].image->udim() : nullptr;
    if (const unsigned int tex = m_raster.previewTexture(maps[shown].image, maps[shown].srgb); tex && udim) {
        // Doku bütün karoların özetidir: u ∈ [0, sütun], v ∈ [1 − satır, 1].
        const float cols = static_cast<float>(udim->cols), top = 1.0f - static_cast<float>(udim->rows);
        const Vec2f c[4] = {{0.0f, top}, {cols, top}, {cols, 1.0f}, {0.0f, 1.0f}};
        ImVec2 s[4];
        for (int i = 0; i < 4; ++i) s[i] = toScreen(tm.applyInverse(c[i]));
        dl->AddImageQuad(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), s[0], s[1], s[2], s[3], ImVec2(0, 0), ImVec2(1, 0), ImVec2(1, 1), ImVec2(0, 1),
                         IM_COL32(255, 255, 255, 210));
        for (int r = 0; r < udim->rows; ++r)
            for (int col = 0; col < udim->cols; ++col) {
                const bool have = udim->tiles[static_cast<size_t>(r) * static_cast<size_t>(udim->cols) + static_cast<size_t>(col)] != nullptr;
                const ImVec2 at = toScreen(tm.applyInverse(Vec2f(static_cast<float>(col), static_cast<float>(-r))));
                const std::string label = std::to_string(1001 + col + 10 * r) + (have ? "" : " yok");
                const ImVec2 size = ImGui::CalcTextSize(label.c_str());
                dl->AddRectFilled(ImVec2(at.x + 4.0f, at.y + 4.0f), ImVec2(at.x + size.x + 14.0f, at.y + size.y + 8.0f), IM_COL32(0, 0, 0, 150), 4.0f);
                dl->AddText(ImVec2(at.x + 9.0f, at.y + 6.0f), have ? IM_COL32_WHITE : ui::col(pal.textFaint), label.c_str());
            }
    } else if (tex) {
        const ImVec2 c[4] = {p0, ImVec2(p1.x, p0.y), p1, ImVec2(p0.x, p1.y)};
        ImVec2 t[4];
        for (int i = 0; i < 4; ++i) {
            const Vec2f q = tm.apply(toUv(c[i]));
            t[i] = ImVec2(q.x, q.y);
        }
        dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerFromTex, nullptr); // dokunun kendi tekrarı (GL_REPEAT)
        dl->AddImageQuad(static_cast<ImTextureID>(static_cast<intptr_t>(tex)), c[0], c[1], c[2], c[3], t[0], t[1], t[2], t[3],
                         IM_COL32(255, 255, 255, 210));
        dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    }

    // Izgara: karo sınırları; yakınlaşınca onda birler.
    {
        const Vec2f lo = toUv(p0), hi = toUv(p1);
        const float unitPx = base * ed.zoom;
        for (const float step : {0.1f, 1.0f}) {
            if (step * unitPx < 28.0f) continue;
            const ImU32 c = step < 1.0f ? IM_COL32(255, 255, 255, 18) : IM_COL32(255, 255, 255, 60);
            for (float x = std::ceil(lo.x / step) * step; x <= hi.x; x += step) dl->AddLine(ImVec2(toScreen({x, 0}).x, p0.y), ImVec2(toScreen({x, 0}).x, p1.y), c);
            for (float y = std::ceil(lo.y / step) * step; y <= hi.y; y += step) dl->AddLine(ImVec2(p0.x, toScreen({0, y}).y), ImVec2(p1.x, toScreen({0, y}).y), c);
        }
        if (!worldBox) dl->AddRect(toScreen({0, 0}), toScreen({1, 1}), IM_COL32(255, 255, 255, 130), 0.0f, 0, 1.5f);
    }

    // Açılım: açık ve koyu dokuda da okunsun diye koyu gölge + parlak çizgi.
    if (!worldBox && ed.showWire) {
        const auto& L = ed.layout.lines;
        const bool dense = L.size() / 2 > 6000;
        for (int pass = dense ? 1 : 0; pass < 2; ++pass)
            for (size_t i = 0; i + 1 < L.size(); i += 2) {
                const ImVec2 a = toScreen(L[i]), b = toScreen(L[i + 1]);
                if (std::max(a.x, b.x) < p0.x || std::min(a.x, b.x) > p1.x || std::max(a.y, b.y) < p0.y || std::min(a.y, b.y) > p1.y) continue;
                if (pass == 0) dl->AddLine(a, b, IM_COL32(0, 0, 0, 110), 3.0f);
                else dl->AddLine(a, b, dense ? ui::col(pal.accent, 0.55f) : ui::col(pal.accent, 0.95f), 1.2f);
            }
    }

    // ── Doku tutamacı ── Tek karo çok küçükse birkaç karoluk bir blok gösterilir: tutulacak yer kalsın.
    const TexturePlacement place = d->texturePlacement();
    const float repeat = d->textureScale();
    const float tilePx = base * ed.zoom / std::max(tm.meanScale(), 1e-6f);
    const float block = std::max(1.0f, std::ceil(110.0f / std::max(tilePx, 1e-3f)));
    const Vec2f texCenter = [&] {
        const Vec2f t = tm.apply(ed.drag ? ed.anchorUv : ed.center);
        return Vec2f(std::floor(t.x / block) * block + block * 0.5f, std::floor(t.y / block) * block + block * 0.5f);
    }();
    const Vec2f frameCenter = ed.drag ? ed.anchorTex : texCenter;
    const float half = block * 0.5f;
    const auto texToScreen = [&](float dx, float dy) { return toScreen(tm.applyInverse(Vec2f(frameCenter.x + dx, frameCenter.y + dy))); };
    const ImVec2 q[4] = {texToScreen(-half, -half), texToScreen(half, -half), texToScreen(half, half), texToScreen(-half, half)};
    const ImVec2 mid = texToScreen(0, 0);
    const ImVec2 top((q[0].x + q[1].x) * 0.5f, (q[0].y + q[1].y) * 0.5f);
    ImVec2 out(top.x - mid.x, top.y - mid.y);
    const float outLen = std::max(1.0f, std::hypot(out.x, out.y));
    const ImVec2 knob(top.x + out.x / outLen * 26.0f, top.y + out.y / outLen * 26.0f);
    const auto near = [&](const ImVec2& a, float r) { return std::hypot(io.MousePos.x - a.x, io.MousePos.y - a.y) <= r; };
    m_uvWidgets = {{"mid", ImVec4(mid.x, mid.y, mid.x, mid.y)}, {"corner", ImVec4(q[2].x, q[2].y, q[2].x, q[2].y)}, {"knob", ImVec4(knob.x, knob.y, knob.x, knob.y)}};
    int hot = 0; // 1 taşı, 2 döndür, 3 boyutlandır
    if (hovered || ed.drag) {
        hot = near(knob, 10.0f) ? 2 : 1;
        for (const ImVec2& c : q)
            if (near(c, 9.0f)) hot = 3;
        if (ed.drag) hot = ed.drag;
        const ImU32 fc = IM_COL32(255, 255, 255, 230), sh = IM_COL32(0, 0, 0, 140);
        dl->AddQuad(q[0], q[1], q[2], q[3], sh, 4.0f);
        dl->AddQuad(q[0], q[1], q[2], q[3], fc, 1.8f);
        dl->AddLine(top, knob, sh, 3.5f);
        dl->AddLine(top, knob, fc, 1.6f);
        dl->AddCircleFilled(knob, 7.5f, sh);
        dl->AddCircleFilled(knob, 6.0f, hot == 2 ? ui::col(pal.accent) : fc);
        for (const ImVec2& c : q) {
            dl->AddRectFilled(ImVec2(c.x - 6, c.y - 6), ImVec2(c.x + 6, c.y + 6), sh, 2.0f);
            dl->AddRectFilled(ImVec2(c.x - 4.5f, c.y - 4.5f), ImVec2(c.x + 4.5f, c.y + 4.5f), hot == 3 ? ui::col(pal.accent) : fc, 1.5f);
        }
        if (hot == 1) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
        else if (hot == 3) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNWSE);
        else if (hot == 2) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (ed.cursorValid) { // viewport'ta imlecin altındaki nokta
        const ImVec2 c = toScreen(ed.cursor);
        dl->AddCircle(c, 7.0f, IM_COL32(0, 0, 0, 200), 0, 3.0f);
        dl->AddCircle(c, 7.0f, ui::col(pal.accent), 0, 1.8f);
        dl->AddCircleFilled(c, 2.0f, ui::col(pal.accent));
    }

    // ── Etkileşim ──
    const Vec2f mouseUv = toUv(io.MousePos);
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        ed.drag = hot;
        ed.undoPushed = false;
        // Taşırken tutulan doku noktası, ötekilerde karonun ortası sabit kalır.
        ed.anchorUv = tm.applyInverse(texCenter);
        ed.anchorTex = texCenter;
        ed.grabUv = mouseUv;
        ed.startPlacement = place;
        ed.startRepeat = repeat;
    }
    if (ed.drag && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        TexturePlacement np = ed.startPlacement;
        float nr = ed.startRepeat;
        const Vec2f a = ed.grabUv - ed.anchorUv, b = mouseUv - ed.anchorUv;
        if (ed.drag == 1) {
            Vec2f move = mouseUv - ed.grabUv;
            if (io.KeyShift) (std::abs(move.x) > std::abs(move.y) ? move.y : move.x) = 0.0f; // tek eksen
            np.offset = np.offset + move;
        } else if (ed.drag == 2) {
            const float turn = (std::atan2(-b.y, b.x) - std::atan2(-a.y, a.x)) / DEG_TO_RAD;
            np.rotation = wrapDegrees(np.rotation + turn);
            if (io.KeyCtrl || io.KeyShift) np.rotation = std::round(np.rotation / 15.0f) * 15.0f;
            np.offset = textureOffsetFor(np, nr, !worldBox, ed.anchorUv, ed.anchorTex);
        } else {
            const float la = std::hypot(a.x, a.y), lb = std::hypot(b.x, b.y);
            if (la > 1e-6f && lb > 1e-6f) nr = std::clamp(nr * la / lb, 0.01f, 100.0f);
            np.offset = textureOffsetFor(np, nr, !worldBox, ed.anchorUv, ed.anchorTex);
        }
        if (!(np == place) || nr != repeat) {
            if (!ed.undoPushed) {
                pushUndo();
                ed.undoPushed = true;
            }
            editLive([&] {
                d->setTextureScale(nr);
                d->setTexturePlacement(np);
            });
        }
        // Taşırken çerçeve imleçle gider: aynı doku karosu gösterilir.
        if (ed.drag == 1) ed.anchorUv = d->textureTransform().applyInverse(ed.anchorTex);
    } else if (ed.drag) {
        if (ed.undoPushed && d->displacementImage()) markDocumentChanged(true);
        ed.drag = 0;
    }
    if (active && (ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f) || ImGui::IsMouseDragging(ImGuiMouseButton_Right, 0.0f))) {
        ed.center.x -= io.MouseDelta.x / (base * ed.zoom);
        ed.center.y -= io.MouseDelta.y / (base * ed.zoom);
    }
    if (hovered && io.MouseWheel != 0.0f) {
        // İmlecin altındaki nokta yerinde kalır.
        ed.zoom = std::clamp(ed.zoom * std::exp(io.MouseWheel * 0.15f), 1e-3f, 1e3f);
        const Vec2f now = toUv(io.MousePos);
        ed.center = ed.center + (mouseUv - now);
    }
    if (ed.fitPending && !ed.job.valid()) {
        fit();
        ed.fitPending = false;
    }

    // Tuvalin köşesindeki bilgi satırı ve durum iletileri.
    {
        char info[192];
        const UvStats& s = ed.layout.stats;
        if (ed.job.valid()) std::snprintf(info, sizeof(info), "Açılım okunuyor…");
        else if (worldBox) std::snprintf(info, sizeof(info), "Sahneye sabit kutu eşleme: açılım kullanılmaz");
        else
            std::snprintf(info, sizeof(info), "%s üçgen   %zu ada%s   U %.2f–%.2f   V %.2f–%.2f%s", ui::formatCount(s.triangles).c_str(),
                          s.islands, ed.layout.boundaryOnly ? " (yalnız kenarlar)" : "", s.min.x, s.max.x, s.min.y, s.max.y,
                          s.degenerate ? ("   " + std::to_string(s.degenerate) + " üçgende UV yok").c_str() : "");
        const float h = ImGui::GetTextLineHeight();
        dl->AddRectFilled(ImVec2(p0.x, p1.y - h - 10.0f), p1, IM_COL32(0, 0, 0, 130));
        dl->AddText(ImVec2(p0.x + 8.0f, p1.y - h - 5.0f), ui::col(!worldBox && !s.usable() && !ed.job.valid() ? pal.warning : pal.text), info);
        if (hovered) {
            char pos[64];
            std::snprintf(pos, sizeof(pos), "%.3f, %.3f", mouseUv.x, mouseUv.y);
            const float w = ImGui::CalcTextSize(pos).x;
            dl->AddText(ImVec2(p1.x - w - 8.0f, p1.y - h - 5.0f), ui::col(pal.textDim), pos);
        }
    }
    dl->PopClipRect();
    dl->AddRect(p0, p1, ui::col(pal.border));

    // ── Sağ sütun ──
    ImGui::SetCursorScreenPos(ImVec2(p1.x + 12.0f, p0.y));
    ImGui::BeginChild("##uvside", ImVec2(0, canvas.y));
    ImGui::PushFont(ui::fonts().semibold, 0.0f);
    // Kullanıcının seçtiği nesnenin adı (içindeki mesh'inki değil).
    {
        const SceneNode* chosen = m_s.selNodes.size() == 1 ? selectedNode() : nullptr;
        std::string title = chosen ? chosen->name : std::to_string(parts.size()) + " parça";
        if (chosen && parts.size() > 1) title += "  (" + std::to_string(parts.size()) + " parça)";
        ImGui::TextUnformatted(title.c_str());
    }
    ImGui::PopFont();
    if (ui::BeginProps("uvview", 0.34f)) {
        ui::Prop("Göster", "Arkada görünen harita. Yerleşim bütün haritalara birlikte uygulanır");
        if (ImGui::BeginCombo("##map", maps[shown].name)) {
            for (int i = 0; i < kMaps; ++i)
                if (maps[i].image && ImGui::Selectable(maps[i].name, i == shown)) ed.map = i;
            ImGui::EndCombo();
        }
        ui::Prop("Açılım");
        ui::Toggle("wire", &ed.showWire);
        ImGui::SameLine();
        if (ui::GhostButton(ICON_MAXIMIZE "  Sığdır")) fit();
        ui::EndProps();
    }
    if (m_rasterOk) {
        const bool on = m_s.viewMode == ViewMode::Uv;
        if (ui::GhostButton(on ? ICON_CHECK "  Modelde kontrol deseni açık" : ICON_GRID_3X3 "  Modelde kontrol desenini göster", ImVec2(-1, 0)))
            setViewMode(on ? ViewMode::Render : ViewMode::Uv);
        ui::Tooltip("Kareler eşit ve kare ise doku gerilmez; harfler düz okunuyorsa aynalanmaz");
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    drawTexturePlacement(parts, d);
    ImGui::Spacing();
    ui::Hint("Sürükle: dokuyu taşı. Köşe: boyutlandır. Yuvarlak: döndür (Shift ile 15°). Tekerlek: yakınlaş, sağ tuş: kaydır.");
    ImGui::EndChild();
    ImGui::End();
}

} // namespace photon
