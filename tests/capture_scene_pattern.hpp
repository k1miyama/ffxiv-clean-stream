#pragma once

#include <stdint.h>

// An exact, deterministic native game image. The lower scene has dark shadow
// gradients and one-pixel variations that a reduced-resolution capture cannot
// preserve. Keep the top strip blue for the native HUD and overlay markers.
inline uint32_t FcsTestScenePixel(uint32_t x, uint32_t y,
                                  uint32_t width, uint32_t height) {
    if (y < 32) return 0xFFFF0000u; // RGBA blue, opaque.
    const uint32_t ground = 32 + ((x * 5 + y * 3) % 96);
    const bool shadow = x >= width / 4 && x < (width * 3) / 4 &&
                        y >= height / 2 && y < (height * 7) / 8;
    const uint32_t shade = (shadow ? ground / 8 : ground) + ((x ^ y) & 1);
    const uint32_t red = shade;
    const uint32_t green = shade + (x & 3);
    const uint32_t blue = shade + (y & 3);
    return 0xFF000000u | (blue << 16) | (green << 8) | red;
}

inline uint32_t FcsTestCleanPixel(uint32_t x, uint32_t y,
                                  uint32_t width, uint32_t height) {
    if (x >= 8 && x < 24 && y >= 8 && y < 24) return 0xFF00FF00u;
    return FcsTestScenePixel(x, y, width, height);
}
