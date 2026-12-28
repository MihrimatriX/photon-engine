// window_frame.cpp — Win32 pencere yordamı: yalnız üst kenardaki başlık istemci alanına katılır; yan ve alt
// kenarlıklar sistemde kaldığı için boyutlandırma, gölge ve Snap davranışı değişmez.
#include "app/window_frame.h"

#include <GLFW/glfw3.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif

#include <algorithm>
#include <utility>

namespace photon {

#ifdef _WIN32

struct WindowFrameProc {
    static inline WindowFrame* frame = nullptr; // tek ana pencere

    static int border(HWND h) {
        const UINT dpi = GetDpiForWindow(h);
        return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    }

    static bool inside(const ImVec4& r, const POINT& p) {
        return static_cast<float>(p.x) >= r.x && static_cast<float>(p.x) < r.z && static_cast<float>(p.y) >= r.y && static_cast<float>(p.y) < r.w;
    }

    static int buttonOf(WPARAM hit) {
        return hit == HTMINBUTTON ? WindowFrame::Minimize : hit == HTMAXBUTTON ? WindowFrame::Maximize : hit == HTCLOSE ? WindowFrame::Close : -1;
    }

    /// Kendiliğinden gizlenen görev çubuğu: büyütülmüş pencere o kenarı bütünüyle kaplarsa çubuk açılamaz.
    static void leaveRoomForHiddenTaskbar(HWND h, RECT& r) {
        APPBARDATA bar{};
        bar.cbSize = sizeof(bar);
        if (!(SHAppBarMessage(ABM_GETSTATE, &bar) & ABS_AUTOHIDE)) return;
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) return;
        for (const UINT edge : {ABE_BOTTOM, ABE_TOP, ABE_LEFT, ABE_RIGHT}) {
            APPBARDATA q{};
            q.cbSize = sizeof(q);
            q.uEdge = edge;
            q.rc = mi.rcMonitor;
            if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &q)) continue;
            if (edge == ABE_BOTTOM) r.bottom -= 2;
            else if (edge == ABE_TOP) r.top += 2;
            else if (edge == ABE_LEFT) r.left += 2;
            else r.right -= 2;
        }
    }

    static void press(HWND h, int button) {
        if (button == WindowFrame::Minimize) ShowWindow(h, SW_MINIMIZE);
        else if (button == WindowFrame::Maximize) ShowWindow(h, IsZoomed(h) ? SW_RESTORE : SW_MAXIMIZE);
        else if (button == WindowFrame::Close) PostMessageW(h, WM_CLOSE, 0, 0);
    }

    static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        WindowFrame* f = frame;
        if (!f || !f->m_previousProc) return DefWindowProcW(h, msg, wp, lp);
        const auto previous = reinterpret_cast<WNDPROC>(f->m_previousProc);
        auto pass = [&] { return CallWindowProcW(previous, h, msg, wp, lp); };
        constexpr UINT_PTR kTimer = 0x5048;
        switch (msg) {
            case WM_NCCALCSIZE: {
                if (!wp) break;
                auto* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                const LONG top = p->rgrc[0].top;
                const LRESULT r = DefWindowProcW(h, msg, wp, lp);
                if (r != 0) return r;
                p->rgrc[0].top = top;
                if (IsZoomed(h)) {
                    p->rgrc[0].top += border(h);
                    leaveRoomForHiddenTaskbar(h, p->rgrc[0]);
                }
                return 0;
            }
            case WM_NCHITTEST: {
                const LRESULT edge = DefWindowProcW(h, msg, wp, lp);
                if (edge != HTCLIENT) return edge; // yan ve alt kenarlar
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(h, &pt);
                if (!IsZoomed(h) && pt.y < std::max(4, border(h) / 2)) {
                    RECT c;
                    GetClientRect(h, &c);
                    const int corner = border(h) * 2;
                    return pt.x < corner ? HTTOPLEFT : pt.x >= c.right - corner ? HTTOPRIGHT : HTTOP;
                }
                if (static_cast<float>(pt.y) >= f->m_height) return HTCLIENT;
                if (inside(f->m_buttons[WindowFrame::Close], pt)) return HTCLOSE;
                if (inside(f->m_buttons[WindowFrame::Maximize], pt)) return HTMAXBUTTON; // Windows 11 Snap düzenleri buradan açılır
                if (inside(f->m_buttons[WindowFrame::Minimize], pt)) return HTMINBUTTON;
                for (const ImVec4& r : f->m_controls)
                    if (inside(r, pt)) return HTCLIENT;
                return HTCAPTION;
            }
            case WM_NCMOUSEMOVE: {
                f->m_hover = buttonOf(wp);
                TRACKMOUSEEVENT t{sizeof(TRACKMOUSEEVENT), TME_LEAVE | TME_NONCLIENT, h, 0};
                TrackMouseEvent(&t);
                break;
            }
            case WM_NCMOUSELEAVE:
            case WM_MOUSEMOVE:
                f->m_hover = -1;
                if (msg == WM_NCMOUSELEAVE) f->m_press = -1;
                break;
            case WM_NCLBUTTONDOWN:
            case WM_NCLBUTTONDBLCLK:
                if (const int b = buttonOf(wp); b >= 0) {
                    f->m_press = f->m_hover = b;
                    return 0; // sistemin eski görünümlü düğmeleri çizilmesin
                }
                if (wp == HTCAPTION) f->m_captionClick = true;
                break;
            case WM_NCLBUTTONUP:
                if (const int b = buttonOf(wp); b >= 0) {
                    const bool fire = f->m_press == b;
                    f->m_press = -1;
                    if (fire) press(h, b);
                    return 0;
                }
                break;
            case WM_NCRBUTTONUP:
                if (wp == HTCAPTION) {
                    HMENU menu = GetSystemMenu(h, FALSE);
                    const bool zoomed = IsZoomed(h) != 0;
                    EnableMenuItem(menu, SC_RESTORE, MF_BYCOMMAND | (zoomed ? MF_ENABLED : MF_GRAYED));
                    EnableMenuItem(menu, SC_MOVE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
                    EnableMenuItem(menu, SC_SIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
                    EnableMenuItem(menu, SC_MAXIMIZE, MF_BYCOMMAND | (zoomed ? MF_GRAYED : MF_ENABLED));
                    const int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), 0, h, nullptr);
                    if (cmd) PostMessageW(h, WM_SYSCOMMAND, static_cast<WPARAM>(cmd), 0);
                    return 0;
                }
                break;
            // Taşıma ve boyutlandırma Windows'un kendi döngüsünde sürer: görüntü donmasın diye kare çizdirilir.
            case WM_ENTERSIZEMOVE:
                SetTimer(h, kTimer, 16, nullptr);
                break;
            case WM_EXITSIZEMOVE:
                KillTimer(h, kTimer);
                break;
            case WM_TIMER:
                if (wp == kTimer) {
                    if (f->m_paint) f->m_paint();
                    return 0;
                }
                break;
            default: break;
        }
        return pass();
    }
};

bool WindowFrame::attach(GLFWwindow* window, std::function<void()> paint) {
    HWND h = glfwGetWin32Window(window);
    if (!h || WindowFrameProc::frame) return false;
    m_window = window;
    m_paint = std::move(paint);
    WindowFrameProc::frame = this;
    m_previousProc = reinterpret_cast<void*>(SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WindowFrameProc::proc)));
    m_active = m_previousProc != nullptr;
    if (!m_active) {
        WindowFrameProc::frame = nullptr;
        return false;
    }
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    return true;
}

void WindowFrame::detach() {
    if (!m_active) return;
    SetWindowLongPtrW(glfwGetWin32Window(m_window), GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_previousProc));
    WindowFrameProc::frame = nullptr;
    m_previousProc = nullptr;
    m_active = false;
}

void WindowFrame::resizeClient(int w, int h) {
    HWND hwnd = glfwGetWin32Window(m_window);
    RECT wr, cr;
    GetWindowRect(hwnd, &wr);
    GetClientRect(hwnd, &cr);
    const int ow = w + (wr.right - wr.left) - cr.right, oh = h + (wr.bottom - wr.top) - cr.bottom;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& a = mi.rcWork;
    const int x = a.left + std::max(0L, (a.right - a.left - ow) / 2), y = a.top + std::max(0L, (a.bottom - a.top - oh) / 2);
    SetWindowPos(hwnd, nullptr, x, y, ow, oh, SWP_NOZORDER | SWP_NOACTIVATE);
}

WindowFrame::Placement WindowFrame::placement() const {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!m_active || !GetWindowPlacement(glfwGetWin32Window(m_window), &wp)) return {};
    const RECT& r = wp.rcNormalPosition;
    // Simge durumundayken kapatılırsa bir sonraki açılış, simgeye inmeden önceki hâl olur.
    const bool zoomed = wp.showCmd == SW_SHOWMAXIMIZED || (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED));
    return {r.left, r.top, r.right - r.left, r.bottom - r.top, zoomed};
}

void WindowFrame::applyPlacement(const Placement& p) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    wp.showCmd = p.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    wp.rcNormalPosition = {p.x, p.y, p.x + p.w, p.y + p.h};
    SetWindowPlacement(glfwGetWin32Window(m_window), &wp);
}

void WindowFrame::setColors(const ImVec4& chrome, bool light) {
    if (!m_active) return;
    HWND h = glfwGetWin32Window(m_window);
    const BOOL dark = !light;
    auto byte = [](float v) { return static_cast<BYTE>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    const COLORREF c = RGB(byte(chrome.x), byte(chrome.y), byte(chrome.z));
    // Bilinmeyen öznitelikleri (Windows 10) sistem yok sayar.
    DwmSetWindowAttribute(h, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    DwmSetWindowAttribute(h, 35 /* DWMWA_CAPTION_COLOR */, &c, sizeof(c));
}

bool WindowFrame::maximized() const { return m_active && IsZoomed(glfwGetWin32Window(m_window)); }

#else

bool WindowFrame::attach(GLFWwindow* window, std::function<void()>) {
    m_window = window;
    return false;
}
void WindowFrame::detach() {}
void WindowFrame::resizeClient(int w, int h) { glfwSetWindowSize(m_window, w, h); }
WindowFrame::Placement WindowFrame::placement() const { return {}; }
void WindowFrame::applyPlacement(const Placement& p) {
    if (p.w > 0) glfwSetWindowSize(m_window, p.w, p.h);
    if (p.maximized) glfwMaximizeWindow(m_window);
}
void WindowFrame::setColors(const ImVec4&, bool) {}
bool WindowFrame::maximized() const { return m_window && glfwGetWindowAttrib(m_window, GLFW_MAXIMIZED); }

#endif

void WindowFrame::setCaption(float height, const ImVec4 (&buttons)[ButtonCount], std::vector<ImVec4> controls) {
    m_height = height;
    std::copy(buttons, buttons + ButtonCount, m_buttons);
    m_controls = std::move(controls);
}

} // namespace photon
