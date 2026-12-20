#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "system/util/hid_types.h"
#include "vid_skin_color.h"

/*
 * Themes. Two of them only draw the panels (vid_panel.c) in their own way:
 *
 *   classic  the first design of topos, blue on black. vid_classic.c
 *   black    vid_panel.c
 *
 * The other two, the skins, replace the drawing of both screens and the input:
 *
 *   cloth    the film is a cloth. A row is a round number of minutes, a stitch takes the colour of the
 *            picture when it is played. Files are folded cloths, settings are the back of the cloth.
 *   fibre    the film is a Hopf torus seen from above. Its 12 fibres are the 12 parts of the film, its
 *            hue is the position. Turning the circle pad is time.
 *
 * vid_skin.c has the input and the state they share, vid_skin_cloth.c and vid_skin_fibre.c only draw.
 * Same order as the settings row. Saved as field 36, see vid_settings.c.
 */
enum { VID_SKIN_CLASSIC, VID_SKIN_BLACK, VID_SKIN_CLOTH, VID_SKIN_FIBRE, VID_SKIN_COUNT };

/* One turn of the circle pad in the fibre skin, saved as field 37. */
enum { VID_TURN_30S, VID_TURN_1MIN, VID_TURN_5MIN, VID_TURN_COUNT };

/* cloth or fibre */
bool Vid_skin_on(void);

/* HID thread */
void Vid_skin_tick(void);                  /* every scan, whatever is pressed */
void Vid_skin_hid(const Hid_info *key);    /* instead of Vid_hid_enqueue() and Vid_hid_enqueue_seek() */

/* Draw thread */
void Vid_skin_frame(bool has_picture);     /* once per frame, first */
void Vid_skin_draw_bottom(void);
void Vid_skin_draw_top(bool right_eye);    /* over the video: closed while nothing plays, then opens */
bool Vid_skin_film_visible(void);          /* nothing covers the top screen */
void Vid_skin_release_targets(void);       /* before citro3d is shut down or restarted */
void Vid_skin_exit(void);
