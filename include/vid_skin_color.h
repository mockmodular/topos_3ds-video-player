#pragma once

#include <stdint.h>

/* Colours of the skins, C2D order (A B G R). */

/* OKLCH, hue = 25 + 360 u degrees: red at 0, cyan at one half, red again at 1. */
uint32_t Vid_skin_hue(float u, float lightness, float chroma, float alpha);
uint32_t Vid_skin_oklab(float lightness, float a, float b, float alpha);
uint32_t Vid_skin_grey(float lightness, float alpha);

static inline uint32_t Vid_skin_rgba(int r, int g, int b, float alpha)
{
    return (uint32_t)(r & 255) | (uint32_t)(g & 255) << 8 | (uint32_t)(b & 255) << 16
         | (uint32_t)(alpha <= 0.0f ? 0.0f : alpha >= 1.0f ? 255.0f : alpha * 255.0f + 0.5f) << 24;
}

/* a + (b - a) t for every channel */
static inline uint32_t Vid_skin_mix(uint32_t a, uint32_t b, float t)
{
    uint32_t out = 0;
    for (int s = 0; s < 32; s += 8) {
        const float x = (float)(a >> s & 255u), y = (float)(b >> s & 255u);
        out |= (uint32_t)(x + (y - x) * t + 0.5f) << s;
    }
    return out;
}

static inline uint32_t Vid_skin_fade(uint32_t color, float alpha)
{
    return (color & 0x00FFFFFFu)
         | (uint32_t)((float)(color >> 24) * (alpha <= 0.0f ? 0.0f : alpha >= 1.0f ? 1.0f : alpha) + 0.5f) << 24;
}

static inline uint32_t Vid_skin_from565(uint16_t c)
{
    const unsigned r = c >> 11, g = c >> 5 & 63u, b = c & 31u;
    return (r << 3 | r >> 2) | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2) << 16 | 0xFF000000u;
}
