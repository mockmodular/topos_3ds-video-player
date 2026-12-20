#include "panel_widgets.h"
#include "vid_panel_theme.h"
#include "vid_panel_layout.h"
#include "system/draw/draw.h"
#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include "vid_player.h"
#include "vid_panel.h"
#include "vid_skin.h"
#include "vid_classic.h"
#include "vid_panel_draw.h"
#include "system/util/util.h"

static u64       s_top_until     = 0;    /* time line on the top screen */
#define VP_TOP_TIME_MS    1500u
#define VP_TOP_FADE_MS    250u

static u32 p_alpha(u32 color, float a)
{
    u32 v = (u32)((float)(color >> 24) * a + 0.5f);
    return (color & 0x00FFFFFFu) | (v << 24);
}

/* ── Top screen ── */

void Vid_panel_show_top_time(void)
{
    s_top_until = osGetTime() + VP_TOP_TIME_MS;
}

/* Once per frame, before either eye is drawn. */
bool Vid_panel_prepare_top_time(void)
{
    static bool last_paused = true;
    const u64 now = osGetTime();
    const bool paused = Player_view()->user_playback_paused;

    if (Player_view()->state == PLAYER_STATE_IDLE || Player_view()->state == PLAYER_STATE_PREPARE_PLAYING) {
        last_paused = paused;
        s_top_until = 0;
        return false;
    }
    const VidSeekEngineView sv = VidSeekEngine_get_view();
    if (sv.is_drag_active || sv.is_seeking || paused != last_paused)
        Vid_panel_show_top_time();
    last_paused = paused;
    if (now >= s_top_until) return false;
    Draw_set_refresh_needed(true); /* keep drawing until it has faded out */
    return true;
}

/* Half of the distance between both eyes' pictures, in pixels: > 0 in front of the screen, < 0 behind it.
 * Follows the 3D slider; nothing moves in 2D. */
static float p_depth(bool right_eye, float depth)
{
    if (!Draw_is_3d_mode()) return 0.0f;
    const float d = depth * osGet3DSliderState();
    return right_eye ? -d : d;
}

void Vid_panel_draw_top_time(bool right_eye)
{
    const VidSeekEngineView sv = VidSeekEngine_get_view();
    const u64 now = osGetTime();
    const u64 left = s_top_until > now ? s_top_until - now : 0;
    const float a = left < VP_TOP_FADE_MS ? (float)left / (float)VP_TOP_FADE_MS : 1.0f;
    const u32 shade = C2D_Color32(0, 0, 0, (u8)(0xD0 * a)), clear = C2D_Color32(0, 0, 0, 0);
    const float x = 20.0f + floorf(p_depth(right_eye, 2.0f) + 0.5f), w = 360.0f, base = 62.0f;
    const bool hours = sv.duration_ms >= 3600e3;
    char buf[24];

    C2D_DrawRectangle(0, 0, VP_Z, 400, 96, shade, shade, clear, clear);
    p_clock(sv.display_pos_ms, hours, '\0', buf, sizeof(buf));
    p_num(buf, x, 16, 0.5f, p_alpha(VP_COL_TEXT, a));
    if (sv.duration_ms > 0.0) {
        const float head = p_ratio(Player_view()->media_current_pos, sv.duration_ms) * w;
        p_clock(sv.duration_ms - sv.display_pos_ms, hours, '-', buf, sizeof(buf));
        p_text(buf, x + w, 28, VP_FONT_SMALL, p_alpha(VP_COL_TEXT, a), VP_RIGHT_ALIGN);
        p_time_scale(x, w, base, sv.duration_ms, Player_view()->media_current_pos, p_alpha(VP_COL_TEXT, a),
                     p_alpha(VP_COL_TEXT, 0.4f * a));
        p_needle(x + head, base - 17, base + 4, p_alpha(VP_COL_ACCENT, a));
        if (sv.is_drag_active || sv.is_seeking)
            p_needle(x + p_ratio(sv.display_pos_ms, sv.duration_ms) * w, base - 21, base + 4, p_alpha(VP_COL_TEXT, a));
    }
}

/* Nothing playing: the name, and a time scale running away into the screen. */
void Vid_panel_draw_top_idle(bool right_eye)
{
    if (Player_view()->settings.skin == VID_SKIN_CLASSIC) {
        Vid_classic_draw_top_idle();
        return;
    }
    const float x0 = 36.0f, end = 456.0f, cy = 152.0f;
    for (int i = 30; i > 0; i--) {
        const float near = 1.0f / (1.0f + 0.1f * (float)i);
        const float h = floorf(((i % 5) ? 26.0f : 56.0f) * near * 0.5f + 0.5f);
        p_rect(floorf(end - (end - x0) * near + p_depth(right_eye, -4.5f * (1.0f - near)) + 0.5f), cy - h, 1, h * 2.0f,
               p_alpha(VP_COL_TEXT, near * 0.95f));
    }
    p_needle(x0 + 1, cy - 30, cy + 30, VP_COL_ACCENT);
    p_num("topos", x0 + 4.0f + floorf(p_depth(right_eye, 3.0f) + 0.5f), 58, 1.0f, VP_COL_TEXT);
}

float Vid_ui_depth(bool right_eye, float depth) { return p_depth(right_eye, depth); }
