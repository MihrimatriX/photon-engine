// window_frame.h — Uygulamanın kendi pencere çerçevesi: Windows başlığı kaldırılır, yerine üst çubuğumuz
// (logo, menüler, belge adı, küçült / büyüt / kapat) çizilir. Pencere yine gerçek bir Windows penceresidir:
// kenara yapıştırma, Snap düzenleri, çift tıkla büyütme, gölge ve boyutlandırma sistemden gelir.
// Windows dışındaki sistemlerde attach() false döner ve yerel başlık kalır.
#pragma once

#include <imgui.h>

#include <functional>
#include <vector>

struct GLFWwindow;

namespace photon {

class WindowFrame {
public:
    enum Button { Minimize = 0, Maximize, Close, ButtonCount };

    ~WindowFrame() { detach(); }

    /// @p paint: pencere sürüklenir ya da boyutlandırılırken (sistemin iç döngüsünde) kare çizdirmek için.
    bool attach(GLFWwindow* window, std::function<void()> paint);
    void detach();
    bool active() const { return m_active; }

    /// Pencerenin büyütülmemiş yeri (ekran pikseli) ve büyütülmüş olup olmadığı; w = 0: henüz yok.
    struct Placement {
        int x = 0, y = 0, w = 0, h = 0;
        bool maximized = true;
    };
    Placement placement() const;
    /// Açılış ekranından ana pencereye geçer (ekran dışında kalan yer sistemce düzeltilir).
    void applyPlacement(const Placement& p);
    /// İçeriği tam @p w × @p h piksel yapar ve ekranın çalışma alanında ortalar.
    void resizeClient(int w, int h);
    /// Kenarlık ve sistem menüsü renkleri temaya uyar.
    void setColors(const ImVec4& chrome, bool light);

    /// Her kare: üst çubuğun yüksekliği, düğmelerin ve tıklanabilir bölgelerin yeri (pencere pikseli).
    /// Kalan boş yerler pencereyi taşır.
    void setCaption(float height, const ImVec4 (&buttons)[ButtonCount], std::vector<ImVec4> controls);

    bool maximized() const;
    bool hovered(Button b) const { return m_hover == b; }
    bool pressed(Button b) const { return m_press == b && m_hover == b; }
    /// Başlığın boş yerine basıldı mı (açık menüler kapansın)? Okununca sıfırlanır.
    bool takeCaptionClick() { const bool c = m_captionClick; m_captionClick = false; return c; }

private:
#ifdef _WIN32
    friend struct WindowFrameProc;
#endif
    GLFWwindow* m_window = nullptr;
    std::function<void()> m_paint;
    std::vector<ImVec4> m_controls;
    ImVec4 m_buttons[ButtonCount] = {};
    void* m_previousProc = nullptr;
    float m_height = 0.0f;
    int m_hover = -1, m_press = -1;
    bool m_captionClick = false;
    bool m_active = false;
};

} // namespace photon
