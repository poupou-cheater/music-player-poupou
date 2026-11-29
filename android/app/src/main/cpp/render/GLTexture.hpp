#pragma once

#include <GLES3/gl3.h>
#include <imgui.h>
#include <cstdint>

class GLTexture {
public:
    GLTexture() = default;
    ~GLTexture() { destroy(); }

    GLTexture(const GLTexture&) = delete;
    GLTexture& operator=(const GLTexture&) = delete;

    GLTexture(GLTexture&& other) noexcept { *this = std::move(other); }
    GLTexture& operator=(GLTexture&& other) noexcept;

    bool createFromRGBA(const uint8_t* rgbaData, uint32_t w, uint32_t h);
    void destroy();

    bool isValid() const { return m_texId != 0; }
    ImTextureID imguiId() const { return reinterpret_cast<ImTextureID>(static_cast<intptr_t>(m_texId)); }
    uint32_t width() const { return m_width; }
    uint32_t height() const { return m_height; }

private:
    GLuint m_texId = 0;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
};
