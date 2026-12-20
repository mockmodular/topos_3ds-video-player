#include "vid_player.h"
#include "vid_classic.h"

#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "system/draw/draw.h"
#include "system/font.h"
#include "vid_cmd.h"
#include "vid_panel.h"
#include "vid_panel_draw.h"
#include "vid_panel_settings.h"
#include "vid_seek_engine.h"

#define W 320
#define H 240

/* A constant expression, unlike C2D_Color32() */
#define RGB(hex) (0xFF000000u | ((hex) & 0xFFu) << 16 | ((hex) & 0xFF00u) | (hex) >> 16)

#define COL_BG       RGB(0x000000u)
#define COL_BAR      RGB(0x080A0Eu) /* top and bottom strip */
#define COL_LINE     RGB(0x1C2030u)
#define COL_FIELD    RGB(0x0C0E14u) /* buttons, options */
#define COL_BORDER   RGB(0x263046u)
#define COL_SELECTED RGB(0x121C30u)
#define COL_PRESSED  RGB(0x1E304Eu)
#define COL_ACCENT   RGB(0x244470u) /* chosen option */
#define COL_FILL     RGB(0x2C5074u) /* played */
#define COL_BLUE     RGB(0x5C8CB8u) /* folders, cursor */
#define COL_LIGHT    RGB(0xA4CCF0u) /* the open film */
#define COL_HEAD     RGB(0xC8D4E0u)
#define COL_TEXT     RGB(0xD4D8DEu)
#define COL_DIM      RGB(0x788494u)

#define FONT 0.45f

#define TOP_H     24                    /* strip, then a line */
#define FOOT_Y    218                   /* strip; the line is above it */
#define TEXT_X    8
#define TEXT_R    (W - TEXT_X)

#define BTN_W     66
#define BTN_H     18
#define BTN_L     2
#define BTN_R     (W - BTN_W - 2)
#define BTN_TOP   3
#define BTN_FOOT  (FOOT_Y + 2)

#define LIST_Y    (TOP_H + 1)
#define ROW_H     16
#define LIST_H    (VID_CLASSIC_ROWS * ROW_H)
#define SCROLL_X  312                   /* touch column of the scroll bar */

#define BAR_X     10                    /* progress bar */
#define BAR_W     300
#define BAR_Y     200
#define BAR_H     3
#define BAR_HIT   16                    /* above and below its middle */

#define SET_H     24
#define SET_X     112                   /* options and sliders */
#define SET_W     (TEXT_R - SET_X)
#define SET_GAP   2
#define SET_STEP_W 24                   /* "<" and ">" */
#define SLIDE_W   164
#define HINT_Y    (LIST_Y + VP_SETTINGS_MAX_ROWS * SET_H)

#define MOVE_PX   5

const VidStatusStyle vid_classic_status = {
    .x = TEXT_X, .step = 78, .y = 29, .bar_x = 24, .bar_w = 258, .bar_h = 5, .percent_x = 288,
    .text = COL_TEXT, .detail = COL_BLUE, .memory = COL_DIM, .bar_back = COL_LINE, .bar = COL_FILL,
};

typedef enum { BTN_NONE, BTN_TOP_RIGHT, BTN_FOOT_LEFT, BTN_FOOT_RIGHT } Button;

/* What the finger is on. Written by the HID thread; the draw thread only reads it to show what is held. */
static struct {
    bool down, moved;
    int  x, y, scroll;
    enum { ON_NOTHING, ON_BUTTON, ON_ROW, ON_SCROLL, ON_PROGRESS, ON_SLIDER } on;
    Button button;
    int  row, option;
} s_touch = { .row = -1, .option = -1 };

/* ── Drawing ── */

static void p_text(const char *str, float x, float cy, u32 color) { Vid_ui_text(str, x, cy, FONT, color, VID_UI_LEFT); }

static void p_frame(float x, float y, float w, float h, u32 fill, u32 border)
{
    Vid_ui_rect(x, y, w, h, border);
    Vid_ui_rect(x + 1, y + 1, w - 2, h - 2, fill);
}

/* "back(b)": the key is dimmer than the word. */
static void p_button(Button id, const char *label, const char *key, bool usable)
{
    const float x = id == BTN_FOOT_LEFT ? BTN_L : BTN_R, y = id == BTN_TOP_RIGHT ? BTN_TOP : BTN_FOOT;
    const bool held = s_touch.down && !s_touch.moved && s_touch.button == id;
    const float w = Vid_ui_text_width(label, FONT), all = w + Vid_ui_text_width(key, FONT);
    const float tx = floorf(x + (BTN_W - all) * 0.5f + 0.5f), cy = y + BTN_H * 0.5f;
    p_frame(x, y, BTN_W, BTN_H, held && usable ? COL_PRESSED : COL_FIELD, usable ? COL_BORDER : COL_LINE);
    p_text(label, tx, cy, usable ? COL_TEXT : COL_BORDER);
    p_text(key, tx + w, cy, usable ? COL_DIM : COL_BORDER);
}

static void p_strips(void)
{
    Vid_ui_rect(0, 0, W, TOP_H, COL_BAR);
    Vid_ui_rect(0, TOP_H, W, 1, COL_LINE);
    Vid_ui_rect(0, FOOT_Y - 1, W, 1, COL_LINE);
    Vid_ui_rect(0, FOOT_Y, W, H - FOOT_Y, COL_BAR);
}

static void p_title(const char *str, u32 color)
{
    char fit[FS_PATH_LEN];
    p_text(Vid_ui_fit(str, FONT, BTN_R - 8 - TEXT_X, fit, sizeof(fit)), TEXT_X, TOP_H * 0.5f, color);
}

static void p_row_back(float y, float h, bool selected, bool held)
{
    if (selected || held) Vid_ui_rect(0, y, W, h, held ? COL_PRESSED : COL_SELECTED);
    if (selected) Vid_ui_rect(0, y, 2, h, COL_BLUE);
}

/* The square on a line that marks a position, on the film and on a slider. */
static void p_head(float x, float cy) { Vid_ui_rect(floorf(x + 0.5f) - 4, floorf(cy) - 4, 9, 9, COL_HEAD); }

static void p_scroll_thumb(int *y, int *h)
{
    const int total = Vid_ui_list()->count;
    *h = total > VID_CLASSIC_ROWS ? LIST_H * VID_CLASSIC_ROWS / total : LIST_H;
    if (*h < 16) *h = 16;
    *y = total > VID_CLASSIC_ROWS ? (LIST_H - *h) * Vid_ui_list_scroll() / (total - VID_CLASSIC_ROWS) : 0;
}

static void p_draw_files(void)
{
    const FsListing *list = Vid_ui_list();
    const int first = Vid_ui_list_scroll(), playing = Vid_ui_list_playing();
    char name[FS_NAME_LEN + 1], fit[FS_NAME_LEN + 1];

    for (int i = first; i < list->count && i < first + VID_CLASSIC_ROWS; i++) {
        const FsEntry *e = &list->entries[i];
        const bool folder = e->type == FS_DIR;
        const float y = (float)(LIST_Y + (i - first) * ROW_H), cy = y + ROW_H * 0.5f;
        p_row_back(y, ROW_H, i == Vid_ui_list_selected(), s_touch.down && !s_touch.moved && s_touch.on == ON_ROW && s_touch.row == i);
        snprintf(name, sizeof(name), "%s%s", folder ? "/" : "", e->name);
        p_text(Vid_ui_fit(name, FONT, (i == playing ? 280 : 296), fit, sizeof(fit)), TEXT_X, cy,
               folder ? COL_BLUE : i == playing ? COL_LIGHT : COL_TEXT);
        if (i == playing) Vid_ui_rect(296, cy - 3, 6, 6, COL_LIGHT);
    }
    if (list->count == 0) p_text("(empty)", TEXT_X, LIST_Y + ROW_H * 0.5f, COL_DIM);
    if (list->count > VID_CLASSIC_ROWS) {
        int y, h;
        p_scroll_thumb(&y, &h);
        Vid_ui_rect(W - 6, LIST_Y, 6, LIST_H, COL_BG);
        Vid_ui_rect(W - 3, LIST_Y, 1, LIST_H, COL_LINE);
        Vid_ui_rect(W - 4, (float)(LIST_Y + y), 3, (float)h, s_touch.down && s_touch.on == ON_SCROLL ? COL_HEAD : COL_DIM);
    }

    p_strips();
    /* The end of a long path is the part that matters. */
    const char *path = Vid_ui_list_path(), *rest = path;
    if (Vid_ui_text_width(path, FONT) > BTN_R - 8 - TEXT_X)
        for (const char *p = strchr(path, '/'); p; p = strchr(p + 1, '/')) {
            rest = p;
            snprintf(name, sizeof(name), "..%s", p);
            if (Vid_ui_text_width(name, FONT) <= BTN_R - 8 - TEXT_X) break;
        }
    p_title(rest == path ? path : name, COL_TEXT);
    p_button(BTN_TOP_RIGHT, "setting", "(s)", true);
    p_button(BTN_FOOT_LEFT, "back", "(b)", Vid_ui_list_can_go_up());
    p_button(BTN_FOOT_RIGHT, "player", "(x)", true);
}

static void p_draw_player(void)
{
    const VidSeekEngineView v = VidSeekEngine_get_view();
    const bool idle = Player_view()->state == PLAYER_STATE_IDLE, hours = v.duration_ms >= 3600e3;
    const float cy = BAR_Y + BAR_H * 0.5f;
    char now[24], all[24], text[64];

    p_strips();
    Font_file_text(!idle);
    p_title(idle ? "no video open" : Player_view()->name, idle ? COL_DIM : COL_TEXT);
    Font_file_text(false);
    p_button(BTN_TOP_RIGHT, "setting", "(s)", true);
    const bool paused = Player_view()->state == PLAYER_STATE_PREPARE_PLAYING || Player_view()->user_playback_paused;
    p_button(BTN_FOOT_LEFT, idle || paused ? "play" : "pause", "(a)", !idle);
    p_button(BTN_FOOT_RIGHT, "file", "(x)", true);

    if (Player_view()->settings.osd) {
        snprintf(text, sizeof(text), "%02ufps", (unsigned)Draw_query_fps());
        Font_osd(text, TEXT_R, vid_classic_status.y, 0.5f, COL_DIM, FONT_RIGHT);
    }

    Vid_ui_rect(BAR_X, BAR_Y, BAR_W, BAR_H, COL_LINE);
    if (!idle && v.duration_ms > 0.0) {
        const float at = Vid_ui_part(Player_view()->media_current_pos, v.duration_ms) * BAR_W;
        Vid_ui_rect(BAR_X, BAR_Y, at, BAR_H, COL_FILL);
        p_head(BAR_X + at, cy);
        if (v.is_drag_active || v.is_seeking) /* where it will go on */
            Vid_ui_rect(floorf(BAR_X + Vid_ui_part(v.display_pos_ms, v.duration_ms) * BAR_W) - 1, BAR_Y - 7, 2, 17, COL_BLUE);
    }

    Vid_ui_clock(idle ? 0.0 : v.display_pos_ms, hours, '\0', now, sizeof(now));
    Vid_ui_clock(idle ? 0.0 : v.duration_ms, hours, '\0', all, sizeof(all));
    const float ty = BAR_Y - 16;
    const float w = Vid_ui_text(now, BAR_X, ty, FONT, idle ? COL_DIM : v.is_drag_active ? COL_LIGHT : COL_TEXT, VID_UI_LEFT);
    snprintf(text, sizeof(text), " / %s", all);
    p_text(text, BAR_X + w, ty, COL_DIM);

    if (idle) return;
    if (Vid_ui_volume_shown()) snprintf(text, sizeof(text), "volume %u", (unsigned)Player_view()->settings.volume);
    else if (Vid_ui_subtitle_shown()) snprintf(text, sizeof(text), "subtitles %s", Player_view()->settings.subtitles.enabled ? "on" : "off");
    else {
        Vid_ui_text(Vid_ui_status(text, sizeof(text)), BAR_X + BAR_W, ty, FONT, COL_DIM, VID_UI_RIGHT);
        return;
    }
    Vid_ui_text(text, BAR_X + BAR_W, ty, FONT, COL_TEXT, VID_UI_RIGHT);
    Draw_set_refresh_needed(true); /* until it goes away */
}

/* Left edge and width of option k. */
static void p_option_box(const VpSettingRowDesc *d, int k, int *x, int *w)
{
    if (d->kind == VP_SETTING_ROW_STEPPER) {
        *w = SET_STEP_W;
        *x = k ? SET_X + SET_W - SET_STEP_W : SET_X;
    } else {
        const int x0 = k * (SET_W + SET_GAP) / d->num_opts, x1 = (k + 1) * (SET_W + SET_GAP) / d->num_opts;
        *x = SET_X + x0;
        *w = x1 - x0 - SET_GAP;
    }
}

static void p_draw_settings(void)
{
    VpSettingsView view;
    char text[64], fit[64];
    vid_panel_settings_fill_view(&view);

    for (int i = 0; i < view.row_count; i++) {
        const VpSettingRowDesc *d = vid_panel_settings_row(i);
        const float y = (float)(LIST_Y + i * SET_H), cy = y + SET_H * 0.5f;
        const bool on = i == view.selected_row, held = s_touch.down && !s_touch.moved && s_touch.on == ON_ROW && s_touch.row == i;
        if (!d) continue;
        p_row_back(y, SET_H, on, held && d->kind == VP_SETTING_ROW_SUBMENU);
        p_text(d->label, TEXT_X, cy, COL_TEXT);
        (void)vid_panel_settings_value_text(i, text, sizeof(text));

        switch (d->kind) {
            case VP_SETTING_ROW_SUBMENU:
                Vid_ui_text(text, TEXT_R - 14, cy, FONT, COL_DIM, VID_UI_RIGHT);
                Vid_ui_text(">", TEXT_R, cy, FONT, on ? COL_TEXT : COL_DIM, VID_UI_RIGHT);
                break;
            case VP_SETTING_ROW_SLIDER: {
                const float at = SLIDE_W * (float)(view.values[i] - d->slider_min) / (float)(d->slider_max - d->slider_min);
                Vid_ui_rect(SET_X, cy - 1, SLIDE_W, BAR_H, COL_BORDER);
                Vid_ui_rect(SET_X, cy - 1, at, BAR_H, COL_FILL);
                p_head(SET_X + at, cy);
                Vid_ui_text(text, TEXT_R, cy, FONT, COL_TEXT, VID_UI_RIGHT);
                break;
            }
            case VP_SETTING_ROW_STEPPER:
            case VP_SETTING_ROW_CHOICE:
                for (int k = 0; k < d->num_opts; k++) {
                    const bool chosen = k == view.values[i] && d->kind == VP_SETTING_ROW_CHOICE;
                    int x, w;
                    p_option_box(d, k, &x, &w);
                    p_frame((float)x, y + 3, (float)w, SET_H - 6, held && s_touch.option == k ? COL_PRESSED : chosen ? COL_ACCENT : COL_FIELD,
                            chosen ? COL_BLUE : COL_BORDER);
                    Vid_ui_text(d->opt_labels[k], (float)x + (float)w * 0.5f, cy, FONT, chosen ? COL_TEXT : COL_DIM, VID_UI_CENTER);
                }
                if (d->kind == VP_SETTING_ROW_STEPPER)
                    Vid_ui_text(Vid_ui_fit(text, FONT, SET_W - 2 * SET_STEP_W - 8, fit, sizeof(fit)), SET_X + SET_W * 0.5f, cy, FONT,
                                COL_TEXT, VID_UI_CENTER);
                break;
        }
    }

    const VpSettingRowDesc *sel = vid_panel_settings_row(view.selected_row);
    Vid_ui_rect(0, HINT_Y, W, 1, COL_LINE);
    if (sel) p_text(vid_panel_settings_hint(sel->id), TEXT_X, (HINT_Y + FOOT_Y) * 0.5f, COL_DIM);

    p_strips();
    snprintf(text, sizeof(text), "settings%s%s", view.subpage == VP_SUBPAGE_ROOT ? "" : " > ", view.subpage == VP_SUBPAGE_ROOT ? "" : view.title);
    p_title(text, COL_TEXT);
    p_button(BTN_TOP_RIGHT, "close", "(s)", true);
    p_button(BTN_FOOT_LEFT, "back", "(b)", true);
    p_button(BTN_FOOT_RIGHT, "topos", "(y)", true);
}

static void p_message(const char *first, u32 first_color, const char *second, float second_scale, u32 second_color, float cy)
{
    Vid_ui_rect(0, 0, W, H, C2D_Color32(0, 0, 0, 0xB0));
    p_frame(20, 66, 280, 108, COL_BAR, COL_BORDER);
    Vid_ui_text(first, W * 0.5f, cy, FONT, first_color, VID_UI_CENTER);
    Vid_ui_text(second, W * 0.5f, cy + 22, second_scale, second_color, VID_UI_CENTER);
}

void Vid_classic_draw_error(void)
{
    p_message("can't open this file", COL_TEXT, "format not supported", FONT, COL_DIM, 92);
    const float x = (W - BTN_W) * 0.5f, y = 140;
    const bool held = Vid_ui_error_button(x - 20, y - 8, BTN_W + 40, BTN_H + 16);
    p_frame(x, y, BTN_W, BTN_H, held ? COL_PRESSED : COL_FIELD, COL_BLUE);
    const float w = Vid_ui_text_width("ok", FONT), all = w + Vid_ui_text_width("(a)", FONT), tx = floorf((W - all) * 0.5f);
    p_text("ok", tx, y + BTN_H * 0.5f, COL_TEXT);
    p_text("(a)", tx + w, y + BTN_H * 0.5f, COL_DIM);
}

void Vid_classic_draw_bottom(void)
{
    switch (Vid_panel_current()) {
        case VID_PANEL_FILES:
            Font_file_text(true);
            p_draw_files();
            Font_file_text(false);
            break;
        case VID_PANEL_SETTING:
            p_draw_settings();
            if (Vid_ui_about_open()) p_message("software created by", COL_DIM, "William Lawvere", 0.64f, COL_TEXT, 108);
            break;
        default: p_draw_player(); break;
    }
}

/* Nothing open: the name over an empty progress bar. */
void Vid_classic_draw_top_idle(void)
{
    const float w = Vid_ui_num("topos", 0, 0, 1.0f, 0), x = floorf((400.0f - w) * 0.5f);
    Vid_ui_num("topos", x, 84, 1.0f, COL_BLUE);
    Vid_ui_rect(50, 156, 300, BAR_H, COL_LINE);
    p_head(50, 156 + BAR_H * 0.5f);
}

/* ── Touch ── */

static bool p_on_progress(int x, int y)
{
    return abs(y - (BAR_Y + BAR_H / 2)) <= BAR_HIT && x >= 0 && Player_view()->state != PLAYER_STATE_IDLE && Player_view()->media_duration > 0.0;
}

bool Vid_classic_touch_is_control(int x, int y)
{
    return y <= TOP_H || y >= FOOT_Y - 1 || p_on_progress(x, y) || Player_view()->state == PLAYER_STATE_IDLE;
}

/* The corners, with the part of the strip around the button. */
static Button p_button_at(int x, int y)
{
    if (y <= TOP_H) return x >= BTN_R - 4 ? BTN_TOP_RIGHT : BTN_NONE;
    if (y < FOOT_Y - 1) return BTN_NONE;
    return x < BTN_L + BTN_W + 4 ? BTN_FOOT_LEFT : x >= BTN_R - 4 ? BTN_FOOT_RIGHT : BTN_NONE;
}

static void p_seek_to(int x)
{
    const double part = (double)(x - BAR_X) / BAR_W;
    (void)VidSeekEngine_preview_to((part < 0.0 ? 0.0 : part > 1.0 ? 1.0 : part) * Player_view()->media_duration);
}

static void p_scroll_to(int y)
{
    int thumb_y, thumb_h;
    p_scroll_thumb(&thumb_y, &thumb_h);
    if (LIST_H > thumb_h)
        Vid_ui_list_set_scroll((y - LIST_Y - thumb_h / 2) * (Vid_ui_list()->count - VID_CLASSIC_ROWS) / (LIST_H - thumb_h));
}

static void p_slide_to(int x) { vid_panel_settings_slide(s_touch.row, (float)(x - SET_X) / SLIDE_W); }

void Vid_classic_press(int x, int y)
{
    memset(&s_touch, 0, sizeof(s_touch));
    s_touch.row = s_touch.option = -1;
    if (Vid_panel_current() == VID_PANEL_SETTING && Vid_ui_about_open()) {
        Vid_panel_toggle_quick_menu();
        return;
    }
    s_touch.x = x;
    s_touch.y = y;
    s_touch.button = p_button_at(x, y);

    if (s_touch.button != BTN_NONE) s_touch.on = ON_BUTTON;
    else if (Vid_panel_current() == VID_PANEL_PLAYER) {
        if (p_on_progress(x, y)) {
            s_touch.on = ON_PROGRESS;
            p_seek_to(x);
        } else if (!Vid_classic_touch_is_control(x, y)) {
            (void)Vid_cmd_push((VidCmd){ .id = VID_CMD_ENTER_FULLSCREEN });
            return; /* no release follows */
        }
    } else if (y >= LIST_Y && y < LIST_Y + LIST_H && Vid_panel_current() == VID_PANEL_FILES) {
        s_touch.scroll = Vid_ui_list_scroll();
        if (x >= SCROLL_X && Vid_ui_list()->count > VID_CLASSIC_ROWS) {
            s_touch.on = ON_SCROLL;
            p_scroll_to(y);
        } else {
            s_touch.on  = ON_ROW;
            s_touch.row = s_touch.scroll + (y - LIST_Y) / ROW_H;
        }
    } else if (y >= LIST_Y && y < HINT_Y && Vid_panel_current() == VID_PANEL_SETTING) {
        const int row = (y - LIST_Y) / SET_H;
        const VpSettingRowDesc *d = vid_panel_settings_row(row);
        if (d) {
            s_touch.on  = ON_ROW;
            s_touch.row = row;
            for (int k = 0; k < d->num_opts; k++) {
                int ox, ow;
                p_option_box(d, k, &ox, &ow);
                if (x >= ox && x < ox + ow + SET_GAP) s_touch.option = k;
            }
            if (d->kind == VP_SETTING_ROW_SLIDER && x >= SET_X - 10 && x <= SET_X + SLIDE_W + 10) {
                s_touch.on = ON_SLIDER;
                vid_panel_settings_select(row);
                p_slide_to(x);
            }
        }
    }
    s_touch.down = true;
    Draw_set_refresh_needed(true);
}

void Vid_classic_move(int x, int y)
{
    if (!s_touch.down) return;
    if (abs(x - s_touch.x) > MOVE_PX || abs(y - s_touch.y) > MOVE_PX) s_touch.moved = true;
    switch (s_touch.on) {
        case ON_PROGRESS: p_seek_to(x); break;
        case ON_SLIDER:   p_slide_to(x); break;
        case ON_SCROLL:   p_scroll_to(y); break;
        case ON_ROW:
            if (s_touch.moved && Vid_panel_current() == VID_PANEL_FILES) Vid_ui_list_set_scroll(s_touch.scroll + (s_touch.y - y) / ROW_H);
            break;
        default: break;
    }
    Draw_set_refresh_needed(true);
}

static void p_press_button(Button button)
{
    if (Vid_panel_current() == VID_PANEL_SETTING) {
        if (button == BTN_TOP_RIGHT) Vid_panel_leave_settings();
        else if (button == BTN_FOOT_LEFT) Vid_panel_back();
        else Vid_panel_toggle_quick_menu();
    } else if (button == BTN_TOP_RIGHT) Vid_panel_go_settings();
    else if (button == BTN_FOOT_RIGHT) Vid_panel_toggle_player_files();
    else if (Vid_panel_current() == VID_PANEL_FILES) Vid_panel_back();
    else (void)Vid_cmd_push((VidCmd){ .id = VID_CMD_TOGGLE_PLAY });
}

void Vid_classic_release(void)
{
    if (!s_touch.down) return;
    s_touch.down = false;
    Draw_set_refresh_needed(true);
    if (s_touch.on == ON_PROGRESS) {
        (void)VidSeekEngine_preview_commit();
        return;
    }
    if (s_touch.moved) return;
    if (s_touch.on == ON_BUTTON) p_press_button(s_touch.button);
    else if (s_touch.on == ON_ROW && Vid_panel_current() == VID_PANEL_FILES) {
        if (s_touch.row == Vid_ui_list_selected()) Vid_ui_list_open(s_touch.row);
        else Vid_ui_list_select(s_touch.row);
    } else if (s_touch.on == ON_ROW) {
        const VpSettingRowDesc *d = vid_panel_settings_row(s_touch.row);
        if (!d) return;
        vid_panel_settings_select(s_touch.row);
        if (d->kind == VP_SETTING_ROW_SUBMENU) vid_panel_settings_use(s_touch.row);
        else vid_panel_settings_choose(s_touch.row, s_touch.option);
    }
}
