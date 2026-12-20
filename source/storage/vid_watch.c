#include "vid_player.h"
#include "vid_watch.h"

#include <3ds.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "system/draw/draw.h"
#include "system/util/util.h"
#include "system/util/err_types.h"
#include "system/util/file.h"
#include "vid_seek_engine.h"
#include "vid_skin.h"
#include "vid_skin_color.h"

#define WATCH_DIR    "/3ds/topos/watch/"
#define WATCH_MAGIC  0x31575654u /* "TVW1" */

/* The open film and slot cache are shared between the HID and draw threads.
 * Disk I/O always runs outside s_watch_lock so the renderer never blocks on SDMC. */
static LightLock s_watch_lock = 1;
static VidWatch s_film;
static uint64_t s_film_key;
static bool     s_open;
static bool     s_dirty;
static bool     s_from_start;
static double   s_resume_ms;     /* go there as soon as a seek is possible, 0 = no */
static u64      s_resume_until;
static unsigned s_revision;

/* Average of the pictures seen during the current cell (draw thread). */
static struct { int cell; unsigned n; float r, g, b; u64 next; } s_mean = { .cell = -1 };

/* List entries. Draw thread requests (WANTED), HID thread claims (LOADING), reads SDMC, and publishes (READY). */
enum { SLOT_FREE, SLOT_WANTED, SLOT_LOADING, SLOT_READY };
typedef struct { uint64_t key; unsigned used; int state; VidWatchBand band; } Slot;
#define SLOTS 24
static Slot     s_slot[SLOTS];
static unsigned s_clock;

/* ── Records ── */

bool Vid_watch_layout(VidWatch *w, double duration_ms)
{
    static const uint16_t units[] = { 15, 30, 60, 120, 300, 600, 900, 1200, 1800, 3600 };
    if (!(duration_ms >= 1.0) || duration_ms > 14.0 * 3600e3) return false;
    unsigned i = 0;
    while (duration_ms > units[i] * 1000.0 * VID_WATCH_ROWS) i++;
    memset(w, 0, sizeof(*w));
    w->magic       = WATCH_MAGIC;
    w->duration_ms = (uint32_t)duration_ms;
    w->unit_ms     = units[i] * 1000u;
    w->rows        = (uint16_t)((w->duration_ms + w->unit_ms - 1) / w->unit_ms);
    w->cells       = (uint16_t)ceil((double)w->duration_ms * VID_WATCH_COLS / w->unit_ms);
    return true;
}

double Vid_watch_cell_ms(const VidWatch *w)
{
    return (double)w->unit_ms / VID_WATCH_COLS;
}

static bool p_valid(const VidWatch *w)
{
    VidWatch want;
    return w->magic == WATCH_MAGIC && Vid_watch_layout(&want, w->duration_ms) && want.unit_ms == w->unit_ms
        && want.rows == w->rows && want.cells == w->cells && w->knots <= VID_WATCH_KNOTS && w->at_ms <= w->duration_ms;
}

/* Same film whether it comes from the list ("sdmc:/a") or from the player ("/a/"). */
static uint64_t p_key(const char *directory, const char *name)
{
    uint64_t h = 14695981039346656037ULL;
    if (!strncmp(directory, "sdmc:", 5)) directory += 5;
    size_t len = strlen(directory);
    while (len && directory[len - 1] == '/') len--;
    for (size_t i = 0; i < len; i++) h = (h ^ (uint8_t)directory[i]) * 1099511628211ULL;
    h = (h ^ '/') * 1099511628211ULL;
    for (; *name; name++) h = (h ^ (uint8_t)*name) * 1099511628211ULL;
    return h ? h : 1;
}

static void p_file_name(uint64_t key, char out[24])
{
    snprintf(out, 24, "%016" PRIx64 ".bin", key);
}

static bool p_read(uint64_t key, VidWatch *out)
{
    char name[24];
    uint8_t *raw = NULL;
    uint32_t size = 0;
    p_file_name(key, name);
    bool ok = Util_file_load_from_file(name, WATCH_DIR, &raw, sizeof(*out), 0, &size) == DEF_SUCCESS
           && size == sizeof(*out);
    if (ok) {
        memcpy(out, raw, sizeof(*out));
        ok = p_valid(out);
    }
    free(raw);
    return ok;
}

void Vid_watch_flush(void)
{
    static VidWatch snap;
    uint64_t key = 0;

    LightLock_Lock(&s_watch_lock);
    if (!s_dirty || !s_film_key) {
        LightLock_Unlock(&s_watch_lock);
        return;
    }
    snap = s_film;
    key = s_film_key;
    s_dirty = false;
    LightLock_Unlock(&s_watch_lock);

    char name[24];
    p_file_name(key, name);
    /* true = replace the old record; with false it would be added to the end of the file. */
    (void)Util_file_save_to_file(name, WATCH_DIR, (const uint8_t *)&snap, sizeof(snap), true);

    LightLock_Lock(&s_watch_lock);
    for (int i = 0; i < SLOTS; i++)
        if (s_slot[i].key == key && s_slot[i].state == SLOT_READY)
            s_slot[i].state = SLOT_WANTED;
    LightLock_Unlock(&s_watch_lock);
}

const VidWatch *Vid_watch_last(void)
{
    LightLock_Lock(&s_watch_lock);
    bool have = s_film_key != 0;
    LightLock_Unlock(&s_watch_lock);
    return have ? &s_film : NULL;
}

const VidWatch *Vid_watch_current(void)
{
    return __atomic_load_n(&s_open, __ATOMIC_ACQUIRE) ? &s_film : NULL;
}

unsigned Vid_watch_revision(void)
{
    return __atomic_load_n(&s_revision, __ATOMIC_ACQUIRE);
}

static void p_changed_locked(void)
{
    s_dirty = true;
    __atomic_add_fetch(&s_revision, 1, __ATOMIC_ACQ_REL);
}

void Vid_watch_from_start(bool from_start)
{
    s_from_start = from_start;
}

void Vid_watch_toggle_knot(double ms)
{
    LightLock_Lock(&s_watch_lock);
    VidWatch *w = &s_film;
    if (!s_open || !w->unit_ms) {
        LightLock_Unlock(&s_watch_lock);
        return;
    }
    const double near = Vid_watch_cell_ms(w) * 2.0;
    for (int i = 0; i < w->knots; i++) {
        if (fabs((double)w->knot[i] - ms) >= near) continue;
        memmove(&w->knot[i], &w->knot[i + 1], (size_t)(w->knots - i - 1) * sizeof(w->knot[0]));
        w->knots--;
        p_changed_locked();
        LightLock_Unlock(&s_watch_lock);
        return;
    }
    if (w->knots == VID_WATCH_KNOTS) { /* the oldest one goes */
        memmove(&w->knot[0], &w->knot[1], (VID_WATCH_KNOTS - 1) * sizeof(w->knot[0]));
        w->knots--;
    }
    w->knot[w->knots++] = (uint32_t)ms;
    p_changed_locked();
    LightLock_Unlock(&s_watch_lock);
}

/* ── The open film ── */

static void p_open(uint64_t key, double duration_ms, double pos)
{
    const bool from_start = s_from_start;
    s_from_start = false;
    static VidWatch next, disk;
    if (!Vid_watch_layout(&next, duration_ms)) { /* no time line: nothing to keep */
        LightLock_Lock(&s_watch_lock);
        s_film_key = 0;
        LightLock_Unlock(&s_watch_lock);
        return;
    }
    if (p_read(key, &disk) && fabs((double)disk.duration_ms - duration_ms) < 1000.0)
        next = disk;

    LightLock_Lock(&s_watch_lock);
    s_film = next;
    s_film_key = key;
    s_dirty = false;
    s_mean.cell = -1;
    const double at = s_film.at_ms;
    __atomic_store_n(&s_open, true, __ATOMIC_RELEASE);
    __atomic_add_fetch(&s_revision, 1, __ATOMIC_ACQ_REL);
    LightLock_Unlock(&s_watch_lock);

    /* Go on where it was left, but not for a few seconds, and not when only the skin was changed. */
    s_resume_ms = (!from_start && at > 5000.0 && pos < 3000.0) ? at : 0.0;
    s_resume_until = osGetTime() + 5000;
}

static void p_close(void)
{
    LightLock_Lock(&s_watch_lock);
    if (!s_open) {
        LightLock_Unlock(&s_watch_lock);
        return;
    }
    __atomic_store_n(&s_open, false, __ATOMIC_RELEASE);
    s_mean.cell = -1;
    __atomic_add_fetch(&s_revision, 1, __ATOMIC_ACQ_REL);
    LightLock_Unlock(&s_watch_lock);
    Vid_watch_flush();
}

static void p_load_one_slot(void)
{
    static VidWatch w;
    int idx = -1;
    uint64_t key = 0;

    LightLock_Lock(&s_watch_lock);
    for (int i = 0; i < SLOTS; i++) {
        if (s_slot[i].state == SLOT_WANTED) {
            s_slot[i].state = SLOT_LOADING;
            idx = i;
            key = s_slot[i].key;
            break;
        }
    }
    LightLock_Unlock(&s_watch_lock);
    if (idx < 0) return;

    VidWatchBand band;
    if (p_read(key, &w)) Vid_watch_make_band(&band, &w);
    else memset(&band, 0, sizeof(band));

    LightLock_Lock(&s_watch_lock);
    if (s_slot[idx].state == SLOT_LOADING && s_slot[idx].key == key) {
        s_slot[idx].band = band;
        s_slot[idx].state = SLOT_READY;
    }
    LightLock_Unlock(&s_watch_lock);
    Draw_set_refresh_needed(true);
}

void Vid_watch_tick(void)
{
    static Vid_player_main_state last = PLAYER_STATE_IDLE;
    // Fast switches can skip the idle phase between two HID polls.
    static uint32_t session;
    if (session != Player_view()->session_id) {
        p_close();
        session = Player_view()->session_id;
        last = PLAYER_STATE_IDLE;
    }
    const double pos = Player_view()->media_current_pos;
    const double duration = Player_view()->media_duration;
    const Vid_player_main_state state = Player_view()->state;
    const bool playable = state != PLAYER_STATE_IDLE && state != PLAYER_STATE_PREPARE_PLAYING
        && !Player_view()->playback_not_started && duration > 0.0;

    if (!playable || !Vid_skin_on()) p_close();
    else if (!s_open) p_open(p_key(Player_view()->directory, Player_view()->name), duration, pos);

    if (s_open && s_resume_ms > 0.0) {
        if (VidSeekEngine_preview_to(s_resume_ms)) {
            (void)VidSeekEngine_preview_commit();
            s_resume_ms = 0.0;
        } else if (osGetTime() >= s_resume_until)
            s_resume_ms = 0.0;
    } else if (s_open && (state == PLAYER_STATE_PLAYING || state == PLAYER_STATE_PAUSE) && isfinite(pos) && pos >= 0.0) {
        const bool end = Player_near_end(pos, s_film.duration_ms);
        const uint32_t at = end ? 0 : (uint32_t)Util_min_d(pos, s_film.duration_ms);
        if (at != s_film.at_ms) {
            s_film.at_ms = at;
            s_dirty = true;
        }
        if (end && !s_film.done) {
            s_film.done = 1;
            s_dirty = true;
        }
        /* Not while it plays: the file reader needs the card then. */
        if (state == PLAYER_STATE_PAUSE && last != PLAYER_STATE_PAUSE) Vid_watch_flush();
    }
    last = state;
    p_load_one_slot();
}

/* ── Colours ── */

static inline unsigned p_tile_offset(unsigned x, unsigned y, unsigned tex_w)
{
    unsigned in = 0;
    for (unsigned b = 0; b < 3; b++)
        in |= ((x >> b & 1u) << (2 * b)) | ((y >> b & 1u) << (2 * b + 1));
    return ((y >> 3) * (tex_w >> 3) + (x >> 3)) * 64 + in;
}

/* Mean of 48 pixels, 0..255 each. A few stale cache lines do not matter for a colour. */
static bool p_mean_colour(const Large_image *picture, float out[3])
{
    const C3D_Tex *tex = (picture && picture->images && picture->num_of_images) ? picture->images[0].c2d.tex : NULL;
    if (!tex || !tex->data) return false;
    const unsigned w = (unsigned)Util_min(picture->image_width, tex->width);
    const unsigned h = (unsigned)Util_min(picture->image_height, tex->height);
    if (w < 16 || h < 16) return false;
    uint32_t r = 0, g = 0, b = 0;
    for (unsigned j = 0; j < 6; j++) {
        for (unsigned i = 0; i < 8; i++) {
            const unsigned at = p_tile_offset((2 * i + 1) * w / 16, (2 * j + 1) * h / 12, tex->width);
            const uint8_t *data = tex->data;
            if (tex->fmt == GPU_RGB565) {
                const uint16_t v = ((const uint16_t *)tex->data)[at];
                r += (v >> 11) << 3; g += (v >> 5 & 63u) << 2; b += (v & 31u) << 3;
            } else if (tex->fmt == GPU_RGB8) {
                b += data[at * 3]; g += data[at * 3 + 1]; r += data[at * 3 + 2];
            } else if (tex->fmt == GPU_RGBA8) {
                b += data[at * 4 + 1]; g += data[at * 4 + 2]; r += data[at * 4 + 3];
            } else
                return false;
        }
    }
    out[0] = (float)r / 48.0f; out[1] = (float)g / 48.0f; out[2] = (float)b / 48.0f;
    return true;
}

/* The mean of a picture is nearly grey: push it away from grey, and keep black scenes visible. */
static uint16_t p_dye(const float c[3])
{
    const float m = (c[0] + c[1] + c[2]) / 3.0f;
    unsigned v[3];
    for (int i = 0; i < 3; i++) {
        const float x = (m + (c[i] - m) * 1.6f) * 1.05f + 26.0f;
        v[i] = (unsigned)(x < 22.0f ? 22.0f : x > 250.0f ? 250.0f : x);
    }
    const uint16_t out = (uint16_t)((v[0] >> 3) << 11 | (v[1] >> 2) << 5 | (v[2] >> 3));
    return out ? out : 1;
}

void Vid_watch_sample(const Large_image *picture)
{
    if (!Vid_watch_current()) {
        LightLock_Lock(&s_watch_lock);
        s_mean.cell = -1;
        LightLock_Unlock(&s_watch_lock);
        return;
    }
    if (Player_view()->state != PLAYER_STATE_PLAYING) return;
    const u64 now = osGetTime();
    const double pos = Player_view()->media_current_pos;
    if (!(pos >= 0.0)) return;

    float c[3];
    bool have_colour = p_mean_colour(picture, c);
    if (!have_colour && picture) return; /* no texture yet */

    LightLock_Lock(&s_watch_lock);
    if (!s_open || !s_film.unit_ms || !s_film.cells || !s_film.duration_ms) {
        LightLock_Unlock(&s_watch_lock);
        return;
    }
    const double step = Vid_watch_cell_ms(&s_film);
    const int cell = (int)(pos / step);
    if (cell < 0 || cell >= s_film.cells || (cell == s_mean.cell && (now < s_mean.next || s_mean.n >= 6))) {
        LightLock_Unlock(&s_watch_lock);
        return;
    }
    if (!have_colour) {
        const u32 hue = Vid_skin_hue((float)(pos / s_film.duration_ms), 0.62f, 0.10f, 1.0f);
        for (int i = 0; i < 3; i++) c[i] = (float)(hue >> (8 * i) & 255u);
    }
    if (cell != s_mean.cell) {
        s_mean.cell = cell;
        s_mean.n = 0;
        s_mean.r = s_mean.g = s_mean.b = 0.0f;
    }
    s_mean.n++;
    s_mean.r += c[0]; s_mean.g += c[1]; s_mean.b += c[2];
    s_mean.next = now + (u64)Util_max_d(step / 6.0, 80.0);
    const float k = 1.0f / (float)s_mean.n, mean[3] = { s_mean.r * k, s_mean.g * k, s_mean.b * k };
    const uint16_t dyed = p_dye(mean);
    if (s_film.cell[cell] != dyed) {
        s_film.cell[cell] = dyed;
        p_changed_locked();
    }
    LightLock_Unlock(&s_watch_lock);
}

/* ── Lists ── */

void Vid_watch_make_band(VidWatchBand *out, const VidWatch *w)
{
    memset(out, 0, sizeof(*out));
    out->known       = true;
    out->done        = w->done != 0;
    out->duration_ms = w->duration_ms;
    out->at_ms       = w->at_ms;
    if (!w->cells) return;
    for (int i = 0; i < VID_WATCH_COLS; i++) {
        /* A colour from this part of the film, not necessarily from its middle. */
        const int a = i * w->cells / VID_WATCH_COLS, b = (i + 1) * w->cells / VID_WATCH_COLS;
        int seen = 0, pick = 0;
        for (int k = a; k < b || k == a; k++)
            if (w->cell[k]) { seen++; if (!pick || k <= (a + b) / 2) pick = w->cell[k]; }
        if (seen * 2 >= (b > a ? b - a : 1)) out->band[i] = (uint16_t)pick;
    }
    const double step = (double)w->duration_ms / Vid_watch_cell_ms(w) / VID_WATCH_PARTS;
    for (int i = 0; i < VID_WATCH_PARTS; i++) {
        const int at = (int)((i + 0.5) * step);
        if (at < w->cells && w->cell[at]) out->seen[i >> 3] |= (uint8_t)(1u << (i & 7));
    }
}

/* Of the open film; made again only when something has changed. */
const VidWatchBand *Vid_watch_band_of(const VidWatch *w)
{
    static VidWatchBand band;
    static unsigned made;
    static bool valid;
    const unsigned rev = Vid_watch_revision();
    if (!valid || made != rev) {
        Vid_watch_make_band(&band, w);
        made = rev;
        valid = true;
    }
    band.at_ms = w->at_ms;
    band.done  = w->done != 0;
    return &band;
}

const VidWatchBand *Vid_watch_band(const char *directory, const char *name)
{
    static const VidWatchBand none;
    static VidWatchBand draw_band;
    const uint64_t key = p_key(directory, name);
    Slot *oldest = NULL;

    LightLock_Lock(&s_watch_lock);
    if (s_open && key == s_film_key) {
        draw_band = *Vid_watch_band_of(&s_film);
        LightLock_Unlock(&s_watch_lock);
        return &draw_band;
    }
    s_clock++;
    for (int i = 0; i < SLOTS; i++) {
        Slot *s = &s_slot[i];
        const int state = s->state;
        if (state != SLOT_FREE && s->key == key) {
            s->used = s_clock;
            if (state == SLOT_READY || s->band.known) {
                draw_band = s->band;
                LightLock_Unlock(&s_watch_lock);
                return &draw_band;
            }
            LightLock_Unlock(&s_watch_lock);
            return &none;
        }
        if (state == SLOT_WANTED || state == SLOT_LOADING) continue; /* the other thread has it */
        if (!oldest || state == SLOT_FREE || (oldest->state != SLOT_FREE && s->used < oldest->used)) oldest = s;
    }
    if (oldest) {
        oldest->key  = key;
        oldest->used = s_clock;
        memset(&oldest->band, 0, sizeof(oldest->band));
        oldest->state = SLOT_WANTED;
    }
    LightLock_Unlock(&s_watch_lock);
    return &none;
}
