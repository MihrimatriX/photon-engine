// file_drag.h — Gezgin'den pencereye sürüklenen dosyalar. GLFW yalnız bırakma anını bildirir; burada sürükleme
// boyunca imlecin yeri ve dosyalar da gelir, böylece dosya nereye düşecekse orası önceden yanar.
// Windows'ta OLE sürükle-bırak hedefidir. Kurulamazsa (öteki sistemler, yönetici olarak açılmış uygulama: Windows
// normal programdan gelen OLE sürüklemesini ona iletmez) attach() false döner ve GLFW'nin bırakma olayı kalır.
#pragma once

#include <functional>
#include <string>
#include <vector>

struct GLFWwindow;

namespace photon {

class FileDrag {
public:
    struct Events {
        /// Dosyalar pencerenin üstünde; x, y pencere pikseli. Her hareket için bir kez.
        std::function<void(const std::vector<std::string>& paths, float x, float y)> over;
        std::function<void()> leave;
        std::function<void(const std::vector<std::string>& paths, float x, float y)> drop;
    };

    FileDrag() = default;
    FileDrag(const FileDrag&) = delete;
    FileDrag& operator=(const FileDrag&) = delete;
    ~FileDrag() { detach(); }

    bool attach(GLFWwindow* window, Events events);
    /// Pencere kapatılmadan önce çağrılır.
    void detach();
    bool active() const { return m_target != nullptr; }

    /// Duman testleri: dosyaları Windows'un vereceği nesneyle (CF_HDROP) kayıtlı hedefe sürükler. @p drop false
    /// ise yalnız üstünde gezdirir.
    static bool simulate(GLFWwindow* window, const std::vector<std::string>& paths, float x, float y, bool drop);

private:
    GLFWwindow* m_window = nullptr;
    void* m_target = nullptr;
};

} // namespace photon
