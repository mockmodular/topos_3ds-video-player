#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#include "vid_panel.h"
#include "vid_watch.h"

/* Shared by vid_skin.c, vid_skin_cloth.c and vid_skin_fibre.c only. */

typedef struct {
    /* HID thread writes */
    uint64_t woke;          /* last input */
    uint64_t due;           /* when the previewed position is taken, 0 = none, UINT64_MAX = still held */
    double   origin_ms;     /* where the preview started */
    double   undo_ms;       /* where the last jump started, < 0 = none */
    uint64_t undo_until;
    bool     about;         /* author page */
    bool     extra;         /* cloth settings: the row after the last one is selected */
    /* Draw thread writes */
    Vid_panel shown;        /* panel on screen */
    float    film_o, shelf_o, set_o; /* open row or selected item, gliding */
    float    light;         /* bottom screen: 1 = lit, 0 = dimmed while playing */
    float    cover;         /* top screen: 0 = closed, 1 = the film is visible */
    uint64_t changed;       /* when the panel changed */
    Vid_panel before;
    bool     reread;        /* it was the folder that changed, not the panel */
    bool     numbers_right; /* cloth: the finger is on the left */
    int      choices;       /* fibre settings: where the options of the selected row are */
    float    choice_x[6];
    float    dt;            /* seconds since the last frame */
} VidSkinState;

extern VidSkinState vid_skin;

#define VID_SKIN_DIM_MS    6500u
#define VID_SKIN_UNDO_MS   9000u

static inline float Vid_skin_clamp(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float Vid_skin_ease(float v) { return v * v * (3.0f - 2.0f * v); }

/* ── Cloth: rows of height `closed`, one of them open ── */

#define VID_CLOTH_SHELF_H  26.0f
#define VID_CLOTH_SHELF_N  7       /* rows that fit on the shelf; more scroll */
#define VID_CLOTH_SET_H    17.0f

static inline float Vid_cloth_film_h(int rows) { return rows > 10 ? 13.0f : 18.0f; }

typedef struct { float y, h, w; } VidClothRow; /* w: 0 closed .. 1 open */

/* o = the open row, between two rows while it moves. `fit` rows fill the screen. */
static inline VidClothRow Vid_cloth_row(int n, int fit, float closed, float o, int i)
{
    const int   vis = n < fit ? n : fit;
    const float room = 240.0f - (float)vis * closed;
    const int   f = (int)o;
    const float part = o - (float)f;
    const float w = i == f ? 1.0f - part : i == f + 1 ? part : 0.0f;
    const float before = i <= f ? 0.0f : i == f + 1 ? 1.0f - part : 1.0f;
    const float scroll = Vid_skin_clamp(o - (float)(vis - 1) * 0.5f, 0.0f, (float)(n - vis)) * closed;
    return (VidClothRow){ (float)i * closed + room * before - scroll, closed + room * w, w };
}

/* ── Fibre ── */

#define VID_FIBRE_CX     116.0f    /* the film's dial; its text is on the right */
#define VID_FIBRE_CY     120.0f
#define VID_FIBRE_OUTER  111.0f    /* ring: the whole film */
#define VID_FIBRE_INNER  44.0f     /* ring: one turn of the pad */

/* Lists are a wheel whose centre is outside the screen. Returns x and y of the item at distance d. */
static inline void Vid_fibre_node(float d, float *x, float *y)
{
    const float dy = sinf(d * 0.34906585f) * 126.5f + Vid_skin_clamp(d, -1.0f, 1.0f) * 17.0f;
    const float in = 136.0f * 136.0f - dy * dy;
    *y = VID_FIBRE_CY + dy;
    *x = -68.0f + (in > 0.0f ? sqrtf(in) : 0.0f);
}

double Vid_skin_turn_ms(void);
/* Settings rows shown by this skin. */
int    Vid_skin_set_count(void);
int    Vid_skin_set_selected(void);
const VidWatchBand *Vid_skin_list_band(int index);
/* Film drawn on the closed top screen. */
const VidWatchBand *Vid_skin_top_band(void);

void Vid_cloth_draw_bottom(void);
void Vid_cloth_draw_top(bool right_eye);
void Vid_cloth_exit(void);
void Vid_fibre_draw_bottom(void);
void Vid_fibre_draw_top(bool right_eye);
void Vid_fibre_release_target(void);
void Vid_fibre_exit(void);
