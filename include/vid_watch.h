#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "vid_picture.h"

/*
 * What has been watched of each film, and the colour it had there.
 *
 * A film is cut into rows of a round length (15 s ... 1 h, 14 rows at most) of 80 cells each. A cell
 * keeps the average colour of the picture while it was playing; 0 = not watched. One small file per
 * film in /3ds/topos/watch/. Used by the cloth and fibre skins only: with the classic and black themes nothing is
 * sampled and nothing is written.
 *
 * HID thread: Vid_watch_tick(), everything that changes the record except the colours.
 * Draw thread: Vid_watch_sample(), Vid_watch_band() and reading.
 */
#define VID_WATCH_COLS   80
#define VID_WATCH_ROWS   14
#define VID_WATCH_CELLS  (VID_WATCH_COLS * VID_WATCH_ROWS)
#define VID_WATCH_KNOTS  8
#define VID_WATCH_PARTS  288     /* equal parts of a film, 12 fibres x 24 */

typedef struct {
    uint32_t magic;
    uint32_t duration_ms;
    uint32_t at_ms;              /* where to go on next time, 0 = start */
    uint32_t unit_ms;            /* length of a row */
    uint16_t rows, cells;
    uint8_t  done;               /* played to the end once */
    uint8_t  knots;
    uint16_t reserved;
    uint32_t knot[VID_WATCH_KNOTS];
    uint16_t cell[VID_WATCH_CELLS]; /* RGB565 */
} VidWatch;

/* Small picture of a record, for lists. */
typedef struct {
    bool     known;              /* there is a record */
    bool     done;
    uint32_t duration_ms, at_ms;
    uint16_t band[VID_WATCH_COLS];
    uint8_t  seen[VID_WATCH_PARTS / 8];
} VidWatchBand;

static inline bool Vid_watch_part_seen(const VidWatchBand *b, int part)
{
    return (b->seen[part >> 3] >> (part & 7)) & 1;
}

/* ── HID thread ── */
void Vid_watch_tick(void);
void Vid_watch_flush(void);                 /* write what has not been written yet */
void Vid_watch_from_start(bool from_start); /* for the next file opened */
void Vid_watch_toggle_knot(double ms);

/* ── Any thread ── */
const VidWatch *Vid_watch_current(void);    /* the open film, NULL = none yet */
const VidWatch *Vid_watch_last(void);       /* also after it has been closed */
unsigned Vid_watch_revision(void);          /* changes with the cells, the knots and the film */
double   Vid_watch_cell_ms(const VidWatch *w);

/* ── Draw thread ── */
void Vid_watch_sample(const Large_image *picture); /* the picture on screen, NULL = sound only */
/* directory as in FsListing paths. Never NULL; known = false until the record has been read. */
const VidWatchBand *Vid_watch_band(const char *directory, const char *name);
const VidWatchBand *Vid_watch_band_of(const VidWatch *w);

/* Exposed for the host checks. */
bool Vid_watch_layout(VidWatch *w, double duration_ms);
void Vid_watch_make_band(VidWatchBand *out, const VidWatch *w);
