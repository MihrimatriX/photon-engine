// brand.cpp — İşaretin çizimi. Ölçüler 100 birimlik karede: yörünge yarıçapı 33, iz kalınlığı 1,5 → 16,
// baş yarıçapı 11, iz −15° → 310° (scripts/gen_brand.ps1 ile aynı).
#include "ui/brand.h"
#include "ui/theme.h"

#include <algorithm>
#include <cmath>

namespace photon::ui {

namespace {

ImVec4 mix(const ImVec4& a, const ImVec4& b, float t) {
    return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, 1.0f);
}

} // namespace

void DrawMark(ImDrawList* dl, const ImVec2& pos, float size, float turn, ImU32 mono, float alpha) {
    constexpr float kPi = 3.14159265f;
    const float u = size / 100.0f;
    const ImVec2 c(pos.x + size * 0.5f, pos.y + size * 0.5f);
    const float r = 33.0f * u, a0 = -15.0f * kPi / 180.0f + turn * 2.0f * kPi, a1 = 310.0f * kPi / 180.0f + turn * 2.0f * kPi;
    const ImVec4 deep(0.84f, 0.17f, 0.20f, 1), mid(1.0f, 0.46f, 0.17f, 1), hot(1.0f, 0.80f, 0.38f, 1), head(1.0f, 0.953f, 0.84f, 1);
    auto color = [&](const ImVec4& v, float a) {
        if (mono) {
            ImVec4 m = ImGui::ColorConvertU32ToFloat4(mono);
            m.w *= a * alpha;
            return ImGui::ColorConvertFloat4ToU32(m);
        }
        return ImGui::ColorConvertFloat4ToU32(ImVec4(v.x, v.y, v.z, a * alpha));
    };
    // İz: dört noktalı kesitlerden bir şerit; dıştaki iki nokta saydam (kenar yumuşatma).
    const int n = std::clamp(static_cast<int>(size * 0.9f), 40, 180);
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    dl->PrimReserve(n * 18, (n + 1) * 4);
    const auto base = static_cast<unsigned int>(dl->_VtxCurrentIdx);
    for (int i = 0; i <= n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n);
        const float a = a0 + (a1 - a0) * t;
        const float half = std::max(0.35f, 0.5f * (1.5f + 14.5f * std::pow(t, 0.8f)) * u);
        const ImVec4 v = t < 0.6f ? mix(deep, mid, t / 0.6f) : mix(mid, hot, (t - 0.6f) / 0.4f);
        const ImU32 solid = color(v, 1.0f), clear = color(v, 0.0f);
        const float ca = std::cos(a), sa = std::sin(a);
        const float radii[4] = {r + half + 0.5f, r + half - 0.5f, r - half + 0.5f, r - half - 0.5f};
        for (int k = 0; k < 4; ++k)
            dl->PrimWriteVtx(ImVec2(c.x + radii[k] * ca, c.y + radii[k] * sa), uv, k == 0 || k == 3 ? clear : solid);
    }
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < 3; ++k) {
            const unsigned int p = base + static_cast<unsigned int>(i * 4 + k), q = p + 4;
            for (const unsigned int idx : {p, q, q + 1, p, q + 1, p + 1}) dl->PrimWriteIdx(static_cast<ImDrawIdx>(idx));
        }
    dl->AddCircleFilled(ImVec2(c.x + r * std::cos(a1), c.y + r * std::sin(a1)), 11.0f * u, color(head, 1.0f), 0);
}

void Spinner(float size) {
    const float s = size > 0.0f ? size : ImGui::GetTextLineHeight() + 2.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    DrawMark(ImGui::GetWindowDrawList(), ImVec2(p.x, p.y + (ImGui::GetTextLineHeight() - s) * 0.5f), s,
             static_cast<float>(std::fmod(ImGui::GetTime() * 0.9, 1.0)));
    ImGui::Dummy(ImVec2(s, ImGui::GetTextLineHeight()));
}

} // namespace photon::ui
