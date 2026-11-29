#pragma once

#include <stb_image.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

inline void downscaleRgbaIfNeeded(std::vector<uint8_t>& rgba, uint32_t& w, uint32_t& h, uint32_t maxSide) {
    if (maxSide == 0 || (w <= maxSide && h <= maxSide) || w == 0 || h == 0) return;
    float scale = (w >= h) ? (static_cast<float>(maxSide) / static_cast<float>(w))
                           : (static_cast<float>(maxSide) / static_cast<float>(h));
    uint32_t nw = std::max(1u, static_cast<uint32_t>(w * scale));
    uint32_t nh = std::max(1u, static_cast<uint32_t>(h * scale));
    std::vector<uint8_t> dst(static_cast<size_t>(nw) * nh * 4);
    for (uint32_t y = 0; y < nh; ++y) {
        uint32_t sy = std::min(h - 1, (y * h) / nh);
        for (uint32_t x = 0; x < nw; ++x) {
            uint32_t sx = std::min(w - 1, (x * w) / nw);
            const uint8_t* srcPx = &rgba[(static_cast<size_t>(sy) * w + sx) * 4];
            uint8_t* dstPx = &dst[(static_cast<size_t>(y) * nw + x) * 4];
            dstPx[0] = srcPx[0];
            dstPx[1] = srcPx[1];
            dstPx[2] = srcPx[2];
            dstPx[3] = srcPx[3];
        }
    }
    rgba.swap(dst);
    w = nw;
    h = nh;
}

inline bool loadImageRGBA(const std::string& path, std::vector<uint8_t>& outRgba,
                          uint32_t& outW, uint32_t& outH, uint32_t maxSide = 0) {
    outRgba.clear();
    outW = outH = 0;
    if (path.empty()) return false;

    int w = 0, h = 0, comp = 0;
    unsigned char* stbiData = stbi_load(path.c_str(), &w, &h, &comp, 4);
    if (stbiData && w > 0 && h > 0) {
        outW = static_cast<uint32_t>(w);
        outH = static_cast<uint32_t>(h);
        outRgba.assign(stbiData, stbiData + static_cast<size_t>(w) * h * 4);
        stbi_image_free(stbiData);
        downscaleRgbaIfNeeded(outRgba, outW, outH, maxSide);
        return true;
    }
    if (stbiData) stbi_image_free(stbiData);
    return false;
}
