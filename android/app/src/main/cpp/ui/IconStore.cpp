#include "ui/IconStore.hpp"
#include "EmbeddedIcons.hpp"

#include <nanosvg.h>
#include <nanosvgrast.h>
#include <algorithm>
#include <vector>

static void rasterizeAndStore(NSVGrasterizer* rast,
                              std::vector<uint8_t>& rgba, int sizePx,
                              std::unordered_map<std::string, GLTexture>& icons,
                              const std::string& key, NSVGimage* image) {
    if (!image || image->width <= 0.0f || image->height <= 0.0f) {
        if (image) nsvgDelete(image);
        return;
    }

    float scaleX = static_cast<float>(sizePx) / image->width;
    float scaleY = static_cast<float>(sizePx) / image->height;
    float scale = std::min(scaleX, scaleY);

    std::fill(rgba.begin(), rgba.end(), 0);
    nsvgRasterize(rast, image, 0.0f, 0.0f, scale, rgba.data(), sizePx, sizePx, sizePx * 4);
    nsvgDelete(image);

    GLTexture tex;
    if (tex.createFromRGBA(rgba.data(), static_cast<uint32_t>(sizePx), static_cast<uint32_t>(sizePx))) {
        icons[key] = std::move(tex);
    }
}

bool IconStore::loadAll(int sizePx) {
    NSVGrasterizer* rast = nsvgCreateRasterizer();
    if (!rast) return false;

    std::vector<uint8_t> rgba(static_cast<size_t>(sizePx) * sizePx * 4);
    for (const auto& [name, svgText] : kEmbeddedIcons) {
        std::string buf(svgText);
        NSVGimage* image = nsvgParse(buf.data(), "px", 96.0f);
        rasterizeAndStore(rast, rgba, sizePx, m_icons, std::string(name), image);
    }

    nsvgDeleteRasterizer(rast);
    return !m_icons.empty();
}

void IconStore::destroyAll() {
    m_icons.clear();
}

ImTextureID IconStore::get(const std::string& name) const {
    auto it = m_icons.find(name);
    if (it != m_icons.end() && it->second.isValid()) {
        return it->second.imguiId();
    }
    return 0;
}

void IconStore::draw(const std::string& name, float size, ImVec4 tint) const {
    ImTextureID id = get(name);
    if (id) {
        ImGui::Image(id, ImVec2(size, size), ImVec2(0, 0), ImVec2(1, 1), tint);
    } else {
        ImGui::Dummy(ImVec2(size, size));
    }
}

bool IconStore::button(const char* strId, const std::string& iconName, float size, ImVec4 tint, ImVec4 bg) const {
    ImTextureID id = get(iconName);
    if (!id) {
        return ImGui::Button(strId, ImVec2(size + 8.0f, size + 8.0f));
    }
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 4.0f));
    bool clicked = ImGui::ImageButton(strId, id, ImVec2(size, size), ImVec2(0, 0), ImVec2(1, 1), bg, tint);
    ImGui::PopStyleVar(2);
    return clicked;
}
