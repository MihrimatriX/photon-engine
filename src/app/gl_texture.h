// gl_texture.h — Sahipli OpenGL dokusu: son sahibi bırakınca silinir. Yalnız UI thread'inde kullanılır.
#pragma once

#include <GLFW/glfw3.h>
#include <imgui.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

namespace photon {

struct GlTexture {
    GLuint id = 0;
    int w = 0, h = 0;

    GlTexture() = default;
    GlTexture(const GlTexture&) = delete;
    GlTexture& operator=(const GlTexture&) = delete;
    ~GlTexture() {
        if (id) glDeleteTextures(1, &id);
    }
    /// RGBA8, satır 0 = üst. Kimlik sabit kalır.
    void upload(const uint8_t* rgba, int width, int height) {
        if (!id) {
            glGenTextures(1, &id);
            glBindTexture(GL_TEXTURE_2D, id);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, 0x812F /* CLAMP_TO_EDGE */);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, 0x812F);
        }
        glBindTexture(GL_TEXTURE_2D, id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glBindTexture(GL_TEXTURE_2D, 0);
        w = width;
        h = height;
    }
    ImTextureID im() const { return static_cast<ImTextureID>(static_cast<intptr_t>(id)); }
};
using TexturePtr = std::shared_ptr<GlTexture>;

inline TexturePtr makeTexture(const std::vector<uint8_t>& rgba, int w, int h) {
    auto t = std::make_shared<GlTexture>();
    t->upload(rgba.data(), w, h);
    return t;
}

/// Dokunun içeriği, RGBA8. @p flip: alttan üste saklanan dokuyu (GPU görünümü) üstten alta çevirir.
inline std::vector<uint8_t> readTexture(GLuint id, int& w, int& h, bool flip) {
    glBindTexture(GL_TEXTURE_2D, id);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    const size_t row = static_cast<size_t>(w) * 4;
    std::vector<uint8_t> px(row * static_cast<size_t>(h));
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    if (!px.empty()) glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindTexture(GL_TEXTURE_2D, 0);
    if (flip)
        for (int y = 0; y < h / 2; ++y)
            std::swap_ranges(px.begin() + static_cast<ptrdiff_t>(row * static_cast<size_t>(y)),
                             px.begin() + static_cast<ptrdiff_t>(row * static_cast<size_t>(y + 1)),
                             px.begin() + static_cast<ptrdiff_t>(row * static_cast<size_t>(h - 1 - y)));
    return px;
}

} // namespace photon
