#include "vid_panel.h"
#include "vid_panel_fs.h"
#include "vid_panel_menu.h"
#include "vid_panel_theme.h"
#include "vid_panel_layout.h"
#include "vid_panel_settings.h"
#include "vid_numerals.h"
#include "vid_state.h"
#include "vid_cmd.h"
#include "vid_seek_engine.h"
#include "vid_screen.h"
#include "vid_settings.h"
#include "vid_panel_draw.h"
#include "vid_skin.h"
#include "vid_classic.h"

#include <citro2d.h>
#include <citro3d.h>
#include <3ds.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <malloc.h>

#include "system/draw/draw.h"
#include "system/draw/text_cache.h"
#include "system/sem.h"
#include "system/util/err.h"
#include "system/util/hid.h"
#include "system/util/hid_types.h"
#include "system/util/log.h"
#include "system/util/util.h"
#include "system/util/sync.h"

/* ──────────────────────────────────────────────────────────────────────────────
 * Static state (private to this module)
 * ────────────────────────────────────────────────────────────────────────────*/
static C2D_Font    s_font = NULL;
static unsigned    s_applied_font = VID_FONT_COUNT;
static bool        s_font_unavailable;
static C2D_TextBuf s_tbuf = NULL;
/* Layout cache for s_font: unchanged strings are not re-parsed on every redraw (see text_cache.h).
 * NULL is fine: p_text_layout() then parses into s_tbuf every time, as before. */
static Draw_text_cache* s_tcache = NULL;
#define VP_TEXT_CACHE_GLYPHS 2048

/* 依赖注入上下文（由 Vid_panel_init 写入，之后只读） */
static VidPanelCtx s_ctx = { 0, };

/* Back-reference to previous panel (for Settings "Back" action) */
static Vid_panel   s_panel_before_setting = VID_PANEL_PLAYER;

/* Lawvere 信息覆盖层（仅设置面板） */
static bool        s_quick_menu_open = false;

/* File browser */
static FsListing s_listing       = { { { {0}, 0 } }, 0 };
static char      s_path[FS_PATH_LEN];
static int       s_selected      = 0;
static int       s_scroll_off    = 0;
static unsigned  s_list_generation = 0;
static int       s_flash_row     = -1;
static u64       s_flash_until   = 0;   /* osGetTime() ms，到期后清除闪 */
static int       s_touch_x0      = -1;  /* press x – used for hit-test on release */
static int       s_touch_y0      = -1;
static int       s_touch_off0    = 0;
static int       s_touch_state   = 0;   /* 0=idle 1=press(may tap) 2=dragging */
static int       s_press_row     = -1;  /* row highlighted on press-down */

/* Files panel scrollbar drag state (mirrors Settings drag state) */
/* s_fs_drag: 0=idle 1=tentative 2=dragging-content 3=dragging-scrollbar */
static int       s_fs_drag       = 0;
static int       s_fs_touch_y0   = 0;
static int       s_fs_scroll0    = 0;   /* s_scroll_off (rows) at drag start */

/* Settings panel: slider under the finger, -1 = none */
static int       s_slider_row    = -1;

/* Marker beside the selected row: where it is drawn now, -1 = put it at the row at once */
static float     s_cursor_y      = -1.0f;
static u64       s_cursor_ts     = 0;

/* Files: the current folder has a parent we may go to (refreshed with the listing) */
static bool      s_can_go_up     = false;

/* Settings: left edges of the options of the selected row, and the right edge (written by the draw) */
static float     s_option_x[VP_SETTING_MAX_OPTS + 1];
static int       s_options       = 0;

/* Player: short messages. osGetTime() ms, 0 = none */
static u64       s_volume_until  = 0;
static u64       s_sub_until     = 0;
static u64       s_unsaved_since = 0;    /* settings not written yet when != 0 */
static u64       s_top_until     = 0;    /* time line on the top screen */
#define VP_MESSAGE_MS     1300u
#define VP_TOP_TIME_MS    1500u
#define VP_TOP_FADE_MS    250u
#define VP_SAVE_AFTER_MS  1000u

/* Player panel seek state: -1 = not seeking, >=0 = current seek-line screen X */
static int       s_seek_x        = -1;

/* FILES：从列表打开失败（非空路径但无法播放） */
static bool            s_files_play_err_visible = false;
static Draw_image_data s_files_play_err_ok      = { 0, };

/* ──────────────────────────────────────────────────────────────────────────────
 * Internal drawing helpers
 * ────────────────────────────────────────────────────────────────────────────*/

/* citro2d 的 z 不用于层叠：同一层全部 0.5f，靠绘制顺序覆盖；只有整页提示用更高的 z。 */
#define VP_Z          0.5f
#define VP_Z_ROW_TEXT VP_Z
#define VP_Z_NOTE     0.60f

/* Lay out str (parse + optimize) for drawing/measuring with s_font.
 * Uses the layout cache; falls back to parsing into s_tbuf (old path) if the string can not be cached.
 * The result must be used (measured / drawn) before the next p_text_layout() call.
 * Returns false if nothing could be laid out: the caller then skips this text. */
static bool p_text_layout(const char *str, C2D_Text *out)
{
    if (!str || str[0] == '\0' || !out) return false;
    if (Draw_text_cache_get(s_tcache, str, strlen(str), out)) return true;
    if (!s_tbuf) return false;
    /* Fallback: the result is used right away, so the buffer can be cleared first (no truncation). */
    C2D_TextBufClear(s_tbuf);
    if (!C2D_TextFontParse(out, s_font, s_tbuf, str)) return false;
    C2D_TextOptimize(out);
    return true;
}

/* Width as drawn. This citro2d measures with the system font's scale but draws with the scale of s_font;
 * the two differ when the fonts have different cell heights. */
static float p_drawn_width(const C2D_Text *t, float scale)
{
    FINF_s *used = s_font ? C2D_FontGetInfo(s_font) : NULL;
    FINF_s *sys = used ? C2D_FontGetInfo(NULL) : NULL;
    if (used && sys && used->tglp && sys->tglp && used->tglp->cellHeight && sys->tglp->cellHeight)
        scale *= (float)sys->tglp->cellHeight / (float)used->tglp->cellHeight;
    return t->width * scale;
}

typedef enum { VP_LEFT, VP_CENTER, VP_RIGHT_ALIGN } VpAlign;

static void p_rect(float x, float y, float w, float h, u32 color)
{
    if (w > 0.0f && h > 0.0f)
        C2D_DrawRectSolid(x, y, VP_Z, w, h, color);
}

static u32 p_alpha(u32 color, float a)
{
    u32 v = (u32)((float)(color >> 24) * a + 0.5f);
    return (color & 0x00FFFFFFu) | (v << 24);
}

/* One line, vertically centered on cy. Returns its width. */
static float p_text_z(const char *str, float x, float cy, float z, float scale, u32 color, VpAlign align)
{
    C2D_Text t;
    if (!p_text_layout(str, &t)) return 0.0f;
    float w = p_drawn_width(&t, scale);
    if (align == VP_CENTER) x -= w * 0.5f;
    else if (align == VP_RIGHT_ALIGN) x -= w;
    /* Whole pixels keep the glyph edges sharp. */
    C2D_DrawText(&t, C2D_WithColor, floorf(x + 0.5f), floorf(cy - 15.0f * scale + 0.5f), z, scale, scale, color);
    return w;
}

static float p_text(const char *str, float x, float cy, float scale, u32 color, VpAlign align)
{
    return p_text_z(str, x, cy, VP_Z, scale, color, align);
}

static float p_text_width(const char *str, float scale)
{
    C2D_Text t;
    return p_text_layout(str, &t) ? p_drawn_width(&t, scale) : 0.0f;
}

/* Copy str, shortened with "..." when it is wider than max_w. Glyph widths only, nothing is parsed,
 * and the result is the same every frame so that it stays in the layout cache. */
static const char *p_fit(const char *str, float scale, float max_w, char *out, size_t cap)
{
    FINF_s *info = C2D_FontGetInfo(s_font);
    /* Citro2D scales every font to a 30 px cell (same as the subtitle measuring below). */
    float k = scale * 30.0f / ((info && info->tglp && info->tglp->cellHeight)
        ? (float)info->tglp->cellHeight : 30.0f);
    charWidthInfo_s *dot = C2D_FontGetCharWidthInfo(s_font, C2D_FontGlyphIndexFromCodePoint(s_font, '.'));
    float dots = 3.0f * (dot ? (float)dot->charWidth : 10.0f) * k;
    float width = 0.0f;
    size_t pos = 0, cut = 0;

    while (str[pos]) {
        uint32_t cp;
        ssize_t len = decode_utf8(&cp, (const uint8_t *)&str[pos]);
        if (len <= 0) break;
        charWidthInfo_s *w = C2D_FontGetCharWidthInfo(s_font, C2D_FontGlyphIndexFromCodePoint(s_font, cp));
        width += (w ? (float)w->charWidth : 30.0f) * k;
        if (width > max_w) {
            if (cut > cap - 4) cut = 0;
            memcpy(out, str, cut);
            strcpy(out + cut, "...");
            return out;
        }
        pos += (size_t)len;
        if (width + dots <= max_w) cut = pos;
    }
    return str;
}

/* Arrow tip pointing right (dir = 1) or left (dir = -1) */
static void p_chevron(float x, float cy, int dir, u32 color)
{
    for (int k = -3; k <= 3; k++)
        p_rect(x + (float)(dir * (1 - abs(k))), cy + (float)k, 2, 1, color);
}

/* ── Large numerals (vid_numerals.c): one alpha texture, tinted like text ── */

static C3D_Tex s_num_tex;
static bool    s_num_ready = false;

static void p_num_init(void)
{
    if (s_num_ready || !C3D_TexInit(&s_num_tex, VID_NUMERAL_TEX_W, VID_NUMERAL_TEX_H, GPU_A8)) return;
    C3D_TexUpload(&s_num_tex, vid_numerals_tex);
    /* Linear: exact at full size on whole pixels, and a clean 2x2 average at half size. */
    C3D_TexSetFilter(&s_num_tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&s_num_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    s_num_ready = true;
}

static void p_num_exit(void)
{
    if (s_num_ready) C3D_TexDelete(&s_num_tex);
    s_num_ready = false;
}

/* str uses VID_NUMERAL_CHARS only. (x, y) = pen and top of the digits, size = 1 or 0.5.
 * Returns the width; draws nothing when color is 0. */
static float p_num(const char *str, float x, float y, float size, u32 color)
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
static void p_needle(float x, float y0, float y1, u32 color)
{
    p_rect(floorf(x + 0.5f) - 1.0f, y0, 2, y1 - y0, color);
}

/* Ticks at round times, so that their number says how long the film is. Lit up to lit_ms.
 * The last tick is the end of the film. */
static void p_time_scale(float x, float w, float base, double duration_ms, double lit_ms, u32 lit, u32 unlit)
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
static void p_value_scale(float x, float w, float cy, float value, u32 lit, u32 needle)
{
    const float at = floorf(w * value + 0.5f);
    for (float t = 0.0f; t <= w; t += VP_SCALE_STEP)
        p_rect(x + t, cy - 3, 1, 6, t <= at ? lit : VP_COL_LINE);
    p_needle(x + at, cy - 7, cy + 7, needle);
}

/* List position: ticks at the right edge, lit where the visible rows are. */
static void p_scroll_scale(int top, int track, int total, int visible, int offset, bool dragging)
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
static float p_cursor_glide(float cy, bool snap)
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

static void p_row_cursor(float cy, u32 color)
{
    p_rect(VP_CURSOR_X, floorf(cy) - VP_CURSOR_H / 2, VP_CURSOR_W, VP_CURSOR_H, color);
}

/* with_hours: digits keep their place for the whole film. */
static void p_clock(double ms, bool with_hours, char sign, char *out, size_t cap)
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

/* files / player / settings: same place on every panel, with the button that goes there. */
static void p_draw_tabs(void)
{
    static const struct { Vid_panel panel; const char *label; } tab[] = {
        { VID_PANEL_FILES, "files" }, { VID_PANEL_PLAYER, "player" }, { VID_PANEL_SETTING, "settings" },
    };
    p_rect(0, VP_TAB_Y, VP_SCREEN_W, VP_SCREEN_H - VP_TAB_Y, VP_COL_BG);

    for (int i = 0; i < 3; i++) {
        bool active = vid_player.panel == tab[i].panel;
        const char *key = "";
        if (active)
            ;
        else if (vid_player.panel == VID_PANEL_SETTING)
            key = (tab[i].panel == s_panel_before_setting) ? "start" : "";
        else
            key = (tab[i].panel == VID_PANEL_SETTING) ? "start" : "x";

        float w = p_text_width(tab[i].label, VP_FONT_BODY);
        float kw = key[0] ? p_text_width(key, VP_FONT_HINT) + 5.0f : 0.0f;
        float x = (i == 0) ? (float)VP_MARGIN : (i == 2) ? (float)VP_RIGHT - w - kw
                                                         : ((float)VP_SCREEN_W - w - kw) * 0.5f;
        x = floorf(x + 0.5f);
        p_text(tab[i].label, x, VP_TAB_CY, VP_FONT_BODY, active ? VP_COL_TEXT : VP_COL_DIM, VP_LEFT);
        if (key[0])
            p_text(key, x + w + 5.0f, VP_TAB_CY + 1, VP_FONT_HINT, VP_COL_FAINT, VP_LEFT);
    }
}

static void p_draw_header(const char *title, bool can_go_back, const char *right)
{
    char fit[FS_NAME_LEN];
    float x = VP_MARGIN;
    p_rect(0, 0, VP_SCREEN_W, VP_HEADER_H, VP_COL_BG);
    if (can_go_back) {
        p_chevron(x + 2, VP_HEADER_CY, -1, VP_COL_DIM);
        x += 13.0f;
    }
    p_text(p_fit(title, VP_FONT_SMALL, 220.0f - x, fit, sizeof(fit)), x, VP_HEADER_CY, VP_FONT_SMALL, VP_COL_DIM, VP_LEFT);
    if (right)
        p_text(right, VP_RIGHT, VP_HEADER_CY, VP_FONT_SMALL, VP_COL_FAINT, VP_RIGHT_ALIGN);
}

/* ──────────────────────────────────────────────────────────────────────────────
 * Internal: file browser helpers
 * ────────────────────────────────────────────────────────────────────────────*/

static void panel_reload_listing(void);

/* 设置项「媒体目录」在卡上的实际路径：优先 sdmc:/movies，兼容旧版 sdmc:/movie；均无则返回 NULL → 回退 TF 根。 */
static const char *panel_media_sdmc_path(void)
{
    if (fs_directory_exists("sdmc:/movies"))
        return "sdmc:/movies";
    if (fs_directory_exists("sdmc:/movie"))
        return "sdmc:/movie";
    return NULL;
}

/* Effective top of file browser: 媒体模式且卡上存在上述目录之一 → 该目录；否则 sdmc:/ */
static void panel_effective_files_root(char *out, size_t out_sz)
{
    if (vid_player.fs_browser_root_mode == VID_FS_BROWSER_ROOT_MOVIE) {
        const char *p = panel_media_sdmc_path();
        if (p) {
            snprintf(out, out_sz, "%s", p);
            return;
        }
    }
    snprintf(out, out_sz, "sdmc:/");
}

void Vid_panel_files_sync_after_settings_load(void)
{
    char root[FS_PATH_LEN];

    panel_effective_files_root(root, sizeof(root));
    snprintf(s_path, sizeof(s_path), "%s", root);
    /* 须始终刷新列表：否则当前若在 PLAYER，s_path 已随存档更新而 s_listing 仍是 init 时默认根目录的快照 */
    panel_reload_listing();
}

void Vid_panel_files_on_root_mode_changed(void)
{
    char root[FS_PATH_LEN];

    panel_effective_files_root(root, sizeof(root));
    fs_path_clamp_to_root(s_path, root);
    /* 与 s_path 保持一致，避免在设置里改根目录后进入文件页仍显示旧目录列表 */
    panel_reload_listing();
}

static void panel_reload_listing(void)
{
    fs_list(s_path, &s_listing);
    s_list_generation++;
    s_selected    = 0;
    s_scroll_off  = 0;
    s_flash_row   = -1;
    s_cursor_y    = -1.0f;
    s_flash_until = 0;

    char root[FS_PATH_LEN], parent[FS_PATH_LEN];
    panel_effective_files_root(root, sizeof(root));
    snprintf(parent, sizeof(parent), "%s", s_path);
    s_can_go_up = fs_path_up_bounded(parent, root) != 0;
}

static int p_visible_rows(void) { return vid_player.skin == VID_SKIN_CLASSIC ? VID_CLASSIC_ROWS : VP_VISIBLE_ROWS; }

static void panel_clamp_scroll(void)
{
    int max_off = s_listing.count - p_visible_rows();
    if (max_off < 0) max_off = 0;
    if (s_scroll_off > max_off) s_scroll_off = max_off;
    if (s_scroll_off < 0)       s_scroll_off = 0;
}

/* ──────────────────────────────────────────────────────────────────────────────
 * Internal: open a selected file for playback
 * ────────────────────────────────────────────────────────────────────────────*/
static void panel_open_file(const char *filename, const char *directory)
{
    Vid_file *file_data = (Vid_file *)malloc(sizeof(Vid_file));
    if (!file_data) return;

    /* vid_decode.c 把 directory + name 拼成传给 FFmpeg 的路径：
     *   Util_str_set(&path, file.directory);
     *   Util_str_add(&path, file.name);
     * 约定：directory 为 "/Videos/"（无 sdmc:，末尾有 /），name 为 "movie.mp4"。
     * s_path 常为 "sdmc:/Videos"：去掉 "sdmc:" 前缀并保证末尾 '/'。 */
    file_data->index = 0;
    file_data->request_player_panel_on_ok = true;
    snprintf(file_data->name, sizeof(file_data->name), "%s", filename);

    {
        const char *dir = directory;
        /* 去掉 "sdmc:" 前缀，与解码层路径约定一致 */
        if (strncmp(dir, "sdmc:", 5) == 0)
            dir += 5;

        int dlen = (int)strlen(dir);
        if (dlen > 0 && dir[dlen - 1] == '/') {
            snprintf(file_data->directory, sizeof(file_data->directory), "%s", dir);
        } else {
            snprintf(file_data->directory, sizeof(file_data->directory), "%s/", dir);
        }
    }

    Util_sync_lock(&vid_player.play_request_pending_lock, UINT64_MAX);
    if (vid_player.play_request_pending)
        free(vid_player.play_request_pending);
    vid_player.play_request_pending = file_data;
    Util_sync_unlock(&vid_player.play_request_pending_lock);

    vid_player.user_playback_paused = false;

    VidSeekEngine_mark_playback_not_started();

    uint32_t result = DEF_ERR_OTHER;
    DEF_LOG_RESULT_SMART(result,
        Util_queue_add(&vid_player.decode_thread_command_queue,
                       DECODE_THREAD_PLAY_REQUEST,
                       NULL, QUEUE_OP_TIMEOUT_US,
                       (Queue_option)(QUEUE_OPTION_SEND_TO_FRONT | QUEUE_OPTION_DO_NOT_ADD_IF_EXIST)),
        (result == DEF_SUCCESS), result);
}

static void p_draw_files_play_error_overlay(void)
{
    if (!s_files_play_err_visible)
        return;
    if (!s_tbuf)
        return;
    if (vid_player.skin == VID_SKIN_CLASSIC) {
        Vid_classic_draw_error();
        return;
    }

    C2D_DrawRectSolid(0, 0, VP_Z_NOTE, VP_SCREEN_W, VP_SCREEN_H, VP_COL_BG);
    p_text_z("can't open this file", VP_MARGIN, VP_NOTE_CY, VP_Z_NOTE, VP_FONT_TITLE, VP_COL_TEXT, VP_LEFT);
    p_text_z("format not supported", VP_MARGIN, VP_NOTE_SUB_CY, VP_Z_NOTE, VP_FONT_BODY, VP_COL_DIM, VP_LEFT);
    float w = p_text_z("ok", VP_MARGIN, VP_TAB_CY, VP_Z_NOTE, VP_FONT_BODY,
                       s_files_play_err_ok.selected ? VP_COL_DIM : VP_COL_TEXT, VP_LEFT);
    p_text_z("a", VP_MARGIN + w + 5, VP_TAB_CY + 1, VP_Z_NOTE, VP_FONT_HINT, VP_COL_FAINT, VP_LEFT);

    /* The whole bottom strip is the button. */
    s_files_play_err_ok.x      = 0.0;
    s_files_play_err_ok.y      = VP_TAB_Y;
    s_files_play_err_ok.x_size = VP_SCREEN_W;
    s_files_play_err_ok.y_size = VP_SCREEN_H - VP_TAB_Y;
}

void Vid_panel_files_show_play_error(void)
{
    s_files_play_err_visible     = true;
    s_files_play_err_ok.selected = false;
    s_files_play_err_ok.x       = 0.0;
    s_files_play_err_ok.y       = VP_TAB_Y;
    s_files_play_err_ok.x_size  = VP_SCREEN_W;
    s_files_play_err_ok.y_size  = VP_SCREEN_H - VP_TAB_Y;
}

bool Vid_panel_files_play_error_is_visible(void)
{
    return s_files_play_err_visible;
}

void Vid_panel_files_play_error_hid(const Hid_info *k)
{
    if (!s_files_play_err_visible || !k)
        return;

    if ((DEF_HID_PHY_PR(k->touch) && DEF_HID_INIT_IN(s_files_play_err_ok, (*k))) || DEF_HID_PHY_PR(k->a))
    {
        s_files_play_err_ok.selected = true;
        Draw_set_refresh_needed(true);
    }

    if (((DEF_HID_PR_EM(k->touch, 1) || DEF_HID_HD(k->touch)) && DEF_HID_INIT_LAST_IN(s_files_play_err_ok, (*k)))
    || (DEF_HID_PR_EM(k->a, 1) || DEF_HID_HD(k->a)))
    {
        s_files_play_err_visible     = false;
        s_files_play_err_ok.selected = false;
        Util_hid_reset_key_state(HID_KEY_BIT_ALL);
        Draw_set_refresh_needed(true);
        return;
    }

    if (DEF_HID_PHY_NP(k->touch) && DEF_HID_PHY_NP(k->a))
    {
        if (s_files_play_err_ok.selected)
            Draw_set_refresh_needed(true);
        s_files_play_err_ok.selected = false;
    }
}

/* ──────────────────────────────────────────────────────────────────────────────
 * Panel rendering
 * ────────────────────────────────────────────────────────────────────────────*/

/* "movie.mkv" -> length of "movie"; *ext = "mkv". Anything odd stays whole with an empty *ext. */
static size_t p_split_ext(const char *name, const char **ext)
{
    const char *dot = strrchr(name, '.');
    size_t len = strlen(name);
    *ext = "";
    if (!dot || dot == name || !dot[1] || strlen(dot + 1) > 5 || strchr(dot, ' ')) return len;
    *ext = dot + 1;
    return (size_t)(dot - name);
}

static void p_copy(char *out, size_t cap, const char *str, size_t len)
{
    if (len >= cap) len = cap - 1;
    memcpy(out, str, len);
    out[len] = '\0';
}

/* The folder shown in the list is the one the open file came from. */
static bool p_list_is_playing_folder(void)
{
    if (vid_player.state == PLAYER_STATE_IDLE || !vid_player.file.name[0]) return false;
    const char *dir = strncmp(s_path, "sdmc:", 5) ? s_path : s_path + 5;
    size_t len = strlen(dir);
    while (len && dir[len - 1] == '/') len--;
    return !strncmp(vid_player.file.directory, dir, len) && !strcmp(&vid_player.file.directory[len], "/");
}

static void draw_files_panel(void)
{
    char name[FS_NAME_LEN], fit[FS_NAME_LEN], count[32];
    const bool here = p_list_is_playing_folder();
    float playing_cy = -1.0f;

    /* Flash：按绝对时间结束，与帧率无关 */
    if (s_flash_row >= 0 && (u64)osGetTime() >= s_flash_until)
        s_flash_row = -1;
    if (s_flash_row >= 0)
        Draw_set_refresh_needed(true);

    p_rect(0, 0, VP_SCREEN_W, VP_SCREEN_H, VP_COL_BG);

    if (s_listing.count == 0)
        p_text("empty folder", VP_MARGIN, VP_LIST_Y + VP_ROW_H * 0.5f, VP_FONT_BODY, VP_COL_DIM, VP_LEFT);

    for (int i = s_scroll_off; i < s_listing.count && i < s_scroll_off + VP_VISIBLE_ROWS; i++) {
        const FsEntry *e = &s_listing.entries[i];
        const float y  = (float)(VP_LIST_Y + (i - s_scroll_off) * VP_ROW_H);
        const float cy = y + VP_ROW_H * 0.5f;
        const bool playing = here && e->type == FS_FILE && !strcmp(e->name, vid_player.file.name);
        const char *ext = "";

        const bool on = i == s_selected || i == s_flash_row;

        if (i == s_flash_row)
            p_rect(0, y, VP_SCROLLBAR_X, VP_ROW_H, VP_COL_PRESSED);
        if (i == s_selected)
            p_row_cursor(p_cursor_glide(cy, s_fs_drag >= 2), VP_COL_TEXT);
        if (playing)
            playing_cy = cy;

        p_copy(name, sizeof(name), e->name, e->type == FS_DIR ? strlen(e->name) : p_split_ext(e->name, &ext));
        p_text(p_fit(name, VP_FONT_BODY, VP_LIST_NAME_RIGHT - VP_MARGIN, fit, sizeof(fit)),
               VP_MARGIN, cy, VP_FONT_BODY, on ? VP_COL_TEXT : VP_COL_DIM, VP_LEFT);
        if (e->type == FS_DIR)
            p_chevron(VP_LIST_EXT_X - 4, cy, 1, on ? VP_COL_TEXT : VP_COL_FAINT);
        else
            p_text(ext, VP_LIST_EXT_X, cy, VP_FONT_HINT, VP_COL_FAINT, VP_RIGHT_ALIGN);
    }
    if (playing_cy >= 0.0f)
        p_row_cursor(playing_cy, VP_COL_ACCENT);
    p_scroll_scale(VP_LIST_Y, VP_LIST_CONTENT_BOT - VP_LIST_Y, s_listing.count, VP_VISIBLE_ROWS,
                   s_scroll_off, s_fs_drag == 3);

    /* Folder name only; the SD card root has none. */
    const char *folder = strrchr(s_path, '/');
    folder = (folder && folder[1]) ? folder + 1 : "sd card";
    count[0] = '\0';
    if (s_listing.count > 0)
        snprintf(count, sizeof(count), "%d / %d", s_selected + 1, s_listing.count);
    p_draw_header(folder, s_can_go_up, count);
    p_draw_tabs();
}

/* The selected row shows all its options; the others only what is chosen. */
static void p_draw_options(const VpSettingRowDesc *d, int value, float cy)
{
    float x = VP_RIGHT;
    for (int k = 0; k < d->num_opts; k++)
        x -= p_text_width(d->opt_labels[k], VP_FONT_BODY) + (k ? VP_SET_OPTION_GAP : 0.0f);
    for (int k = 0; k < d->num_opts; k++) {
        s_option_x[k] = x;
        x += p_text(d->opt_labels[k], x, cy, VP_FONT_BODY, k == value ? VP_COL_TEXT : VP_COL_FAINT, VP_LEFT) + VP_SET_OPTION_GAP;
    }
    s_option_x[d->num_opts] = x;
    s_options = d->num_opts;
}

static void draw_setting_panel(void)
{
    VpSettingsView sv;
    char text[64], fit[64];
    vid_panel_settings_fill_view(&sv);

    p_rect(0, 0, VP_SCREEN_W, VP_SCREEN_H, VP_COL_BG);

    for (int row = 0; row < sv.row_count; row++) {
        const VpSettingRowDesc *d = vid_panel_settings_row(row);
        const float cy = VP_SET_Y + (float)row * VP_SET_ROW_H + VP_SET_ROW_H * 0.5f;
        const bool  on = row == sv.selected_row;
        const u32   color = on ? VP_COL_TEXT : VP_COL_DIM;
        if (!d) continue;
        if (on) {
            p_row_cursor(p_cursor_glide(cy, false), VP_COL_TEXT);
            s_options = 0;
        }
        p_text(d->label, VP_MARGIN, cy, VP_FONT_BODY, color, VP_LEFT);
        (void)vid_panel_settings_value_text(row, text, sizeof(text));

        switch (d->kind) {
            case VP_SETTING_ROW_CHOICE:
                if (on) p_draw_options(d, sv.values[row], cy);
                else p_text(text, VP_RIGHT, cy, VP_FONT_BODY, color, VP_RIGHT_ALIGN);
                break;
            case VP_SETTING_ROW_STEPPER: {
                const float right = on ? VP_RIGHT - 14.0f : VP_RIGHT;
                const float w = p_text(p_fit(text, VP_FONT_BODY, 150.0f, fit, sizeof(fit)), right, cy, VP_FONT_BODY, color, VP_RIGHT_ALIGN);
                if (!on) break;
                p_chevron(floorf(right - w - 12.0f), cy, -1, VP_COL_DIM);
                p_chevron(VP_SET_CHEVRON_X, cy, 1, VP_COL_DIM);
                s_option_x[0] = right - w - 22.0f;
                s_option_x[1] = right - w * 0.5f;
                s_option_x[2] = VP_SCREEN_W;
                s_options = 2;
                break;
            }
            case VP_SETTING_ROW_SLIDER: {
                const float part = (float)(sv.values[row] - d->slider_min) / (float)(d->slider_max - d->slider_min);
                p_value_scale(VP_SET_SLIDER_X, VP_SET_SLIDER_W, cy, part, color, color);
                p_text(text, VP_RIGHT, cy, VP_FONT_BODY, color, VP_RIGHT_ALIGN);
                break;
            }
            case VP_SETTING_ROW_SUBMENU:
                p_text(text, VP_SET_SUMMARY_RIGHT, cy, VP_FONT_SMALL, VP_COL_FAINT, VP_RIGHT_ALIGN);
                p_chevron(VP_SET_CHEVRON_X, cy, 1, on ? VP_COL_TEXT : VP_COL_FAINT);
                break;
        }
    }

    const VpSettingRowDesc *sel = vid_panel_settings_row(sv.selected_row);
    if (sel)
        p_text(vid_panel_settings_hint(sel->id), VP_MARGIN, VP_SET_HINT_CY, VP_FONT_SMALL, VP_COL_FAINT, VP_LEFT);

    p_draw_header(sv.title, vid_panel_settings_can_go_back(), "about  y");
    p_draw_tabs();
}

/* Citro2D represents the already mapped regional font with NULL. All four
 * standard regions share one archive. Only non-native handles are owned here. */
static bool p_load_panel_font(unsigned choice, C2D_Font *out)
{
    static const CFG_Region regions[VID_FONT_COUNT] = {
        [VID_FONT_KOR] = CFG_REGION_KOR, [VID_FONT_STD] = CFG_REGION_JPN,
        [VID_FONT_TWN] = CFG_REGION_TWN, [VID_FONT_CHN] = CFG_REGION_CHN,
    };
    *out = NULL;
    u8 region;
    if (choice >= VID_FONT_COUNT || R_FAILED(CFGU_SecureInfoGetRegion(&region)))
        return false;
    bool standard = region == CFG_REGION_JPN || region == CFG_REGION_USA ||
                    region == CFG_REGION_EUR || region == CFG_REGION_AUS;
    if (region == regions[choice] || (standard && choice == VID_FONT_STD))
        return R_SUCCEEDED(fontEnsureMapped());
    *out = C2D_FontLoadSystem(regions[choice]);
    return *out != NULL;
}

/* ──────────────────────────────────────────────────────────────────────────────
 * Public API
 * ────────────────────────────────────────────────────────────────────────────*/

void Vid_panel_init(VidPanelCtx ctx)
{
    s_ctx = ctx;
    // Settings are read after panel initialization. Load only the saved choice
    // on the first rendered frame.
    s_applied_font = VID_FONT_COUNT;
    s_font_unavailable = false;

    s_tbuf = C2D_TextBufNew(VP_TEXT_BUF_CHARS);
    p_num_init();
    /* Optional: on failure text is parsed every time as before. Bound to s_font: destroyed before it. */
    s_tcache = Draw_text_cache_create(s_font, VP_TEXT_CACHE_GLYPHS);

    vid_panel_settings_init();

    {
        char root0[FS_PATH_LEN];

        panel_effective_files_root(root0, sizeof(root0));
        snprintf(s_path, sizeof(s_path), "%s", root0);
    }
    panel_reload_listing();

    s_panel_before_setting = VID_PANEL_PLAYER;
    if (s_ctx.panel)
        *s_ctx.panel = VID_PANEL_PLAYER;
    else
        vid_player.panel = VID_PANEL_PLAYER;

    s_files_play_err_ok = Draw_get_empty_image();
    s_files_play_err_ok.selected = false;
}

/* The top screens share one immutable layout per frame. Keep its buffer
 * separate from the menu cache, which can be recycled on any lookup. */
static C2D_TextBuf sub_buf;
static char sub_last[SUB_TEXT_CAP];
static unsigned sub_size, sub_lines;
static float sub_scale;
static C2D_Text sub_rows[5];

// The HID callback only publishes the choice. Wait for FrameBegin to finish
// the previous GPU draw before retiring glyph sheets used by either screen.
void Vid_panel_sync_font(void)
{
    unsigned choice = __atomic_load_n(&vid_player.font_choice, __ATOMIC_ACQUIRE);
    if (choice == s_applied_font) return;

    Draw_text_cache_set_font(s_tcache, NULL);
    Draw_set_text_font(NULL);
    if (s_tbuf) C2D_TextBufClear(s_tbuf);
    if (sub_buf) C2D_TextBufClear(sub_buf);
    memset(sub_rows, 0, sizeof(sub_rows));
    sub_size = sub_lines = 0;
    if (s_font) C2D_FontFree(s_font);

    // A missing archive leaves the mapped system font available for the UI.
    // Never search other archives or replace individual characters.
    s_font_unavailable = !p_load_panel_font(choice, &s_font);
    s_applied_font = choice;
    Draw_text_cache_set_font(s_tcache, s_font);
    Draw_set_text_font(s_font);
}


bool Vid_panel_prepare_subtitle(int64_t ms, unsigned pixels)
{
    char text[SUB_TEXT_CAP];
    if (!VidSub_snapshot(ms, text)) return false;
    if (sub_size == pixels && !strcmp(text, sub_last)) return sub_lines > 0;
    if (!sub_buf) sub_buf = C2D_TextBufNew(512);
    if (!sub_buf) return false;
    C2D_TextBufClear(sub_buf);
    strcpy(sub_last, text);
    sub_size = pixels;
    sub_lines = 0;
    FINF_s *info = C2D_FontGetInfo(s_font);
    // Citro2D scales every font to a 30 px cell. Measure raw advances with
    // the same cell height to keep wrapping and drawing in agreement.
    sub_scale = (float)pixels / 30.0f;
    float advance_scale = (float)pixels / (info && info->tglp && info->tglp->cellHeight
        ? (float)info->tglp->cellHeight : 30.0f);
    char *line = text;
    while (*line && sub_lines < sizeof(sub_rows)/sizeof(sub_rows[0])) {
        char *p = line, *space = NULL;
        float width = 0;
        /* Word boundaries when available, glyph boundaries for CJK. */
        while (*p && *p != '\n') {
            uint32_t cp;
            ssize_t len = decode_utf8(&cp, (const uint8_t *)p);
            if (len <= 0) break;
            int index = C2D_FontGlyphIndexFromCodePoint(s_font, cp);
            charWidthInfo_s *w = C2D_FontGetCharWidthInfo(s_font, index);
            width += (w ? (float)w->charWidth : 30.0f) * advance_scale;
            if (*p == ' ') space = p;
            if (width > 380.0f && p != line) {
                if (space && space != line) p = space;
                break;
            }
            p += len;
        }
        char saved = *p;
        *p = 0;
        C2D_Text *row = &sub_rows[sub_lines];
        if (*line && C2D_TextFontParse(row, s_font, sub_buf, line)) {
            C2D_TextOptimize(row);
            ++sub_lines;
        }
        *p = saved;
        if (!saved || (p == line && saved != '\n')) break;
        line = p + (saved == '\n' || saved == ' ');
    }
    return sub_lines > 0;
}

void Vid_panel_draw_subtitle(void)
{
    float y = 232.0f - (float)(sub_lines * (sub_size + 2));
    static const int offset[][2] = {{-1,0},{1,0},{0,-1},{0,1},{0,0}};
    for (unsigned i = 0; i < sub_lines; ++i) {
        C2D_Text *row = &sub_rows[i];
        float x = floorf(200.0f - row->width * sub_scale * 0.5f);
        for (unsigned j = 0; j < 5; ++j)
            C2D_DrawText(row, C2D_WithColor, x + (float)offset[j][0], y + (float)offset[j][1],
                         VP_Z_ROW_TEXT, sub_scale, sub_scale, j == 4 ? 0xffffffffu : 0xff000000u);
        y += (float)(sub_size + 2);
    }
}

void Vid_panel_exit(void)
{
    if (s_unsaved_since) Vid_save_settings();
    s_unsaved_since = 0;
    Vid_skin_exit();
    if (sub_buf) { C2D_TextBufDelete(sub_buf); sub_buf = NULL; }
    sub_lines = sub_size = 0;
    p_num_exit();
    Draw_text_cache_destroy(s_tcache); s_tcache = NULL;
    if (s_tbuf) { C2D_TextBufDelete(s_tbuf); s_tbuf = NULL; }
    Draw_set_text_font(NULL);
    if (s_font)  { C2D_FontFree(s_font);        s_font  = NULL; }
    s_touch_x0 = s_touch_y0 = -1;
    s_quick_menu_open = false;
    s_files_play_err_visible     = false;
    s_files_play_err_ok.selected = false;
}

void Vid_panel_draw_overlay(void)
{
    if (!s_quick_menu_open || !s_tbuf) return;
    if (vid_player.panel != VID_PANEL_SETTING) return;

    C2D_DrawRectSolid(0, 0, VP_Z_NOTE, VP_SCREEN_W, VP_SCREEN_H, VP_COL_BG);
    p_text_z("software created by", VP_MARGIN, VP_NOTE_CY, VP_Z_NOTE, VP_FONT_BODY, VP_COL_DIM, VP_LEFT);
    p_text_z("William Lawvere", VP_MARGIN, VP_NOTE_SUB_CY, VP_Z_NOTE, VP_FONT_TITLE, VP_COL_TEXT, VP_LEFT);
}

void Vid_panel_toggle_quick_menu(void)
{
    if (vid_player.panel != VID_PANEL_SETTING)
        return;
    s_quick_menu_open = !s_quick_menu_open;
}

static const char *p_player_status(const VidSeekEngineView *sv, char *buf, size_t cap)
{
    if (vid_player.state == PLAYER_STATE_PREPARE_PLAYING) return "opening...";
    if (vid_player.state == PLAYER_STATE_BUFFERING) {
        double percent = vid_player.buffer_progress;
        snprintf(buf, cap, "buffering %d%%", (isfinite(percent) && percent > 0) ? (int)Util_min_d(percent, 100.0) : 0);
        return buf;
    }
    if (sv->is_seeking) return "seeking...";
    if (vid_player.state == PLAYER_STATE_PAUSE)
        return (sv->duration_ms > 0.0 && vid_player.media_current_pos >= sv->duration_ms - 1.0) ? "ended" : "paused";
    return "";
}

static float p_ratio(double pos, double duration)
{
    if (!isfinite(pos) || !(duration > 0.0)) return 0.0f;
    return (float)Util_min_d(Util_max_d(pos / duration, 0.0), 1.0);
}

static void draw_player_panel(void)
{
    const bool mod = vid_player.ui_mod;
    const u64 now = osGetTime();
    char name[FS_NAME_LEN], fit[FS_NAME_LEN], buf[64];

    if (vid_player.state == PLAYER_STATE_IDLE) {
        s_seek_x = -1;
        if (!mod) {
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
    p_copy(name, sizeof(name), vid_player.file.name, p_split_ext(vid_player.file.name, &ext));
    p_text(p_fit(name, VP_FONT_TITLE, VP_RIGHT - VP_MARGIN, fit, sizeof(fit)), VP_MARGIN,
           mod ? VP_PLAYER_MOD_TITLE_CY : VP_PLAYER_TITLE_CY, VP_FONT_TITLE, VP_COL_TEXT, VP_LEFT);

    const bool paused = vid_player.state == PLAYER_STATE_PREPARE_PLAYING || vid_player.user_playback_paused;
    const bool preview = sv.is_drag_active && sv.duration_ms > 0.0;
    const bool hours = sv.duration_ms >= 3600e3;
    const bool volume_msg = now < s_volume_until, sub_msg = now < s_sub_until;
    const char *glyph = paused ? ">" : "|";
    if (volume_msg || sub_msg)
        Draw_set_refresh_needed(true);

    if (mod) {
        snprintf(buf, sizeof(buf), "%02" PRIu32 "fps", (uint32_t)Draw_query_fps());
        p_text(buf, VP_RIGHT, VP_PLAYER_STATUS_Y + 6, VP_FONT_HINT, VP_COL_TEXT, VP_RIGHT_ALIGN);
        p_num(glyph, VP_PLAYER_MOD_PLAY_X, VP_PLAYER_SUB_CY - 11, 0.5f, VP_COL_TEXT);
        p_clock(sv.display_pos_ms, hours, '\0', buf, sizeof(buf));
        float w = p_text(buf, VP_MARGIN, VP_PLAYER_SUB_CY, VP_FONT_SMALL, VP_COL_TEXT, VP_LEFT);
        char status[32];
        if (volume_msg) snprintf(status, sizeof(status), "vol %u", (unsigned)vid_player.volume);
        else if (sub_msg) snprintf(status, sizeof(status), "sub %s", vid_player.subtitles.enabled ? "on" : "off");
        else snprintf(status, sizeof(status), "%s", p_player_status(&sv, buf, sizeof(buf)));
        p_text(status, VP_MARGIN + w + 6, VP_PLAYER_SUB_CY, VP_FONT_HINT, VP_COL_DIM, VP_LEFT);
    } else {
        if (volume_msg) {
            float w = p_text("volume", VP_MARGIN, VP_PLAYER_META_CY, VP_FONT_SMALL, VP_COL_TEXT, VP_LEFT);
            float x = floorf(VP_MARGIN + w + 10);
            p_value_scale(x, VP_SET_SLIDER_W, VP_PLAYER_META_CY, (float)vid_player.volume / 100.0f, VP_COL_TEXT, VP_COL_TEXT);
            snprintf(buf, sizeof(buf), "%u", (unsigned)vid_player.volume);
            p_text(buf, x + VP_SET_SLIDER_W + 10, VP_PLAYER_META_CY, VP_FONT_SMALL, VP_COL_TEXT, VP_LEFT);
        } else {
            if (sub_msg)
                snprintf(buf, sizeof(buf), "subtitles %s", vid_player.subtitles.enabled ? "on" : "off");
            else if (vid_player.state == PLAYER_STATE_PREPARE_PLAYING)
                snprintf(buf, sizeof(buf), "%s", ext);
            else if (vid_player.num_of_video_tracks == 0)
                snprintf(buf, sizeof(buf), "%s  audio", ext);
            else
                snprintf(buf, sizeof(buf), "%s  %s  %u fps", ext, vid_player.is_sbs_3d ? "3d" : "2d",
                         (unsigned)(Util_max_d(vid_player.video_info[EYE_LEFT].framerate, 0.0) + 0.5));
            p_text(buf, VP_MARGIN, VP_PLAYER_META_CY, VP_FONT_SMALL, sub_msg ? VP_COL_TEXT : VP_COL_FAINT, VP_LEFT);
        }

        /* Bright while the film runs or while you choose a new position. */
        p_clock(sv.display_pos_ms, hours, '\0', buf, sizeof(buf));
        p_num(buf, VP_PLAYER_TIME_X, VP_PLAYER_TIME_Y, 1.0f, (paused && !preview) ? VP_COL_DIM : VP_COL_TEXT);
        if (preview) {
            const double delta = sv.display_pos_ms - vid_player.media_current_pos;
            p_clock(fabs(delta) + 500.0, false, delta < 0.0 ? '-' : '+', buf, sizeof(buf));
            p_num(buf, VP_RIGHT + 4 - p_num(buf, 0, 0, 0.5f, 0), VP_PLAYER_TIME_Y + VID_NUMERAL_CAP / 2, 0.5f, VP_COL_TEXT);
        } else
            p_num(glyph, paused ? VP_PLAYER_PLAY_X : VP_PLAYER_PAUSE_X, VP_PLAYER_TIME_Y, 1.0f, VP_COL_TEXT);
        p_text(p_player_status(&sv, buf, sizeof(buf)), VP_MARGIN, VP_PLAYER_SUB_CY, VP_FONT_SMALL, VP_COL_DIM, VP_LEFT);
    }

    /* 亮刻度和红针 = 实际播放头；白针 = 预览 / 跳转目标。 */
    if (sv.duration_ms > 0.0) {
        const float head   = p_ratio(vid_player.media_current_pos, sv.duration_ms) * VP_PROGRESS_TOTAL_W;
        const float target = p_ratio(sv.display_pos_ms, sv.duration_ms) * VP_PROGRESS_TOTAL_W;
        const float top = VP_PROGRESS_Y - VP_NEEDLE_TOP, bottom = VP_PROGRESS_Y + VP_NEEDLE_BOTTOM;
        p_time_scale(VP_PROGRESS_X_MIN, VP_PROGRESS_TOTAL_W, VP_PROGRESS_Y, sv.duration_ms,
                     vid_player.media_current_pos, VP_COL_TEXT, VP_COL_LINE);
        p_needle(VP_PROGRESS_X_MIN + head, top, bottom, VP_COL_ACCENT);
        if (sv.is_drag_active || sv.is_seeking)
            p_needle(VP_PROGRESS_X_MIN + target, top - 4, bottom, VP_COL_TEXT);
        p_clock(sv.duration_ms - sv.display_pos_ms, hours, '-', buf, sizeof(buf));
        p_text(buf, VP_RIGHT, VP_PLAYER_SUB_CY, VP_FONT_SMALL, VP_COL_FAINT, VP_RIGHT_ALIGN);
    }
    p_draw_tabs();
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
    const bool paused = vid_player.user_playback_paused;

    if (vid_player.state == PLAYER_STATE_IDLE || vid_player.state == PLAYER_STATE_PREPARE_PLAYING) {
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
        const float head = p_ratio(vid_player.media_current_pos, sv.duration_ms) * w;
        p_clock(sv.duration_ms - sv.display_pos_ms, hours, '-', buf, sizeof(buf));
        p_text(buf, x + w, 28, VP_FONT_SMALL, p_alpha(VP_COL_TEXT, a), VP_RIGHT_ALIGN);
        p_time_scale(x, w, base, sv.duration_ms, vid_player.media_current_pos, p_alpha(VP_COL_TEXT, a),
                     p_alpha(VP_COL_TEXT, 0.4f * a));
        p_needle(x + head, base - 17, base + 4, p_alpha(VP_COL_ACCENT, a));
        if (sv.is_drag_active || sv.is_seeking)
            p_needle(x + p_ratio(sv.display_pos_ms, sv.duration_ms) * w, base - 21, base + 4, p_alpha(VP_COL_TEXT, a));
    }
}

/* Nothing playing: the name, and a time scale running away into the screen. */
void Vid_panel_draw_top_idle(bool right_eye)
{
    if (vid_player.skin == VID_SKIN_CLASSIC) {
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

/* ── Player buttons that have no settings row of their own ── */

void Vid_panel_volume_step(int delta)
{
    int v = (int)vid_player.volume + delta;
    Vid_set_volume((uint16_t)(v < 0 ? 0 : v > 100 ? 100 : v));
    s_volume_until = osGetTime() + VP_MESSAGE_MS;
    Vid_panel_save_soon();
}

/* Written once after the last change: an SD card write for every step could disturb playback. */
void Vid_panel_save_soon(void) { s_unsaved_since = osGetTime(); }

void Vid_panel_save_when_idle(void)
{
    if (!s_unsaved_since || osGetTime() < s_unsaved_since + VP_SAVE_AFTER_MS) return;
    s_unsaved_since = 0;
    Vid_save_settings();
}

void Vid_panel_toggle_subtitles(void)
{
    vid_player.subtitles.enabled = !vid_player.subtitles.enabled;
    VidSub_apply(vid_player.subtitles, vid_player.media_current_pos);
    Vid_panel_save_soon();
    s_sub_until = osGetTime() + VP_MESSAGE_MS;
    s_volume_until = 0;
}

void Vid_panel_draw_bottom(void)
{
    if (!s_tbuf) return;
    C2D_TextBufClear(s_tbuf);

    switch (vid_player.panel) {
        case VID_PANEL_FILES:   draw_files_panel();   break;
        case VID_PANEL_SETTING: draw_setting_panel(); break;
        default: break;
    }
}

/* ── Navigation ── */

/* Put the cursor on the open file if its folder is listed. */
void Vid_panel_select_playing_file(void)
{
    if (!p_list_is_playing_folder()) return;
    for (int i = 0; i < s_listing.count; i++) {
        if (s_listing.entries[i].type == FS_DIR || strcmp(s_listing.entries[i].name, vid_player.file.name)) continue;
        Vid_ui_list_select(i);
        return;
    }
}

void Vid_panel_go_files(void)
{
    s_seek_x          = -1;
    s_quick_menu_open = false;
    VidSeekEngine_cancel_kbd_preview();
    vid_player.panel  = VID_PANEL_FILES;
    s_cursor_y = -1.0f;
    Sem_reset_bottom_lcd_idle_timer();
    Draw_set_refresh_needed(true);
}

void Vid_panel_go_player(void)
{
    s_quick_menu_open = false;
    VidSeekEngine_cancel_kbd_preview();
    vid_player.panel = VID_PANEL_PLAYER;
    Sem_reset_bottom_lcd_idle_timer();
    Draw_set_refresh_needed(true);
}

void Vid_panel_toggle_player_files(void)
{
    s_seek_x = -1;
    if (vid_player.panel == VID_PANEL_FILES)
        Vid_panel_go_player();
    else if (vid_player.panel == VID_PANEL_PLAYER)
        Vid_panel_go_files();
}

void Vid_panel_go_settings(void)
{
    s_seek_x               = -1;
    s_quick_menu_open      = false;
    VidSeekEngine_cancel_kbd_preview();
    s_slider_row           = -1;
    s_panel_before_setting = vid_player.panel;
    vid_player.panel       = VID_PANEL_SETTING;
    s_cursor_y = -1.0f;
    Sem_reset_bottom_lcd_idle_timer();
    Draw_set_refresh_needed(true);
}

void Vid_panel_leave_settings(void)
{
    if (vid_player.panel != VID_PANEL_SETTING)
        return;
    s_quick_menu_open = false;
    s_slider_row = -1;
    /* Keep settings page / selection across panel switches */
    if (s_panel_before_setting == VID_PANEL_FILES)
        Vid_panel_go_files();
    else
        Vid_panel_go_player();
}

void Vid_panel_back(void)
{
    switch (vid_player.panel) {
        case VID_PANEL_SETTING:
            /* B：关掉信息层 -> 回到上一级 -> 离开设置 */
            if (s_quick_menu_open)
                s_quick_menu_open = false;
            else if (vid_panel_settings_can_go_back())
                vid_panel_settings_go_back();
            else
                Vid_panel_leave_settings();
            break;
        case VID_PANEL_FILES: {
            char root[FS_PATH_LEN];

            /* Stop at effective root: sdmc:/ 或媒体目录（movies / 旧 movie，存在时）。 */
            panel_effective_files_root(root, sizeof(root));
            if (fs_path_up_bounded(s_path, root))
                panel_reload_listing();
            break;
        }
        default:
            VidSeekEngine_cancel_kbd_preview();
            vid_player.panel = VID_PANEL_PLAYER;
            Sem_reset_bottom_lcd_idle_timer();
            Draw_set_refresh_needed(true);
            break;
    }
}

/* ── File list touch input ── */

static int row_from_y(int py)
{
    if (py < VP_LIST_Y || py >= VP_LIST_CONTENT_BOT) return -1;
    return s_scroll_off + (py - VP_LIST_Y) / VP_ROW_H;
}

static bool hit_tabs(int py) { return py >= VP_TAB_Y; }

static bool hit_header_back(int px, int py)
{
    return py < VP_HEADER_H && px < VP_HEADER_BACK_W;
}

static bool hit_play(int px, int py)
{
    if (vid_player.ui_mod)
        return px >= VP_PLAYER_MOD_PLAY_HIT_X && px < VP_PLAYER_MOD_PLAY_HIT_X + VP_PLAYER_MOD_PLAY_HIT_W
            && py >= VP_PROGRESS_HIT_TOP + VP_PROGRESS_HIT_H && py < VP_TAB_Y;
    return px >= VP_PLAYER_PLAY_HIT_X && py >= VP_PLAYER_PLAY_HIT_Y && py < VP_PLAYER_PLAY_HIT_Y + VP_PLAYER_PLAY_HIT_H;
}

static void p_tap_tab(int px)
{
    Vid_panel target = px < VP_TAB_SPLIT_1 ? VID_PANEL_FILES : px < VP_TAB_SPLIT_2 ? VID_PANEL_PLAYER : VID_PANEL_SETTING;
    if (target == vid_player.panel) return;
    if (target == VID_PANEL_FILES) Vid_panel_go_files();
    else if (target == VID_PANEL_PLAYER) Vid_panel_go_player();
    else Vid_panel_go_settings();
}

/* Player：标题、标签、播放键、进度条；其余空白处点一下关/开下屏 */
static int vp_player_hit_chrome_controls(int px, int py)
{
    return py < VP_HEADER_H || hit_tabs(py) || vp_progress_hit(px, py) || hit_play(px, py)
        || vid_player.state == PLAYER_STATE_IDLE;
}

bool Vid_panel_player_touch_resets_auto_dim(int px, int py)
{
    if (vid_player.panel != VID_PANEL_PLAYER)
        return false;
    if (Vid_skin_on() || s_seek_x >= 0)
        return true;
    if (vid_player.skin == VID_SKIN_CLASSIC)
        return Vid_classic_touch_is_control(px, py);
    return vp_player_hit_chrome_controls(px, py) != 0;
}

static int set_row_at(int py)
{
    return py < VP_SET_Y ? -1 : (py - VP_SET_Y) / VP_SET_ROW_H;
}

static void set_slide(int px)
{
    vid_panel_settings_slide(s_slider_row, (float)(px - VP_SET_SLIDER_X) / VP_SET_SLIDER_W);
}

void Vid_panel_list_press(int px, int py)
{
    if (vid_player.skin == VID_SKIN_CLASSIC) {
        Vid_classic_press(px, py);
        return;
    }
    s_touch_x0    = px;
    s_touch_y0    = py;
    s_touch_off0  = s_scroll_off;
    s_touch_state = 1;   /* tentative tap */
    s_press_row   = -1;

    if (vid_player.panel == VID_PANEL_FILES) {
        s_fs_touch_y0 = py;
        s_fs_scroll0  = s_scroll_off;
        if (px >= VP_SCROLLBAR_X
            && py >= VP_LIST_Y && py < VP_LIST_CONTENT_BOT)
            s_fs_drag = 3;  /* direct scrollbar drag */
        else
            s_fs_drag = 1;  /* tentative: may become content drag */
    } else if (vid_player.panel == VID_PANEL_SETTING) {
        if (s_quick_menu_open) { /* 整页提示：点哪里都关闭 */
            s_quick_menu_open = false;
            s_touch_x0    = s_touch_y0 = -1;
            s_touch_state = 0;
            return;
        }
        /* 滑块：按下即跟手。其余行松手时才生效。 */
        const int row = set_row_at(py);
        const VpSettingRowDesc *d = vid_panel_settings_row(row);
        if (d && d->kind == VP_SETTING_ROW_SLIDER && px >= VP_SET_SLIDER_X - VP_SET_SLIDER_SLOP
            && px <= VP_SET_SLIDER_X + VP_SET_SLIDER_W + VP_SET_SLIDER_SLOP) {
            vid_panel_settings_select(row);
            s_slider_row = row;
            set_slide(px);
        }
    } else if (vid_player.panel == VID_PANEL_PLAYER) {
        /* 点空白处（非标题/标签/播放键/进度条）：与 Select 相同，切换底屏亮/灭 */
        if (!vp_player_hit_chrome_controls(px, py)) {
            (void)Vid_cmd_push((VidCmd){ .id = VID_CMD_ENTER_FULLSCREEN });
            /* 息屏后路由不再投递 LIST_RELEASE，避免残留 press 状态 */
            s_touch_x0 = s_touch_y0 = -1;
            s_touch_state = 0;
            return;
        }
        /* Start a seek drag if the press is within the progress bar slop zone */
        if (vp_progress_hit(px, py) && vid_player.state != PLAYER_STATE_IDLE && vid_player.media_duration > 0.0) {
            s_seek_x = vp_progress_seek_x(px);
            (void)Vid_cmd_push((VidCmd){ .id   = VID_CMD_SEEK_BAR_DRAG,
                                         .iarg = (int32_t)s_seek_x });
        }
    }
}

/* Called on physical press-down: flash the row under the finger immediately */
void Vid_panel_list_press_flash(int px, int py)
{
    if (vid_player.panel != VID_PANEL_FILES || vid_player.skin == VID_SKIN_CLASSIC) return;
    /* Ignore the scrollbar column; row_from_y() ignores header and tabs */
    if (px >= VP_SCROLLBAR_X)
    { s_press_row = -1; return; }
    int row = row_from_y(py);
    if (row < 0 || row >= s_listing.count) { s_press_row = -1; return; }
    s_press_row   = row;
    s_flash_row   = row;
    s_flash_until = (u64)osGetTime() + VP_FLASH_MS_PRESS;
}

/* Files scrollbar drag: map touch_y → s_scroll_off */
static void fs_scroll_to_bar(int touch_y)
{
    int total = s_listing.count;
    if (total <= VP_VISIBLE_ROWS) return;
    int visible      = VP_VISIBLE_ROWS;
    int track_h      = VP_LIST_CONTENT_BOT - VP_LIST_Y;
    int thumb_h      = track_h * visible / total;
    if (thumb_h < 12) thumb_h = 12;
    int track_travel = track_h - thumb_h;
    if (track_travel <= 0) return;
    int rel = touch_y - VP_LIST_Y - thumb_h / 2;
    if (rel < 0) rel = 0;
    if (rel > track_travel) rel = track_travel;
    s_scroll_off = rel * (total - visible) / track_travel;
    panel_clamp_scroll();
}

void Vid_panel_list_scroll(int px, int py)
{
    if (vid_player.skin == VID_SKIN_CLASSIC) {
        Vid_classic_move(px, py);
        return;
    }
    /* Player panel: update seek drag while held */
    if (vid_player.panel == VID_PANEL_PLAYER && s_seek_x >= 0) {
        s_seek_x = vp_progress_seek_x(px);
        (void)Vid_cmd_push((VidCmd){ .id   = VID_CMD_SEEK_BAR_DRAG,
                                     .iarg = (int32_t)s_seek_x });
        return;
    }

    /* Files panel: handle content drag and scrollbar drag */
    if (vid_player.panel == VID_PANEL_FILES) {
        if (s_fs_drag == 3) {
            fs_scroll_to_bar(py);
        } else if (s_fs_drag == 1) {
            if (abs(py - s_fs_touch_y0) > VP_SCROLL_THRESH)
                s_fs_drag = 2;
        }
        if (s_fs_drag == 2) {
            int delta    = (s_fs_touch_y0 - py) / VP_ROW_H;
            s_scroll_off = s_fs_scroll0 + delta;
            panel_clamp_scroll();
        }
        return;
    }

    /* Settings panel: a slider follows the finger; anything else is no longer a tap */
    if (vid_player.panel == VID_PANEL_SETTING) {
        if (s_slider_row >= 0) set_slide(px);
        else if (abs(px - s_touch_x0) > VP_SCROLL_THRESH * 2 || abs(py - s_touch_y0) > VP_SCROLL_THRESH * 2)
            s_touch_state = 2;
        return;
    }

    if (s_touch_y0 < 0) return;
    int moved = abs(py - s_touch_y0);
    if (s_touch_state == 1 && moved > VP_SCROLL_THRESH) {
        s_touch_state = 2;
        s_press_row   = -1;
        s_flash_row   = -1;
        s_flash_until = 0;
    }
    if (s_touch_state == 2) {
        int delta    = (s_touch_y0 - py) / VP_ROW_H;
        s_scroll_off = s_touch_off0 + delta;
        panel_clamp_scroll();
    }
}

void Vid_panel_list_release(int px, int py)
{
    if (vid_player.skin == VID_SKIN_CLASSIC) {
        Vid_classic_release();
        return;
    }
    int tap_x = (s_touch_x0 >= 0) ? s_touch_x0 : px;
    int tap_y = (s_touch_y0 >= 0) ? s_touch_y0 : py;
    int was_tap = (s_touch_state == 1);
    s_touch_x0    = s_touch_y0 = -1;
    s_touch_state = 0;
    s_press_row   = -1;

    /* Chrome button taps per panel */
    if (vid_player.panel == VID_PANEL_PLAYER) {
        /* Commit seek on release (whether it was a tap or a drag) */
        if (s_seek_x >= 0) {
            (void)Vid_cmd_push((VidCmd){ .id = VID_CMD_SEEK_BAR_COMMIT });
            s_seek_x = -1;
            return;
        }
        if (!was_tap) return;
        if (hit_tabs(tap_y)) { p_tap_tab(tap_x); return; }
        if (vid_player.state == PLAYER_STATE_IDLE) {
            if (tap_y >= VP_HEADER_H) Vid_panel_go_files();
            return;
        }
        if (hit_play(tap_x, tap_y))
            (void)Vid_cmd_push((VidCmd){ .id = VID_CMD_TOGGLE_PLAY });
        return;
    } else if (vid_player.panel == VID_PANEL_FILES) {
        int was_fs_drag = s_fs_drag;
        s_fs_drag = 0;

        if (was_fs_drag < 2 && hit_tabs(tap_y)) { p_tap_tab(tap_x); return; }
        if (was_fs_drag < 2 && hit_header_back(tap_x, tap_y)) { Vid_panel_back(); return; }

        /* Scrollbar column: snap on tap, ignore on drag */
        if (was_fs_drag == 3) {
            fs_scroll_to_bar(py);
            return;
        }
        if (tap_x >= VP_SCROLLBAR_X) return;

        /* Content area: only process taps (not drags) */
        if (was_fs_drag >= 2) return;
        if (!was_tap) return;

        /* List item tap: first tap selects, second tap on same selected row opens */
        int row = row_from_y(tap_y);
        if (row < 0 || row >= s_listing.count) return;

        if (row == s_selected) {
            /* Second tap on already-selected row: open it */
            s_flash_row   = row;
            s_flash_until = (u64)osGetTime() + VP_FLASH_MS_TAP;
            const FsEntry *e = &s_listing.entries[row];
            if (e->type == FS_DIR) {
                fs_path_enter(s_path, e->name);
                panel_reload_listing();
            } else {
                panel_open_file(e->name, s_path);
            }
        } else {
            /* First tap: just select and highlight */
            s_selected    = row;
            s_flash_row   = row;
            s_flash_until = (u64)osGetTime() + VP_FLASH_MS_TAP;
        }
        return;
    } else if (vid_player.panel == VID_PANEL_SETTING) {
        const bool slid = s_slider_row >= 0;
        s_slider_row = -1;
        if (slid || !was_tap) return;
        if (hit_tabs(tap_y)) { p_tap_tab(tap_x); return; }
        if (tap_y < VP_HEADER_H) {
            if (tap_x >= VP_SCREEN_W - 90) Vid_panel_toggle_quick_menu();
            else if (hit_header_back(tap_x, tap_y) && vid_panel_settings_can_go_back()) vid_panel_settings_go_back();
            return;
        }

        const int row = set_row_at(tap_y);
        const VpSettingRowDesc *d = vid_panel_settings_row(row);
        if (!d) return;
        if (d->kind == VP_SETTING_ROW_SUBMENU) {
            vid_panel_settings_use(row);
            return;
        }
        /* Like a file: the first tap selects, which shows the options. Then tap the one you want. */
        if (row != vid_panel_settings_get_selected()) {
            vid_panel_settings_select(row);
            s_options = 0;
            return;
        }
        for (int k = 0; k < s_options; k++)
            if ((float)tap_x >= s_option_x[k] - VP_SET_OPTION_GAP * 0.5f && (float)tap_x < s_option_x[k + 1] - VP_SET_OPTION_GAP * 0.5f)
                vid_panel_settings_choose(row, k);
        return;
    }
}

void Vid_panel_list_go_up(void)
{
    if (vid_player.panel == VID_PANEL_FILES) {
        Vid_panel_back();
    } else if (vid_player.panel == VID_PANEL_SETTING) {
        if (vid_panel_settings_can_go_back())
            vid_panel_settings_go_back();
    }
}

void Vid_panel_confirm(void)
{
    if (vid_player.panel != VID_PANEL_FILES) return;
    if (s_selected < 0 || s_selected >= s_listing.count) return;

    s_flash_row   = s_selected;
    s_flash_until = (u64)osGetTime() + VP_FLASH_MS_TAP;

    const FsEntry *e = &s_listing.entries[s_selected];
    if (e->type == FS_DIR) {
        fs_path_enter(s_path, e->name);
        panel_reload_listing();
    } else {
        panel_open_file(e->name, s_path);
    }
}

void Vid_panel_nav_select(int delta)
{
    if (vid_player.panel != VID_PANEL_FILES) return;
    if (s_listing.count == 0) return;

    s_selected += delta;
    if (s_selected < 0)                   s_selected = 0;
    if (s_selected >= s_listing.count)    s_selected = s_listing.count - 1;

    /* 让选中行保持在可见区域内 */
    if (s_selected < s_scroll_off)
        s_scroll_off = s_selected;
    else if (s_selected >= s_scroll_off + p_visible_rows())
        s_scroll_off = s_selected - p_visible_rows() + 1;

    panel_clamp_scroll();
}

void Vid_panel_nav_page(int dir) { Vid_panel_nav_select(dir * (p_visible_rows() - 1)); }

/* ── Settings panel keyboard control ────────────────────────────────────────
 * 上下键：移动选中行
 * 左右键：上一个 / 下一个值；在「打开一页」的行上按右也打开
 * A 键：打开一页，或换到下一个选项
 * ─────────────────────────────────────────────────────────────────────────*/
void Vid_panel_settings_kbd_nav(int delta)
{
    if (vid_player.panel == VID_PANEL_SETTING && !s_quick_menu_open) vid_panel_settings_move_selection(delta);
}

void Vid_panel_settings_kbd_adjust(int delta)
{
    if (vid_player.panel == VID_PANEL_SETTING && !s_quick_menu_open)
        vid_panel_settings_adjust(vid_panel_settings_get_selected(), delta);
}

void Vid_panel_settings_kbd_use(void)
{
    if (vid_player.panel != VID_PANEL_SETTING) return;
    if (s_quick_menu_open) s_quick_menu_open = false;
    else vid_panel_settings_use(vid_panel_settings_get_selected());
}

/* Codec / res / decode / CPU / SBS / preview thumbnail — only when ui mod on */
static void p_draw_status(const VidStatusStyle *style)
{
    /* 底屏坐标偏移（与 vid_draw.c 保持一致：x-=40, y-=240） */
    const double video_x = vid_player.video_x_offset[EYE_LEFT] - 40.0;
    const double video_y = vid_player.video_y_offset[EYE_LEFT] - 240.0;
    const uint8_t draw = vid_player.next_draw_index[EYE_LEFT];
    const uint8_t index = draw > 0 ? (uint8_t)(draw - 1) : (uint8_t)(VIDEO_BUFFERS - 1);
    const Large_image *image = &vid_player.large_image[index][EYE_LEFT];
    const double zoom = vid_player.video_zoom[EYE_LEFT];

    Vid_panel_player_draw_status(style, video_x, video_y,
        image->image_width  * vid_player.video_info[EYE_LEFT].sar_width  * zoom,
        image->image_height * vid_player.video_info[EYE_LEFT].sar_height * zoom, index);
}

/* ── 统一底屏渲染入口 ──────────────────────────────────────────────────────────
 * 替代 vid_draw.c 原来的 if(config.is_bottom_lcd_on) 大块。
 * vid_draw.c 每帧调用此函数一次即可完成底屏全部绘制。
 *
 * 参数说明见 vid_panel.h。
 * ────────────────────────────────────────────────────────────────────────────*/
void Vid_panel_draw_bottom_screen(bool     is_bottom_lcd_on,
                                   bool     is_err_shown)
{
    if (!is_bottom_lcd_on)
        return;

    if (Vid_skin_on())
    {
        C2D_TextBufClear(s_tbuf);
        Vid_skin_draw_bottom();
        if (is_err_shown)
            Util_err_draw();
        p_draw_files_play_error_overlay();
    }
    else if (vid_player.skin == VID_SKIN_CLASSIC)
    {
        Draw_screen_ready(DRAW_SCREEN_BOTTOM, DEF_DRAW_BLACK);
        C2D_TextBufClear(s_tbuf);
        if (vid_player.panel == VID_PANEL_PLAYER && vid_player.ui_mod)
            p_draw_status(&vid_classic_status);
        Vid_classic_draw_bottom();
        if (is_err_shown)
            Util_err_draw();
        p_draw_files_play_error_overlay();
    }
    else if (vid_player.panel != VID_PANEL_PLAYER)
    {
        /* FILES / SETTING 面板 */
        Draw_screen_ready(DRAW_SCREEN_BOTTOM, DEF_DRAW_BLACK);
        Vid_panel_draw_bottom();
        if (is_err_shown)
            Util_err_draw();
        p_draw_files_play_error_overlay();
        /* Lawvere 最后绘制：盖住 Util_err / 文件错误层 */
        Vid_panel_draw_overlay();
    }
    else
    {
        /* PLAYER 面板 */
        Draw_screen_ready(DRAW_SCREEN_BOTTOM, VP_COL_BG);

        if (vid_player.ui_mod)
        {
            const VidStatusStyle style = {
                .x = VP_MARGIN, .step = 76, .y = VP_PLAYER_STATUS_Y, .bar_x = 34, .bar_w = 236, .bar_h = 3, .percent_x = 278,
                .text = VP_COL_TEXT, .detail = VP_COL_TEXT, .memory = VP_COL_DIM, .bar_back = VP_COL_LINE, .bar = VP_COL_TEXT,
            };
            p_draw_status(&style);
        }
        C2D_TextBufClear(s_tbuf);
        draw_player_panel();

        if (is_err_shown)
            Util_err_draw();
    }
}

/* ── For the other themes (vid_panel_draw.h) ── */

void Vid_ui_rect(float x, float y, float w, float h, u32 color) { p_rect(x, y, w, h, color); }

float Vid_ui_text(const char *str, float x, float cy, float scale, u32 color, int align)
{
    if (!(color >> 24)) return 0.0f;
    return p_text(str, x, cy, scale, color, (VpAlign)align);
}

float Vid_ui_text_width(const char *str, float scale) { return p_text_width(str, scale); }

const char *Vid_ui_fit(const char *str, float scale, float max_w, char *out, size_t cap)
{
    return p_fit(str, scale, max_w, out, cap);
}

size_t Vid_ui_line(const char *str, float scale, float max_w)
{
    FINF_s *info = C2D_FontGetInfo(s_font);
    float k = scale * 30.0f / ((info && info->tglp && info->tglp->cellHeight)
        ? (float)info->tglp->cellHeight : 30.0f);
    float width = 0.0f;
    size_t pos = 0, space = 0;
    while (str[pos] && str[pos] != '\n') {
        uint32_t cp;
        ssize_t len = decode_utf8(&cp, (const uint8_t *)&str[pos]);
        if (len <= 0) break;
        charWidthInfo_s *w = C2D_FontGetCharWidthInfo(s_font, C2D_FontGlyphIndexFromCodePoint(s_font, cp));
        width += (w ? (float)w->charWidth : 30.0f) * k;
        if (cp == ' ') space = pos;
        if (width > max_w && pos) return space ? space : pos;
        pos += (size_t)len;
        /* File names often have no spaces. */
        if (cp == '-' || cp == '_' || cp == '.') space = pos;
    }
    return pos;
}

float Vid_ui_num(const char *str, float x, float y, float size, u32 color) { return p_num(str, x, y, size, color); }

float Vid_ui_part(double pos, double duration) { return p_ratio(pos, duration); }

void Vid_ui_clock(double ms, bool with_hours, char sign, char *out, size_t cap) { p_clock(ms, with_hours, sign, out, cap); }

const char *Vid_ui_status(char *buf, size_t cap)
{
    const VidSeekEngineView sv = VidSeekEngine_get_view();
    /* Between the request and the first picture the state is already "playing". */
    if (vid_player.state != PLAYER_STATE_IDLE && vid_player.playback_not_started) return "opening...";
    return p_player_status(&sv, buf, cap);
}

static bool p_is_subtitle_ext(const char *ext)
{
    return !strcasecmp(ext, "srt") || !strcasecmp(ext, "ass") || !strcasecmp(ext, "ssa");
}

bool Vid_ui_is_subtitle(const char *file_name)
{
    const char *ext;
    p_split_ext(file_name, &ext);
    return p_is_subtitle_ext(ext);
}

void Vid_ui_title(const char *file_name, char *out, size_t cap)
{
    const char *ext;
    size_t len = p_split_ext(file_name, &ext);
    /* "movie.srt" next to "movie.mkv" would look like the same film twice. */
    if (p_is_subtitle_ext(ext)) len = strlen(file_name);
    p_copy(out, cap, file_name, len);
}

bool  Vid_ui_font_missing(void)   { return s_font_unavailable; }
bool  Vid_ui_about_open(void)     { return s_quick_menu_open; }
bool  Vid_ui_error_open(void)     { return s_files_play_err_visible; }
bool  Vid_ui_volume_shown(void)   { return osGetTime() < s_volume_until; }
bool  Vid_ui_subtitle_shown(void) { return osGetTime() < s_sub_until; }
float Vid_ui_depth(bool right_eye, float depth) { return p_depth(right_eye, depth); }

bool Vid_ui_error_button(float x, float y, float w, float h)
{
    s_files_play_err_ok.x      = x;
    s_files_play_err_ok.y      = y;
    s_files_play_err_ok.x_size = w;
    s_files_play_err_ok.y_size = h;
    return s_files_play_err_ok.selected;
}

int Vid_ui_list_scroll(void) { return s_scroll_off; }

void Vid_ui_list_set_scroll(int row)
{
    s_scroll_off = row;
    panel_clamp_scroll();
}

const FsListing *Vid_ui_list(void)     { return &s_listing; }
unsigned Vid_ui_list_generation(void)  { return s_list_generation; }
const char *Vid_ui_list_path(void)     { return s_path; }
int  Vid_ui_list_selected(void)        { return s_selected; }
bool Vid_ui_list_can_go_up(void)       { return s_can_go_up; }

void Vid_ui_list_select(int index)
{
    if (index < 0 || index >= s_listing.count) return;
    s_selected = index;
    if (s_selected < s_scroll_off || s_selected >= s_scroll_off + p_visible_rows())
        s_scroll_off = s_selected - p_visible_rows() / 2;
    panel_clamp_scroll();
}

void Vid_ui_list_open(int index)
{
    if (index < 0 || index >= s_listing.count) return;
    const FsEntry *e = &s_listing.entries[index];
    Vid_ui_list_select(index);
    if (e->type == FS_DIR) {
        fs_path_enter(s_path, e->name);
        panel_reload_listing();
    } else
        panel_open_file(e->name, s_path);
}

bool Vid_ui_list_select_name(const char *name)
{
    for (int i = 0; i < s_listing.count; i++) {
        if (strcmp(s_listing.entries[i].name, name)) continue;
        Vid_ui_list_select(i);
        return true;
    }
    return false;
}

int Vid_ui_list_playing(void)
{
    if (!p_list_is_playing_folder()) return -1;
    for (int i = 0; i < s_listing.count; i++)
        if (s_listing.entries[i].type == FS_FILE && !strcmp(s_listing.entries[i].name, vid_player.file.name)) return i;
    return -1;
}
