#include "panel_widgets.h"
#include "vid_player.h"
#include "vid_panel_layout.h"
#include "vid_panel_theme.h"
#include "vid_numerals.h"
#include "system/font.h"
#include "system/draw/draw.h"
#include "system/util/util.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

void Panel_draw_player(bool volume_msg, bool sub_msg)
{
    const bool osd = Player_view()->settings.osd;
    char name[FS_NAME_LEN], fit[FS_NAME_LEN], buf[64];

    if (Player_view()->state == PLAYER_STATE_IDLE) {
        if (!osd) {
            /* The same instrument, not lit. */
            p_text("nothing playing", VP_MARGIN, VP_PLAYER_TITLE_CY, VP_FONT_TITLE, VP_COL_TEXT, VP_LEFT);
            p_text("choose a video in files", VP_MARGIN, VP_PLAYER_META_CY, VP_FONT_SMALL, VP_COL_FAINT, VP_LEFT);
            p_num("0:00:00", VP_PLAYER_TIME_X, VP_PLAYER_TIME_Y, 1.0f, VP_COL_LINE);
            p_time_scale(VP_PROGRESS_X_MIN, VP_PROGRESS_TOTAL_W, VP_PROGRESS_Y, 7200e3, -1.0, VP_COL_TEXT, VP_COL_LINE);
        }
        p_draw_tabs();
        return;
    }

    const VidSeekEngineView sv = VidSeekEngine_get_view();
    const char *ext;
    p_copy(name, sizeof(name), Player_view()->name, p_split_ext(Player_view()->name, &ext));
    Font_file_text(true);
    p_text(Font_fit(name, VP_FONT_TITLE, VP_RIGHT - VP_MARGIN, fit, sizeof(fit)), VP_MARGIN,
           osd ? VP_PLAYER_OSD_TITLE_CY : VP_PLAYER_TITLE_CY, VP_FONT_TITLE, VP_COL_TEXT, VP_LEFT);
    Font_file_text(false);

    const bool paused = Player_view()->state == PLAYER_STATE_PREPARE_PLAYING || Player_view()->user_playback_paused;
    const bool preview = sv.is_drag_active && sv.duration_ms > 0.0;
    const bool hours = sv.duration_ms >= 3600e3;
    const char *glyph = paused ? ">" : "|";
    if (volume_msg || sub_msg)
        Draw_set_refresh_needed(true);

    if (osd) {
        snprintf(buf, sizeof(buf), "%02" PRIu32 "fps", (uint32_t)Draw_query_fps());
        Font_osd(buf, VP_RIGHT, VP_PLAYER_STATUS_Y, VP_Z, VP_COL_TEXT, FONT_RIGHT);
        p_num(glyph, VP_PLAYER_OSD_PLAY_X, VP_PLAYER_SUB_CY - 11, 0.5f, VP_COL_TEXT);
        p_clock(sv.display_pos_ms, hours, '\0', buf, sizeof(buf));
        float w = p_text(buf, VP_MARGIN, VP_PLAYER_SUB_CY, VP_FONT_SMALL, VP_COL_TEXT, VP_LEFT);
        char status[32];
        if (volume_msg) snprintf(status, sizeof(status), "vol %u", (unsigned)Player_view()->settings.volume);
        else if (sub_msg) snprintf(status, sizeof(status), "sub %s", Player_view()->settings.subtitles.enabled ? "on" : "off");
        else snprintf(status, sizeof(status), "%s", p_player_status(&sv, buf, sizeof(buf)));
        p_text(status, VP_MARGIN + w + 6, VP_PLAYER_SUB_CY, VP_FONT_HINT, VP_COL_DIM, VP_LEFT);
    } else {
        if (volume_msg) {
            float w = p_text("volume", VP_MARGIN, VP_PLAYER_META_CY, VP_FONT_SMALL, VP_COL_TEXT, VP_LEFT);
            float x = floorf(VP_MARGIN + w + 10);
            p_value_scale(x, VP_SET_SLIDER_W, VP_PLAYER_META_CY, (float)Player_view()->settings.volume / 100.0f, VP_COL_TEXT, VP_COL_TEXT);
            snprintf(buf, sizeof(buf), "%u", (unsigned)Player_view()->settings.volume);
            p_text(buf, x + VP_SET_SLIDER_W + 10, VP_PLAYER_META_CY, VP_FONT_SMALL, VP_COL_TEXT, VP_LEFT);
        } else {
            if (sub_msg)
                snprintf(buf, sizeof(buf), "subtitles %s", Player_view()->settings.subtitles.enabled ? "on" : "off");
            else if (Player_view()->state == PLAYER_STATE_PREPARE_PLAYING)
                snprintf(buf, sizeof(buf), "%s", ext);
            else if (Player_view()->has_video == 0)
                snprintf(buf, sizeof(buf), "%s  audio", ext);
            else
                snprintf(buf, sizeof(buf), "%s  %s  %u fps", ext, Player_view()->is_sbs_3d ? "3d" : "2d",
                         (unsigned)(Util_max_d(Player_view()->framerate, 0.0) + 0.5));
            p_text(buf, VP_MARGIN, VP_PLAYER_META_CY, VP_FONT_SMALL, sub_msg ? VP_COL_TEXT : VP_COL_FAINT, VP_LEFT);
        }

        /* Bright while the film runs or while you choose a new position. */
        p_clock(sv.display_pos_ms, hours, '\0', buf, sizeof(buf));
        p_num(buf, VP_PLAYER_TIME_X, VP_PLAYER_TIME_Y, 1.0f, (paused && !preview) ? VP_COL_DIM : VP_COL_TEXT);
        if (preview) {
            const double delta = sv.display_pos_ms - Player_view()->media_current_pos;
            p_clock(fabs(delta) + 500.0, false, delta < 0.0 ? '-' : '+', buf, sizeof(buf));
            p_num(buf, VP_RIGHT + 4 - p_num(buf, 0, 0, 0.5f, 0), VP_PLAYER_TIME_Y + VID_NUMERAL_CAP / 2, 0.5f, VP_COL_TEXT);
        } else
            p_num(glyph, paused ? VP_PLAYER_PLAY_X : VP_PLAYER_PAUSE_X, VP_PLAYER_TIME_Y, 1.0f, VP_COL_TEXT);
        p_text(p_player_status(&sv, buf, sizeof(buf)), VP_MARGIN, VP_PLAYER_SUB_CY, VP_FONT_SMALL, VP_COL_DIM, VP_LEFT);
    }

    /* 亮刻度和红针 = 实际播放头；白针 = 预览 / 跳转目标。 */
    if (sv.duration_ms > 0.0) {
        const float head   = p_ratio(Player_view()->media_current_pos, sv.duration_ms) * VP_PROGRESS_TOTAL_W;
        const float target = p_ratio(sv.display_pos_ms, sv.duration_ms) * VP_PROGRESS_TOTAL_W;
        const float top = VP_PROGRESS_Y - VP_NEEDLE_TOP, bottom = VP_PROGRESS_Y + VP_NEEDLE_BOTTOM;
        p_time_scale(VP_PROGRESS_X_MIN, VP_PROGRESS_TOTAL_W, VP_PROGRESS_Y, sv.duration_ms,
                     Player_view()->media_current_pos, VP_COL_TEXT, VP_COL_LINE);
        p_needle(VP_PROGRESS_X_MIN + head, top, bottom, VP_COL_ACCENT);
        if (sv.is_drag_active || sv.is_seeking)
            p_needle(VP_PROGRESS_X_MIN + target, top - 4, bottom, VP_COL_TEXT);
        p_clock(sv.duration_ms - sv.display_pos_ms, hours, '-', buf, sizeof(buf));
        p_text(buf, VP_RIGHT, VP_PLAYER_SUB_CY, VP_FONT_SMALL, VP_COL_FAINT, VP_RIGHT_ALIGN);
    }
    p_draw_tabs();
}
