#include "panel_widgets.h"
#include "vid_panel_theme.h"
#include "vid_panel_layout.h"
#include "system/draw/draw.h"
#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include "vid_numerals.h"
#include "system/font.h"
#include "system/util/util.h"
#include <inttypes.h>
#include <string.h>
#include <stdlib.h>

/* Marker beside the selected row: where it is drawn now, -1 = put it at the row at once */
static float     s_cursor_y      = -1.0f;
static u64       s_cursor_ts     = 0;

void p_cursor_reset(void) { s_cursor_y = -1.0f; }

/* ──────────────────────────────────────────────────────────────────────────────
 * Internal drawing helpers
 * ────────────────────────────────────────────────────────────────────────────*/

/* citro2d 的 z 不用于层叠：同一层全部 0.5f，靠绘制顺序覆盖；只有整页提示用更高的 z。 */

void p_rect(float x, float y, float w, float h, u32 color)
{
    if (w > 0.0f && h > 0.0f)
        C2D_DrawRectSolid(x, y, VP_Z, w, h, color);
}

float p_text_z(const char *str, float x, float cy, float z, float scale, u32 color, VpAlign align)
{
    return Font_label(str, x, cy, z, scale, color, (FontAlign)align);
}

float p_text(const char *str, float x, float cy, float scale, u32 color, VpAlign align)
{
    return p_text_z(str, x, cy, VP_Z, scale, color, align);
}

/* Arrow tip pointing right (dir = 1) or left (dir = -1) */
void p_chevron(float x, float cy, int dir, u32 color)
{
    for (int k = -3; k <= 3; k++)
        p_rect(x + (float)(dir * (1 - abs(k))), cy + (float)k, 2, 1, color);
}

/* ── Large numerals (vid_numerals.c): one alpha texture, tinted like text ── */

static C3D_Tex s_num_tex;
static bool    s_num_ready = false;

void p_num_init(void)
{
    if (s_num_ready || !C3D_TexInit(&s_num_tex, VID_NUMERAL_TEX_W, VID_NUMERAL_TEX_H, GPU_A8)) return;
    C3D_TexUpload(&s_num_tex, vid_numerals_tex);
    /* Linear: exact at full size on whole pixels, and a clean 2x2 average at half size. */
    C3D_TexSetFilter(&s_num_tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&s_num_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    s_num_ready = true;
}

void p_num_exit(void)
{
    if (s_num_ready) C3D_TexDelete(&s_num_tex);
    s_num_ready = false;
}

/* str uses VID_NUMERAL_CHARS only. (x, y) = pen and top of the digits, size = 1 or 0.5.
 * Returns the width; draws nothing when color is 0. */
float p_num(const char *str, float x, float y, float size, u32 color)
{
    static const char chars[] = VID_NUMERAL_CHARS;
    C2D_ImageTint tint;
    float pen = floorf(x + 0.5f);
    const float start = pen;

    C2D_PlainImageTint(&tint, color, 1.0f);
    y = floorf(y + 0.5f);
    for (; *str; str++) {
        const char *at = strchr(chars, *str);
        if (!at) continue;
        const VidNumeral *g = &vid_numerals[at - chars];
        if (color && s_num_ready) {
            const Tex3DS_SubTexture sub = {
                g->w, g->h,
                (float)g->x / VID_NUMERAL_TEX_W,          1.0f - (float)g->y / VID_NUMERAL_TEX_H,
                (float)(g->x + g->w) / VID_NUMERAL_TEX_W, 1.0f - (float)(g->y + g->h) / VID_NUMERAL_TEX_H,
            };
            C2D_DrawImageAt((C2D_Image){ &s_num_tex, &sub }, pen + g->off_x * size, y + g->off_y * size, VP_Z,
                            &tint, size, size);
        }
        pen += g->advance * size;
    }
    return pen - start;
}

/* ── Scales: everything that has a size is drawn as the same row of ticks ── */

/* The marker: red = where the film is, white = where you are. */
void p_needle(float x, float y0, float y1, u32 color)
{
    p_rect(floorf(x + 0.5f) - 1.0f, y0, 2, y1 - y0, color);
}

/* Ticks at round times, so that their number says how long the film is. Lit up to lit_ms.
 * The last tick is the end of the film. */
void p_time_scale(float x, float w, float base, double duration_ms, double lit_ms, u32 lit, u32 unlit)
{
    static const struct { double ms; int major; } steps[] = {
        { 1e3, 5 }, { 5e3, 6 }, { 10e3, 6 }, { 30e3, 10 }, { 60e3, 5 }, { 120e3, 5 },
        { 300e3, 6 }, { 600e3, 6 }, { 1800e3, 4 }, { 3600e3, 6 },
    };
    unsigned i = 0;
    if (!(duration_ms > 0.0)) return;
    while (i + 1 < sizeof(steps) / sizeof(steps[0]) && (double)w * steps[i].ms / duration_ms < 8.0) i++;
    const double step = Util_max_d(steps[i].ms, duration_ms / 64.0);
    for (int k = 0; (double)w * (duration_ms - (double)k * step) / duration_ms >= 4.0; k++) {
        const float h = (k % steps[i].major) ? VP_TICK_MINOR : VP_TICK_MAJOR;
        const double t = (double)k * step;
        p_rect(floorf(x + w * (float)(t / duration_ms)), base - h, 1, h, t <= lit_ms ? lit : unlit);
    }
    p_rect(x + w - 1, base - VP_TICK_MAJOR, 1, VP_TICK_MAJOR, duration_ms <= lit_ms ? lit : unlit);
}

/* A plain amount, 0..1: even ticks, lit up to the value. */
void p_value_scale(float x, float w, float cy, float value, u32 lit, u32 needle)
{
    const float at = floorf(w * value + 0.5f);
    for (float t = 0.0f; t <= w; t += VP_SCALE_STEP)
        p_rect(x + t, cy - 3, 1, 6, t <= at ? lit : VP_COL_LINE);
    p_needle(x + at, cy - 7, cy + 7, needle);
}

/* List position: ticks at the right edge, lit where the visible rows are. */
void p_scroll_scale(int top, int track, int total, int visible, int offset, bool dragging)
{
    if (total <= visible) return;
    int h = track * visible / total;
    if (h < 12) h = 12;
    const int y0 = (track - h) * offset / (total - visible);
    for (int y = VP_SCROLL_TICK_STEP / 2; y < track; y += VP_SCROLL_TICK_STEP)
        p_rect(VP_SCROLL_TICK_X, (float)(top + y), VP_SCROLL_TICK_W, 1,
               (y < y0 || y >= y0 + h) ? VP_COL_PRESSED : dragging ? VP_COL_TEXT : VP_COL_FAINT);
}

/* The selected row. The marker slides there instead of jumping, unless the list is dragged by hand. */
float p_cursor_glide(float cy, bool snap)
{
    const u64 now = osGetTime();
    const float dt = (float)(now - s_cursor_ts);
    /* In eco mode the last drawn frame can be long ago: start moving now, not at the end. */
    if (snap || s_cursor_y < 0.0f) s_cursor_y = cy;
    else s_cursor_y += (cy - s_cursor_y) * (1.0f - expf(-(dt < 17.0f ? dt : 17.0f) / 40.0f));
    s_cursor_ts = now;
    if (fabsf(cy - s_cursor_y) < 0.5f) s_cursor_y = cy;
    else Draw_set_refresh_needed(true);
    return s_cursor_y;
}

void p_row_cursor(float cy, u32 color)
{
    p_rect(VP_CURSOR_X, floorf(cy) - VP_CURSOR_H / 2, VP_CURSOR_W, VP_CURSOR_H, color);
}

/* with_hours: digits keep their place for the whole film. */
void p_clock(double ms, bool with_hours, char sign, char *out, size_t cap)
{
    char lead[2] = { sign, '\0' };
    if (!isfinite(ms) || ms < 0.0) ms = 0.0;
    if (ms > 359999000.0) ms = 359999000.0;
    unsigned sec = (unsigned)(ms / 1000.0);
    if (with_hours || sec >= 3600)
        snprintf(out, cap, "%s%u:%02u:%02u", lead, sec / 3600, sec / 60 % 60, sec % 60);
    else
        snprintf(out, cap, "%s%u:%02u", lead, sec / 60, sec % 60);
}

void p_draw_header(const char *title, bool can_go_back, const char *right)
{
    char fit[FS_NAME_LEN];
    float x = VP_MARGIN;
    p_rect(0, 0, VP_SCREEN_W, VP_HEADER_H, VP_COL_BG);
    if (can_go_back) {
        p_chevron(x + 2, VP_HEADER_CY, -1, VP_COL_DIM);
        x += 13.0f;
    }
    p_text(Font_fit(title, VP_FONT_SMALL, 220.0f - x, fit, sizeof(fit)), x, VP_HEADER_CY, VP_FONT_SMALL, VP_COL_DIM, VP_LEFT);
    if (right)
        p_text(right, VP_RIGHT, VP_HEADER_CY, VP_FONT_SMALL, VP_COL_FAINT, VP_RIGHT_ALIGN);
}
