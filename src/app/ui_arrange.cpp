// ui_arrange.cpp — Sahneye yerleştirme araçları: seçilince viewport'un altında çıkan etiketli hızlı
// çubuk (zemine oturt, hizala, dizi, ölçü, doku ...), Dizi penceresi, ölçü çizgileri, ok tuşlarıyla
// kaydırma, malzeme damlalığı ve kütüphaneden sürüklerken yerin önizlemesi. Hesaplar scene/arrange.h.
#include "app/application.h"
#include "app/ui_common.h"
#include "app/viewport_math.h"
#include "scene/arrange.h"
#include "scene/placement.h"
#include "ui/drag_drop.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace photon {

namespace {

constexpr int kMaxCopies = 2000;

std::string formatLength(float meters) {
    char buf[32];
    const float a = std::abs(meters);
    if (a < 0.01f) std::snprintf(buf, sizeof(buf), "%.1f mm", meters * 1000.0f);
    else if (a < 1.0f) std::snprintf(buf, sizeof(buf), "%.1f cm", meters * 100.0f);
    else std::snprintf(buf, sizeof(buf), "%.2f m", meters);
    return buf;
}

constexpr int kBoxEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};

void drawCorners(const ViewProj& vp, const Vec3f c[8], const ImVec2& origin, const ImVec2& size, ImU32 col, float thickness) {
    ImVec2 s[8];
    bool ok[8];
    for (int i = 0; i < 8; ++i) ok[i] = project(vp, c[i], origin, size, s[i]);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (const auto& e : kBoxEdges)
        if (ok[e[0]] && ok[e[1]]) dl->AddLine(s[e[0]], s[e[1]], col, thickness);
}

void textPill(ImDrawList* dl, const ImVec2& center, const char* text, ImU32 bg, ImU32 fg) {
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 p(center.x - ts.x * 0.5f, center.y - ts.y * 0.5f);
    dl->AddRectFilled(ImVec2(p.x - 6, p.y - 2), ImVec2(p.x + ts.x + 6, p.y + ts.y + 2), bg, 5.0f);
    dl->AddText(p, fg, text);
}

AABB boundsOf(const std::vector<SceneNode*>& nodes) {
    AABB b = AABB::empty();
    for (const SceneNode* n : nodes) b.merge(SceneGraph::nodeWorldBounds(*n));
    return b;
}

bool validBox(const AABB& b) { return b.pMin.x <= b.pMax.x; }

} // namespace

// ── İşlemler ─────────────────────────────────────────────────────────────

void Application::shiftSelection(const Vec3f& delta, unsigned int undoKey) {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty()) return;
    if (undoKey) coalescedUndo(undoKey);
    else pushUndo();
    const Mat4f m = Transform::translate(delta).matrix();
    for (SceneNode* n : nodes) transformNodeWorld(*n, m);
    markDocumentChanged(undoKey != 0);
}

// Neye göre: 0 son seçilen (yerinde kalır), 1 seçimin ortak kutusu, 2 sahnedeki öteki nesneler.
void Application::alignSelection(int axis, int edge) {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty()) return;
    const int mode = nodes.size() < 2 ? 2 : m_s.alignTo;
    AABB ref = AABB::empty();
    const SceneNode* fixed = nullptr;
    if (mode == 0) {
        fixed = m_s.graph.findByUid(m_s.selUid);
        if (!fixed || std::find(nodes.begin(), nodes.end(), fixed) == nodes.end()) fixed = nodes.back();
        ref = SceneGraph::nodeWorldBounds(*fixed);
    } else if (mode == 1) {
        ref = boundsOf(nodes);
    } else {
        for (const auto& c : m_s.graph.root()->children)
            if (std::none_of(nodes.begin(), nodes.end(), [&](const SceneNode* n) { return n == c.get() || SceneGraph::isAncestor(*c, *n); }))
                ref.merge(SceneGraph::nodeWorldBounds(*c));
    }
    if (!validBox(ref)) {
        setStatus("Hizalanacak başka nesne yok", true);
        return;
    }
    pushUndo();
    // Ötekilere göre hizalarken seçim tek parça gibi gider (aralarındaki düzen bozulmaz).
    const AABB all = boundsOf(nodes);
    for (SceneNode* n : nodes) {
        if (n == fixed) continue;
        const Vec3f s = alignShift(mode == 2 ? all : SceneGraph::nodeWorldBounds(*n), ref, axis, static_cast<AlignEdge>(edge));
        transformNodeWorld(*n, Transform::translate(s).matrix());
    }
    markDocumentChanged();
    setStatus(mode == 0 ? "Hizalandı: " + fixed->name + " yerinde kaldı" : "Hizalandı");
}

void Application::distributeSelection(int axis) {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.size() < 3) return;
    std::vector<AABB> boxes;
    for (const SceneNode* n : nodes) boxes.push_back(SceneGraph::nodeWorldBounds(*n));
    const std::vector<Vec3f> shifts = distributeShifts(boxes, axis);
    pushUndo();
    for (size_t i = 0; i < nodes.size(); ++i) transformNodeWorld(*nodes[i], Transform::translate(shifts[i]).matrix());
    markDocumentChanged();
    setStatus("Aralıklar eşitlendi");
}

// Tek nesne kendi ortasında, birden çok nesne ortak ortalarında döner; taban yüksekliği korunur.
void Application::rotateSelection(int axis, float degrees) {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (nodes.empty()) return;
    pushUndo();
    if (nodes.size() == 1) {
        rotateNodeAboutCenter(*nodes.front(), axis, degrees);
    } else {
        const AABB before = boundsOf(nodes);
        const Vec3f c = before.centroid();
        const float a = degrees * DEG_TO_RAD;
        const Transform r = axis == 0 ? Transform::rotateX(a) : axis == 1 ? Transform::rotateY(a) : Transform::rotateZ(a);
        const Mat4f m = (Transform::translate(c) * r * Transform::translate(Vec3f(-c.x, -c.y, -c.z))).matrix();
        for (SceneNode* n : nodes) transformNodeWorld(*n, m);
        const float drop = before.pMin.y - boundsOf(nodes).pMin.y;
        for (SceneNode* n : nodes) transformNodeWorld(*n, Transform::translate(Vec3f(0, drop, 0)).matrix());
    }
    markDocumentChanged();
}

float Application::moveStep() const {
    const AABB all = m_s.graph.worldBounds();
    const float diag = validBox(all) ? (all.pMax - all.pMin).length() : 1.0f;
    return std::pow(10.0f, std::floor(std::log10(std::max(diag, 1e-4f)))) * 0.1f;
}

// Ok tuşları: ekrandaki yöne en yakın dünya ekseninde bir adım (Shift: onda bir), PageUp/Down dikey.
bool Application::handleNudgeKeys() {
    if (m_s.selKind != SelectionKind::Node) return false;
    const auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
    const int dx = (key(ImGuiKey_RightArrow) ? 1 : 0) - (key(ImGuiKey_LeftArrow) ? 1 : 0);
    const int dz = (key(ImGuiKey_UpArrow) ? 1 : 0) - (key(ImGuiKey_DownArrow) ? 1 : 0);
    const int dy = (key(ImGuiKey_PageUp) ? 1 : 0) - (key(ImGuiKey_PageDown) ? 1 : 0);
    if (!dx && !dy && !dz) return false;
    const float step = moveStep() * (ImGui::GetIO().KeyShift ? 0.1f : 1.0f);
    const Vec3f f = m_s.camera.targetVec() - m_s.camera.position();
    // İleri yön yatay düzlemde en yakın eksene yuvarlanır; sağ yön ona diktir.
    const Vec3f fwd = std::abs(f.x) > std::abs(f.z) ? Vec3f(f.x > 0 ? 1.0f : -1.0f, 0, 0) : Vec3f(0, 0, f.z > 0 ? 1.0f : -1.0f);
    const Vec3f right = fwd.cross(Vec3f(0, 1, 0));
    const Vec3f d = right * (step * static_cast<float>(dx)) + fwd * (step * static_cast<float>(dz)) +
                    Vec3f(0, step * static_cast<float>(dy), 0);
    shiftSelection(d, ImGui::GetID("nudge"));
    setStatus("Kaydırıldı: " + formatLength(step) + " adım (Shift: ince)");
    return true;
}

// ── Hızlı çubuk ──────────────────────────────────────────────────────────

void Application::drawQuickBar(const ImVec2& origin, const ImVec2& size) {
    const bool nodeSel = m_s.selKind == SelectionKind::Node && !selectedNodes().empty();
    const bool lightSel = m_s.selKind == SelectionKind::Light;
    if (!nodeSel && !lightSel) return;
    const float bw = 62.0f * m_s.dpiScale, bh = 44.0f * m_s.dpiScale;
    // Dar viewport'ta ikinci derecedeki düğmeler düşer (hepsi menüde ve sağ tıkta da var).
    const float limit = size.x - 2.0f * 120.0f;
    const int fit = std::max(4, static_cast<int>(limit / bw));
    const float y = origin.y + size.y - bh - 18.0f - (m_s.showTimeline ? 88.0f : 0.0f);
    const float x = origin.x + std::max(10.0f, (size.x - m_quickBarW) * 0.5f);

    ui::BeginOverlay(ImVec2(x, y));
    int shown = 0;
    const auto button = [&](const char* icon, const char* caption, const char* tip, bool active = false) {
        if (shown >= fit) return false;
        if (shown++) ImGui::SameLine();
        const bool hit = ui::CaptionButton(icon, caption, tip, active, ImVec2(bw, bh));
        const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        m_overlayButtons.emplace_back(caption, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f));
        return hit;
    };
    if (lightSel) {
        if (button(ICON_TARGET, "Parlama", "Işığın yansımasını modelde tıkladığınız noktaya yerleştirir", m_s.pickHighlight))
            m_s.pickHighlight = !m_s.pickHighlight;
        if (button(ICON_COPY, "Çoğalt", "Işığı çoğaltır (Ctrl+D)")) duplicateSelection();
        if (button(ICON_FOCUS, "Odaklan", "Kamerayı seçime götürür (F)")) frameSelection();
        if (button(ICON_TRASH_2, "Sil", "Işığı siler (Del)")) deleteSelection();
    } else {
        if (button(ICON_ARROW_DOWN_TO_LINE, "Zemine", "Zemine oturtur (G)")) placeSelectionOnGround();
        if (button(ICON_MOUNTAIN_SNOW, "Yüzeye", "Açıkken nesneyi sürükleyin: imlecin altındaki yüzeye oturur (S). Alt: yüzeyin eğimine döner",
                   m_s.surfaceSnap)) {
            m_s.surfaceSnap = !m_s.surfaceSnap;
            if (m_s.surfaceSnap && m_s.gizmoOp > 1) m_s.gizmoOp = 1;
        }
        if (button(ICON_ROTATE_CW, "90° çevir", "Kendi çevresinde 90° döndürür. Shift: ters yöne. Sağ tık: eksen seç"))
            rotateSelection(1, ImGui::GetIO().KeyShift ? -90.0f : 90.0f);
        if (ImGui::BeginPopupContextItem("rotaxis")) {
            if (ImGui::MenuItem("X ekseninde (öne yatır)")) rotateSelection(0, 90.0f);
            if (ImGui::MenuItem("Y ekseninde (çevir)")) rotateSelection(1, 90.0f);
            if (ImGui::MenuItem("Z ekseninde (yana yatır)")) rotateSelection(2, 90.0f);
            ImGui::EndPopup();
        }
        if (button(ICON_ALIGN_CENTER, "Hizala", "Hizala ve eşit aralıklarla dağıt")) ImGui::OpenPopup("align");
        if (button(ICON_COPY, "Çoğalt", "Yanına bir kopya koyar (Ctrl+D)")) duplicateSelection();
        if (button(ICON_LAYOUT_GRID, "Dizi", "Sıra, ızgara ya da çember halinde çoğaltır", m_s.showArray)) m_s.showArray = !m_s.showArray;
        if (button(ICON_VECTOR_SQUARE, "UV", "UV açılımı ve doku yerleşimi penceresi (U)", m_s.showUvEditor))
            m_s.showUvEditor = !m_s.showUvEditor;
        if (button(ICON_SCAN_EYE, "Yalnız bu", "Öteki nesneleri gizler (I). Alt+H hepsini geri getirir")) isolateSelection();
        if (button(ICON_TRASH_2, "Sil", "Seçimi siler (Del)")) deleteSelection();
    }
    const ImVec4 box = ui::EndOverlay("##quickbar");
    m_quickBarW = box.z - box.x;
    if (nodeSel) drawAlignPopup();
}

void Application::drawAlignPopup() {
    if (!ImGui::BeginPopup("align")) return;
    alignMenuItems();
    ImGui::EndPopup();
}

// Hızlı çubuktaki açılır pencere, Düzen menüsü ve sağ tık menüsü aynı içeriği gösterir.
void Application::alignMenuItems() {
    const size_t count = selectedNodes().size();
    ImGui::PushFont(ui::fonts().semibold, 0.0f);
    ImGui::TextUnformatted("Hizala");
    ImGui::PopFont();
    if (count > 1) {
        static const char* kRef[] = {"Son seçilene", "Birbirine", "Sahneye"};
        ui::Segmented("alignto", &m_s.alignTo, kRef, 3, 300.0f);
        ui::Tooltip("Son seçilene: o nesne yerinde kalır. Birbirine: seçimin ortak kutusu. Sahneye: seçilmeyen nesneler");
    } else {
        ui::Hint("Sahnedeki öteki nesnelere göre");
    }
    static const char* kRows[3] = {"X", "Y", "Z"};
    static const char* kNames[3][3] = {{"Sol", "Orta", "Sağ"}, {"Alt", "Orta", "Üst"}, {"Arka", "Orta", "Ön"}};
    for (int a = 0; a < 3; ++a) {
        ImGui::PushID(a);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ui::palette().textDim, "%s", kRows[a]);
        for (int e = 0; e < 3; ++e) {
            ImGui::SameLine(28.0f + 92.0f * static_cast<float>(e));
            ImGui::PushID(e);
            if (ui::GhostButton(kNames[a][e], ImVec2(88, 0))) alignSelection(a, e);
            ImGui::PopID();
        }
        ImGui::PopID();
    }
    ImGui::Separator();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Eşit aralık");
    ImGui::BeginDisabled(count < 3);
    static const char* kAxes[] = {"X boyunca", "Y boyunca", "Z boyunca"};
    for (int a = 0; a < 3; ++a) {
        if (a) ImGui::SameLine(0, 4);
        if (ui::GhostButton(kAxes[a], ImVec2(97, 0))) distributeSelection(a);
    }
    ImGui::EndDisabled();
    if (count < 3) ui::Hint("Dağıtmak için en az üç nesne seçin (Ctrl+tık)");
}

// ── Dizi ─────────────────────────────────────────────────────────────────

void Application::drawArrayWindow(const ImVec2& origin, const ImVec2& size) {
    const std::vector<SceneNode*> nodes = selectedNodes();
    if (!m_s.showArray) {
        m_arrayFor = 0;
        return;
    }
    if (m_s.selKind != SelectionKind::Node || nodes.empty()) {
        m_s.showArray = false;
        return;
    }
    const AABB box = boundsOf(nodes);
    if (!validBox(box)) return;
    const Vec3f dim = box.pMax - box.pMin;
    const float biggest = std::max({dim.x, dim.y, dim.z, 1e-4f});
    ArraySpec& s = m_arraySpec;
    if (m_arrayFor != m_s.selUid) { // yeni nesne: aralık ve yarıçap onun boyundan
        m_arrayFor = m_s.selUid;
        s.gap = biggest * 0.25f;
        s.radius = biggest * 2.0f;
    }

    ImGui::SetNextWindowPos(ImVec2(origin.x + 12.0f, origin.y + 64.0f), ImGui::GetFrameCount() < 10 ? ImGuiCond_Always : ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(330.0f, 0.0f));
    bool open = true;
    const std::vector<Mat4f> xf = [&] {
        ArraySpec c = s;
        return c.total() <= kMaxCopies ? arrayTransforms(c, box) : std::vector<Mat4f>{};
    }();
    if (ImGui::Begin(ICON_LAYOUT_GRID "  Dizi###array", &open,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings)) {
        int mode = static_cast<int>(s.mode);
        static const char* kModes[] = {"Sıra", "Izgara", "Çember"};
        if (ui::Segmented("mode", &mode, kModes, 3)) s.mode = static_cast<ArraySpec::Mode>(mode);
        if (ui::BeginProps("arr", 0.36f)) {
            if (s.mode == ArraySpec::Mode::Grid) {
                ui::Prop("Yan yana", "X yönündeki adet");
                ui::SliderI("##nx", &s.count, 1, 40);
                ui::Prop("Arka arkaya", "Z yönündeki adet");
                ui::SliderI("##nz", &s.countZ, 1, 40);
            } else {
                ui::Prop("Adet", "Seçili nesne dahil toplam");
                ui::SliderI("##n", &s.count, 2, 100);
            }
            if (s.mode == ArraySpec::Mode::Circle) {
                ui::Prop("Yarıçap");
                ui::SliderF("##rad", &s.radius, biggest * 0.1f, biggest * 20.0f, "%.3f m", ImGuiSliderFlags_Logarithmic);
                ui::Prop("Açı", "360 = tam tur");
                ui::SliderF("##ang", &s.angle, -360.0f, 360.0f, "%.0f°");
                ui::Prop("Merkeze göre dön", "Kopyalar çemberin çevresinde döner (sandalyeler, yapraklar)");
                ui::Toggle("face", &s.faceOut);
            } else {
                if (s.mode == ArraySpec::Mode::Line) {
                    ui::Prop("Yön");
                    static const char* kAxes[] = {"X", "Y (üst üste)", "Z"};
                    ui::Segmented("axis", &s.axis, kAxes, 3);
                }
                ui::Prop("Boşluk", "Komşu nesneler arasındaki mesafe; 0 = değer, eksi = üst üste biner");
                ui::SliderF("##gap", &s.gap, -biggest, biggest * 4.0f, "%.3f m");
            }
            ui::Prop("Rastgele dönüş", "Her kopya farklı yöne bakar: doğal görünüm");
            ui::SliderF("##jr", &s.jitterRotation, 0.0f, 180.0f, "± %.0f°");
            ui::Prop("Rastgele boy");
            float pct = s.jitterScale * 100.0f;
            if (ui::SliderF("##js", &pct, 0.0f, 80.0f, "± %%%.0f")) s.jitterScale = pct * 0.01f;
            ui::EndProps();
        }
        if (s.jitterRotation > 0.0f || s.jitterScale > 0.0f)
            if (ui::GhostButton(ICON_REFRESH_CW "  Başka bir rastgele diziliş", ImVec2(-1, 0))) ++s.seed;
        ImGui::Spacing();
        char label[64];
        std::snprintf(label, sizeof(label), "%zu kopya oluştur", xf.size() * nodes.size());
        ImGui::BeginDisabled(xf.empty());
        if (ui::PrimaryButton(label, ImVec2(-1, 0))) applyArray(xf);
        ImGui::EndDisabled();
        if (s.total() > kMaxCopies) ui::Hint("En çok 2000 kopya");
        else ui::Hint("Kopyalar geometriyi ve malzemeyi paylaşır: bellek artmaz, birini boyayınca hepsi değişir.");
    }
    ImGui::End();
    if (!open) m_s.showArray = false;

    // Kopyaların yeri viewport'ta kutularla gösterilir; uygulanana dek sahne değişmez.
    if (!m_s.showArray) return;
    const ViewProj vp = viewProj(m_s.camera, size.x / size.y);
    std::vector<OrientedBox> boxes;
    for (const SceneNode* n : nodes) boxes.push_back(nodeOrientedBox(*n));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);
    size_t drawn = 0;
    for (const Mat4f& m : xf)
        for (const OrientedBox& b : boxes) {
            if (!b.valid() || ++drawn > 1500) continue;
            Vec3f c[8];
            for (int i = 0; i < 8; ++i) {
                const Vec3f p = b.corner(i);
                const Vec4f q = m * Vec4f(p.x, p.y, p.z, 1.0f);
                c[i] = Vec3f(q.x, q.y, q.z);
            }
            drawCorners(vp, c, origin, size, ui::col(ui::palette().accent, 0.6f), 1.2f);
        }
    dl->PopClipRect();
}

// ── Bindirmeler: ölçüler, hizalama kılavuzları, damlalık, bırakma yeri ────

void Application::drawArrangeOverlays(const ImVec2& origin, const ImVec2& size, bool hovered) {
    const ui::Palette& pal = ui::palette();
    const ViewProj vp = viewProj(m_s.camera, size.x / size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);

    const std::vector<SceneNode*> nodes = m_s.selKind == SelectionKind::Node ? selectedNodes() : std::vector<SceneNode*>{};
    if (m_s.showDimensions && !nodes.empty()) {
        OrientedBox b;
        if (nodes.size() == 1) b = nodeOrientedBox(*nodes.front());
        else b.local = boundsOf(nodes);
        ImVec2 s[8];
        bool ok = b.valid();
        Vec3f c[8];
        ImVec2 mid(0, 0);
        for (int i = 0; i < 8 && ok; ++i) {
            c[i] = b.corner(i);
            ok = project(vp, c[i], origin, size, s[i]);
            mid = ImVec2(mid.x + s[i].x / 8.0f, mid.y + s[i].y / 8.0f);
        }
        // Her eksenin dört kenarından ekranda nesnenin en dışında kalanı ölçülendirilir.
        for (int a = 0; a < 3 && ok; ++a) {
            int best = -1;
            float bestScore = -1e30f;
            for (int e = a * 4; e < a * 4 + 4; ++e) {
                const ImVec2 p = s[kBoxEdges[e][0]], q = s[kBoxEdges[e][1]];
                const float len = std::max(1e-3f, std::hypot(q.x - p.x, q.y - p.y));
                const float dist = std::abs((q.x - p.x) * (mid.y - p.y) - (q.y - p.y) * (mid.x - p.x)) / len;
                const float score = dist + 0.35f * ((p.y + q.y) * 0.5f - mid.y); // altta olan yeğlenir
                if (score > bestScore) bestScore = score, best = e;
            }
            const ImVec2 p = s[kBoxEdges[best][0]], q = s[kBoxEdges[best][1]];
            const float len = std::hypot(q.x - p.x, q.y - p.y);
            if (len < 12.0f) continue;
            ImVec2 n(-(q.y - p.y) / len, (q.x - p.x) / len);
            const ImVec2 em((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f);
            if ((em.x - mid.x) * n.x + (em.y - mid.y) * n.y < 0.0f) n = ImVec2(-n.x, -n.y);
            const float off = 20.0f;
            const ImVec2 p2(p.x + n.x * off, p.y + n.y * off), q2(q.x + n.x * off, q.y + n.y * off);
            const ImU32 col = IM_COL32(255, 255, 255, 220), dark = IM_COL32(0, 0, 0, 130);
            for (int pass = 0; pass < 2; ++pass) {
                const ImU32 k = pass ? col : dark;
                const float w = pass ? 1.3f : 3.0f;
                dl->AddLine(ImVec2(p.x + n.x * 4, p.y + n.y * 4), ImVec2(p2.x + n.x * 5, p2.y + n.y * 5), k, w);
                dl->AddLine(ImVec2(q.x + n.x * 4, q.y + n.y * 4), ImVec2(q2.x + n.x * 5, q2.y + n.y * 5), k, w);
                dl->AddLine(p2, q2, k, w);
            }
            const float value = (c[kBoxEdges[best][1]] - c[kBoxEdges[best][0]]).length();
            textPill(dl, ImVec2((p2.x + q2.x) * 0.5f, (p2.y + q2.y) * 0.5f), formatLength(value).c_str(), ui::col(pal.bg0, 0.92f), ui::col(pal.text));
        }
    }

    // Taşırken yapışılan hizalar: iki nesneyi hizalanan koordinatta birleştiren çizgi.
    for (const auto& g : m_snapLines) {
        ImVec2 a, b;
        if (!project(vp, g.a, origin, size, a) || !project(vp, g.b, origin, size, b)) continue;
        dl->AddLine(a, b, IM_COL32(0, 0, 0, 120), 3.5f);
        dl->AddLine(a, b, ui::col(pal.success), 1.6f);
        dl->AddCircleFilled(a, 3.5f, ui::col(pal.success));
        dl->AddCircleFilled(b, 3.5f, ui::col(pal.success));
    }

    if (m_s.materialPick && hovered) {
        const ImVec2 mp = ImGui::GetIO().MousePos;
        const std::string text = m_s.materialPick == 1 ? std::string(ICON_PIPETTE "  Malzemesini almak için tıklayın")
                                                       : ICON_PAINTBRUSH "  Sür: " + m_pickedName;
        const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
        textPill(dl, ImVec2(mp.x + 18.0f + ts.x * 0.5f, mp.y + 20.0f), text.c_str(), ui::col(pal.bg0, 0.92f), ui::col(pal.accent));
    }
    dl->PopClipRect();
}

// Kütüphaneden şekil ya da model sürüklenirken bırakılacağı yer: şekilde gerçek boyda kutu, modelde
// (boyu yüklenmeden bilinmez) yüzeye yatık halka.
void Application::drawDropGhost(const ImVec2& origin, const ImVec2& size, float u, float v) {
    const ImGuiPayload* peek = ImGui::GetDragDropPayload();
    if (!peek) return;
    const bool prim = peek->IsDataType(kPayloadPrimitive), model = peek->IsDataType(kPayloadModel);
    if (!prim && !model) return;
    Vec3f hit, n(0, 1, 0);
    if (!pickAt(u, v, &hit, &n)) return;
    const ViewProj vp = viewProj(m_s.camera, size.x / size.y);
    const float typical = typicalObjectSize(m_s.graph);
    const float s = typical > 0.0f ? typical : 1.0f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 col = ui::col(ui::palette().accent, 0.95f);
    if (prim) {
        int kind = 0;
        std::memcpy(&kind, peek->Data, sizeof(kind));
        static std::shared_ptr<TriangleMesh> meshes[kPrimitiveCount];
        if (kind < 0 || kind >= kPrimitiveCount) return;
        if (!meshes[kind]) meshes[kind] = makePrimitiveMesh(static_cast<PrimitiveKind>(kind));
        const AABB b = meshes[kind]->bounds();
        Vec3f c[8];
        for (int i = 0; i < 8; ++i)
            c[i] = hit + Vec3f(i & 1 ? b.pMax.x : b.pMin.x, i & 2 ? b.pMax.y : b.pMin.y, i & 4 ? b.pMax.z : b.pMin.z) * s;
        drawCorners(vp, c, origin, size, IM_COL32(0, 0, 0, 120), 3.5f);
        drawCorners(vp, c, origin, size, col, 1.6f);
        return;
    }
    const Vec3f t = (std::abs(n.y) < 0.9f ? Vec3f(0, 1, 0) : Vec3f(1, 0, 0)).cross(n).normalized(), b = n.cross(t);
    for (int pass = 0; pass < 2; ++pass)
        for (const float r : {0.5f, 0.12f}) {
            ImVec2 prev;
            bool have = false;
            for (int i = 0; i <= 48; ++i) {
                const float a = 2.0f * PI * static_cast<float>(i) / 48.0f;
                ImVec2 q;
                const bool ok = project(vp, hit + (t * std::cos(a) + b * std::sin(a)) * (r * s), origin, size, q);
                if (ok && have) dl->AddLine(prev, q, pass ? col : IM_COL32(0, 0, 0, 120), pass ? 1.8f : 3.6f);
                prev = q;
                have = ok;
            }
        }
}

// ── Malzeme damlalığı ────────────────────────────────────────────────────

void Application::toggleMaterialPicker() {
    m_s.materialPick = m_s.materialPick ? 0 : 1;
    m_pickedMaterial.reset();
    if (m_s.materialPick) {
        m_s.textureTool = false;
        setStatus("Damlalık: malzemesini almak istediğiniz parçaya tıklayın (Esc ile kapanır)");
    }
}

void Application::materialPickerClick(uint64_t uid, bool independent) {
    SceneNode* n = m_s.graph.findByUid(uid);
    if (!n || !n->material) {
        setStatus("Damlalık için modelin üzerine tıklayın", true);
        return;
    }
    if (m_s.materialPick == 1 || !m_pickedMaterial) {
        m_pickedMaterial = n->material;
        m_pickedName = n->name;
        m_s.materialPick = 2;
        setStatus("Malzeme alındı: " + n->name + ". Sürmek için başka parçalara tıklayın (Alt: bağımsız kopya, Esc: bitir)");
        return;
    }
    if (n->material == m_pickedMaterial) return;
    pushUndo();
    n->material = independent ? cloneMaterial(*m_pickedMaterial) : m_pickedMaterial;
    markDocumentChanged();
    setStatus(m_pickedName + " malzemesi → " + n->name + (independent ? " (bağımsız kopya)" : ""));
}

} // namespace photon
