#include "panel_widgets.h"
#include "vid_player.h"
#include "vid_panel.h"
#include "system/font.h"
#include "vid_panel_fs.h"
#include "vid_panel_menu.h"
#include "vid_panel_theme.h"
#include "vid_panel_layout.h"
#include "vid_panel_settings.h"
#include "vid_numerals.h"
#include "vid_cmd.h"
#include "vid_seek_engine.h"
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
static int s_seek_x = -1;
static Vid_panel current_panel;
Vid_panel Vid_panel_current(void)
{
    return (Vid_panel)__atomic_load_n(&current_panel, __ATOMIC_ACQUIRE);
}

static void panel_set_current(Vid_panel next)
{
    __atomic_store_n(&current_panel, next, __ATOMIC_RELEASE);
}

void Vid_panel_poll(void)
{
    if (Player_view()->state == PLAYER_STATE_IDLE) s_seek_x = -1;
    switch(Player_poll_event())
    {
        case PLAYER_OPENED:
            Vid_panel_go_player();
            break;
        case PLAYER_ERROR:
            Util_err_set_show_flag(false);
            Vid_panel_go_files();
            Vid_panel_files_show_play_error();
            break;
        default:
            break;
    }
}

/* Back-reference to previous panel (for Settings "Back" action) */
static Vid_panel   s_panel_before_setting = VID_PANEL_PLAYER;

/* Lawvere 信息覆盖层（仅设置面板） */
static bool        s_quick_menu_open = false;

/* File browser (guarded by s_list_lock across HID and draw threads; SDMC scan runs outside lock) */
static LightLock s_list_lock = 1;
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

/* Files: the current folder has a parent we may go to (refreshed with the listing) */
static bool      s_can_go_up     = false;

/* Settings: left edges of the options of the selected row, and the right edge (written by the draw) */

static LightLock s_option_lock;
static OptionBounds s_bounds;

/* Player: short messages. osGetTime() ms, 0 = none */
static u64       s_volume_until  = 0;
static u64       s_sub_until     = 0;
static u64       s_unsaved_since = 0;    /* settings not written yet when != 0 */
#define VP_MESSAGE_MS     1300u
#define VP_SAVE_AFTER_MS  1000u

/* Player panel seek state: -1 = not seeking, >=0 = current seek-line screen X */

/* FILES：从列表打开失败（非空路径但无法播放） */
static bool            s_files_play_err_visible = false;
static Draw_image_data s_files_play_err_ok      = { 0, };

/* files / player / settings: same place on every panel, with the button that goes there. */
void p_draw_tabs(void)
{
    static const struct { Vid_panel panel; const char *label; } tab[] = {
        { VID_PANEL_FILES, "files" }, { VID_PANEL_PLAYER, "player" }, { VID_PANEL_SETTING, "settings" },
    };
    p_rect(0, VP_TAB_Y, VP_SCREEN_W, VP_SCREEN_H - VP_TAB_Y, VP_COL_BG);

    for (int i = 0; i < 3; i++) {
        bool active = current_panel == tab[i].panel;
        const char *key = "";
        if (active)
            ;
        else if (current_panel == VID_PANEL_SETTING)
            key = (tab[i].panel == s_panel_before_setting) ? "start" : "";
        else
            key = (tab[i].panel == VID_PANEL_SETTING) ? "start" : "x";

        float w = Font_width(tab[i].label, VP_FONT_BODY);
        float kw = key[0] ? Font_width(key, VP_FONT_HINT) + 5.0f : 0.0f;
        float x = (i == 0) ? (float)VP_MARGIN : (i == 2) ? (float)VP_RIGHT - w - kw
                                                         : ((float)VP_SCREEN_W - w - kw) * 0.5f;
        x = floorf(x + 0.5f);
        p_text(tab[i].label, x, VP_TAB_CY, VP_FONT_BODY, active ? VP_COL_TEXT : VP_COL_DIM, VP_LEFT);
        if (key[0])
            p_text(key, x + w + 5.0f, VP_TAB_CY + 1, VP_FONT_HINT, VP_COL_FAINT, VP_LEFT);
    }
}

/* ──────────────────────────────────────────────────────────────────────────────
 * Internal: file browser helpers
 * ────────────────────────────────────────────────────────────────────────────*/

static void panel_reload_listing_to(const char *new_path);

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
    if (Player_view()->settings.fs_browser_root_mode == VID_FS_BROWSER_ROOT_MOVIE) {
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
    /* 须始终刷新列表：否则当前若在 PLAYER，s_path 已随存档更新而 s_listing 仍是 init 时默认根目录的快照 */
    panel_reload_listing_to(root);
}

void Vid_panel_files_on_root_mode_changed(void)
{
    char root[FS_PATH_LEN], next_path[FS_PATH_LEN];

    panel_effective_files_root(root, sizeof(root));
    LightLock_Lock(&s_list_lock);
    snprintf(next_path, sizeof(next_path), "%s", s_path);
    LightLock_Unlock(&s_list_lock);
    fs_path_clamp_to_root(next_path, root);
    /* 与 s_path 保持一致，避免在设置里改根目录后进入文件页仍显示旧目录列表 */
    panel_reload_listing_to(next_path);
}

static void panel_reload_listing_to(const char *new_path)
{
    char root[FS_PATH_LEN], parent[FS_PATH_LEN];
    panel_effective_files_root(root, sizeof(root));
    snprintf(parent, sizeof(parent), "%s", new_path);
    bool can_up = fs_path_up_bounded(parent, root) != 0;

    /* Scan into a staging buffer outside s_list_lock so SDMC I/O never stalls rendering. */
    FsListing *staged = (FsListing *)malloc(sizeof(FsListing));
    if (staged) {
        fs_list(new_path, staged);
        LightLock_Lock(&s_list_lock);
        snprintf(s_path, sizeof(s_path), "%s", new_path);
        s_listing = *staged;
    } else {
        LightLock_Lock(&s_list_lock);
        snprintf(s_path, sizeof(s_path), "%s", new_path);
        fs_list(s_path, &s_listing);
    }
    s_list_generation++;
    s_selected    = 0;
    s_scroll_off  = 0;
    s_flash_row   = -1;
    p_cursor_reset();
    s_flash_until = 0;
    s_can_go_up   = can_up;
    LightLock_Unlock(&s_list_lock);
    free(staged);
}

static int p_visible_rows(void) { return Player_view()->settings.skin == VID_SKIN_CLASSIC ? VID_CLASSIC_ROWS : VP_VISIBLE_ROWS; }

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
    if (!Player_open(filename, directory)) {
        Vid_panel_files_show_play_error();
        Draw_set_refresh_needed(true);
    }
}

static void p_draw_files_play_error_overlay(void)
{
    if (!s_files_play_err_visible)
        return;
    if (Player_view()->settings.skin == VID_SKIN_CLASSIC) {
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
size_t p_split_ext(const char *name, const char **ext)
{
    const char *dot = strrchr(name, '.');
    size_t len = strlen(name);
    *ext = "";
    if (!dot || dot == name || !dot[1] || strlen(dot + 1) > 5 || strchr(dot, ' ')) return len;
    *ext = dot + 1;
    return (size_t)(dot - name);
}

void p_copy(char *out, size_t cap, const char *str, size_t len)
{
    if (len >= cap) len = cap - 1;
    memcpy(out, str, len);
    out[len] = '\0';
}

/* The folder shown in the list is the one the open file came from. */
static bool p_list_is_playing_folder(void)
{
    if (Player_view()->state == PLAYER_STATE_IDLE || !Player_view()->name[0]) return false;
    const char *dir = strncmp(s_path, "sdmc:", 5) ? s_path : s_path + 5;
    size_t len = strlen(dir);
    while (len && dir[len - 1] == '/') len--;
    return !strncmp(Player_view()->directory, dir, len) && !strcmp(&Player_view()->directory[len], "/");
}

/* ──────────────────────────────────────────────────────────────────────────────
 * Public API
 * ────────────────────────────────────────────────────────────────────────────*/

void Vid_panel_init(void)
{
    LightLock_Init(&s_option_lock);
    LightLock_Init(&s_list_lock);
    p_num_init();
    vid_panel_settings_init();

    {
        char root0[FS_PATH_LEN];

        panel_effective_files_root(root0, sizeof(root0));
        panel_reload_listing_to(root0);
    }

    s_panel_before_setting = VID_PANEL_PLAYER;
    panel_set_current(VID_PANEL_PLAYER);

    s_files_play_err_ok = Draw_get_empty_image();
    s_files_play_err_ok.selected = false;
}

bool Vid_panel_prepare_subtitle(int64_t ms)
{
    // A hint is optional. Only the subtitle provider knows the movie timeline.
    static int64_t next_hint;
    char text[SUB_TEXT_CAP];
    bool visible = VidSub_snapshot(ms, text) && Font_prepare_subtitle(text, 380);
    if (ms >= next_hint || ms < next_hint - 250) {
        next_hint = ms + 250;
        if (VidSub_snapshot(ms + 850, text)) Font_prefetch(text);
    }
    return visible;
}

void Vid_panel_draw_subtitle(int offset_x)
{
    // Both eyes use the same 380 px layout, baseline and outline.
    Font_draw_subtitle(200.0f + offset_x, 232.0f, VP_Z_ROW_TEXT);
}

void Vid_panel_exit(void)
{
    if (s_unsaved_since) Vid_save_settings();
    s_unsaved_since = 0;
    Vid_skin_exit();
    p_num_exit();
    s_touch_x0 = s_touch_y0 = -1;
    s_quick_menu_open = false;
    s_files_play_err_visible     = false;
    s_files_play_err_ok.selected = false;
}

void Vid_panel_draw_overlay(void)
{
    if (!s_quick_menu_open) return;
    if (current_panel != VID_PANEL_SETTING) return;

    C2D_DrawRectSolid(0, 0, VP_Z_NOTE, VP_SCREEN_W, VP_SCREEN_H, VP_COL_BG);
    p_text_z("software created by", VP_MARGIN, VP_NOTE_CY, VP_Z_NOTE, VP_FONT_BODY, VP_COL_DIM, VP_LEFT);
    p_text_z("William Lawvere", VP_MARGIN, VP_NOTE_SUB_CY, VP_Z_NOTE, VP_FONT_TITLE, VP_COL_TEXT, VP_LEFT);
}

void Vid_panel_toggle_quick_menu(void)
{
    if (current_panel != VID_PANEL_SETTING)
        return;
    s_quick_menu_open = !s_quick_menu_open;
}

const char *p_player_status(const VidSeekEngineView *sv, char *buf, size_t cap)
{
    if (Player_view()->state == PLAYER_STATE_PREPARE_PLAYING) return "opening...";
    if (Player_view()->state == PLAYER_STATE_BUFFERING) {
        double percent = Player_view()->buffer_progress;
        snprintf(buf, cap, "buffering %d%%", (isfinite(percent) && percent > 0) ? (int)Util_min_d(percent, 100.0) : 0);
        return buf;
    }
    if (sv->is_seeking) return "seeking...";
    if (Player_view()->state == PLAYER_STATE_PAUSE)
        return (sv->duration_ms > 0.0 && Player_view()->media_current_pos >= sv->duration_ms - 1.0) ? "ended" : "paused";
    return "";
}

float p_ratio(double pos, double duration)
{
    if (!isfinite(pos) || !(duration > 0.0)) return 0.0f;
    return (float)Util_min_d(Util_max_d(pos / duration, 0.0), 1.0);
}

/* ── Player buttons that have no settings row of their own ── */

void Vid_panel_volume_step(int delta)
{
    int v = (int)Player_view()->settings.volume + delta;
    VidSettings next = Vid_settings_read();
    next.volume = (uint16_t)(v < 0 ? 0 : v > 100 ? 100 : v);
    Vid_settings_apply(next);
    Player_capture();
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
    VidSettings next = Vid_settings_read();
    next.subtitles.enabled = !next.subtitles.enabled;
    Vid_settings_apply(next);
    Player_capture();
    VidSub_apply(Player_view()->settings.subtitles, Player_view()->media_current_pos);
    Vid_panel_save_soon();
    s_sub_until = osGetTime() + VP_MESSAGE_MS;
    s_volume_until = 0;
}

void Vid_panel_draw_bottom(void)
{
    switch (Vid_panel_current()) {
        case VID_PANEL_FILES:
            Font_file_text(true);
            LightLock_Lock(&s_list_lock);
            Panel_draw_files(&(FilesView){
                &s_listing, s_path, s_selected, s_scroll_off,
                osGetTime() < s_flash_until ? s_flash_row : -1,
                s_fs_drag, s_can_go_up, p_list_is_playing_folder()
            });
            LightLock_Unlock(&s_list_lock);
            Font_file_text(false);
            break;
        case VID_PANEL_SETTING: {
            OptionBounds bounds = {0};
            Panel_draw_settings(&bounds);
            LightLock_Lock(&s_option_lock);
            s_bounds = bounds;
            LightLock_Unlock(&s_option_lock);
            break;
        }
        default: break;
    }
}

/* ── Navigation ── */

/* Put the cursor on the open file if its folder is listed. */
void Vid_panel_select_playing_file(void)
{
    int match = -1;
    LightLock_Lock(&s_list_lock);
    if (p_list_is_playing_folder()) {
        for (int i = 0; i < s_listing.count; i++) {
            if (s_listing.entries[i].type == FS_DIR || strcmp(s_listing.entries[i].name, Player_view()->name)) continue;
            match = i;
            break;
        }
    }
    LightLock_Unlock(&s_list_lock);
    if (match >= 0) Vid_ui_list_select(match);
}

void Vid_panel_go_files(void)
{
    s_seek_x          = -1;
    s_quick_menu_open = false;
    VidSeekEngine_cancel_kbd_preview();
    panel_set_current(VID_PANEL_FILES);
    p_cursor_reset();
    Sem_reset_bottom_lcd_idle_timer();
    Draw_set_refresh_needed(true);
}

void Vid_panel_go_player(void)
{
    s_quick_menu_open = false;
    VidSeekEngine_cancel_kbd_preview();
    panel_set_current(VID_PANEL_PLAYER);
    Sem_reset_bottom_lcd_idle_timer();
    Draw_set_refresh_needed(true);
}

void Vid_panel_toggle_player_files(void)
{
    s_seek_x = -1;
    Vid_panel cur = Vid_panel_current();
    if (cur == VID_PANEL_FILES)
        Vid_panel_go_player();
    else if (cur == VID_PANEL_PLAYER)
        Vid_panel_go_files();
}

void Vid_panel_go_settings(void)
{
    s_seek_x               = -1;
    s_quick_menu_open      = false;
    VidSeekEngine_cancel_kbd_preview();
    s_slider_row           = -1;
    s_panel_before_setting = Vid_panel_current();
    panel_set_current(VID_PANEL_SETTING);
    p_cursor_reset();
    Sem_reset_bottom_lcd_idle_timer();
    Draw_set_refresh_needed(true);
}

void Vid_panel_leave_settings(void)
{
    if (Vid_panel_current() != VID_PANEL_SETTING)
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
    switch (Vid_panel_current()) {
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
            char root[FS_PATH_LEN], next_path[FS_PATH_LEN];

            /* Stop at effective root: sdmc:/ 或媒体目录（movies / 旧 movie，存在时）。 */
            panel_effective_files_root(root, sizeof(root));
            LightLock_Lock(&s_list_lock);
            snprintf(next_path, sizeof(next_path), "%s", s_path);
            LightLock_Unlock(&s_list_lock);
            if (fs_path_up_bounded(next_path, root))
                panel_reload_listing_to(next_path);
            break;
        }
        default:
            VidSeekEngine_cancel_kbd_preview();
            panel_set_current(VID_PANEL_PLAYER);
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
    if (Player_view()->settings.osd)
        return px >= VP_PLAYER_OSD_PLAY_HIT_X && px < VP_PLAYER_OSD_PLAY_HIT_X + VP_PLAYER_OSD_PLAY_HIT_W
            && py >= VP_PROGRESS_HIT_TOP + VP_PROGRESS_HIT_H && py < VP_TAB_Y;
    return px >= VP_PLAYER_PLAY_HIT_X && py >= VP_PLAYER_PLAY_HIT_Y && py < VP_PLAYER_PLAY_HIT_Y + VP_PLAYER_PLAY_HIT_H;
}

static void p_tap_tab(int px)
{
    Vid_panel target = px < VP_TAB_SPLIT_1 ? VID_PANEL_FILES : px < VP_TAB_SPLIT_2 ? VID_PANEL_PLAYER : VID_PANEL_SETTING;
    if (target == current_panel) return;
    if (target == VID_PANEL_FILES) Vid_panel_go_files();
    else if (target == VID_PANEL_PLAYER) Vid_panel_go_player();
    else Vid_panel_go_settings();
}

/* Player：标题、标签、播放键、进度条；其余空白处点一下关/开下屏 */
static int vp_player_hit_chrome_controls(int px, int py)
{
    return py < VP_HEADER_H || hit_tabs(py) || vp_progress_hit(px, py) || hit_play(px, py)
        || Player_view()->state == PLAYER_STATE_IDLE;
}

bool Vid_panel_player_touch_resets_auto_dim(int px, int py)
{
    if (current_panel != VID_PANEL_PLAYER)
        return false;
    if (Vid_skin_on() || s_seek_x >= 0)
        return true;
    if (Player_view()->settings.skin == VID_SKIN_CLASSIC)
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
    if (Player_view()->settings.skin == VID_SKIN_CLASSIC) {
        Vid_classic_press(px, py);
        return;
    }
    s_touch_x0    = px;
    s_touch_y0    = py;
    s_touch_off0  = s_scroll_off;
    s_touch_state = 1;   /* tentative tap */
    s_press_row   = -1;

    if (current_panel == VID_PANEL_FILES) {
        s_fs_touch_y0 = py;
        s_fs_scroll0  = s_scroll_off;
        if (px >= VP_SCROLLBAR_X
            && py >= VP_LIST_Y && py < VP_LIST_CONTENT_BOT)
            s_fs_drag = 3;  /* direct scrollbar drag */
        else
            s_fs_drag = 1;  /* tentative: may become content drag */
    } else if (current_panel == VID_PANEL_SETTING) {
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
    } else if (current_panel == VID_PANEL_PLAYER) {
        /* 点空白处（非标题/标签/播放键/进度条）：与 Select 相同，切换底屏亮/灭 */
        if (!vp_player_hit_chrome_controls(px, py)) {
            (void)Vid_cmd_push((VidCmd){ .id = VID_CMD_ENTER_FULLSCREEN });
            /* 息屏后路由不再投递 LIST_RELEASE，避免残留 press 状态 */
            s_touch_x0 = s_touch_y0 = -1;
            s_touch_state = 0;
            return;
        }
        /* Start a seek drag if the press is within the progress bar slop zone */
        if (vp_progress_hit(px, py) && Player_view()->state != PLAYER_STATE_IDLE && Player_view()->media_duration > 0.0) {
            s_seek_x = vp_progress_seek_x(px);
            (void)Vid_cmd_push((VidCmd){ .id   = VID_CMD_SEEK_BAR_DRAG,
                                         .iarg = (int32_t)s_seek_x });
        }
    }
}

/* Called on physical press-down: flash the row under the finger immediately */
void Vid_panel_list_press_flash(int px, int py)
{
    if (Vid_panel_current() != VID_PANEL_FILES || Player_view()->settings.skin == VID_SKIN_CLASSIC) return;
    /* Ignore the scrollbar column; row_from_y() ignores header and tabs */
    if (px >= VP_SCROLLBAR_X)
    { s_press_row = -1; return; }
    LightLock_Lock(&s_list_lock);
    int row = row_from_y(py);
    if (row < 0 || row >= s_listing.count) {
        s_press_row = -1;
        LightLock_Unlock(&s_list_lock);
        return;
    }
    s_press_row   = row;
    s_flash_row   = row;
    s_flash_until = (u64)osGetTime() + VP_FLASH_MS_PRESS;
    LightLock_Unlock(&s_list_lock);
}

/* Files scrollbar drag: map touch_y → s_scroll_off */
static void fs_scroll_to_bar(int touch_y)
{
    LightLock_Lock(&s_list_lock);
    int total = s_listing.count;
    if (total <= VP_VISIBLE_ROWS) { LightLock_Unlock(&s_list_lock); return; }
    int visible      = VP_VISIBLE_ROWS;
    int track_h      = VP_LIST_CONTENT_BOT - VP_LIST_Y;
    int thumb_h      = track_h * visible / total;
    if (thumb_h < 12) thumb_h = 12;
    int track_travel = track_h - thumb_h;
    if (track_travel <= 0) { LightLock_Unlock(&s_list_lock); return; }
    int rel = touch_y - VP_LIST_Y - thumb_h / 2;
    if (rel < 0) rel = 0;
    if (rel > track_travel) rel = track_travel;
    s_scroll_off = rel * (total - visible) / track_travel;
    panel_clamp_scroll();
    LightLock_Unlock(&s_list_lock);
}

void Vid_panel_list_scroll(int px, int py)
{
    if (Player_view()->settings.skin == VID_SKIN_CLASSIC) {
        Vid_classic_move(px, py);
        return;
    }
    /* Player panel: update seek drag while held */
    if (current_panel == VID_PANEL_PLAYER && s_seek_x >= 0) {
        s_seek_x = vp_progress_seek_x(px);
        (void)Vid_cmd_push((VidCmd){ .id   = VID_CMD_SEEK_BAR_DRAG,
                                     .iarg = (int32_t)s_seek_x });
        return;
    }

    /* Files panel: handle content drag and scrollbar drag */
    if (current_panel == VID_PANEL_FILES) {
        if (s_fs_drag == 3) {
            fs_scroll_to_bar(py);
        } else if (s_fs_drag == 1) {
            if (abs(py - s_fs_touch_y0) > VP_SCROLL_THRESH)
                s_fs_drag = 2;
        }
        if (s_fs_drag == 2) {
            int delta = (s_fs_touch_y0 - py) / VP_ROW_H;
            LightLock_Lock(&s_list_lock);
            s_scroll_off = s_fs_scroll0 + delta;
            panel_clamp_scroll();
            LightLock_Unlock(&s_list_lock);
        }
        return;
    }

    /* Settings panel: a slider follows the finger; anything else is no longer a tap */
    if (current_panel == VID_PANEL_SETTING) {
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
    if (Player_view()->settings.skin == VID_SKIN_CLASSIC) {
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
    if (current_panel == VID_PANEL_PLAYER) {
        /* Commit seek on release (whether it was a tap or a drag) */
        if (s_seek_x >= 0) {
            (void)Vid_cmd_push((VidCmd){ .id = VID_CMD_SEEK_BAR_COMMIT });
            s_seek_x = -1;
            return;
        }
        if (!was_tap) return;
        if (hit_tabs(tap_y)) { p_tap_tab(tap_x); return; }
        if (Player_view()->state == PLAYER_STATE_IDLE) {
            if (tap_y >= VP_HEADER_H) Vid_panel_go_files();
            return;
        }
        if (hit_play(tap_x, tap_y))
            (void)Vid_cmd_push((VidCmd){ .id = VID_CMD_TOGGLE_PLAY });
        return;
    } else if (current_panel == VID_PANEL_FILES) {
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
        bool do_open = false;
        FsType entry_type = FS_FILE;
        char entry_name[FS_NAME_LEN];
        char dir_path[FS_PATH_LEN];

        LightLock_Lock(&s_list_lock);
        int row = row_from_y(tap_y);
        if (row >= 0 && row < s_listing.count) {
            if (row == s_selected) {
                /* Second tap on already-selected row: open it */
                s_flash_row   = row;
                s_flash_until = (u64)osGetTime() + VP_FLASH_MS_TAP;
                entry_type    = s_listing.entries[row].type;
                snprintf(entry_name, sizeof(entry_name), "%s", s_listing.entries[row].name);
                snprintf(dir_path, sizeof(dir_path), "%s", s_path);
                do_open = true;
            } else {
                /* First tap: just select and highlight */
                s_selected    = row;
                s_flash_row   = row;
                s_flash_until = (u64)osGetTime() + VP_FLASH_MS_TAP;
            }
        }
        LightLock_Unlock(&s_list_lock);

        if (do_open) {
            if (entry_type == FS_DIR) {
                fs_path_enter(dir_path, entry_name);
                panel_reload_listing_to(dir_path);
            } else {
                panel_open_file(entry_name, dir_path);
            }
        }
        return;
    } else if (current_panel == VID_PANEL_SETTING) {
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
            LightLock_Lock(&s_option_lock);
            s_bounds.count = 0;
            LightLock_Unlock(&s_option_lock);
            return;
        }
        LightLock_Lock(&s_option_lock);
        OptionBounds bounds = s_bounds;
        LightLock_Unlock(&s_option_lock);
        for (int k = 0; k < bounds.count; k++)
            if ((float)tap_x >= bounds.x[k] - VP_SET_OPTION_GAP * 0.5f && (float)tap_x < bounds.x[k + 1] - VP_SET_OPTION_GAP * 0.5f)
                vid_panel_settings_choose(row, k);
        return;
    }
}

void Vid_panel_confirm(void)
{
    if (Vid_panel_current() != VID_PANEL_FILES) return;
    bool ok = false;
    FsType entry_type = FS_FILE;
    char entry_name[FS_NAME_LEN];
    char dir_path[FS_PATH_LEN];

    LightLock_Lock(&s_list_lock);
    if (s_selected >= 0 && s_selected < s_listing.count) {
        s_flash_row   = s_selected;
        s_flash_until = (u64)osGetTime() + VP_FLASH_MS_TAP;
        entry_type    = s_listing.entries[s_selected].type;
        snprintf(entry_name, sizeof(entry_name), "%s", s_listing.entries[s_selected].name);
        snprintf(dir_path, sizeof(dir_path), "%s", s_path);
        ok = true;
    }
    LightLock_Unlock(&s_list_lock);
    if (!ok) return;

    if (entry_type == FS_DIR) {
        fs_path_enter(dir_path, entry_name);
        panel_reload_listing_to(dir_path);
    } else {
        panel_open_file(entry_name, dir_path);
    }
}

void Vid_panel_nav_select(int delta)
{
    if (Vid_panel_current() != VID_PANEL_FILES) return;
    LightLock_Lock(&s_list_lock);
    if (s_listing.count == 0) { LightLock_Unlock(&s_list_lock); return; }

    s_selected += delta;
    if (s_selected < 0)                   s_selected = 0;
    if (s_selected >= s_listing.count)    s_selected = s_listing.count - 1;

    /* 让选中行保持在可见区域内 */
    if (s_selected < s_scroll_off)
        s_scroll_off = s_selected;
    else if (s_selected >= s_scroll_off + p_visible_rows())
        s_scroll_off = s_selected - p_visible_rows() + 1;

    panel_clamp_scroll();
    LightLock_Unlock(&s_list_lock);
}

void Vid_panel_nav_page(int dir) { Vid_panel_nav_select(dir * (p_visible_rows() - 1)); }

/* ── Settings panel keyboard control ────────────────────────────────────────
 * 上下键：移动选中行
 * 左右键：上一个 / 下一个值；在「打开一页」的行上按右也打开
 * A 键：打开一页，或换到下一个选项
 * ─────────────────────────────────────────────────────────────────────────*/
void Vid_panel_settings_kbd_nav(int delta)
{
    if (current_panel == VID_PANEL_SETTING && !s_quick_menu_open) vid_panel_settings_move_selection(delta);
}

void Vid_panel_settings_kbd_adjust(int delta)
{
    if (current_panel == VID_PANEL_SETTING && !s_quick_menu_open)
        vid_panel_settings_adjust(vid_panel_settings_get_selected(), delta);
}

void Vid_panel_settings_kbd_use(void)
{
    if (current_panel != VID_PANEL_SETTING) return;
    if (s_quick_menu_open) s_quick_menu_open = false;
    else vid_panel_settings_use(vid_panel_settings_get_selected());
}

/* Codec / res / decode / CPU / SBS / preview thumbnail — only when OSD on */
static void p_draw_status(const VidStatusStyle *style)
{
    Vid_panel_player_draw_status(style);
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
        LightLock_Lock(&s_list_lock);
        Vid_skin_draw_bottom();
        LightLock_Unlock(&s_list_lock);
        if (is_err_shown)
            Util_err_draw();
        p_draw_files_play_error_overlay();
    }
    else if (Player_view()->settings.skin == VID_SKIN_CLASSIC)
    {
        Draw_screen_ready(DRAW_SCREEN_BOTTOM, DEF_DRAW_BLACK);
        if (Vid_panel_current() == VID_PANEL_PLAYER && Player_view()->settings.osd)
            p_draw_status(&vid_classic_status);
        LightLock_Lock(&s_list_lock);
        Vid_classic_draw_bottom();
        LightLock_Unlock(&s_list_lock);
        if (is_err_shown)
            Util_err_draw();
        p_draw_files_play_error_overlay();
    }
    else if (Vid_panel_current() != VID_PANEL_PLAYER)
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

        if (Player_view()->settings.osd)
        {
            const VidStatusStyle style = {
                .x = VP_MARGIN, .step = 76, .y = VP_PLAYER_STATUS_Y, .bar_x = 34, .bar_w = 236, .bar_h = 3, .percent_x = 278,
                .text = VP_COL_TEXT, .detail = VP_COL_TEXT, .memory = VP_COL_DIM, .bar_back = VP_COL_LINE, .bar = VP_COL_TEXT,
            };
            p_draw_status(&style);
        }
        Panel_draw_player(Vid_ui_volume_shown(), Vid_ui_subtitle_shown());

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

float Vid_ui_text_width(const char *str, float scale) { return Font_width(str, scale); }

const char *Vid_ui_fit(const char *str, float scale, float max_w, char *out, size_t cap)
{
    return Font_fit(str, scale, max_w, out, cap);
}

size_t Vid_ui_line(const char *str, float scale, float max_w)
{
    return Font_line(str, scale, max_w);
}

float Vid_ui_num(const char *str, float x, float y, float size, u32 color) { return p_num(str, x, y, size, color); }

float Vid_ui_part(double pos, double duration) { return p_ratio(pos, duration); }

void Vid_ui_clock(double ms, bool with_hours, char sign, char *out, size_t cap) { p_clock(ms, with_hours, sign, out, cap); }

const char *Vid_ui_status(char *buf, size_t cap)
{
    const VidSeekEngineView sv = VidSeekEngine_get_view();
    /* Between the request and the first picture the state is already "playing". */
    if (Player_view()->state != PLAYER_STATE_IDLE && Player_view()->playback_not_started) return "opening...";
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

bool  Vid_ui_font_missing(void)   { return Font_unavailable(); }
bool  Vid_ui_about_open(void)     { return s_quick_menu_open; }
bool  Vid_ui_volume_shown(void)   { return osGetTime() < s_volume_until; }
bool  Vid_ui_subtitle_shown(void) { return osGetTime() < s_sub_until; }

bool Vid_ui_error_button(float x, float y, float w, float h)
{
    s_files_play_err_ok.x      = x;
    s_files_play_err_ok.y      = y;
    s_files_play_err_ok.x_size = w;
    s_files_play_err_ok.y_size = h;
    return s_files_play_err_ok.selected;
}

void Vid_ui_list_lock(void)   { LightLock_Lock(&s_list_lock); }
void Vid_ui_list_unlock(void) { LightLock_Unlock(&s_list_lock); }

int Vid_ui_list_scroll(void) { return s_scroll_off; }

void Vid_ui_list_set_scroll(int row)
{
    LightLock_Lock(&s_list_lock);
    s_scroll_off = row;
    panel_clamp_scroll();
    LightLock_Unlock(&s_list_lock);
}

const FsListing *Vid_ui_list(void)     { return &s_listing; }
unsigned Vid_ui_list_generation(void)  { return s_list_generation; }
const char *Vid_ui_list_path(void)     { return s_path; }
int  Vid_ui_list_selected(void)        { return s_selected; }
bool Vid_ui_list_can_go_up(void)       { return s_can_go_up; }

static void list_select_locked(int index)
{
    if (index < 0 || index >= s_listing.count) return;
    s_selected = index;
    if (s_selected < s_scroll_off || s_selected >= s_scroll_off + p_visible_rows())
        s_scroll_off = s_selected - p_visible_rows() / 2;
    panel_clamp_scroll();
}

void Vid_ui_list_select(int index)
{
    LightLock_Lock(&s_list_lock);
    list_select_locked(index);
    LightLock_Unlock(&s_list_lock);
}

void Vid_ui_list_open(int index)
{
    bool ok = false;
    FsType entry_type = FS_FILE;
    char entry_name[FS_NAME_LEN];
    char dir_path[FS_PATH_LEN];

    LightLock_Lock(&s_list_lock);
    if (index >= 0 && index < s_listing.count) {
        entry_type = s_listing.entries[index].type;
        snprintf(entry_name, sizeof(entry_name), "%s", s_listing.entries[index].name);
        snprintf(dir_path, sizeof(dir_path), "%s", s_path);
        list_select_locked(index);
        ok = true;
    }
    LightLock_Unlock(&s_list_lock);
    if (!ok) return;

    if (entry_type == FS_DIR) {
        fs_path_enter(dir_path, entry_name);
        panel_reload_listing_to(dir_path);
    } else
        panel_open_file(entry_name, dir_path);
}

bool Vid_ui_list_select_name(const char *name)
{
    LightLock_Lock(&s_list_lock);
    for (int i = 0; i < s_listing.count; i++) {
        if (strcmp(s_listing.entries[i].name, name)) continue;
        list_select_locked(i);
        LightLock_Unlock(&s_list_lock);
        return true;
    }
    LightLock_Unlock(&s_list_lock);
    return false;
}

int Vid_ui_list_playing(void)
{
    if (!p_list_is_playing_folder()) return -1;
    for (int i = 0; i < s_listing.count; i++)
        if (s_listing.entries[i].type == FS_FILE && !strcmp(s_listing.entries[i].name, Player_view()->name)) return i;
    return -1;
}
