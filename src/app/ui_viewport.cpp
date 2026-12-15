// ui_viewport.cpp — Ortadaki render görünümü.
//
// İçerik: path-traced görüntü (şeffaf modda dama deseni üstünde), fare ile
// kamera kontrolü (orbit/pan/zoom), tıklayarak seçme, çift tıkla pivot,
// seçili parçanın 3B sınır kutusu, ImGuizmo ile taşı/döndür/ölçekle, sağ altta
// yön küpü, üstte araç çubuğu ve bilgi rozeti (HUD), boş sahnede karşılama
// kartı, kütüphaneden sürükle-bırak hedefi.
#include "app/application.h"
#include "scene/explode.h"
#include "scene/placement.h"
#include "app/ui_common.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include "ui/drag_drop.h"
#include "engine/denoiser.h"
#include "core/math/constants.h"
#include "camera/orthographic_camera.h"
#include "materials/disney.h"
#include "core/image/imager.h"
#include "scene/realtime_scene.h"

#include <ImGuizmo.h>
#include <functional>
#include <unordered_set>
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace photon {

namespace {

// Mat4f satır-öncelikli (m(r,c)); OpenGL/ImGuizmo sütun-öncelikli dizi bekler.
void toColumnMajor(const Mat4f& m, float out[16]) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[c * 4 + r] = m(r, c);
}

Mat4f fromColumnMajor(const float in[16]) {
    Mat4f m = Mat4f::identity();
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) m(r, c) = in[c * 4 + r];
    return m;
}

struct ViewProj {
    Mat4f view;
    Mat4f proj;
};

ViewProj viewProj(const OrbitCamera& cam, float aspect) {
    ViewProj vp;
    vp.view = Mat4f::lookAt(cam.position(), cam.targetVec(), Vec3f(0, 1, 0));
    const float zNear = std::max(1e-3f, cam.radius * 0.01f);
    const float zFar = std::max(zNear * 10.0f, cam.radius * 100.0f);
    const float orthoH = 2.0f * std::tan(cam.fov * DEG_TO_RAD * 0.5f) * cam.radius;
    vp.proj = cam.orthographic ? Mat4f::ortho(orthoH, aspect, zNear, zFar)
                               : Mat4f::perspective(cam.fov * DEG_TO_RAD, aspect, zNear, zFar);
    if (!cam.orthographic) {
        // Lens kaydırma (ışın izleyiciyle aynı): kare yüksekliği cinsinden kayma NDC'de 2·shift'tir;
        // z ile çarpılan terim eksen dışı (off-axis) izdüşüm verir.
        vp.proj.data[0][2] = 2.0f * cam.shiftX / aspect;
        vp.proj.data[1][2] = 2.0f * cam.shiftY;
    }
    return vp;
}

// Dünya noktası → ekran pikseli. Kameranın arkasındaysa false.
bool project(const ViewProj& vp, const Vec3f& p, const ImVec2& origin, const ImVec2& size, ImVec2& out) {
    const Vec4f c = (vp.proj * vp.view) * Vec4f(p.x, p.y, p.z, 1.0f);
    if (c.w <= 1e-6f) return false;
    const float x = c.x / c.w, y = c.y / c.w;
    out = ImVec2(origin.x + (x * 0.5f + 0.5f) * size.x, origin.y + (1.0f - (y * 0.5f + 0.5f)) * size.y);
    return true;
}

} // namespace

void Application::drawViewport() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ui::palette().bg0);
    const bool open = ImGui::Begin("Görünüm###Viewport", nullptr, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    if (!open) {
        ImGui::End();
        return;
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size = ImGui::GetContentRegionAvail();
    m_vpOrigin = origin;
    m_vpSize = size;
    const int pw = std::max(1, static_cast<int>(size.x));
    const int ph = std::max(1, static_cast<int>(size.y));
    m_s.viewportPxW = pw;
    m_s.viewportPxH = ph;
    // Render çözünürlüğü = viewport piksel boyutu × ölçek; en-boy oranı hep aynı.
    m_s.viewport.setViewport(pw, ph, m_s.resolutionScale * ImGui::GetIO().DisplayFramebufferScale.x);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    // GPU dokusu alttan üste saklanır: uv (0,1)-(1,0) ile dikey çevrilir. İçeriği bu
    // karenin sonunda renderRasterView() doldurur; kimlik sabit olduğu için şimdiden konabilir.
    const ImTextureID rasterId = static_cast<ImTextureID>(static_cast<intptr_t>(m_rasterTex));
    const bool nowRaster = isRasterMode(m_s.viewMode);
    if (isRasterMode(m_prevViewMode) && !nowRaster && m_rasterTex) m_modeBlend = 1.0f;
    m_prevViewMode = m_s.viewMode;
    if (nowRaster) {
        m_modeBlend = 0.0f;
    } else if (m_modeBlend > 0.0f) {
        m_modeBlend = std::max(0.0f, m_modeBlend - ImGui::GetIO().DeltaTime * 4.0f);
    }

    if (nowRaster && m_rasterTex) {
        dl->AddImage(rasterId, origin, end, ImVec2(0, 1), ImVec2(1, 0));
    } else {
        if (m_viewHasAlpha && m_checkerTex) {
            dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(m_checkerTex)), origin, end, ImVec2(0, 0),
                         ImVec2(size.x / 16.0f, size.y / 16.0f));
        }
        const unsigned int viewTex = (m_useGpuViewTex && m_gpuViewTex) ? m_gpuViewTex : m_viewTex;
        if (viewTex) dl->AddImage(static_cast<ImTextureID>(static_cast<intptr_t>(viewTex)), origin, end);
        // Raster → ışın izleme geçişinde yumuşak erime (F8.6)
        if (m_modeBlend > 0.005f && m_rasterTex) {
            const uint8_t alpha = static_cast<uint8_t>(std::clamp(m_modeBlend * 255.0f, 0.0f, 255.0f));
            dl->AddImage(rasterId, origin, end, ImVec2(0, 1), ImVec2(1, 0), IM_COL32(255, 255, 255, alpha));
        }
        if (m_s.wireOverlay && m_rasterTex)
            dl->AddImage(rasterId, origin, end, ImVec2(0, 1), ImVec2(1, 0), IM_COL32(255, 255, 255, 150));
    }

    // Tüm alanı kaplayan görünmez düğme: fare etkileşimi ve sürükle-bırak hedefi.
    ImGui::SetCursorScreenPos(origin);
    ImGui::InvisibleButton("##viewport", ImVec2(static_cast<float>(pw), static_cast<float>(ph)),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImGuiIO& io = ImGui::GetIO();

    drawSelectionOutline(origin, size);
    if (m_s.explodeUi.showGuides) drawExplodeGuides(origin, size);
    const bool labelGizmoBusy = handleLabelGizmo(origin, size, hovered);
    drawGizmo(origin, size);
    const bool gizmoBusy = labelGizmoBusy || ImGuizmo::IsUsing() || ImGuizmo::IsOver();

    const bool surfaceDragging = handleSurfaceDrag(origin, size, hovered, gizmoBusy);

    // ── Kamera kontrolü ──
    if ((hovered || active) && !gizmoBusy && !surfaceDragging) {
        const bool lmb = ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f);
        const bool pan = ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 1.0f) ||
                         ImGui::IsMouseDragging(ImGuiMouseButton_Right, 1.0f) || (lmb && io.KeyShift);
        if (pan) m_s.camera.pan(io.MouseDelta.x, io.MouseDelta.y, static_cast<float>(ph));
        else if (lmb) m_s.camera.orbit(io.MouseDelta.x, io.MouseDelta.y);
        if (hovered && io.MouseWheel != 0.0f) {
            if (io.KeyCtrl) {
                // Ctrl + tekerlek: odak uzaklığı (zoom lens), kamera yerinde kalır.
                m_s.camera.focalLengthMm = std::clamp(m_s.camera.focalLengthMm * std::exp(io.MouseWheel * 0.08f), 10.0f, 600.0f);
                m_s.camera.fov = fovDegreesFromFocalMm(m_s.camera.focalLengthMm);
            } else {
                // İmlece doğru zoom: yarıçap s oranında küçülürken hedef de imlecin
                // altındaki P noktasına doğru aynı oranda kayar: t' = P + (t − P)·s.
                // Böylece P ekranda yaklaşık aynı yerde kalır (kamera P'ye doğru yürür).
                Vec3f hit;
                const float u = (io.MousePos.x - origin.x) / size.x;
                const float v = (io.MousePos.y - origin.y) / size.y;
                const float before = m_s.camera.radius;
                m_s.camera.zoom(io.MouseWheel);
                const float s = m_s.camera.radius / before;
                if (!m_s.camera.orthographic && pickAt(u, v, &hit)) {
                    for (int k = 0; k < 3; ++k) {
                        const float p = k == 0 ? hit.x : k == 1 ? hit.y : hit.z;
                        m_s.camera.target[k] = p + (m_s.camera.target[k] - p) * s;
                    }
                }
            }
        }
    }
    // Üzerine gelme vurgusu: imlecin altındaki parça (sürüklemiyorsak).
    m_s.hoverUid = 0;
    if (hovered && !gizmoBusy && !ImGui::IsAnyMouseDown()) {
        const uint64_t h = pickAt((io.MousePos.x - origin.x) / size.x, (io.MousePos.y - origin.y) / size.y);
        m_s.hoverUid = h == kGroundNodeUid ? 0 : h;
    }
    // Tıklama (sürüklemeden bırakma) → seçim; çift tık → pivot.
    if (hovered && !gizmoBusy) {
        const ImVec2 mp = io.MousePos;
        const float u = (mp.x - origin.x) / size.x;
        const float v = (mp.y - origin.y) / size.y;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            Vec3f hit;
            if (pickAt(u, v, &hit)) {
                // Kamerayı oynatmadan pivotu taşı: hedef değişir, yarıçap korunur.
                const Vec3f eye = m_s.camera.position();
                m_s.camera.target[0] = hit.x;
                m_s.camera.target[1] = hit.y;
                m_s.camera.target[2] = hit.z;
                const Vec3f d = eye - hit;
                m_s.camera.radius = std::max(1e-3f, d.length());
                m_s.camera.theta = std::acos(std::clamp(d.y / m_s.camera.radius, -1.0f, 1.0f));
                m_s.camera.phi = std::atan2(d.z, d.x);
                setStatus("Döndürme merkezi taşındı");
            }
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                   ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).x * ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).x +
                           ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).y * ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f).y < 9.0f) {
            Vec3f hit, hitN;
            bool backFace = false;
            const uint64_t uid = pickAt(u, v, &hit, &hitN, &backFace);
            if (m_s.placingLabel >= 0) {
                if (uid) placeLabelAt(uid, hit, hitN, backFace);
                else setStatus("Etiketin merkezine, modelin üzerine tıklayın", true);
                if (!io.KeyShift) m_s.placingLabel = -1; // Shift basılıysa yerini denemeye devam
            } else if (m_s.pickHighlight) {
                if (uid) placeHighlight(hit, hitN);
                else setStatus("Modelin üzerine tıklayın", true);
                m_s.pickHighlight = io.KeyShift; // Shift basılıysa art arda yerleştirmeye devam
            } else if (m_s.pickPivot) {
                SceneNode* target = selectedNode();
                if (uid && target) {
                    pushUndo();
                    setNodePivotWorld(*target, hit);
                    markDocumentChanged();
                    setStatus("Pivot yerleştirildi: tutamaç artık bu noktadan döndürür ve ölçekler");
                } else {
                    setStatus("Pivot için modelin üzerine tıklayın", true);
                }
                m_s.pickPivot = false;
            } else if (m_s.pickFocus) {
                if (uid) {
                    m_s.camera.focusDistance = (hit - m_s.camera.position()).length();
                    m_s.camera.focusExplicit = true;
                    setStatus("Odak mesafesi ayarlandı");
                }
                m_s.pickFocus = false;
            } else {
                // Grubun bir parçasına tıklanırsa önce grup seçilir; seçili grubun
                // içine tekrar tıklayınca parçanın kendisi seçilir (KeyShot davranışı).
                // Ctrl ya da Shift basılıysa aynı hedef seçime eklenir / çıkarılır.
                SceneNode* n = m_s.graph.findByUid(uid);
                uint64_t target = uid;
                if (n && n->parent && n->parent != m_s.graph.root() && !isNodeSelected(uid) &&
                    !isNodeSelected(n->parent->uid))
                    target = n->parent->uid;
                if ((io.KeyCtrl || io.KeyShift) && n) toggleNodeSelection(target);
                else if (!(io.KeyCtrl || io.KeyShift)) selectNode(target);
            }
        }
        if (ImGui::BeginPopupContextItem("##vpctx")) {
            // Sağ tık seçili olmayan bir parçanın üstündeyse önce onu seç.
            if (ImGui::IsWindowAppearing()) {
                const uint64_t under = pickAt((io.MousePos.x - origin.x) / size.x, (io.MousePos.y - origin.y) / size.y);
                if (m_s.graph.findByUid(under) && !isNodeSelected(under)) selectNode(under);
            }
            const bool hasNode = m_s.selKind == SelectionKind::Node;
            if (ImGui::MenuItem(ICON_FOCUS "  Seçime odaklan", "F", false, hasNode)) frameSelection();
            if (ImGui::MenuItem(ICON_MAXIMIZE "  Tümünü kadrajla", "Shift+A")) frameAll();
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_COPY "  Çoğalt", "Ctrl+D", false, hasNode)) duplicateSelection();
            if (ImGui::MenuItem(ICON_GROUP "  Grupla", "Ctrl+G", false, hasNode)) groupSelection();
            if (ImGui::MenuItem("      Zemine oturt", "G", false, hasNode)) placeSelectionOnGround();
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_EYE_OFF "  Gizle", "H", false, hasNode)) toggleSelectionVisibility();
            if (ImGui::MenuItem(ICON_SCAN_EYE "  Yalnız seçimi göster", "I", false, hasNode)) isolateSelection();
            if (ImGui::MenuItem(ICON_EYE "  Hepsini göster", "Alt+H")) showAllNodes();
            ImGui::Separator();
            if (ImGui::MenuItem(ICON_TRASH_2 "  Sil", "Del", false, hasNode)) deleteSelection();
            ImGui::EndPopup();
        }
    }

    // ── Sürükle-bırak: imlecin altındaki parça hedef alınır ──
    if (ImGui::BeginDragDropTarget()) {
        const ImVec2 mp = io.MousePos;
        const float u = (mp.x - origin.x) / size.x;
        const float v = (mp.y - origin.y) / size.y;
        const uint64_t under = pickAt(u, v);
        if (SceneNode* n = m_s.graph.findByUid(under)) {
            // Bırakılacak parçayı çerçevele.
            const ImGuiPayload* peek = ImGui::GetDragDropPayload();
            if (peek && (peek->IsDataType(kPayloadMaterial) || peek->IsDataType(kPayloadTexture))) {
                ImVec2 tl;
                if (project(viewProj(m_s.camera, size.x / size.y), SceneGraph::nodeWorldBounds(*n).centroid(), origin, size, tl))
                    dl->AddText(ImVec2(mp.x + 16, mp.y + 4), ui::col(ui::palette().accent), n->name.c_str());
            }
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadMaterial)) {
            if (const MaterialPreset* preset = m_s.materials.findById(static_cast<const char*>(p->Data)))
                applyMaterialPreset(under ? under : m_s.selUid, *preset);
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadHdr)) {
            for (const auto& e : m_s.environments)
                if (e.id == static_cast<const char*>(p->Data)) applyEnvironment(e);
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadStudio)) {
            for (const auto& s : m_s.studios)
                if (s.id == static_cast<const char*>(p->Data)) applyStudio(s);
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadModel)) {
            // Kütüphane modeli imlecin altındaki yüzeye (zemin ya da başka bir nesnenin üstü) konur.
            Vec3f hit;
            if (pickAt(u, v, &hit)) importModel(static_cast<const char*>(p->Data), true, &hit);
            else importModel(static_cast<const char*>(p->Data));
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadPrimitive)) {
            // Şekil imlecin altındaki yüzeye (zemin ya da başka bir nesnenin üstü) konur.
            int kind = 0;
            std::memcpy(&kind, p->Data, sizeof(kind));
            Vec3f hit;
            if (pickAt(u, v, &hit)) addPrimitive(static_cast<PrimitiveKind>(kind), &hit);
            else addPrimitive(static_cast<PrimitiveKind>(kind));
        }
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayloadTexture)) {
            // Parçanın üzerine bırakılan görüntü: etiket olarak mı, taban rengi dokusu olarak mı?
            openLabelDrop(static_cast<const char*>(p->Data), u, v);
        }
        ImGui::EndDragDropTarget();
    }
    drawLabelDropMenu();

    drawCompositionGuides(origin, size);
    drawViewportOverlay(origin, size);
    drawTimeline(origin, size);
    if (m_s.graph.empty()) drawWelcome(origin, size);
    ImGui::End();
}

// Seçili parçanın dünya uzayı sınır kutusu, 12 kenarı ekrana izdüşürülerek çizilir.
namespace {

// Dünya uzayı kutusunun 12 kenarını ekrana izdüşürerek çizer; isteğe bağlı ad etiketi.
void drawBox(const ViewProj& vp, const AABB& b, const ImVec2& origin, const ImVec2& size, ImU32 col,
             float thickness, const char* label) {
    if (b.pMin.x > b.pMax.x) return;
    Vec3f c[8];
    for (int i = 0; i < 8; ++i)
        c[i] = Vec3f(i & 1 ? b.pMax.x : b.pMin.x, i & 2 ? b.pMax.y : b.pMin.y, i & 4 ? b.pMax.z : b.pMin.z);
    ImVec2 s[8];
    bool ok[8];
    for (int i = 0; i < 8; ++i) ok[i] = project(vp, c[i], origin, size, s[i]);
    static const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                     {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (const auto& e : edges)
        if (ok[e[0]] && ok[e[1]]) dl->AddLine(s[e[0]], s[e[1]], col, thickness);
    if (!label) return;
    // Ad etiketi: kutunun ekrandaki en üst-sol noktasının üstünde.
    float top = 1e9f, left = 1e9f;
    for (int i = 0; i < 8; ++i)
        if (ok[i]) {
            top = std::min(top, s[i].y);
            left = std::min(left, s[i].x);
        }
    if (top < 1e8f) {
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const ImVec2 p(left, top - ts.y - 10.0f);
        dl->AddRectFilled(ImVec2(p.x - 6, p.y - 3), ImVec2(p.x + ts.x + 6, p.y + ts.y + 3), ui::col(ui::palette().accent), 5.0f);
        dl->AddText(p, IM_COL32(20, 16, 12, 255), label);
    }
}

} // namespace

// Seçim ve üzerine gelme vurguları + seçili ışığın şekli (alan ışığı dörtgeni,
// güneş yönü oku, nokta ışık dairesi). Hepsi yalnız ekrana çizilir; render'a girmez.
void Application::drawSelectionOutline(const ImVec2& origin, const ImVec2& size) {
    const ui::Palette& pal = ui::palette();
    const ViewProj vp = viewProj(m_s.camera, size.x / size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);

    if (m_s.hoverUid && !isNodeSelected(m_s.hoverUid)) {
        if (SceneNode* h = m_s.graph.findByUid(m_s.hoverUid))
            drawBox(vp, SceneGraph::nodeWorldBounds(*h), origin, size, ui::col(pal.text, 0.25f), 1.0f, nullptr);
    }
    // Tek seçim: kutu + ad etiketi. Çoklu seçim: her nesnenin kutusu ve hepsini
    // saran soluk bir ortak kutu; etiket ("N nesne") ortak kutunun üstünde.
    const std::vector<SceneNode*> sel = selectedNodes();
    if (sel.size() == 1) {
        drawBox(vp, SceneGraph::nodeWorldBounds(*sel.front()), origin, size, ui::col(pal.accent, 0.8f), 1.25f,
                sel.front()->name.c_str());
    } else if (sel.size() > 1) {
        AABB all = AABB::empty();
        for (SceneNode* n : sel) {
            const AABB b = SceneGraph::nodeWorldBounds(*n);
            all.merge(b);
            drawBox(vp, b, origin, size, ui::col(pal.accent, n->uid == m_s.selUid ? 0.85f : 0.55f), 1.25f, nullptr);
        }
        char label[48];
        std::snprintf(label, sizeof(label), "%zu nesne", sel.size());
        drawBox(vp, all, origin, size, ui::col(pal.accent, 0.18f), 1.0f, label);
    }

    if (m_s.selKind == SelectionKind::Light && m_s.selLight >= 0 && m_s.selLight < static_cast<int>(m_s.lights.size())) {
        const LightDesc& l = m_s.lights[static_cast<size_t>(m_s.selLight)];
        const ImU32 col = ui::col(pal.warning, 0.9f);
        ImVec2 a, b;
        // Dünyada c + ea·cos t + eb·sin t elipsi (disk kenarı, tüp ucu, küre çevresi).
        const auto ring = [&](const Vec3f& c, const Vec3f& ea, const Vec3f& eb, ImU32 rc, float thick) {
            ImVec2 prev;
            bool havePrev = false;
            for (int i = 0; i <= 48; ++i) {
                const float t = TWO_PI * static_cast<float>(i) / 48.0f;
                ImVec2 q;
                const bool ok = project(vp, c + ea * std::cos(t) + eb * std::sin(t), origin, size, q);
                if (ok && havePrev) dl->AddLine(prev, q, rc, thick);
                prev = q;
                havePrev = ok;
            }
        };
        if (l.type == LightDesc::Type::Area) {
            // buildLights ile aynı taban: n hedefe bakar, u ve v dörtgenin kenarları.
            Vec3f n = (l.target - l.position);
            n = n.lengthSquared() > 0.0f ? n.normalized() : Vec3f(0, -1, 0);
            const Vec3f up = std::abs(n.y) > 0.95f ? Vec3f(1, 0, 0) : Vec3f(0, 1, 0);
            const Vec3f u1 = up.cross(n).normalized(), v1 = n.cross(u1).normalized();
            if (l.areaShape == LightDesc::AreaShape::Tube) {
                // Tüp: ekseni n boyunca, boy = genişlik, çap = yükseklik. İki uç çemberi + dört kenar çizgisi.
                const Vec3f h = n * (0.5f * l.width);
                const float r = 0.5f * l.height;
                ring(l.position - h, u1 * r, v1 * r, col, 1.5f);
                ring(l.position + h, u1 * r, v1 * r, col, 1.5f);
                for (int k = 0; k < 4; ++k) {
                    const float t = 0.5f * PI * static_cast<float>(k);
                    const Vec3f o = (u1 * std::cos(t) + v1 * std::sin(t)) * r;
                    if (project(vp, l.position - h + o, origin, size, a) && project(vp, l.position + h + o, origin, size, b))
                        dl->AddLine(a, b, col, 1.5f);
                }
            } else if (l.areaShape == LightDesc::AreaShape::Disk) {
                ring(l.position, u1 * (0.5f * l.width), v1 * (0.5f * l.height), col, 1.5f);
            } else {
                const Vec3f u = u1 * (l.width * 0.5f), v = v1 * (l.height * 0.5f);
                const Vec3f q[4] = {l.position - u - v, l.position + u - v, l.position + u + v, l.position - u + v};
                ImVec2 s[4];
                bool ok = true;
                for (int i = 0; i < 4; ++i) ok = project(vp, q[i], origin, size, s[i]) && ok;
                if (ok) {
                    dl->AddQuadFilled(s[0], s[1], s[2], s[3], ui::col(pal.warning, 0.12f));
                    dl->AddQuad(s[0], s[1], s[2], s[3], col, 1.5f);
                }
            }
            if (project(vp, l.position, origin, size, a) && project(vp, l.target, origin, size, b)) {
                dl->AddLine(a, b, ui::col(pal.warning, 0.45f), 1.0f);
                dl->AddCircleFilled(b, 3.0f, col);
            }
        } else if (l.type == LightDesc::Type::Point) {
            if (project(vp, l.position, origin, size, a)) {
                dl->AddCircle(a, 9.0f, col, 24, 1.5f);
                dl->AddCircleFilled(a, 3.0f, col);
            }
            if (l.radius > 0.0f) {
                // Kürenin kameradan görülen çevresi (bakış yönüne dik çember).
                Vec3f w = m_s.camera.position() - l.position;
                w = w.lengthSquared() > 0.0f ? w.normalized() : Vec3f(0, 0, 1);
                const Vec3f up = std::abs(w.y) > 0.95f ? Vec3f(1, 0, 0) : Vec3f(0, 1, 0);
                const Vec3f e1 = up.cross(w).normalized(), e2 = w.cross(e1);
                ring(l.position, e1 * l.radius, e2 * l.radius, ui::col(pal.warning, 0.7f), 1.25f);
            }
        } else if (l.type == LightDesc::Type::Spot) {
            // Konum noktası + hedefe çizgi + hedefte koninin kesiti (taban çemberi).
            if (project(vp, l.position, origin, size, a)) {
                dl->AddCircle(a, 7.0f, col, 16, 1.5f);
                dl->AddCircleFilled(a, 3.0f, col);
            }
            if (project(vp, l.position, origin, size, a) && project(vp, l.target, origin, size, b))
                dl->AddLine(a, b, ui::col(pal.warning, 0.45f), 1.0f);
            const Vec3f axis = l.target - l.position;
            const float len = axis.length();
            if (len > 1e-6f && l.coneAngleDeg < 179.0f) {
                const Vec3f n = axis / len;
                const Vec3f up = std::abs(n.y) > 0.95f ? Vec3f(1, 0, 0) : Vec3f(0, 1, 0);
                const Vec3f u = up.cross(n).normalized(), v = n.cross(u);
                const float r = len * std::tan(0.5f * l.coneAngleDeg * DEG_TO_RAD);
                ImVec2 prev;
                bool havePrev = false;
                for (int i = 0; i <= 32; ++i) {
                    const float t = TWO_PI * static_cast<float>(i) / 32.0f;
                    ImVec2 q;
                    const bool ok = project(vp, l.target + (u * std::cos(t) + v * std::sin(t)) * r, origin, size, q);
                    if (ok && havePrev) dl->AddLine(prev, q, ui::col(pal.warning, 0.6f), 1.0f);
                    prev = q;
                    havePrev = ok;
                }
            }
        } else {
            // Güneş: sahne merkezinden ışığın geldiği yöne doğru bir ok.
            const AABB box = m_s.graph.worldBounds();
            const Vec3f c = box.pMin.x <= box.pMax.x ? box.centroid() : m_s.camera.targetVec();
            const float r = box.pMin.x <= box.pMax.x ? (box.pMax - box.pMin).length() * 0.6f : 1.0f;
            const Vec3f from = c - directionalTravelDir(l) * r;
            if (project(vp, from, origin, size, a) && project(vp, c, origin, size, b)) {
                dl->AddLine(a, b, col, 2.0f);
                dl->AddCircleFilled(b, 4.0f, col);
                dl->AddText(ImVec2(a.x + 6, a.y - 18), col, ICON_SUN);
            }
        }
    }
    dl->PopClipRect();
}

// Yüzeye oturarak taşıma (Marmoset / Blender "yüzeye yapış" gibi). Kip açıkken ve seç ya da taşı
// aracı etkinken, seçili bir nesnenin üstünde başlayan sol tuş sürüklemesi seçimi taşır: imlecin
// altındaki yüzey seçimin KENDİSİ atlanarak bulunur (pickSurfaceExcluding) ve seçimin sınır kutusu
// o yüzeye değecek biçimde oturtulur (surfaceSnapShift: zeminde taban, duvarda yan yüz).
// Sürükleme başındaki imleç ile nesnenin taban ortası arasındaki ekran farkı korunur; böylece
// nesne tutulduğu yerden kayar, tıklanınca imlecin altına sıçramaz.
bool Application::handleSurfaceDrag(const ImVec2& origin, const ImVec2& size, bool hovered, bool gizmoBusy) {
    ImGuiIO& io = ImGui::GetIO();
    const bool modeOn = m_s.surfaceSnap && m_s.gizmoOp <= 1 && m_s.selKind == SelectionKind::Node &&
                        !m_s.pickFocus && !m_s.pickHighlight && !m_s.pickPivot && m_s.placingLabel < 0;
    if (!modeOn || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (m_surfaceDrag.active) {
            if (m_surfaceDrag.undoPushed) markDocumentChanged(); // sürükleme bitti: tam kalite yeniden derle
            m_surfaceDrag = SurfaceDrag{};
        }
        if (!modeOn) return false;
    }
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty()) return false;

    AABB box = AABB::empty();
    std::unordered_set<uint64_t> own;
    std::function<void(const SceneNode&)> collect = [&](const SceneNode& n) {
        own.insert(n.uid);
        for (const auto& c : n.children) collect(*c);
    };
    for (SceneNode* n : nodes) {
        box.merge(SceneGraph::nodeWorldBounds(*n));
        collect(*n);
    }
    if (box.pMin.x > box.pMax.x) return false;

    const ViewProj vp = viewProj(m_s.camera, size.x / size.y);
    if (!m_surfaceDrag.active) {
        // Başlangıç: sol tuş seçili nesnenin üstünde basıldı mı?
        if (!hovered || gizmoBusy || io.KeyShift || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return false;
        const float u = (io.MousePos.x - origin.x) / size.x, v = (io.MousePos.y - origin.y) / size.y;
        if (!own.count(pickAt(u, v))) return false;
        m_surfaceDrag.active = true;
        m_surfaceDrag.undoPushed = false;
        const Vec3f c = box.centroid();
        ImVec2 base;
        m_surfaceDrag.grabOffset = project(vp, Vec3f(c.x, box.pMin.y, c.z), origin, size, base)
                                       ? ImVec2(io.MousePos.x - base.x, io.MousePos.y - base.y)
                                       : ImVec2(0.0f, 0.0f);
        return true;
    }
    // Sürükleme: 3 pikselden kısa hareket tıklamadır (seçim), nesne oynamaz.
    const ImVec2 drag = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
    if (!m_surfaceDrag.undoPushed && drag.x * drag.x + drag.y * drag.y < 9.0f) return true;
    if (io.MouseDelta.x == 0.0f && io.MouseDelta.y == 0.0f && m_surfaceDrag.undoPushed) return true;

    const float u = (io.MousePos.x - m_surfaceDrag.grabOffset.x - origin.x) / size.x;
    const float v = (io.MousePos.y - m_surfaceDrag.grabOffset.y - origin.y) / size.y;
    Vec3f point, normal;
    if (!pickSurfaceExcluding(u, v, own, point, normal)) return true;
    const bool alignNormal = (io.KeyAlt || m_s.surfaceSnapAlign) && nodes.size() == 1;
    if (alignNormal) {
        if (!m_surfaceDrag.undoPushed) {
            pushUndo();
            m_surfaceDrag.undoPushed = true;
        }
        nodes[0]->localTransform = surfaceSnapAlignTransform(*nodes[0], point, normal);
        markDocumentChanged(true);
        return true;
    }
    const Vec3f shift = surfaceSnapShift(box, point, normal);
    if (shift.lengthSquared() < 1e-12f) return true;
    if (!m_surfaceDrag.undoPushed) {
        pushUndo();
        m_surfaceDrag.undoPushed = true;
    }
    const Mat4f move = Transform::translate(shift).matrix();
    for (SceneNode* n : nodes) {
        const Mat4f world = move * n->worldTransform().matrix();
        n->localTransform = Transform(n->parent->worldTransform().inverseMatrix() * world);
    }
    markDocumentChanged(true);
    return true;
}

// Patlatılmış görünümde parçanın birleşik merkezinden patlatılmış merkezine kesikli kılavuz (F4.29).
void Application::drawExplodeGuides(const ImVec2& origin, const ImVec2& size) {
    if (!m_s.graph.root()) return;
    const std::vector<ExplodeGuideLine> guides = collectExplodeGuides(*m_s.graph.root());
    if (guides.empty()) return;
    const ui::Palette& pal = ui::palette();
    const ViewProj vp = viewProj(m_s.camera, size.x / size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    const ImU32 lineCol = ui::col(pal.accent, 0.55f);
    const ImU32 dotCol = ui::col(pal.accent, 0.85f);
    for (const ExplodeGuideLine& g : guides) {
        ImVec2 a, b;
        if (!project(vp, g.assembledWorld, origin, size, a) || !project(vp, g.explodedWorld, origin, size, b)) continue;
        const float dx = b.x - a.x, dy = b.y - a.y;
        const float dist = std::hypot(dx, dy);
        if (dist < 2.0f) continue;
        const float dash = 6.0f, gap = 4.0f, step = dash + gap;
        for (float t = 0.0f; t < dist; t += step) {
            const float t0 = t / dist;
            const float t1 = std::min(dist, t + dash) / dist;
            dl->AddLine(ImVec2(a.x + dx * t0, a.y + dy * t0), ImVec2(a.x + dx * t1, a.y + dy * t1), lineCol, 1.25f);
        }
        dl->AddCircleFilled(a, 2.5f, dotCol);
        dl->AddCircle(b, 3.0f, dotCol, 12, 1.2f);
    }
    dl->PopClipRect();
}

// Etkileşimli viewport etiket tutamacı (F4.25): Etiketler sekmesi açıkken seçili düğümün
// etiket çerçevesi, taşıma merkezi, köşe boyutlandırma ve üst döndürme tutamaçları çizilir.
bool Application::handleLabelGizmo(const ImVec2& origin, const ImVec2& size, bool hovered) {
    SceneNode* node = selectedNode();
    if (m_s.selKind != SelectionKind::Node || !node || !node->material || !node->material->hasLabels() ||
        m_s.materialTab != 1 || m_s.placingLabel >= 0) {
        m_labelGizmo = LabelGizmo{};
        return false;
    }
    auto& labels = node->material->labels();
    if (labels.empty()) {
        m_labelGizmo = LabelGizmo{};
        return false;
    }

    ImGuiIO& io = ImGui::GetIO();
    const ViewProj vp = viewProj(m_s.camera, size.x / size.y);
    const Transform worldXf = node->worldTransform();
    const Transform invWorldXf = worldXf.inverse();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ui::Palette& pal = ui::palette();
    dl->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);

    auto distPx = [](const ImVec2& a, const ImVec2& b) { return std::hypot(a.x - b.x, a.y - b.y); };

    bool overAny = false;
    for (int i = 0; i < static_cast<int>(labels.size()); ++i) {
        Label& l = labels[static_cast<size_t>(i)];
        Vec3f rightL, upL, normL;
        l.frame(rightL, upL, normL);
        const float hw = 0.5f * std::max(1e-4f, l.width);
        const float hh = 0.5f * std::max(1e-4f, l.height());

        const Vec3f cW = worldXf.transformPoint(l.center);
        const Vec3f qW[4] = {
            worldXf.transformPoint(l.center - rightL * hw - upL * hh),
            worldXf.transformPoint(l.center + rightL * hw - upL * hh),
            worldXf.transformPoint(l.center + rightL * hw + upL * hh),
            worldXf.transformPoint(l.center - rightL * hw + upL * hh),
        };
        const Vec3f topMidW = worldXf.transformPoint(l.center + upL * (hh * 1.45f));

        ImVec2 cS, qS[4], rotS;
        bool ok = project(vp, cW, origin, size, cS);
        for (int k = 0; k < 4; ++k) ok = project(vp, qW[k], origin, size, qS[k]) && ok;
        const bool rotOk = project(vp, topMidW, origin, size, rotS);
        if (!ok) continue;

        const bool isActive = (m_labelGizmo.activeIndex == i && m_labelGizmo.mode != 0);
        const ImU32 frameCol = ui::col(pal.accent, isActive ? 0.95f : 0.75f);
        dl->AddQuad(qS[0], qS[1], qS[2], qS[3], frameCol, isActive ? 2.0f : 1.5f);
        dl->AddCircleFilled(cS, 5.5f, frameCol);
        dl->AddCircle(cS, 7.5f, IM_COL32(20, 20, 20, 200), 16, 1.2f);
        // Köşe boyutlandırma tutamacı (sağ-üst: qS[2])
        dl->AddRectFilled(ImVec2(qS[2].x - 4.5f, qS[2].y - 4.5f), ImVec2(qS[2].x + 4.5f, qS[2].y + 4.5f),
                          ui::col(pal.warning, 0.95f));
        if (rotOk) {
            const ImVec2 topEdge((qS[2].x + qS[3].x) * 0.5f, (qS[2].y + qS[3].y) * 0.5f);
            dl->AddLine(topEdge, rotS, frameCol, 1.25f);
            dl->AddCircleFilled(rotS, 5.0f, ui::col(pal.success, 0.95f));
        }

        const ImVec2 mp = io.MousePos;
        const bool hitMove = distPx(mp, cS) <= 10.0f;
        const bool hitScale = distPx(mp, qS[2]) <= 10.0f;
        const bool hitRot = rotOk && distPx(mp, rotS) <= 10.0f;
        if (hitMove || hitScale || hitRot) overAny = true;

        if (m_labelGizmo.mode == 0 && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (hitMove || hitScale || hitRot) {
                m_labelGizmo.activeIndex = i;
                m_labelGizmo.mode = hitMove ? 1 : (hitScale ? 2 : 3);
                m_labelGizmo.undoPushed = false;
                m_labelGizmo.startWidth = l.width;
                m_labelGizmo.startRotation = l.rotation;
                m_labelGizmo.startDistPx = std::max(8.0f, distPx(mp, cS));
                m_labelGizmo.startAngleRad = std::atan2(mp.y - cS.y, mp.x - cS.x);
            }
        }
    }
    dl->PopClipRect();

    if (m_labelGizmo.mode != 0) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || m_labelGizmo.activeIndex < 0 ||
            m_labelGizmo.activeIndex >= static_cast<int>(labels.size())) {
            if (m_labelGizmo.undoPushed) markDocumentChanged();
            m_labelGizmo = LabelGizmo{};
            return false;
        }
        Label& l = labels[static_cast<size_t>(m_labelGizmo.activeIndex)];
        const ImVec2 mp = io.MousePos;
        const Vec3f cW = worldXf.transformPoint(l.center);
        ImVec2 cS;
        const bool cOk = project(vp, cW, origin, size, cS);
        bool edited = false;

        if (m_labelGizmo.mode == 1) {
            const float u = (mp.x - origin.x) / size.x;
            const float v = (mp.y - origin.y) / size.y;
            Vec3f hitP, hitN;
            if (pickAt(u, v, &hitP, &hitN) == node->uid) {
                if (!m_labelGizmo.undoPushed) {
                    pushUndo();
                    m_labelGizmo.undoPushed = true;
                }
                const Vec3f localP = invWorldXf.transformPoint(hitP);
                const Vec3f localN = invWorldXf.transformNormal(hitN);
                editLive([&] {
                    l.center = localP;
                    if (localN.lengthSquared() > 1e-8f) l.normal = localN.normalized();
                });
                edited = true;
            }
        } else if (m_labelGizmo.mode == 2 && cOk) {
            const float curDist = std::max(4.0f, distPx(mp, cS));
            const float nextW = std::clamp(m_labelGizmo.startWidth * (curDist / m_labelGizmo.startDistPx), 1e-3f, 100.0f);
            if (std::abs(nextW - l.width) > 1e-5f) {
                if (!m_labelGizmo.undoPushed) {
                    pushUndo();
                    m_labelGizmo.undoPushed = true;
                }
                editLive([&] { l.width = nextW; });
                edited = true;
            }
        } else if (m_labelGizmo.mode == 3 && cOk) {
            const float curAngle = std::atan2(mp.y - cS.y, mp.x - cS.x);
            const float deltaDeg = (curAngle - m_labelGizmo.startAngleRad) * RAD_TO_DEG;
            const float nextRot = m_labelGizmo.startRotation - deltaDeg;
            if (std::abs(nextRot - l.rotation) > 1e-3f) {
                if (!m_labelGizmo.undoPushed) {
                    pushUndo();
                    m_labelGizmo.undoPushed = true;
                }
                editLive([&] { l.rotation = nextRot; });
                edited = true;
            }
        }
        if (edited) m_s.documentDirty = true;
        return true;
    }
    return overAny;
}

// Tutamaç (ImGuizmo). Düğümlerin kendisi değil, seçimin ortasındaki bir PİVOT
// matrisi P düzenlenir. ImGuizmo P'yi P' yapınca dünya uzayındaki değişim
//     D = P' · P⁻¹
// her seçili düğüme uygulanır: dünya' = D · dünya, yerel' = ebeveynDünya⁻¹ · dünya'.
// Böylece çoklu seçim tek parça gibi döner/ölçeklenir ve dönme merkezi nesnenin
// orijini değil görünür ortasıdır (içe aktarılan parçaların orijini çoğu zaman
// modelin dışında kalır). P sürükleme boyunca sabit tutulur: her karede sınır
// kutusundan yeniden hesaplansaydı döndürürken kutu değiştiği için merkez kayardı.
void Application::drawGizmo(const ImVec2& origin, const ImVec2& size) {
    ImGuizmo::SetOrthographic(m_s.camera.orthographic);
    ImGuizmo::SetGizmoSizeClipSpace(0.16f);
    ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
    ImGuizmo::SetRect(origin.x, origin.y, size.x, size.y);
    const ViewProj vp = viewProj(m_s.camera, size.x / size.y);
    float view[16], proj[16];
    toColumnMajor(vp.view, view);
    toColumnMajor(vp.proj, proj);

    const std::vector<SceneNode*> nodes = selectedNodes();
    LightDesc* light = nullptr;
    if (m_s.selKind == SelectionKind::Light && m_s.selLight >= 0 && m_s.selLight < static_cast<int>(m_s.lights.size()) &&
        m_s.lights[static_cast<size_t>(m_s.selLight)].type != LightDesc::Type::Directional)
        light = &m_s.lights[static_cast<size_t>(m_s.selLight)];

    // Yüzeye oturarak taşıma açıkken nesnelerin taşıma tutamacı çizilmez: nesnenin kendisi
    // sürüklenir (handleSurfaceDrag). Döndürme ve ölçek tutamaçları ve ışıklar etkilenmez.
    const bool surfaceMove = m_s.surfaceSnap && !light && m_s.gizmoOp == 1;
    if (m_s.gizmoOp > 0 && (!nodes.empty() || light) && !surfaceMove) {
        // Işıklarda yalnız taşıma: alan ışığı hedefine bakmaya devam eder.
        const int opIdx = light ? 1 : m_s.gizmoOp;
        const ImGuizmo::OPERATION op = opIdx == 1 ? ImGuizmo::TRANSLATE : opIdx == 2 ? ImGuizmo::ROTATE : ImGuizmo::SCALE;
        if (!ImGuizmo::IsUsing()) {
            m_gizmoUndoPushed = false;
            Vec3f center;
            Mat4f rot = Mat4f::identity();
            if (light) {
                center = light->position;
            } else {
                // Pivot (scene/placement.h): tek nesnede özel pivot ya da seçili kip (merkez / taban /
                // orijin); çoklu seçimde birleşik kutunun merkezi ya da taban ortası.
                const PivotMode pivotMode = static_cast<PivotMode>(std::clamp(m_s.pivotMode, 0, 2));
                if (nodes.size() == 1) {
                    center = nodePivotWorld(*nodes.front(), pivotMode);
                } else {
                    AABB box = AABB::empty();
                    for (SceneNode* n : nodes) box.merge(SceneGraph::nodeWorldBounds(*n));
                    center = box.pMin.x <= box.pMax.x ? box.centroid() : Vec3f(0.0f);
                    if (pivotMode == PivotMode::Base && box.pMin.x <= box.pMax.x) center.y = box.pMin.y;
                }
                // Tek nesnede yerel eksenler (ölçek her zaman nesnenin kendi eksenlerinde):
                // dünya matrisinin sütunları Gram-Schmidt ile dik birim eksenlere çevrilir.
                if (nodes.size() == 1 && (m_s.gizmoLocal || op == ImGuizmo::SCALE)) {
                    const Mat4f w = nodes.front()->worldTransform().matrix();
                    Vec3f x(w(0, 0), w(1, 0), w(2, 0)), y(w(0, 1), w(1, 1), w(2, 1));
                    if (x.lengthSquared() > 1e-12f && y.lengthSquared() > 1e-12f) {
                        x = x.normalized();
                        y = (y - x * x.dot(y));
                        if (y.lengthSquared() > 1e-12f) {
                            y = y.normalized();
                            const Vec3f z = x.cross(y);
                            for (int r = 0; r < 3; ++r) {
                                rot(r, 0) = r == 0 ? x.x : r == 1 ? x.y : x.z;
                                rot(r, 1) = r == 0 ? y.x : r == 1 ? y.y : y.z;
                                rot(r, 2) = r == 0 ? z.x : r == 1 ? z.y : z.z;
                            }
                        }
                    }
                }
            }
            m_gizmoPivot = Transform::translate(center).matrix() * rot;
        }

        // Adım: Ctrl basılıyken mıknatıs ayarı tersine döner. Taşıma adımı sahne
        // boyutuna göre "yuvarlak" bir sayıdır (3 birimlik sahnede 0.1, 30'da 1).
        float snap[3] = {0, 0, 0};
        const bool snapping = m_s.snap != ImGui::GetIO().KeyCtrl;
        if (snapping) {
            const AABB all = m_s.graph.worldBounds();
            const float diag = all.pMin.x <= all.pMax.x ? (all.pMax - all.pMin).length() : 1.0f;
            const float step = op == ImGuizmo::TRANSLATE ? std::pow(10.0f, std::floor(std::log10(std::max(diag, 1e-4f)))) * 0.1f
                             : op == ImGuizmo::ROTATE    ? 15.0f
                                                         : 0.1f;
            snap[0] = snap[1] = snap[2] = step;
        }

        float model[16];
        toColumnMajor(m_gizmoPivot, model);
        const ImGuizmo::MODE mode = (m_s.gizmoLocal || op == ImGuizmo::SCALE) ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
        if (ImGuizmo::Manipulate(view, proj, op, mode, model, nullptr, snapping ? snap : nullptr)) {
            // Geri al: sürüklemenin İLK DEĞİŞİKLİĞİNDE bir kez (ilk kare değişmeden geçebilir).
            if (!m_gizmoUndoPushed) {
                pushUndo();
                m_gizmoUndoPushed = true;
            }
            const Mat4f next = fromColumnMajor(model);
            const Mat4f delta = next * m_gizmoPivot.inverse();
            // Ölçek tutamacı sıfıra (ya da ters yüz olurken sıfırdan geçerek) çekilirse dönüşümün
            // tersi kalmaz: o kare uygulanmaz, nesne son geçerli hâlinde kalır (F1.41).
            bool degenerate = !Transform(next).isInvertible();
            if (!light && !degenerate)
                for (SceneNode* n : nodes)
                    if (!Transform(delta * n->worldTransform().matrix()).isInvertible()) degenerate = true;
            if (degenerate) {
                setStatus("Ölçek sıfır olamaz", true);
            } else if (light) {
                const Vec4f p = delta * Vec4f(light->position.x, light->position.y, light->position.z, 1.0f);
                light->position = Vec3f(p.x, p.y, p.z);
            } else {
                for (SceneNode* n : nodes) {
                    const Mat4f world = delta * n->worldTransform().matrix();
                    n->localTransform = Transform(n->parent->worldTransform().inverseMatrix() * world);
                }
            }
            if (!degenerate) m_gizmoPivot = next;
            markDocumentChanged(true);
        }
    }

    // Yön küpü (sağ alt): tıklanan yüze kamerayı çevirir; sonuç görünüş matrisinden
    // orbit açılarına geri çevrilir.
    const float cube = 96.0f;
    float viewCopy[16];
    std::memcpy(viewCopy, view, sizeof(view));
    ImGuizmo::ViewManipulate(viewCopy, m_s.camera.radius,
                             ImVec2(origin.x + size.x - cube - 12.0f, origin.y + size.y - cube - 12.0f),
                             ImVec2(cube, cube), 0x00000000);
    if (std::memcmp(viewCopy, view, sizeof(view)) != 0) {
        const Mat4f inv = fromColumnMajor(viewCopy).inverse();
        const Vec3f eye(inv(0, 3), inv(1, 3), inv(2, 3));
        const Vec3f fwd = Vec3f(-inv(0, 2), -inv(1, 2), -inv(2, 2)).normalized();
        const Vec3f target = eye + fwd * m_s.camera.radius;
        const Vec3f d = (eye - target).normalized();
        m_s.camera.target[0] = target.x;
        m_s.camera.target[1] = target.y;
        m_s.camera.target[2] = target.z;
        m_s.camera.theta = std::clamp(std::acos(std::clamp(d.y, -1.0f, 1.0f)), 0.02f, PI - 0.02f);
        m_s.camera.phi = std::atan2(d.z, d.x);
    }
}

// GPU modu ya da tel kafes bindirmesi açıksa: görünür parçaları (dünya matrisi,
// katı modda gösterilecek renk, seçili mi) topla ve RasterView'a çizdir. Renk,
// malzemenin taban rengidir; cam şeffaf çizilemediği için açık mavi-gri gösterilir.
void Application::renderRasterView() {
    const bool raster = isRasterMode(m_s.viewMode);
    if (!m_rasterOk || (!raster && !m_s.wireOverlay) || m_s.viewportPxW <= 0 || m_s.viewportPxH <= 0) return;
    const float fb = ImGui::GetIO().DisplayFramebufferScale.x;
    const ViewProj vp = viewProj(m_s.camera, static_cast<float>(m_s.viewportPxW) / static_cast<float>(m_s.viewportPxH));
    RasterView::Frame f;
    f.width = static_cast<int>(static_cast<float>(m_s.viewportPxW) * fb);
    f.height = static_cast<int>(static_cast<float>(m_s.viewportPxH) * fb);
    f.view = vp.view;
    f.proj = vp.proj;
    f.eye = m_s.camera.position();
    f.focus = m_s.camera.targetVec();
    const AABB box = m_s.graph.worldBounds();
    const bool has = box.pMin.x <= box.pMax.x;
    const float diag = has ? (box.pMax - box.pMin).length() : 3.0f;
    f.groundY = has ? box.pMin.y : 0.0f;
    // Hücre: sahne boyunun yuvarlak bir kesri (3 birimlik sahnede 0.25) — sık ama kalabalık değil.
    f.gridStep = std::pow(10.0f, std::floor(std::log10(std::max(diag, 1e-3f)))) * 0.25f;
    f.grid = m_s.environment.groundEnabled;

    static const std::shared_ptr<const TriangleMesh> unitSphere = makePrimitiveMesh(PrimitiveKind::Sphere);
    const bool realtime = m_s.viewMode == ViewMode::Realtime;
    std::unordered_map<const Material*, Color3f> colors;
    std::unordered_map<const Material*, std::shared_ptr<const RasterView::Material>> pbr;
    auto colorOf = [&](const Material* m) -> Color3f {
        if (!m) return Color3f(0.7f);
        auto it = colors.find(m);
        if (it != colors.end()) return it->second;
        const MaterialPreset p = MaterialLibrary::presetFromMaterial(*m, "");
        const Color3f c = p.kind == MaterialKind::Glass ? Color3f(0.72f, 0.82f, 0.9f) : p.baseColor;
        return colors[m] = c;
    };
    // Gerçek zamanlı mod: malzemenin PBR parametreleri ve yüklü dokuları (ışın izleyicininkilerle aynı).
    auto pbrOf = [&](const Material* m) -> std::shared_ptr<const RasterView::Material> {
        if (!realtime || !m) return nullptr;
        auto it = pbr.find(m);
        if (it != pbr.end()) return it->second;
        const MaterialPreset p = MaterialLibrary::presetFromMaterial(*m, "");
        auto r = std::make_shared<RasterView::Material>();
        r->baseColor = p.baseColor;
        r->metallic = p.metallic;
        r->roughness = p.roughness;
        r->specular = p.specular;
        r->clearCoat = p.clearCoat;
        r->clearCoatRoughness = p.clearCoatRoughness;
        r->emission = p.baseColor * p.emissive;
        if (p.kind == MaterialKind::Glass) {
            r->glass = true;
            r->ior = p.ior;
            r->tint = (p.baseColor * p.absorbColor).clamp(0.0f, 1.0f);
        }
        if (const auto* d = dynamic_cast<const DisneyMaterial*>(m)) {
            r->albedo = d->albedoImage();
            r->roughnessMap = d->roughnessImage();
            r->metalnessMap = d->metalnessImage();
            r->normalMap = d->normalImage();
            r->opacityMap = d->opacityImage();
            r->opacity = d->baseOpacity();
            r->boxMapping = d->textureMapping() == DisneyMaterial::TextureMapping::Box;
            r->texScale = d->textureScale();
        }
        return pbr[m] = r;
    };
    auto labelsOf = [&](const Material* m, const Mat4f& world) -> std::vector<RasterView::Label> {
        std::vector<RasterView::Label> out;
        if (!realtime || !m || !m->hasLabels()) return out;
        const Transform xf(world);
        for (const Label& l : m->labels()) {
            if (!l.pixels || !l.pixels->color || l.width <= 0.0f || l.opacity <= 0.0f) continue;
            Vec3f right, upAxis, n;
            l.frame(right, upAxis, n);
            const float w = l.width, h = l.height(), depth = l.effectiveDepth();
            RasterView::Label rl;
            rl.mode = static_cast<int>(l.projection);
            rl.origin = xf.transformPoint(l.center);
            rl.axisU = xf.transformNormal(right) * (1.0f / w);
            rl.axisV = xf.transformNormal(upAxis) * (1.0f / h);
            rl.normal = xf.transformNormal(n) * (1.0f / depth);
            const Vec3f worldR = xf.transformVector(right * w);
            const Vec3f worldU = xf.transformVector(upAxis * h);
            const Vec3f worldN = xf.transformVector(n * depth);
            rl.worldWidth = std::max(1e-6f, worldR.length());
            rl.worldHeight = std::max(1e-6f, worldU.length());
            rl.worldRadius = std::max(1e-6f, worldN.length());
            rl.rightUnit = worldR / rl.worldWidth;
            rl.upUnit = worldU / rl.worldHeight;
            rl.normalUnit = worldN / rl.worldRadius;
            rl.opacity = std::clamp(l.opacity, 0.0f, 1.0f);
            rl.roughness = std::clamp(l.roughness, 0.0f, 1.0f);
            rl.metallic = std::clamp(l.metallic, 0.0f, 1.0f);
            rl.specular = std::clamp(l.specular, 0.0f, 1.0f);
            rl.flip = l.flip;
            rl.twoSided = l.twoSided;
            rl.color = l.pixels->color;
            rl.alpha = l.pixels->alpha;
            out.push_back(std::move(rl));
        }
        // En üstteki (son eklenen) 3 etiket: OpenGL 3.3'ün 16 parça doku birimi sınırı içinde kalır.
        if (out.size() > 3) out.erase(out.begin(), out.end() - 3);
        return out;
    };
    std::vector<RasterView::Item> items;
    size_t tris = 0;
    auto walk = [&](auto&& self, const SceneNode& n, const Mat4f& parent, bool parentSel) -> void {
        if (!n.visible) return;
        const Mat4f world = parent * n.localTransform.matrix();
        const bool sel = parentSel || isNodeSelected(n.uid);
        if (n.type == SceneNodeType::Mesh && n.mesh) {
            items.push_back({n.mesh, world, colorOf(n.material.get()), sel, pbrOf(n.material.get()),
                             labelsOf(n.material.get(), world)});
            tris += n.mesh->numTriangles();
        } else if (n.type == SceneNodeType::Sphere && n.sphereRadius > 0.0f) {
            // Birim küre (merkez 0, 0.5, 0; yarıçap 0.5) → düğümün merkezine ve yarıçapına.
            const Mat4f m = world * Transform::scale(Vec3f(2.0f * n.sphereRadius)).matrix() *
                            Transform::translate(Vec3f(0.0f, -0.5f, 0.0f)).matrix();
            items.push_back({unitSphere, m, colorOf(n.material.get()), sel, pbrOf(n.material.get()),
                             labelsOf(n.material.get(), world)});
            tris += unitSphere->numTriangles();
        }
        for (const auto& c : n.children) self(self, *c, world, sel);
    };
    walk(walk, *m_s.graph.root(), Mat4f::identity(), false);
    m_rasterTris = tris;
    if (realtime) {
        prepareRealtime(box);
        f.realtime = &m_rtInputs;
    }
    m_rasterTex = m_raster.render(f, items, raster ? m_s.viewMode : ViewMode::Wire, !raster);
}

// Gerçek zamanlı modun sahne girdileri. Ortamın pişirilmesi (1024×512, ~10 ms) ve ton eşleme LUT'u
// yalnız girdileri değişince; ışıklar, zemin ve temas izleri her kare (ucuz). Hepsi ışın
// izleyicinin kullandığı tanımlardan gelir: aynı HDRI/gök, aynı ışıklar, aynı zemin dörtgeni.
void Application::prepareRealtime(const AABB& box) {
    RasterView::Realtime& rt = m_rtInputs;
    const EnvironmentDesc& e = m_s.environment;
    const bool hasBox = box.pMin.x <= box.pMax.x;
    rt.sceneBounds = box;
    rt.ground = e.groundEnabled && hasBox && !m_s.graph.empty();
    rt.groundShadowOnly = e.groundShadowOnly;
    rt.groundColor = e.groundColor;
    rt.groundRoughness = e.groundRoughness;
    if (rt.ground) rt.groundQuad = placeGroundUnder(box);
    const bool groundInEnv = rt.ground && !rt.groundShadowOnly;

    const SkyParams& s = e.sky;
    char key[1400];
    std::snprintf(key, sizeof(key), "%d|%s|%g %g %g|%g %g %g|%g|%g|%g %g %g %g %g %g %g %d|%d %g %g %d %g %g %g|%d %g %g %g",
                  static_cast<int>(e.kind), e.hdrPath.c_str(), e.zenith.r, e.zenith.g, e.zenith.b, e.horizon.r, e.horizon.g,
                  e.horizon.b, e.rotationDeg, e.intensity, s.sunElevationDeg, s.sunAzimuthDeg, s.turbidity, s.ozone,
                  s.groundAlbedo, s.sunSizeDeg, s.sunStrength, s.width, e.skyFromLocation ? 1 : 0, e.latitude, e.longitude,
                  e.dayOfYear, e.hour, e.utcOffset, e.northOffsetDeg, groundInEnv ? 1 : 0, e.groundColor.r, e.groundColor.g,
                  e.groundColor.b);
    if (!rt.env || m_rtEnvKey != key) {
        const auto light = buildEnvironment(e, m_s.envCache);
        rt.env = light ? std::make_shared<const RealtimeEnvironment>(
                             bakeRealtimeEnvironment(*light, 1024, groundInEnv ? e.groundColor : Color3f(-1.0f)))
                       : nullptr;
        m_rtEnvKey = key;
    }
    const uint64_t lutGen = m_s.settings.tmo == ToneMapOperator::Ocio ? ocioViewGeneration() : 0;
    if (!rt.lut || m_rtLutOp != static_cast<int>(m_s.settings.tmo) || m_rtLutGen != lutGen) {
        rt.lut = std::make_shared<const ToneLut>(buildToneLut(m_s.settings.tmo));
        m_rtLutOp = static_cast<int>(m_s.settings.tmo);
        m_rtLutGen = lutGen;
    }
    rt.exposure = std::exp2(m_s.settings.displayEV());
    whiteBalanceMatrix(m_s.imager.whiteBalanceK, m_s.imager.tint, rt.whiteBalance);
    rt.imager = m_s.imager;
    rt.background = static_cast<int>(e.background.mode);
    rt.backgroundColor = e.background.color;

    // Işıklar (+ fiziksel gökte güneş) + IES 1B profil atlası. Zeminin ışıklardan aldığı pay (alt yarıküre radyansı):
    // güneşsiz liste (güneş pişirilen ortamda zaten var), zeminde 9 noktanın ortalaması.
    static const RealtimeEnvironment kNoEnv;
    rt.lights = packRealtimeLights(m_s.lights, rt.env ? *rt.env : kNoEnv, box);
    RealtimeIesAtlas atlas = buildIesAtlas(rt.lights);
    rt.iesAtlas = atlas.slices > 0 ? std::make_shared<const RealtimeIesAtlas>(std::move(atlas)) : nullptr;
    rt.groundExtra = Color3f(0.0f);
    if (groundInEnv) {
        const auto noSun = packRealtimeLights(m_s.lights, kNoEnv, box);
        const Vec3f c = box.centroid();
        const float y = rt.groundQuad.corner.y, R = 0.5f * (box.pMax - box.pMin).length();
        Color3f E(0.0f);
        for (int i = 0; i < 9; ++i) {
            const float a = static_cast<float>(i) * TWO_PI / 8.0f;
            const Vec3f p = i == 0 ? Vec3f(c.x, y, c.z) : Vec3f(c.x + R * std::cos(a), y, c.z + R * std::sin(a));
            E += realtimeIrradiance(noSun, p, Vec3f(0, 1, 0));
        }
        rt.groundExtra = e.groundColor * E * (INV_PI / 9.0f);
    }

    // Temas gölgesi: nesnelerin zemindeki izleri. En üst düzey düğümler; grup ise bir alt düzeyi
    // (içe aktarılmış bir modelin parçaları ayrı izler bıraksın). Büyükten küçüğe en çok 32.
    rt.footprints.clear();
    rt.footprintGaps.clear();
    if (rt.ground) {
        struct Fp {
            Vec4f f;
            float gap, size;
        };
        std::vector<Fp> fps;
        auto add = [&](const SceneNode& n) {
            if (!n.visible) return;
            const AABB b = SceneGraph::nodeWorldBounds(n);
            if (!(b.pMin.x <= b.pMax.x)) return;
            const Vec3f ctr = b.centroid(), half = (b.pMax - b.pMin) * 0.5f;
            fps.push_back({Vec4f(ctr.x, ctr.z, half.x, half.z), b.pMin.y - rt.groundQuad.corner.y, std::max(half.x, half.z)});
        };
        for (const auto& c : m_s.graph.root()->children) {
            if (!c->visible) continue;
            if (c->type == SceneNodeType::Group && !c->children.empty())
                for (const auto& cc : c->children) add(*cc);
            else
                add(*c);
        }
        std::sort(fps.begin(), fps.end(), [](const Fp& a, const Fp& b) { return a.size > b.size; });
        for (size_t i = 0; i < fps.size() && i < 32; ++i) {
            rt.footprints.push_back(fps[i].f);
            rt.footprintGaps.push_back(fps[i].gap);
        }
    }
}

// Kompozisyon kılavuzları ve çıktı kadrajı. Kamera dikey görüş açısını korur: çıktı ile viewport'un
// yüksekliği ortaktır, genişlik çıktının en-boy oranından gelir. Çıktı viewport'tan darsa yanlar
// karartılır; genişse kadraj taşar (kılavuzlar yine çıktıya göre çizilir, viewport'ta kırpılır).
void Application::drawCompositionGuides(const ImVec2& origin, const ImVec2& size) {
    if ((m_s.compositionGuide == 0 && !m_s.showOutputFrame) || size.x < 8.0f || size.y < 8.0f) return;
    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 end(origin.x + size.x, origin.y + size.y);
    dl->PushClipRect(origin, end, true);
    ImVec2 f0 = origin, f1 = end;
    if (m_s.showOutputFrame && m_s.output.width > 0 && m_s.output.height > 0) {
        const float frameW = size.y * static_cast<float>(m_s.output.width) / static_cast<float>(m_s.output.height);
        f0.x = origin.x + (size.x - frameW) * 0.5f;
        f1.x = f0.x + frameW;
        if (frameW < size.x) {
            const ImU32 dim = IM_COL32(0, 0, 0, 150);
            dl->AddRectFilled(origin, ImVec2(f0.x, end.y), dim);
            dl->AddRectFilled(ImVec2(f1.x, origin.y), end, dim);
        }
        dl->AddRect(ImVec2(std::max(f0.x, origin.x), f0.y), ImVec2(std::min(f1.x, end.x), f1.y), ui::col(pal.accent, 0.9f), 0.0f, 0, 1.5f);
        char label[96];
        std::snprintf(label, sizeof(label), "%d × %d%s", m_s.output.width, m_s.output.height,
                      frameW > size.x + 0.5f ? "  (çıktı daha geniş: kenarlarda daha fazlası görünür)" : "");
        const ImVec2 lp(std::max(f0.x, origin.x) + 8.0f, end.y - ImGui::GetFontSize() - 8.0f);
        dl->AddText(ImVec2(lp.x + 1, lp.y + 1), IM_COL32(0, 0, 0, 160), label);
        dl->AddText(lp, ui::col(pal.accent), label);
    }
    const float W = f1.x - f0.x, H = f1.y - f0.y;
    auto at = [&](float fx, float fy) { return ImVec2(f0.x + W * fx, f0.y + H * fy); };
    auto line = [&](const ImVec2& a, const ImVec2& b) {
        dl->AddLine(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 90), 1.0f); // açık zeminde de görünsün
        dl->AddLine(a, b, IM_COL32(255, 255, 255, 150), 1.0f);
    };
    switch (m_s.compositionGuide) {
        case 1: // üçler kuralı
            for (const float t : {1.0f / 3.0f, 2.0f / 3.0f}) {
                line(at(t, 0), at(t, 1));
                line(at(0, t), at(1, t));
            }
            break;
        case 2: { // altın oran ızgarası (1 : 0.618 : 1)
            const float g = 0.381966f;
            for (const float t : {g, 1.0f - g}) {
                line(at(t, 0), at(t, 1));
                line(at(0, t), at(1, t));
            }
            break;
        }
        case 3: // merkez artı köşegenler
            line(at(0.5f, 0), at(0.5f, 1));
            line(at(0, 0.5f), at(1, 0.5f));
            line(at(0, 0), at(1, 1));
            line(at(1, 0), at(0, 1));
            break;
        default: break;
    }
    dl->PopClipRect();
}

void Application::drawViewportOverlay(const ImVec2& origin, const ImVec2& size) {
    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // ── Sol üst: araç çubuğu ──
    // Önce düğmeler (kanal 1), sonra gerçek boyutlarına göre arkalarına kutu (kanal 0):
    // düğme eklenip çıkarılınca genişliği elle hesaplamaya gerek kalmaz.
    const float btn = ImGui::GetFrameHeight() + 2.0f;
    const ImVec2 tb(origin.x + 10.0f, origin.y + 10.0f);
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::SetCursorScreenPos(ImVec2(tb.x + 5.0f, tb.y + 4.0f));
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2, 2));
    // Görüntü modu: ikon + ad + ok; açılır listede tüm modlar ve tel kafes bindirmesi.
    {
        static const char* kModeIcons[kViewModeCount] = {ICON_SPARKLES, ICON_CIRCLE, ICON_CUBOID, ICON_GRID_3X3, ICON_CONTRAST, ICON_GAUGE};
        static const char* kModeHints[kViewModeCount] = {
            "Işın izleme: son görüntü, malzemeler ve ışık",
            "Işın izleme, tüm yüzeyler mat gri: ışık ve formu değerlendirmek için",
            "GPU: anında, gölgesiz; büyük modellerde yerleştirme için",
            "GPU: üçgen ağı (arkadaki çizgiler gizli)",
            "GPU: yüzey yönleri renkli (ters dönmüş yüzleri bulmak için)",
            "GPU: oyun motoru gibi anında PBR — aynı ışıklar, gölge, HDRI yansımaları, dokular. Hızlı "
            "yerleştirme ve animasyon önizlemesi; son görüntü için Render"};
        const int cur = static_cast<int>(m_s.viewMode);
        char label[96];
        std::snprintf(label, sizeof(label), "%s  %s  " ICON_CHEVRON_DOWN, kModeIcons[cur], viewModeName(m_s.viewMode));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8, (btn - ImGui::GetFontSize()) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.bg3);
        if (ImGui::Button(label)) ImGui::OpenPopup("viewmodes");
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar();
        ui::Tooltip("Görüntü modu (Z ile sırayla değiştir)");
        if (ImGui::BeginPopup("viewmodes")) {
            for (const ViewMode m : kViewModeOrder) {
                const int i = static_cast<int>(m);
                char item[96];
                std::snprintf(item, sizeof(item), "%s  %s", kModeIcons[i], viewModeName(m));
                if (ImGui::MenuItem(item, isRasterMode(m) ? "GPU" : nullptr, cur == i, !isRasterMode(m) || m_rasterOk)) setViewMode(m);
                ui::Tooltip(kModeHints[i]);
                if (m == ViewMode::Clay) ImGui::Separator(); // ışın izleme | GPU yardımcı modları
            }
            ImGui::Separator();
            ImGui::MenuItem(ICON_GRID_3X3 "  Tel kafes bindir", nullptr, &m_s.wireOverlay,
                            m_rasterOk && !isRasterMode(m_s.viewMode));
            ui::Tooltip("Render ve Kil görüntüsünün üstüne üçgen ağını çizer");
            ImGui::EndPopup();
        }
    }
    ImGui::SameLine(0, 10);
    if (ui::IconButton(ICON_MOUSE_POINTER_2, "Seç (Q)", m_s.gizmoOp == 0, btn)) m_s.gizmoOp = 0;
    ImGui::SameLine();
    if (ui::IconButton(ICON_MOVE, "Taşı (W)", m_s.gizmoOp == 1, btn)) m_s.gizmoOp = 1;
    ImGui::SameLine();
    if (ui::IconButton(ICON_ROTATE_3D, "Döndür (E)", m_s.gizmoOp == 2, btn)) m_s.gizmoOp = 2;
    ImGui::SameLine();
    if (ui::IconButton(ICON_SCALE_3D, "Ölçekle (R)", m_s.gizmoOp == 3, btn)) m_s.gizmoOp = 3;
    ImGui::SameLine(0, 10);
    if (ui::IconButton(m_s.gizmoLocal ? ICON_LOCATE_FIXED : ICON_EARTH,
                       m_s.gizmoLocal ? "Eksenler: nesnenin kendi eksenleri (tıkla: dünya)" : "Eksenler: dünya (tıkla: nesnenin kendi eksenleri)",
                       m_s.gizmoLocal, btn))
        m_s.gizmoLocal = !m_s.gizmoLocal;
    ImGui::SameLine();
    if (ui::IconButton(ICON_MAGNET, m_s.snap ? "Adımlı hareket açık (Ctrl basılıyken serbest)" : "Adımlı hareket (Ctrl basılı tutarak da olur)",
                       m_s.snap, btn))
        m_s.snap = !m_s.snap;
    ImGui::SameLine();
    if (ui::IconButton(ICON_DOWNLOAD, m_s.surfaceSnap ? "Yüzeye oturarak taşıma açık: seçili nesneyi sürükleyin, imlecin altındaki yüzeye oturur"
                                                      : "Yüzeye oturarak taşı: seçili nesne sürüklenince altındaki yüzeye (nesne, zemin) oturur",
                       m_s.surfaceSnap, btn)) {
        m_s.surfaceSnap = !m_s.surfaceSnap;
        if (m_s.surfaceSnap && m_s.gizmoOp > 1) m_s.gizmoOp = 1;
    }
    ImGui::SameLine(0, 10);
    if (ui::IconButton(ICON_FOCUS, "Seçime odaklan (F)", false, btn)) frameSelection();
    ImGui::SameLine();
    if (ui::IconButton(ICON_CAMERA, "Kamera açıları", false, btn)) ImGui::OpenPopup("campresets");
    if (ImGui::BeginPopup("campresets")) {
        if (ImGui::MenuItem("Ön", "1")) applyCameraPreset("front");
        if (ImGui::MenuItem("Yan", "2")) applyCameraPreset("side");
        if (ImGui::MenuItem("Üst", "3")) applyCameraPreset("top");
        if (ImGui::MenuItem("Dörtte üç", "4")) applyCameraPreset("three_quarter");
        if (ImGui::MenuItem("Alçak açı")) applyCameraPreset("low");
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ui::IconButton(ICON_ORBIT, "Turntable önizleme (T)", m_s.camera.turntable, btn)) m_s.camera.turntable = !m_s.camera.turntable;
    if (!isRasterMode(m_s.viewMode)) {
        ImGui::SameLine(0, 10);
        if (ui::IconButton(ICON_WAND_SPARKLES, denoiseAvailable() ? "Gürültü giderme (OIDN)" : "OIDN bulunamadı", m_s.denoise, btn))
            m_s.denoise = !m_s.denoise;
        ImGui::SameLine();
        if (ui::IconButton(ICON_REFRESH_CW, "Önizlemeyi yeniden başlat (F5)", false, btn)) m_s.viewport.restart(false);
    }
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    {
        const ImVec2 gMax = ImGui::GetItemRectMax();
        dl->ChannelsSetCurrent(0);
        const ImVec2 bMax(gMax.x + 5.0f, gMax.y + 4.0f);
        dl->AddRectFilled(tb, bMax, ui::col(pal.bg1, 0.9f), 8.0f);
        dl->AddRect(tb, bMax, ui::col(pal.border), 8.0f);
        dl->ChannelsMerge();
    }

    // ── Sağ üst: canlı stüdyo HUD rozeti (cihaz, M örnek/sn, VRAM, Guiding/MB/OIDN) ──
    const ViewportStats st = m_s.viewport.stats();
    char line1[128], line2[192];
    if (isRasterMode(m_s.viewMode)) {
        std::snprintf(line1, sizeof(line1), "%s", viewModeName(m_s.viewMode));
        if (m_s.viewMode == ViewMode::Realtime) {
            std::snprintf(line2, sizeof(line2), "GPU v2 (LTC·GTAO·SSR)  •  %s üçgen", ui::formatCount(m_rasterTris).c_str());
        } else {
            std::snprintf(line2, sizeof(line2), "GPU  •  %s üçgen", ui::formatCount(m_rasterTris).c_str());
        }
    } else {
        std::string backend = st.deviceKind.empty() ? "CPU" : st.deviceKind;
        if (!st.gpuModeLabel.empty()) backend += " " + st.gpuModeLabel;
        if (st.targetSpp > 0) {
            if (st.msamplesPerSec > 0.01)
                std::snprintf(line1, sizeof(line1), "%d / %d örnek  •  %.1f M örnek/sn", st.spp, st.targetSpp, st.msamplesPerSec);
            else
                std::snprintf(line1, sizeof(line1), "%d / %d örnek", st.spp, st.targetSpp);
        } else {
            if (st.msamplesPerSec > 0.01)
                std::snprintf(line1, sizeof(line1), "%d örnek  •  %.1f M örnek/sn", st.spp, st.msamplesPerSec);
            else
                std::snprintf(line1, sizeof(line1), "%d örnek", st.spp);
        }
        std::string sub = backend + "  •  " + ui::formatDuration(st.seconds);
        if (st.deviceMemoryBytes > 0 && st.deviceKind != "CPU") {
            char vram[32];
            std::snprintf(vram, sizeof(vram), "  •  %.1f GB",
                          static_cast<double>(st.deviceMemoryBytes) / (1024.0 * 1024.0 * 1024.0));
            sub += vram;
        }
        if (st.pathGuiding) sub += "  •  Guiding";
        if (st.motionBlur) sub += "  •  MB";
        if (st.interactive) sub += "  •  hareket";
        else if (st.denoised) sub += "  •  OIDN";
        if (m_s.viewMode == ViewMode::Clay) sub += "  •  kil";
        std::snprintf(line2, sizeof(line2), "%s", sub.c_str());
    }
    const ImVec2 t1 = ImGui::CalcTextSize(line1);
    const ImVec2 t2 = ImGui::CalcTextSize(line2);
    const float boxW = std::max(t1.x, t2.x) + 44.0f;
    const float boxH = t1.y + t2.y + 12.0f;
    const ImVec2 bp(origin.x + size.x - boxW - 10.0f, origin.y + 10.0f);
    dl->AddRectFilled(bp, ImVec2(bp.x + boxW, bp.y + boxH), ui::col(pal.bg1, 0.9f), 8.0f);
    dl->AddRect(bp, ImVec2(bp.x + boxW, bp.y + boxH), ui::col(pal.border), 8.0f);
    // İlerleme halkası: hedef varsa doluluk, sınırsızsa dönen yay; GPU modunda dolu yeşil daire.
    const ImVec2 rc(bp.x + 17.0f, bp.y + boxH * 0.5f);
    const float rr = 7.5f;
    dl->AddCircle(rc, rr, ui::col(pal.bg3), 32, 2.5f);
    if (isRasterMode(m_s.viewMode)) {
        dl->AddCircleFilled(rc, rr - 2.0f, ui::col(pal.success), 24);
    } else if (st.targetSpp > 0) {
        const float f = std::clamp(static_cast<float>(st.spp) / static_cast<float>(st.targetSpp), 0.0f, 1.0f);
        dl->PathArcTo(rc, rr, -PI * 0.5f, -PI * 0.5f + TWO_PI * f, 32);
        dl->PathStroke(ui::col(st.converged ? pal.success : pal.accent), 0, 3.0f);
    } else {
        const float a = static_cast<float>(ImGui::GetTime()) * 4.0f;
        dl->PathArcTo(rc, rr, a, a + PI * 0.6f, 16);
        dl->PathStroke(ui::col(pal.accent), 0, 3.0f);
    }
    dl->AddText(ImVec2(bp.x + 32.0f, bp.y + 5.0f), ui::col(pal.text), line1);
    dl->AddText(ImVec2(bp.x + 32.0f, bp.y + 7.0f + t1.y), ui::col(pal.textDim), line2);
    // İstenen cihaz kullanılamadıysa (açılamadı ya da sahnede GPU'nun desteklemediği hacim var) neden.
    if (!isRasterMode(m_s.viewMode) && !st.deviceNote.empty()) {
        const ImVec2 tn = ImGui::CalcTextSize(st.deviceNote.c_str());
        const ImVec2 np(origin.x + size.x - tn.x - 22.0f, bp.y + boxH + 8.0f);
        dl->AddRectFilled(ImVec2(np.x - 8.0f, np.y - 4.0f), ImVec2(np.x + tn.x + 8.0f, np.y + tn.y + 4.0f), ui::col(pal.bg1, 0.9f), 6.0f);
        dl->AddText(np, ui::col(pal.warning), st.deviceNote.c_str());
    }

    // Odak / yansıma / etiket seçme modu ipucu.
    if (m_s.pickFocus || m_s.pickHighlight || m_s.pickPivot || m_s.placingLabel >= 0) {
        const char* msg = m_s.pickPivot
                              ? ICON_CROSSHAIR "  Pivotun olacağı noktaya tıklayın  (Esc: vazgeç)"
                          : m_s.placingLabel >= 0
                              ? ICON_TAG "  Etiketin merkezine tıklayın  (Shift: devam, Esc: vazgeç)"
                          : m_s.pickFocus
                              ? ICON_CROSSHAIR "  Odaklanacak noktaya tıklayın"
                              : ICON_CROSSHAIR "  Parlamanın görüneceği noktaya tıklayın  (Shift: devam, Esc: vazgeç)";
        const ImVec2 ms = ImGui::CalcTextSize(msg);
        const ImVec2 mp(origin.x + (size.x - ms.x) * 0.5f, origin.y + 18.0f);
        dl->AddRectFilled(ImVec2(mp.x - 12, mp.y - 6), ImVec2(mp.x + ms.x + 12, mp.y + ms.y + 6), ui::col(pal.accent), 8.0f);
        dl->AddText(mp, IM_COL32(20, 16, 12, 255), msg);
    }
}

void Application::drawWelcome(const ImVec2& origin, const ImVec2& size) {
    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float w = std::min(460.0f, size.x - 40.0f);
    const float h = 300.0f;
    const ImVec2 p(origin.x + (size.x - w) * 0.5f, origin.y + (size.y - h) * 0.5f);
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ui::col(pal.bg1, 0.94f), 14.0f);
    dl->AddRect(p, ImVec2(p.x + w, p.y + h), ui::col(pal.border), 14.0f);

    // Kesikli bırakma alanı.
    const ImVec2 dz0(p.x + 24, p.y + 24), dz1(p.x + w - 24, p.y + 150);
    for (float x = dz0.x; x < dz1.x; x += 12.0f) {
        dl->AddLine(ImVec2(x, dz0.y), ImVec2(std::min(x + 6.0f, dz1.x), dz0.y), ui::col(pal.textFaint), 1.0f);
        dl->AddLine(ImVec2(x, dz1.y), ImVec2(std::min(x + 6.0f, dz1.x), dz1.y), ui::col(pal.textFaint), 1.0f);
    }
    for (float y = dz0.y; y < dz1.y; y += 12.0f) {
        dl->AddLine(ImVec2(dz0.x, y), ImVec2(dz0.x, std::min(y + 6.0f, dz1.y)), ui::col(pal.textFaint), 1.0f);
        dl->AddLine(ImVec2(dz1.x, y), ImVec2(dz1.x, std::min(y + 6.0f, dz1.y)), ui::col(pal.textFaint), 1.0f);
    }
    ImGui::PushFont(ui::fonts().semibold, ui::fonts().baseSize * 2.0f);
    const ImVec2 is = ImGui::CalcTextSize(ICON_UPLOAD);
    dl->AddText(ImVec2(p.x + (w - is.x) * 0.5f, dz0.y + 22), ui::col(pal.accent), ICON_UPLOAD);
    ImGui::PopFont();
    ImGui::PushFont(ui::fonts().semibold, ui::fonts().baseSize * 1.2f);
    const char* title = "Modelinizi buraya bırakın";
    const ImVec2 ts = ImGui::CalcTextSize(title);
    dl->AddText(ImVec2(p.x + (w - ts.x) * 0.5f, dz0.y + 72), ui::col(pal.text), title);
    ImGui::PopFont();
    const char* sub = "FBX  •  OBJ  •  glTF  •  Alembic      HDR / EXR ortamlar";
    const ImVec2 ss = ImGui::CalcTextSize(sub);
    dl->AddText(ImVec2(p.x + (w - ss.x) * 0.5f, dz0.y + 100), ui::col(pal.textDim), sub);

    const float bw = (w - 48.0f - 16.0f) / 3.0f;
    ImGui::SetCursorScreenPos(ImVec2(p.x + 24, p.y + 176));
    if (ui::PrimaryButton(ICON_BOX "  İçe aktar", ImVec2(bw, 38))) openModelDialog();
    ImGui::SameLine(0, 8);
    if (ui::GhostButton(ICON_SPARKLES "  Örnek sahne", ImVec2(bw, 38))) loadSampleScene();
    ImGui::SameLine(0, 8);
    if (ui::GhostButton(ICON_FOLDER_OPEN "  Proje aç", ImVec2(bw, 38))) openProjectDialog();
    ImGui::SetCursorScreenPos(ImVec2(p.x + 24, p.y + 232));
    ImGui::PushTextWrapPos(p.x + w - 24.0f - ImGui::GetWindowPos().x); // pencereye göreli
    ImGui::TextColored(pal.textFaint, "İpucu: Kütüphaneden bir malzemeyi parçanın üzerine sürükleyin, "
                                      "ortamı değiştirmek için bir HDRI'a tıklayın, Ctrl+P ile render alın.");
    ImGui::PopTextWrapPos();
}

} // namespace photon
