#pragma once

#include <stdbool.h>

#include "vid_panel_menu.h"

/*
 * The classic theme: the first bottom screen of topos, blue on black, 16 px rows and a button in the corners.
 * Panels, list, keys and settings are those of vid_panel.c; this only draws them and reads the touch screen.
 */

#define VID_CLASSIC_ROWS 12     /* files on the screen */

extern const VidStatusStyle vid_classic_status;

/* Draw thread */
void Vid_classic_draw_bottom(void);
void Vid_classic_draw_error(void);
void Vid_classic_draw_top_idle(void);

/* HID thread */
void Vid_classic_press(int x, int y);
void Vid_classic_move(int x, int y);
void Vid_classic_release(void);
bool Vid_classic_touch_is_control(int x, int y); /* not the empty part of the player, which turns the screen off */
