#pragma once

#include <citro2d.h>
#include <stdbool.h>
#include <stddef.h>

#include "vid_panel_fs.h"

/*
 * What the other themes use from vid_panel.c: text drawing, thin numerals and file list.
 * Draw thread, between Draw_frame_ready() and Draw_apply_draw(), unless noted.
 */
enum { VID_UI_LEFT, VID_UI_CENTER, VID_UI_RIGHT };

void  Vid_ui_rect(float x, float y, float w, float h, u32 color);
/* One line, vertically centred on cy. Returns its width. */
float Vid_ui_text(const char *str, float x, float cy, float scale, u32 color, int align);
float Vid_ui_text_width(const char *str, float scale);
/* str, or a copy in out that ends in "..." */
const char *Vid_ui_fit(const char *str, float scale, float max_w, char *out, size_t cap);
/* Bytes of str that fit on one line, at a space if there is one. */
size_t Vid_ui_line(const char *str, float scale, float max_w);
/* Thin numerals, vid_numerals.h. (x, y) = pen and top. color 0 = only measure. */
float Vid_ui_num(const char *str, float x, float y, float size, u32 color);

/* Any thread */
void  Vid_ui_clock(double ms, bool with_hours, char sign, char *out, size_t cap);
float Vid_ui_part(double pos, double duration);   /* 0..1 */
/* "paused", "buffering 40%", ... or "" while it plays. */
const char *Vid_ui_status(char *buf, size_t cap);
bool  Vid_ui_is_subtitle(const char *file_name);
/* Name without its extension; subtitle files keep it. */
void  Vid_ui_title(const char *file_name, char *out, size_t cap);
bool  Vid_ui_font_missing(void);      /* the chosen system font is not installed */
bool  Vid_ui_volume_shown(void);
bool  Vid_ui_subtitle_shown(void);
float Vid_ui_depth(bool right_eye, float depth);

/* Full-screen messages of the panels: "software created by", and a file that can not be opened.
 * The second one also takes the place of its button, for the input. */
bool  Vid_ui_about_open(void);
bool  Vid_ui_error_button(float x, float y, float w, float h);   /* true = held down */

/* The file list. The generation changes when another folder has been read. */
void        Vid_ui_list_lock(void);
void        Vid_ui_list_unlock(void);
const FsListing *Vid_ui_list(void);
unsigned    Vid_ui_list_generation(void);
const char *Vid_ui_list_path(void);
int         Vid_ui_list_selected(void);
void        Vid_ui_list_select(int index);
bool        Vid_ui_list_select_name(const char *name);
void        Vid_ui_list_open(int index);     /* HID thread: enter the folder or play the file */
bool        Vid_ui_list_can_go_up(void);
int         Vid_ui_list_playing(void);       /* index of the open file, -1 = not in this folder */
int         Vid_ui_list_scroll(void);        /* first visible row, classic and black */
void        Vid_ui_list_set_scroll(int row);
