// splash.cpp — Açılış ekranı: ana pencere önce küçük ve başlıksız açılır, yükleme adımları gerçek işleri
// gösterir, ilk görüntü gelince aynı pencere çalışma alanına büyür ve arayüz üstüne belirir.
#include "app/application.h"
#include "core/image/image_io.h"
#include "core/platform/path.h"
#include "ui/brand.h"
#include "ui/theme.h"

#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace photon {

namespace {
constexpr float kSplashW = 880.0f, kSplashH = 495.0f; // 16:9, görselle aynı oran
}

void Application::beginSplash() {
    std::vector<uint8_t> px;
    int w = 0, h = 0;
    if (loadRGBA8(pathToUtf8(pathFromUtf8(m_s.assetsRoot) / "branding" / "splash.jpg"), px, w, h)) m_splashArt = makeTexture(px, w, h);
    if (!m_opts.screenshotPath.empty() && m_opts.uiState != "splash") return; // testler doğrudan çalışma alanında başlar
    m_splashOn = true;
    m_frame.resizeClient(static_cast<int>(kSplashW * m_s.dpiScale), static_cast<int>(kSplashH * m_s.dpiScale));
    const ImVec4 none[WindowFrame::ButtonCount] = {};
    m_frame.setCaption(kSplashH * m_s.dpiScale, none, {}); // her yerinden sürüklenir
    splashStep(0.05f, "Başlatılıyor");
    glfwShowWindow(m_window);
    splashStep(0.08f, "Başlatılıyor");
}

/// Görselin üstüne marka, sürüm ve ilerleme. Ana pencere açıldıktan sonra @p alpha ile silinirken de kullanılır.
void Application::drawSplashArt(ImDrawList* dl, const ImVec2& a, const ImVec2& b, float alpha, float focus, float rounding) const {
    dl->AddRectFilled(a, b, ImGui::ColorConvertFloat4ToU32(ImVec4(0.055f, 0.06f, 0.07f, alpha)), rounding, ImDrawFlags_RoundCornersLeft);
    if (!m_splashArt) return;
    // Kırparak doldur: pencere büyürken görsel ezilmesin.
    const float want = (b.x - a.x) / std::max(1.0f, b.y - a.y), have = static_cast<float>(m_splashArt->w) / static_cast<float>(std::max(1, m_splashArt->h));
    ImVec2 u0(0, 0), u1(1, 1);
    if (want > have) u0.y = 0.5f - 0.5f * have / want, u1.y = 1.0f - u0.y;
    else u0.x = std::clamp(focus - 0.5f * want / have, 0.0f, 1.0f - want / have), u1.x = u0.x + want / have;
    const ImU32 tint = ImGui::ColorConvertFloat4ToU32(ImVec4(1, 1, 1, alpha));
    if (rounding > 0.0f) dl->AddImageRounded(m_splashArt->im(), a, b, u0, u1, tint, rounding, ImDrawFlags_RoundCornersLeft);
    else dl->AddImage(m_splashArt->im(), a, b, u0, u1, tint);
}

void Application::splashStep(float progress, const char* text) {
    if (!m_splashOn) return;
    glfwPollEvents();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    const float s = m_s.dpiScale;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    drawSplashArt(dl, ImVec2(0, 0), size, 1.0f);
    // Yazının altı sakin kalsın: soldan ve alttan koyulaşma.
    const ImU32 dark = IM_COL32(10, 11, 14, 225), clear = IM_COL32(10, 11, 14, 0), low = IM_COL32(10, 11, 14, 190);
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(size.x * 0.62f, size.y), dark, clear, clear, dark);
    dl->AddRectFilledMultiColor(ImVec2(0, size.y * 0.72f), size, clear, clear, low, low);

    const float em = ui::fonts().baseSize * s, x = 44.0f * s;
    const ImU32 white = IM_COL32(250, 248, 244, 255), dim = IM_COL32(232, 230, 226, 190), faint = IM_COL32(232, 230, 226, 130);
    const float mark = 62.0f * s;
    ui::DrawMark(dl, ImVec2(x - mark * 0.12f, 44.0f * s), mark, static_cast<float>(std::fmod(ImGui::GetTime() * 0.55, 1.0)));
    dl->AddText(ui::fonts().semibold, em * 3.3f, ImVec2(x - 2.0f * s, 122.0f * s), white, "Photon");
    dl->AddText(ui::fonts().regular, em * 1.12f, ImVec2(x, 184.0f * s), dim, "Fiziksel tabanlı ürün görselleştirme");

    const float base = size.y - 40.0f * s;
    dl->AddText(ui::fonts().regular, em * 0.93f, ImVec2(x, base), dim, text);
    const char* version = "Sürüm " PHOTON_VERSION;
    const float vw = ui::fonts().regular->CalcTextSizeA(em * 0.93f, FLT_MAX, 0.0f, version).x;
    dl->AddText(ui::fonts().regular, em * 0.93f, ImVec2(size.x - 28.0f * s - vw, base), faint, version);
    const float bar = 3.0f * s;
    dl->AddRectFilled(ImVec2(0, size.y - bar), size, IM_COL32(255, 255, 255, 26));
    dl->AddRectFilledMultiColor(ImVec2(0, size.y - bar), ImVec2(size.x * std::clamp(progress, 0.0f, 1.0f), size.y), IM_COL32(214, 44, 52, 255),
                                IM_COL32(255, 176, 70, 255), IM_COL32(255, 176, 70, 255), IM_COL32(214, 44, 52, 255));
    ImGui::Render();
    int w = 0, h = 0;
    glfwGetFramebufferSize(m_window, &w, &h);
    glViewport(0, 0, w, h);
    glClearColor(0.055f, 0.06f, 0.07f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (m_opts.uiState == "splash" && progress >= 0.9f) takeScreenshot(m_opts.screenshotPath);
    glfwSwapBuffers(m_window);
}

// Sahne yüklendi: ilk görüntü gelene kadar (en çok 2,5 sn) açılışta kalınır ki çalışma alanı boş açılmasın.
void Application::endSplash() {
    if (!m_splashOn) {
        m_frame.resizeClient(m_opts.windowW, m_opts.windowH);
        glfwShowWindow(m_window);
        return;
    }
    compileIfDirty();
    m_s.viewport.setSettings(m_s.settings);
    m_s.viewport.setDevice(m_s.output.device);
    m_s.viewport.setViewport(960, 640, 1.0f); // gerçek boy ilk karede verilir; burada motor ısınır
    m_s.viewport.setCamera(cameraParams(), true);
    const double from = glfwGetTime();
    while (!glfwWindowShouldClose(m_window)) {
        const double t = glfwGetTime() - from;
        const bool ready = m_s.graph.empty() || m_s.viewport.stats().spp > 0;
        if ((ready && glfwGetTime() - m_splashShown > 0.9) || t > 2.5) break;
        splashStep(0.85f + 0.12f * static_cast<float>(1.0 - std::exp(-t * 1.5)), "İlk ışınlar gönderiliyor");
    }
    splashStep(1.0f, "Hazır");
    m_splashOn = false;
    WindowFrame::Placement p = m_windowPlacement;
    if (p.w <= 0) { // ilk açılış: büyütülmüş; geri alınınca ortada makul bir boy
        m_frame.resizeClient(static_cast<int>(1440 * m_s.dpiScale), static_cast<int>(880 * m_s.dpiScale));
        p = m_frame.placement();
        p.maximized = true;
    }
    m_frame.applyPlacement(p);
    m_splashFade = 1.0f;
}

} // namespace photon
