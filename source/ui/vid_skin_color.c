#include "vid_skin_color.h"

#include <math.h>
#include <stdbool.h>

#define GAMMA_STEPS 512

/* Linear light 0..1 -> sRGB byte. The table is indexed by the square root, which is nearly linear in sRGB. */
static uint32_t p_srgb(float x)
{
    static uint8_t table[GAMMA_STEPS + 1];
    static bool ready;
    if (!ready) {
        for (int i = 0; i <= GAMMA_STEPS; i++) {
            const float v = (float)i * (float)i / (float)(GAMMA_STEPS * GAMMA_STEPS);
            const float s = v <= 0.0031308f ? v * 12.92f : 1.055f * powf(v, 1.0f / 2.4f) - 0.055f;
            table[i] = (uint8_t)(s * 255.0f + 0.5f);
        }
        ready = true;
    }
    if (!(x > 0.0f)) return 0;
    if (x >= 1.0f) return 255;
    return table[(int)(sqrtf(x) * (float)GAMMA_STEPS + 0.5f)];
}

uint32_t Vid_skin_oklab(float l, float a, float b, float alpha)
{
    float L = l + 0.3963377774f * a + 0.2158037573f * b;
    float M = l - 0.1055613458f * a - 0.0638541728f * b;
    float S = l - 0.0894841775f * a - 1.2914855480f * b;
    L *= L * L; M *= M * M; S *= S * S;
    return p_srgb(4.0767416621f * L - 3.3077115913f * M + 0.2309699292f * S)
         | p_srgb(-1.2684380046f * L + 2.6097574011f * M - 0.3413193965f * S) << 8
         | p_srgb(-0.0041960863f * L - 0.7034186147f * M + 1.7076147010f * S) << 16
         | (uint32_t)((alpha <= 0.0f ? 0.0f : alpha >= 1.0f ? 1.0f : alpha) * 255.0f + 0.5f) << 24;
}

uint32_t Vid_skin_hue(float u, float lightness, float chroma, float alpha)
{
    const float h = (25.0f / 360.0f + u) * 6.2831853f;
    return Vid_skin_oklab(lightness, chroma * cosf(h), chroma * sinf(h), alpha);
}

uint32_t Vid_skin_grey(float lightness, float alpha)
{
    return Vid_skin_oklab(lightness, -0.0039f, -0.0046f, alpha);
}
