#pragma once

#include <stddef.h>
#include <stdbool.h>

/*
 * 设置的内容（有哪些行、值怎么读写、光标在哪）。怎么画、点哪里由各主题决定。
 *
 *   settings    theme, volume, 5 groups
 *     playback    audio track, seek step, seek mode, (fibre) pad turn
 *     picture     3d or 2d, scale, filter, swap 3d eyes
 *     subtitles   show, use first, language, sarasa size, system size
 *     system      start folder, font, region, auto dim, eco mode
 *     decoder     hw decode, hw color, multi decode, fake model, play audio, play video, (classic, black) osd
 *
 * A page has at most VP_SETTINGS_MAX_ROWS rows, so that every theme can show it without scrolling.
 */

/* ── Row kinds ── */
typedef enum {
    VP_SETTING_ROW_CHOICE,    /* 2..4 options */
    VP_SETTING_ROW_SLIDER,
    VP_SETTING_ROW_STEPPER,   /* previous / next of a list that is only known at run time */
    VP_SETTING_ROW_SUBMENU,   /* opens a page */
} VpSettingRowKind;

typedef enum {
    VP_SUBPAGE_ROOT,
    VP_SUBPAGE_PLAYBACK, /* same order as VP_SETTING_ID_ENTER_* */
    VP_SUBPAGE_PICTURE,
    VP_SUBPAGE_SUBTITLES,
    VP_SUBPAGE_SYSTEM,
    VP_SUBPAGE_DECODER,
    VP_SUBPAGE_COUNT
} VpSubpage;

typedef enum {
    VP_SETTING_ID_ENTER_PLAYBACK,
    VP_SETTING_ID_ENTER_PICTURE,
    VP_SETTING_ID_ENTER_SUBTITLES,
    VP_SETTING_ID_ENTER_SYSTEM,
    VP_SETTING_ID_ENTER_DECODER,

    VP_SETTING_ID_SKIN,               /* VID_SKIN_* */
    VP_SETTING_ID_VOLUME,

    VP_SETTING_ID_AUDIO_TRACK,        /* 3, 2, 1, 0; applied on next file open. */
    VP_SETTING_ID_SW_SEEK_DURATION,
    VP_SETTING_ID_SEEK_MODE,          /* exact time vs the keyframe before it */
    VP_SETTING_ID_PAD_TURN,           /* VID_TURN_*, only shown in the fibre theme */

    VP_SETTING_ID_SCREEN_MODE,
    VP_SETTING_ID_VIDEO_SCALE,        /* pixel-perfect vs fit */
    VP_SETTING_ID_SW_TEX_FILTER,
    VP_SETTING_ID_SW_SBS_SWAP,

    VP_SETTING_ID_SUB_ENABLE,
    VP_SETTING_ID_SUB_PRIORITY,
    VP_SETTING_ID_SUB_LANGUAGE,
    VP_SETTING_ID_SUB_SARASA_SIZE,
    VP_SETTING_ID_SUB_SIZE,           /* with the system font */

    VP_SETTING_ID_FS_BROWSER_ROOT,    /* movies folder vs SD root */
    VP_SETTING_ID_FONT_SOURCE,
    VP_SETTING_ID_FONT,
    VP_SETTING_ID_AUTO_DIM_5S,
    VP_SETTING_ID_ECO_MODE,

    VP_SETTING_ID_ADV_HW_DECODE,      /* 允许尝试 MVD（自动回退软解） */
    VP_SETTING_ID_ADV_HW_COLOR,       /* VID_HW_CONV_* */
    VP_SETTING_ID_SW_MULTI_DECODE,    /* 开/关多线程解码；线程数等数值项不在此菜单 */
    VP_SETTING_ID_FAKE_MODEL,
    VP_SETTING_ID_SW_SE1_NO_AUDIO,
    VP_SETTING_ID_SW_SE1_NO_VIDEO,
    VP_SETTING_ID_OSD,             /* full bottom info vs minimal, classic and black themes */
} VpSettingId;

#define VP_SETTING_MAX_OPTS  4
#define VP_SETTINGS_MAX_ROWS 7

/* Static row descriptor — data only, no coordinates */
typedef struct {
    VpSettingRowKind  kind;
    VpSettingId       id;
    const char       *label;
    int               num_opts;
    const char       *opt_labels[VP_SETTING_MAX_OPTS];
    int               slider_min;
    int               slider_max;
} VpSettingRowDesc;

/* Live view snapshot passed to the renderer each frame */
typedef struct {
    int         row_count;
    int         selected_row;
    int         values[VP_SETTINGS_MAX_ROWS];
    VpSubpage   subpage;          /* which page is showing */
    const char *title;            /* its name */
} VpSettingsView;

/* ── Public API ── */
void vid_panel_settings_init(void);

int                      vid_panel_settings_row_count(void);
const VpSettingRowDesc  *vid_panel_settings_row(int i);

void vid_panel_settings_fill_view(VpSettingsView *out);

/* The value as text: the option, the number, or for a group what is set in it. */
const char *vid_panel_settings_value_text(int row, char *buf, size_t cap);
/* One line about a row. */
const char *vid_panel_settings_hint(VpSettingId id);

void vid_panel_settings_select(int row);
void vid_panel_settings_move_selection(int delta);
int  vid_panel_settings_get_selected(void);

/* A: open the page, or take the next option. */
void vid_panel_settings_use(int row);
/* Left, right: previous or next value. Right also opens a page. */
void vid_panel_settings_adjust(int row, int delta);
/* Touch: option k, counted from the left (a stepper has two). */
void vid_panel_settings_choose(int row, int k);
/* Touch: a slider, part = 0..1 */
void vid_panel_settings_slide(int row, float part);

void vid_panel_settings_go_back(void);
bool vid_panel_settings_can_go_back(void);

/* After Sem screen_mode changes (load from disk or settings UI). */
void vid_panel_refit_layout_refresh_tex(void);
