#pragma once
#include "vid_panel_fs.h"
#include "vid_panel_settings.h"
#include "vid_seek_engine.h"
#include <3ds.h>

typedef struct {
    const FsListing *listing;
    const char *path;
    int selected, scroll, flash_row, drag;
    bool can_go_up, playing_here;
} FilesView;

typedef struct {
    int count;
    float x[VP_SETTING_MAX_OPTS + 1];
} OptionBounds;

void Panel_draw_files(const FilesView *files);
void Panel_draw_settings(OptionBounds *bounds);
void Panel_draw_player(bool volume_msg, bool sub_msg);

#define VP_Z          0.5f
#define VP_Z_ROW_TEXT VP_Z
#define VP_Z_NOTE     0.60f

typedef enum { VP_LEFT, VP_CENTER, VP_RIGHT_ALIGN } VpAlign;
void p_num_init(void);
void p_num_exit(void);
void p_cursor_reset(void);
float p_text_z(const char *str, float x, float cy, float z, float scale, u32 color, VpAlign align);
float p_text(const char *str, float x, float cy, float scale, u32 color, VpAlign align);
void p_rect(float x, float y, float w, float h, u32 color);
float p_num(const char *str, float x, float y, float size, u32 color);
void p_draw_header(const char *title, bool can_go_back, const char *right);
void p_draw_tabs(void);
void p_row_cursor(float cy, u32 color);
float p_cursor_glide(float cy, bool snap);
void p_copy(char *out, size_t cap, const char *str, size_t len);
size_t p_split_ext(const char *name, const char **ext);
void p_time_scale(float x, float w, float base, double duration_ms, double lit_ms, u32 lit, u32 unlit);
void p_value_scale(float x, float w, float cy, float value, u32 lit, u32 needle);
void p_scroll_scale(int top, int track, int total, int visible, int offset, bool dragging);
void p_clock(double ms, bool with_hours, char sign, char *out, size_t cap);
void p_chevron(float x, float cy, int dir, u32 color);
void p_needle(float x, float y0, float y1, u32 color);
const char *p_player_status(const VidSeekEngineView *sv, char *buf, size_t cap);
float p_ratio(double pos, double duration);
