#include "vid_renderer.h"
#include "vid_player.h"
#include "vid_panel_settings.h"
#include "system/draw/draw.h"
#include "vid_panel.h"
#include "vid_panel_draw.h"
#include "vid_panel_menu.h"
#include "video_player.h"
#include "vid_settings.h"
#include "system/font.h"
#include "vid_skin.h"
#include "system/sem.h"
#include "system/util/err.h"

#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>

/* Sem_screen_mode ↔ settings UI chip index (0=3d, 1=2d, 2=auto) */
static int screen_mode_ui_from_sem(Sem_screen_mode sm)
{
    if (sm == DEF_SEM_SCREEN_MODE_3D)     return 0;
    if (sm == DEF_SEM_SCREEN_MODE_400PX)  return 1;
    return 2;
}

static Sem_screen_mode screen_mode_sem_from_ui(int ui)
{
    if (ui == 0) return DEF_SEM_SCREEN_MODE_3D;
    if (ui == 1) return DEF_SEM_SCREEN_MODE_400PX;
    return DEF_SEM_SCREEN_MODE_AUTO;
}

/* ── Pages (UI labels and options all lowercase; off is always before on) ── */

#define CHOICE(id, label, n, ...)     { VP_SETTING_ROW_CHOICE,  id, label, n, { __VA_ARGS__ }, 0, 0 }
#define SLIDER(id, label, lo, hi)     { VP_SETTING_ROW_SLIDER,  id, label, 0, { "" }, lo, hi }
#define STEPPER(id, label)            { VP_SETTING_ROW_STEPPER, id, label, 2, { "<", ">" }, 0, 0 }
#define SUBMENU(id, label)            { VP_SETTING_ROW_SUBMENU, id, label, 0, { "" }, 0, 0 }

static const VpSettingRowDesc s_root_rows[] = {
    CHOICE (VP_SETTING_ID_SKIN,            "theme", VID_SKIN_COUNT, "classic", "black", "cloth", "fibre"),
    SLIDER (VP_SETTING_ID_VOLUME,          "volume", 0, 100),
    SUBMENU(VP_SETTING_ID_ENTER_PLAYBACK,  "playback"),
    SUBMENU(VP_SETTING_ID_ENTER_PICTURE,   "picture"),
    SUBMENU(VP_SETTING_ID_ENTER_SUBTITLES, "subtitles"),
    SUBMENU(VP_SETTING_ID_ENTER_SYSTEM,    "system"),
    SUBMENU(VP_SETTING_ID_ENTER_DECODER,   "decoder"),
};

static const VpSettingRowDesc s_playback_rows[] = {
    CHOICE (VP_SETTING_ID_AUDIO_TRACK,      "audio track", 4, "3", "2", "1", "0"),
    SLIDER (VP_SETTING_ID_SW_SEEK_DURATION, "seek step (s)", 1, 99),
    CHOICE (VP_SETTING_ID_SEEK_MODE,        "seek mode", 2, "exact", "keyframe"),
    CHOICE (VP_SETTING_ID_PAD_TURN,         "pad turn", VID_TURN_COUNT, "30 s", "1 min", "5 min"), /* last: see page_rows() */
};

static const VpSettingRowDesc s_picture_rows[] = {
    CHOICE (VP_SETTING_ID_SCREEN_MODE,   "3d or 2d", 3, "3d", "2d", "auto"),
    CHOICE (VP_SETTING_ID_VIDEO_SCALE,   "scale", 2, "pixel", "fit"),
    CHOICE (VP_SETTING_ID_SW_TEX_FILTER, "filter", 3, "bilinear", "nearest", "auto"),
    CHOICE (VP_SETTING_ID_SW_SBS_SWAP,   "swap 3d eyes", 2, "off", "on"),
    CHOICE (VP_SETTING_ID_2D_EYE,        "2d eye", 2, "left", "right"),
};

static const VpSettingRowDesc s_subtitle_rows[] = {
    CHOICE (VP_SETTING_ID_SUB_ENABLE,   "show", 2, "off", "on"),
    CHOICE (VP_SETTING_ID_SUB_PRIORITY, "use first", 2, "internal", "external"),
    STEPPER(VP_SETTING_ID_SUB_LANGUAGE, "language"),
    CHOICE (VP_SETTING_ID_SUB_SARASA_SIZE, "sarasa size", 3, "14", "16", "18"),
    SLIDER (VP_SETTING_ID_SUB_SIZE,     "system size", 12, 24),
    SLIDER (VP_SETTING_ID_SUB_DEPTH,    "3d depth", VID_SUB_DEPTH_MIN, VID_SUB_DEPTH_MAX),
};

static const VpSettingRowDesc s_system_rows[] = {
    CHOICE (VP_SETTING_ID_FS_BROWSER_ROOT, "start folder", 2, "/movies", "sd root"),
    CHOICE (VP_SETTING_ID_FONT_SOURCE,     "font", 2, "system", "sarasa"),
    CHOICE (VP_SETTING_ID_FONT,            "region", VID_FONT_COUNT, "kor", "std", "twn", "chn"),
    CHOICE (VP_SETTING_ID_AUTO_DIM_5S,     "auto dim (5s)", 2, "off", "on"),
    CHOICE (VP_SETTING_ID_ECO_MODE,        "eco mode", 2, "off", "on"),
};

static const VpSettingRowDesc s_decoder_rows[] = {
    CHOICE (VP_SETTING_ID_ADV_HW_DECODE,   "hw decode", 2, "off", "auto"),
    CHOICE (VP_SETTING_ID_ADV_HW_COLOR,    "hw color", 2, "off", "auto"),
    CHOICE (VP_SETTING_ID_SW_MULTI_DECODE, "multi decode", 2, "off", "on"),
    CHOICE (VP_SETTING_ID_FAKE_MODEL,      "fake model", 3, "off", "o3ds", "n3ds"),
    CHOICE (VP_SETTING_ID_SW_SE1_NO_AUDIO, "play audio", 2, "off", "on"),
    CHOICE (VP_SETTING_ID_SW_SE1_NO_VIDEO, "play video", 2, "off", "on"),
    CHOICE (VP_SETTING_ID_OSD,             "osd", 2, "off", "on"), /* last: see page_rows() */
};

#define COUNT(rows) ((int)(sizeof(rows) / sizeof((rows)[0])))
/* A page must fit on the screen: otherwise this does not compile. */
typedef char p_pages_fit[COUNT(s_root_rows) <= VP_SETTINGS_MAX_ROWS && COUNT(s_playback_rows) <= VP_SETTINGS_MAX_ROWS
                      && COUNT(s_picture_rows) <= VP_SETTINGS_MAX_ROWS && COUNT(s_subtitle_rows) <= VP_SETTINGS_MAX_ROWS
                      && COUNT(s_system_rows) <= VP_SETTINGS_MAX_ROWS && COUNT(s_decoder_rows) <= VP_SETTINGS_MAX_ROWS ? 1 : -1];

static const struct { const char *title; const VpSettingRowDesc *rows; int count; } s_pages[VP_SUBPAGE_COUNT] = {
    [VP_SUBPAGE_ROOT]      = { "settings",  s_root_rows,     COUNT(s_root_rows) },
    [VP_SUBPAGE_PLAYBACK]  = { "playback",  s_playback_rows, COUNT(s_playback_rows) },
    [VP_SUBPAGE_PICTURE]   = { "picture",   s_picture_rows,  COUNT(s_picture_rows) },
    [VP_SUBPAGE_SUBTITLES] = { "subtitles", s_subtitle_rows, COUNT(s_subtitle_rows) },
    [VP_SUBPAGE_SYSTEM]    = { "system",    s_system_rows,   COUNT(s_system_rows) },
    [VP_SUBPAGE_DECODER]   = { "decoder",   s_decoder_rows,  COUNT(s_decoder_rows) },
};

/* ── Runtime state ── */
static VpSubpage s_subpage      = VP_SUBPAGE_ROOT;
static int       s_selected     = 0;
static int       s_parent_row   = 0;   /* root row the open sub-page belongs to */

/* Rows of the open page. A row that does nothing in the current theme is left out; it is the last one. */
static const VpSettingRowDesc *page_rows(int *count_out)
{
    int n = s_pages[s_subpage].count;
    const VpSettingRowDesc *rows = s_pages[s_subpage].rows;
    const VpSettingId last = rows[n - 1].id;
    if ((last == VP_SETTING_ID_PAD_TURN && Player_view()->settings.skin != VID_SKIN_FIBRE) || (last == VP_SETTING_ID_OSD && Vid_skin_on()))
        n--;
    *count_out = n;
    return rows;
}

void vid_panel_settings_init(void)
{
    s_subpage    = VP_SUBPAGE_ROOT;
    s_selected   = 0;
    s_parent_row = 0;
}

int vid_panel_settings_row_count(void)
{
    int n;
    page_rows(&n);
    return n;
}

const VpSettingRowDesc *vid_panel_settings_row(int i)
{
    int n;
    const VpSettingRowDesc *rows = page_rows(&n);
    return (i < 0 || i >= n) ? NULL : &rows[i];
}

/* ── Value read ──────────────────────────────────────────────────────── */
static int get_value(VpSettingId id)
{
    Sem_config cfg = { 0, };
    switch (id) {
        case VP_SETTING_ID_FONT_SOURCE: return __atomic_load_n(&Player_view()->settings.sarasa, __ATOMIC_ACQUIRE);
        case VP_SETTING_ID_FONT: return __atomic_load_n(&Player_view()->settings.font_choice, __ATOMIC_ACQUIRE);
        case VP_SETTING_ID_SKIN: return Player_view()->settings.skin;
        case VP_SETTING_ID_PAD_TURN: return Player_view()->settings.pad_turn;
        case VP_SETTING_ID_SUB_ENABLE: return Player_view()->settings.subtitles.enabled;
        case VP_SETTING_ID_SUB_PRIORITY: return Player_view()->settings.subtitles.external;
        case VP_SETTING_ID_SUB_SARASA_SIZE: return (Player_view()->settings.subtitles.sarasa_pixels - 14) / 2;
        case VP_SETTING_ID_SUB_SIZE: return Player_view()->settings.subtitles.pixels;
        case VP_SETTING_ID_SUB_DEPTH: return Player_view()->settings.subtitle_depth;
        case VP_SETTING_ID_SUB_LANGUAGE: return -1;
        case VP_SETTING_ID_AUTO_DIM_5S:
            return Player_view()->settings.auto_dim_5s ? 1 : 0;
        case VP_SETTING_ID_ADV_HW_DECODE:
            /* 0=SW, 1=HW — 与存档一致的是 pending（已载入时下一文件才进解码） */
            return Player_view()->settings.use_hw_decoding ? 1 : 0;
        case VP_SETTING_ID_ADV_HW_COLOR: {
            if (Player_view()->settings.use_hw_color_conversion == VID_HW_CONV_CPU)
                return 0;
            return 1;
        }
        case VP_SETTING_ID_SCREEN_MODE:
            Sem_get_config(&cfg);
            {
                Sem_screen_mode sm = cfg.screen_mode;
                if (sm >= DEF_SEM_SCREEN_MODE_MAX) sm = DEF_SEM_SCREEN_MODE_AUTO;
                return screen_mode_ui_from_sem(sm);
            }
        case VP_SETTING_ID_ECO_MODE:
            Sem_get_config(&cfg); return cfg.is_eco ? 1 : 0;
        case VP_SETTING_ID_FAKE_MODEL: {
            uint8_t fm = Sem_query_fake_model();
            if (fm >= DEF_SEM_MODEL_MAX) return 0;
            return fm == DEF_SEM_MODEL_N3DS ? 2 : 1;
        }

        case VP_SETTING_ID_VOLUME:
            return (Player_view()->settings.volume > 100) ? 100 : (int)Player_view()->settings.volume;
        case VP_SETTING_ID_AUDIO_TRACK:
            return 3 - (Player_view()->settings.audio_track <= 3 ? Player_view()->settings.audio_track : 0);
        case VP_SETTING_ID_SW_SEEK_DURATION:
            return (int)Player_view()->settings.seek_duration;
        case VP_SETTING_ID_SEEK_MODE:
            return Player_view()->settings.seek_exact ? 0 : 1;
        case VP_SETTING_ID_FS_BROWSER_ROOT:
            return (Player_view()->settings.fs_browser_root_mode == VID_FS_BROWSER_ROOT_MOVIE) ? 0 : 1;
        case VP_SETTING_ID_OSD:
            return Player_view()->settings.osd ? 1 : 0;
        case VP_SETTING_ID_SW_TEX_FILTER: {
            int m = (int)Player_view()->settings.texture_filter_mode;
            if (m < 0 || m > 2) m = (int)VID_TEX_FILTER_AUTO;
            return m;
        }
        case VP_SETTING_ID_VIDEO_SCALE: {
            int s = (int)Player_view()->settings.video_scale_mode;
            if (s < 0 || s > 1) s = (int)VID_SCALE_FIT;
            return s;
        }
        case VP_SETTING_ID_SW_MULTI_DECODE:
            return Player_view()->settings.use_multi_threaded_decoding ? 1 : 0;
        case VP_SETTING_ID_SW_SBS_SWAP:
            return Player_view()->settings.sbs_swap_eyes ? 1 : 0;
        case VP_SETTING_ID_2D_EYE:
            return Player_view()->settings.mono_right_eye ? 1 : 0;

        case VP_SETTING_ID_SW_SE1_NO_AUDIO:
            return Player_view()->settings.disable_audio ? 0 : 1;
        case VP_SETTING_ID_SW_SE1_NO_VIDEO:
            return Player_view()->settings.disable_video ? 0 : 1;

        default: return 0;
    }
}

/* ── Value write ─────────────────────────────────────────────────────── */
static void set_value(VpSettingId id, int v)
{
    Sem_config cfg = { 0, };
    VidSettings next = Vid_settings_read();
    bool refresh_layout = false;
    switch (id) {
        case VP_SETTING_ID_FONT_SOURCE:
            __atomic_store_n(&next.sarasa, v != 0, __ATOMIC_RELEASE);
            Draw_set_refresh_needed(true);
            break;
        case VP_SETTING_ID_FONT:
            if (v < 0 || v >= VID_FONT_COUNT) break;
            __atomic_store_n(&next.font_choice, (uint8_t)v, __ATOMIC_RELEASE);
            Draw_set_refresh_needed(true);
            break;
        case VP_SETTING_ID_SKIN:
            if (v < 0 || v >= VID_SKIN_COUNT) break;
            next.skin = (uint8_t)v;
            Draw_set_refresh_needed(true);
            break;
        case VP_SETTING_ID_PAD_TURN:
            if (v < 0 || v >= VID_TURN_COUNT) break;
            next.pad_turn = (uint8_t)v;
            break;
        case VP_SETTING_ID_SUB_DEPTH:
            if (v < VID_SUB_DEPTH_MIN || v > VID_SUB_DEPTH_MAX) return;
            next.subtitle_depth = (int8_t)v;
            break;
        case VP_SETTING_ID_SUB_ENABLE:
        case VP_SETTING_ID_SUB_PRIORITY:
        case VP_SETTING_ID_SUB_SARASA_SIZE:
        case VP_SETTING_ID_SUB_SIZE:
        case VP_SETTING_ID_SUB_LANGUAGE: {
            VidSubPrefs *prefs = &next.subtitles;
            if (id == VP_SETTING_ID_SUB_LANGUAGE)
                VidSub_step(prefs, v ? 1 : -1);
            else if (id == VP_SETTING_ID_SUB_SARASA_SIZE)
                prefs->sarasa_pixels = (uint8_t)(14 + (v < 0 ? 0 : v > 2 ? 2 : v) * 2);
            else if (id == VP_SETTING_ID_SUB_SIZE)
                prefs->pixels = (uint8_t)(v < 12 ? 12 : v > 24 ? 24 : v);
            else {
                if (id == VP_SETTING_ID_SUB_ENABLE) prefs->enabled = v != 0;
                else prefs->external = v != 0;
                VidSub_apply(*prefs, Player_view()->media_current_pos);
            }
            Draw_set_refresh_needed(true);
            break;
        }
        case VP_SETTING_ID_AUTO_DIM_5S:
            next.auto_dim_5s = (v != 0);
            break;
        case VP_SETTING_ID_ADV_HW_DECODE:
            next.use_hw_decoding = v != 0;
            break;
        case VP_SETTING_ID_ADV_HW_COLOR: {
            uint8_t m = (v == 0) ? VID_HW_CONV_CPU : VID_HW_CONV_Y2R_X2;
            next.use_hw_color_conversion = m;
            break;
        }
        case VP_SETTING_ID_SCREEN_MODE:
            Sem_get_config(&cfg);
            if (v < 0) v = 0;
            if (v > 2) v = 2;
            cfg.screen_mode = screen_mode_sem_from_ui(v);
            Sem_set_config(&cfg);
            refresh_layout = true;
            break;
        case VP_SETTING_ID_ECO_MODE:
            Sem_get_config(&cfg);
            cfg.is_eco = (v != 0);
            Sem_set_config(&cfg);
            break;
        case VP_SETTING_ID_FAKE_MODEL:
            if (v == 0) Sem_set_fake_model(255);
            else if (v == 2) Sem_set_fake_model(DEF_SEM_MODEL_N3DS);
            else Sem_set_fake_model(DEF_SEM_MODEL_O3DS);
            break;

        case VP_SETTING_ID_VOLUME: {
            int vol = v;
            if (vol < 0) vol = 0;
            if (vol > 100) vol = 100;
            next.volume = (uint16_t)vol;
            break;
        }
        case VP_SETTING_ID_AUDIO_TRACK:
            if (v < 0 || v > 3) break;
            next.audio_track = (uint8_t)(3 - v);
            break;
        case VP_SETTING_ID_SW_SEEK_DURATION: {
            int s = v;
            if (s < 1) s = 1;
            if (s > 99) s = 99;
            next.seek_duration = (uint8_t)s;
            break;
        }
        case VP_SETTING_ID_SEEK_MODE:
            next.seek_exact = (v == 0); /* Used from the next seek on. */
            break;
        case VP_SETTING_ID_FS_BROWSER_ROOT: {
            int m = v;
            if (m < 0) m = 0;
            if (m > 1) m = 1;
            next.fs_browser_root_mode = (m == 0) ? VID_FS_BROWSER_ROOT_MOVIE : VID_FS_BROWSER_ROOT_TF;
            break;
        }
        case VP_SETTING_ID_OSD: {
            int m = v;
            if (m < 0) m = 0;
            if (m > 1) m = 1;
            next.osd = (m == 1);
            Vid_panel_player_invalidate_cpu_bar_layout();
            break;
        }
        case VP_SETTING_ID_SW_TEX_FILTER: {
            int m = v;
            if (m < 0) m = 0;
            if (m > 2) m = 2;
            next.texture_filter_mode = (uint8_t)m;
            refresh_layout = true;
            break;
        }
        case VP_SETTING_ID_VIDEO_SCALE: {
            int s = v;
            if (s < 0) s = 0;
            if (s > 1) s = 1;
            next.video_scale_mode = (uint8_t)s;
            refresh_layout = true;
            break;
        }
        case VP_SETTING_ID_SW_MULTI_DECODE:
            next.use_multi_threaded_decoding = (v != 0);
            break;
        case VP_SETTING_ID_SW_SBS_SWAP:
            next.sbs_swap_eyes = (v != 0);
            break;
        case VP_SETTING_ID_2D_EYE:
            next.mono_right_eye = (v != 0);
            break;

        case VP_SETTING_ID_SW_SE1_NO_AUDIO:
            next.disable_audio = (v == 0);
            break;
        case VP_SETTING_ID_SW_SE1_NO_VIDEO:
            next.disable_video = (v == 0);
            break;

        default: return;
    }
    Vid_settings_apply(next);
    Player_capture();
    if (id == VP_SETTING_ID_SKIN) Vid_ui_list_select(Vid_ui_list_selected());
    if (id == VP_SETTING_ID_FS_BROWSER_ROOT) Vid_panel_files_on_root_mode_changed();
    if (refresh_layout) Renderer_refresh_layout();
    Vid_panel_save_soon();
}

/* ── View ── */
void vid_panel_settings_fill_view(VpSettingsView *out)
{
    int n;
    const VpSettingRowDesc *rows = page_rows(&n);
    out->row_count    = n;
    out->selected_row = s_selected;
    out->subpage      = s_subpage;
    out->title        = s_pages[s_subpage].title;
    for (int i = 0; i < n; i++)
        out->values[i] = get_value(rows[i].id);
}

static const char *option_text(const VpSettingRowDesc *d)
{
    const int v = get_value(d->id);
    return v >= 0 && v < d->num_opts ? d->opt_labels[v] : "";
}

const char *vid_panel_settings_value_text(int row, char *buf, size_t cap)
{
    const VpSettingRowDesc *d = vid_panel_settings_row(row);
    buf[0] = '\0';
    if (!d) return buf;
    switch (d->kind) {
        case VP_SETTING_ROW_STEPPER:
            VidSub_label(buf, cap);
            break;
        case VP_SETTING_ROW_SLIDER:
            if (d->id == VP_SETTING_ID_SUB_DEPTH && get_value(d->id) > 0)
                snprintf(buf, cap, "+%d", get_value(d->id));
            else
                snprintf(buf, cap, "%d", get_value(d->id));
            break;
        case VP_SETTING_ROW_CHOICE:
            snprintf(buf, cap, "%s%s", option_text(d), d->id == VP_SETTING_ID_FONT_SOURCE && Vid_ui_font_missing() ? " (missing)" : "");
            break;
        case VP_SETTING_ROW_SUBMENU:
            /* What you would otherwise have to open the page for. */
            if (d->id == VP_SETTING_ID_ENTER_PLAYBACK)
                snprintf(buf, cap, "%d s, %s", get_value(VP_SETTING_ID_SW_SEEK_DURATION), option_text(&s_playback_rows[2]));
            else if (d->id == VP_SETTING_ID_ENTER_PICTURE)
                snprintf(buf, cap, "%s, %s", option_text(&s_picture_rows[0]), option_text(&s_picture_rows[1]));
            else if (d->id == VP_SETTING_ID_ENTER_SUBTITLES && Player_view()->settings.subtitles.enabled)
                snprintf(buf, cap, "on, %u px", (unsigned)(get_value(VP_SETTING_ID_FONT_SOURCE) ? Player_view()->settings.subtitles.sarasa_pixels : Player_view()->settings.subtitles.pixels));
            else if (d->id == VP_SETTING_ID_ENTER_SUBTITLES)
                snprintf(buf, cap, "off");
            else if (d->id == VP_SETTING_ID_ENTER_SYSTEM)
                snprintf(buf, cap, "%s, %s", option_text(&s_system_rows[0]), option_text(&s_system_rows[1]));
            else
                snprintf(buf, cap, "hw %s", option_text(&s_decoder_rows[0]));
            break;
    }
    return buf;
}

/* ── Change a value ── */
void vid_panel_settings_choose(int row, int k)
{
    const VpSettingRowDesc *d = vid_panel_settings_row(row);
    if (d && k >= 0 && k < d->num_opts) set_value(d->id, k);
}

void vid_panel_settings_slide(int row, float part)
{
    const VpSettingRowDesc *d = vid_panel_settings_row(row);
    if (!d || d->kind != VP_SETTING_ROW_SLIDER) return;
    part = part < 0.0f ? 0.0f : part > 1.0f ? 1.0f : part;
    const int v = d->slider_min + (int)(part * (float)(d->slider_max - d->slider_min) + 0.5f);
    if (v != get_value(d->id)) set_value(d->id, v);
}

void vid_panel_settings_adjust(int row, int delta)
{
    static VpSettingId last_id;
    static int last_delta, held;
    static u64 last_ts;
    const VpSettingRowDesc *d = vid_panel_settings_row(row);
    if (!d || !delta) return;
    const int cur = get_value(d->id);

    switch (d->kind) {
        case VP_SETTING_ROW_STEPPER:
            set_value(d->id, delta > 0);
            break;
        case VP_SETTING_ROW_CHOICE:
            set_value(d->id, (cur + delta % d->num_opts + d->num_opts) % d->num_opts);
            break;
        case VP_SETTING_ROW_SLIDER: {
            /* Held for a while: over a long range go on in fives. */
            const u64 now = osGetTime();
            held = (d->id == last_id && delta == last_delta && now - last_ts < 150) ? held + 1 : 0;
            last_id = d->id; last_delta = delta; last_ts = now;
            int v = cur + delta;
            if (held > 5 && abs(delta) == 1 && d->slider_max - d->slider_min > 50)
                v = delta > 0 ? (cur / 5 + 1) * 5 : (cur - 1) / 5 * 5;
            if (v < d->slider_min) v = d->slider_min;
            if (v > d->slider_max) v = d->slider_max;
            if (v != cur) set_value(d->id, v);
            break;
        }
        case VP_SETTING_ROW_SUBMENU:
            if (delta > 0) vid_panel_settings_use(row);
            break;
    }
}

void vid_panel_settings_use(int row)
{
    const VpSettingRowDesc *d = vid_panel_settings_row(row);
    if (!d) return;
    if (d->kind == VP_SETTING_ROW_SUBMENU) {
        s_parent_row = row;
        s_subpage    = (VpSubpage)(VP_SUBPAGE_PLAYBACK + (d->id - VP_SETTING_ID_ENTER_PLAYBACK));
        s_selected   = 0;
    } else if (d->kind != VP_SETTING_ROW_SLIDER)
        vid_panel_settings_adjust(row, 1);
}

/* ── Selection, pages ── */
void vid_panel_settings_select(int row)
{
    if (row >= 0 && row < vid_panel_settings_row_count()) s_selected = row;
}

void vid_panel_settings_move_selection(int delta)
{
    const int last = vid_panel_settings_row_count() - 1, to = s_selected + delta;
    s_selected = to < 0 ? 0 : to > last ? last : to;
}

int vid_panel_settings_get_selected(void) { return s_selected; }

bool vid_panel_settings_can_go_back(void) { return s_subpage != VP_SUBPAGE_ROOT; }

void vid_panel_settings_go_back(void)
{
    s_subpage  = VP_SUBPAGE_ROOT;
    s_selected = s_parent_row;
}

/* ── One line about a row ── */
const char *vid_panel_settings_hint(VpSettingId id)
{
    switch (id) {
        case VP_SETTING_ID_ENTER_PLAYBACK:   return "audio track and seeking";
        case VP_SETTING_ID_ENTER_PICTURE:    return "3d, scale, filter and eye selection";
        case VP_SETTING_ID_ENTER_SUBTITLES:  return "source, text size and 3d depth";
        case VP_SETTING_ID_ENTER_SYSTEM:     return "start folder, font and battery";
        case VP_SETTING_ID_ENTER_DECODER:    return "hardware use and test options";
        case VP_SETTING_ID_SKIN:             return "the look and the controls";
        case VP_SETTING_ID_VOLUME:           return "output volume";
        case VP_SETTING_ID_AUDIO_TRACK:      return "used from the next file";
        case VP_SETTING_ID_SW_SEEK_DURATION: return "seconds for each left or right press";
        case VP_SETTING_ID_SEEK_MODE:        return "exact: precise.  keyframe: faster";
        case VP_SETTING_ID_PAD_TURN:         return "time for one turn of the circle pad";
        case VP_SETTING_ID_SCREEN_MODE:      return "auto follows the video";
        case VP_SETTING_ID_VIDEO_SCALE:      return "pixel: original size.  fit: fill screen";
        case VP_SETTING_ID_SW_TEX_FILTER:    return "bilinear: smooth.  nearest: sharp";
        case VP_SETTING_ID_SW_SBS_SWAP:      return "swap video only, keep subtitle depth";
        case VP_SETTING_ID_2D_EYE:           return "eye shown in 2d after swapping";
        case VP_SETTING_ID_SUB_ENABLE:       return "press y in the player to switch";
        case VP_SETTING_ID_SUB_PRIORITY:     return "in the video, or a file next to it";
        case VP_SETTING_ID_SUB_LANGUAGE:     return "subtitle track inside the video";
        case VP_SETTING_ID_SUB_SARASA_SIZE:  return "subtitle pixels when font is sarasa";
        case VP_SETTING_ID_SUB_SIZE:         return "subtitle pixels when font is system";
        case VP_SETTING_ID_SUB_DEPTH:        return "- behind, 0 screen, + closer";
        case VP_SETTING_ID_FS_BROWSER_ROOT:  return "where the file list starts";
        case VP_SETTING_ID_FONT_SOURCE:      return "for the whole player";
        case VP_SETTING_ID_FONT:             return "only for the system font";
        case VP_SETTING_ID_AUTO_DIM_5S:      return "turn this screen off after 5 seconds";
        case VP_SETTING_ID_ECO_MODE:         return "redraw less to save battery";
        case VP_SETTING_ID_ADV_HW_DECODE:    return "h.264 on new 3ds, if the file allows it";
        case VP_SETTING_ID_ADV_HW_COLOR:     return "off: cpu.  auto: y2r hardware";
        case VP_SETTING_ID_SW_MULTI_DECODE:  return "decode on several cores";
        case VP_SETTING_ID_FAKE_MODEL:       return "for testing only";
        case VP_SETTING_ID_SW_SE1_NO_AUDIO:  return "off: play without sound";
        case VP_SETTING_ID_SW_SE1_NO_VIDEO:  return "off: play sound only";
        case VP_SETTING_ID_OSD:              return "codec, speed and memory in the player";
    }
    return "";
}
