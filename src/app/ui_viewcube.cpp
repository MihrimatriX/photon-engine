// ui_viewcube.cpp — Yön küpü (viewport'un sağ alt köşesi).
//
// Küpün görünen yüzleri 3×3 hücreye bölünür: orta hücre yüzün kendisi, kenar hücreleri iki yüzün arası,
// köşe hücreleri üç yüzün arasıdır (toplam 26 yön). Tıklanan yöne kamera hedefin çevresinde yumuşakça
// döner, uzaklık ve kadraj değişmez. Küpü sürüklemek sahneyi döndürür (CAD programlarındaki gibi).
#include "app/application.h"
#include "app/ui_common.h"
#include "ui/widgets.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace photon {

namespace {

struct CubeFace {
    const char* name;
    Vec3f n, u, v; ///< dışa normal, yazının sağı, yazının aşağısı
};

const CubeFace kFaces[6] = {
    {"Ön", {0, 0, 1}, {1, 0, 0}, {0, -1, 0}},  {"Arka", {0, 0, -1}, {-1, 0, 0}, {0, -1, 0}},
    {"Sağ", {1, 0, 0}, {0, 0, -1}, {0, -1, 0}}, {"Sol", {-1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
    {"Üst", {0, 1, 0}, {1, 0, 0}, {0, 0, 1}},   {"Alt", {0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
};

constexpr float kCell = 0.56f; ///< orta hücrenin yarı genişliği (yüzün yarısı = 1)

int cellOf(float t) { return t < -kCell ? -1 : t > kCell ? 1 : 0; }
bool same(const Vec3f& a, const Vec3f& b) { return (a - b).lengthSquared() < 0.01f; }

ImVec4 mix(const ImVec4& a, const ImVec4& b, float t, float alpha) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, alpha);
}

} // namespace

void Application::drawViewCube(const ImVec2& origin, const ImVec2& size) {
    OrbitCamera& cam = m_s.camera;
    CameraTurn& turn = m_cameraTurn;

    // Süren dönüş: kamerayı bu arada başkası oynattıysa (fare, kısayol, çekim) bırakılır.
    if (turn.t < 1.0f) {
        if (cam.theta != turn.theta || cam.phi != turn.phi) {
            turn.t = 1.0f;
        } else {
            turn.t = std::min(1.0f, turn.t + ImGui::GetIO().DeltaTime / 0.28f);
            const float s = turn.t * turn.t * (3.0f - 2.0f * turn.t);
            cam.theta = turn.theta = turn.theta0 + (turn.theta1 - turn.theta0) * s;
            cam.phi = turn.phi = turn.phi0 + (turn.phi1 - turn.phi0) * s;
        }
    }

    const float dpi = m_s.dpiScale;
    const float half = 23.0f * dpi, reach = half * 1.75f;
    const ImVec2 mid(origin.x + size.x - reach - 14.0f * dpi,
                     origin.y + size.y - reach - 10.0f * dpi - (m_s.showTimeline ? 88.0f : 0.0f));
    if (size.x < 260.0f * dpi || size.y < 200.0f * dpi) return;

    const Vec3f toEye = (cam.position() - cam.targetVec()).normalized();
    const Vec3f right = Vec3f(0, 1, 0).cross(toEye).normalized();
    const Vec3f up = toEye.cross(right);
    const auto flat = [&](const Vec3f& d) { return ImVec2(d.dot(right) * half, -d.dot(up) * half); };

    // İmlecin altındaki yön (sıfır: yok).
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    Vec3f hot(0.0f);
    for (const CubeFace& f : kFaces) {
        if (f.n.dot(toEye) <= 0.02f) continue;
        const ImVec2 c = flat(f.n), a = flat(f.u), b = flat(f.v);
        const float det = a.x * b.y - a.y * b.x;
        if (std::abs(det) < 1e-3f) continue;
        const float px = mouse.x - mid.x - c.x, py = mouse.y - mid.y - c.y;
        const float s = (px * b.y - py * b.x) / det, t = (a.x * py - a.y * px) / det;
        if (std::abs(s) <= 1.0f && std::abs(t) <= 1.0f) hot = f.n + f.u * static_cast<float>(cellOf(s)) + f.v * static_cast<float>(cellOf(t));
    }
    bool hovered = false;
    if (!same(hot, Vec3f(0.0f)) || m_cubeHeld) {
        ImGui::SetCursorScreenPos(ImVec2(mid.x - reach, mid.y - reach));
        ImGui::SetNextItemAllowOverlap();
        const bool clicked = ImGui::InvisibleButton("##viewcube", ImVec2(reach * 2.0f, reach * 2.0f));
        hovered = ImGui::IsItemHovered() || ImGui::IsItemActive();
        m_cubeHeld = ImGui::IsItemActive();
        if (ImGui::IsItemActivated()) m_cubeDragged = false;
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f)) {
            m_cubeDragged = true;
            turn.t = 1.0f;
            const ImVec2 d = ImGui::GetIO().MouseDelta;
            cam.orbit(d.x * 1.6f, d.y * 1.6f);
        }
        if (m_cubeDragged && ImGui::IsItemActive()) hot = Vec3f(0.0f);
        if (clicked && !m_cubeDragged && !same(hot, Vec3f(0.0f))) turnCameraTo(hot);
        if (hovered && !same(hot, Vec3f(0.0f)) && !ImGui::IsItemActive()) {
            std::string tip;
            for (const CubeFace& f : kFaces)
                if (f.n.dot(hot) > 0.5f) tip += (tip.empty() ? "" : " + ") + std::string(f.name);
            ui::Tooltip((tip + "\nTıkla: bu yönden bak  ·  Sürükle: döndür").c_str());
        }
    }

    const ui::Palette& pal = ui::palette();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const Vec3f lamp = (toEye * 0.75f + up * 0.55f - right * 0.35f).normalized();
    ImFont* font = ui::fonts().semibold ? ui::fonts().semibold : ImGui::GetFont();
    const float fs = ImGui::GetFontSize() * 0.92f;
    // Her görüntünün üstünde okunsun diye yumuşak gölge.
    for (int i = 4; i >= 1; --i)
        dl->AddCircleFilled(ImVec2(mid.x, mid.y + 2.0f * dpi), half * (1.25f + 0.11f * static_cast<float>(i)), IM_COL32(0, 0, 0, 7), 48);
    for (const CubeFace& f : kFaces) {
        const float facing = f.n.dot(toEye);
        if (facing <= 0.02f) continue;
        const ImVec2 o = flat(f.n), a = flat(f.u), b = flat(f.v);
        const auto at = [&](float s, float t) { return ImVec2(mid.x + o.x + a.x * s + b.x * t, mid.y + o.y + a.y * s + b.y * t); };
        const float light = std::clamp(f.n.dot(lamp), 0.0f, 1.0f);
        const ImVec4 fill = mix(pal.bg1, pal.text, 0.05f + 0.17f * light, 0.97f);
        dl->AddQuadFilled(at(-1, -1), at(1, -1), at(1, 1), at(-1, 1), ImGui::ColorConvertFloat4ToU32(fill));
        const float edge[4] = {-1.0f, -kCell, kCell, 1.0f};
        for (int j = 0; j < 3 && hovered; ++j)
            for (int i = 0; i < 3; ++i)
                if (same(f.n + f.u * static_cast<float>(i - 1) + f.v * static_cast<float>(j - 1), hot))
                    dl->AddQuadFilled(at(edge[i], edge[j]), at(edge[i + 1], edge[j]), at(edge[i + 1], edge[j + 1]), at(edge[i], edge[j + 1]),
                                      ui::col(pal.accent));
        dl->AddQuad(at(-1, -1), at(1, -1), at(1, 1), at(-1, 1), ui::col(pal.text, 0.28f), 1.0f);

        // Yazı yüzün düzlemine yatar: düz yazılır, köşeleri yüzün eksenlerine taşınır.
        const ImVec2 c = at(0, 0), ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, f.name);
        const int first = dl->VtxBuffer.Size;
        const ImVec4 ink = same(f.n, hot) && hovered ? pal.onAccent : pal.text;
        dl->AddText(font, fs, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), ui::col(ink, std::clamp((facing - 0.18f) * 3.0f, 0.0f, 1.0f)), f.name);
        for (int i = first; i < dl->VtxBuffer.Size; ++i) {
            ImVec2& p = dl->VtxBuffer[i].pos;
            const float s = (p.x - c.x) / half, t = (p.y - c.y) / half;
            p = at(s, t);
        }
        m_overlayButtons.emplace_back(std::string("#küp:") + f.name, c);
    }
}

// Kamerayı hedefin çevresinde @p dir yönüne döndürür (uzaklık değişmez).
void Application::turnCameraTo(const Vec3f& dir) {
    const Vec3f d = dir.normalized();
    const OrbitCamera& cam = m_s.camera;
    CameraTurn& turn = m_cameraTurn;
    turn.theta = turn.theta0 = cam.theta;
    turn.phi = turn.phi0 = cam.phi;
    turn.theta1 = std::clamp(std::acos(std::clamp(d.y, -1.0f, 1.0f)), 0.02f, PI - 0.02f);
    // Tam tepeden ya da alttan bakışta yatay açı serbest: en yakın dik açıya oturur, yazılar düz durur.
    const float phi = std::abs(d.x) + std::abs(d.z) < 1e-3f ? std::round(cam.phi / (PI * 0.5f)) * (PI * 0.5f) : std::atan2(d.z, d.x);
    turn.phi1 = turn.phi0 + std::remainder(phi - turn.phi0, TWO_PI); // kısa yoldan
    turn.t = 0.0f;
}

} // namespace photon
