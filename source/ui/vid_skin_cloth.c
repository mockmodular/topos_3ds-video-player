#include "vid_player.h"
/* Cloth skin, drawing only. Input is in vid_skin.c, the row geometry in vid_skin_state.h. */
#include "vid_skin.h"

#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "system/draw/draw.h"
#include "vid_panel_draw.h"
#include "vid_panel_settings.h"
#include "vid_satin.h"
#include "vid_seek_engine.h"
#include "vid_skin_state.h"

#define INK     Vid_skin_rgba(13, 14, 19, 1.0f)
#define WARP    Vid_skin_rgba(74, 78, 94, 1.0f)      /* a bare thread */
#define PAPER   Vid_skin_rgba(236, 239, 246, 1.0f)
#define WHITE   0xFFFFFFFFu
#define Z       0.5f
#define W       320.0f
#define H       240.0f

#define FLIP_MS 420.0f   /* to the back of the cloth */
#define FOLD_MS 480.0f   /* film <-> shelf */
#define PAGE_MS 280.0f   /* another folder or page of the settings */

/* One texture: a texel is a screen pixel wide and stretched over the height of its row. */
#define TEX_W        512
#define TEX_H        64
#define T_CLOTH      0     /* the film, 14 rows */
#define T_STITCH     16    /* subtitle lines of the film, white */
#define T_SHELF      32    /* files, by index */
#define T_BARE       63    /* not watched */
#define SHELF_ROWS   16    /* more than are visible at once */
#define NO_COLOUR    0xFFFFu /* Vid_watch never makes it */

static C3D_Tex s_tex, s_satin;
static bool    s_ready, s_satin_ready;
static u16     s_film_cell[VID_WATCH_CELLS], s_shelf_cell[SHELF_ROWS][VID_WATCH_COLS]; /* what the texture shows */

static u32 p_ink(float alpha)   { return Vid_skin_fade(INK, alpha); }
static u32 p_white(float alpha) { return Vid_skin_fade(PAPER, alpha); }

static void p_box(float x, float y, float w, float h, u32 color) { Vid_ui_rect(x, y, w, h, color); }

/* From left to right. */
static void p_fade_box(float x, float y, float w, float h, u32 left, u32 right)
{
    if (w > 0.0f && h > 0.0f) C2D_DrawRectangle(x, y, Z, w, h, left, right, left, right);
}

/* ── Texture ── */

static inline u32 *p_texel(int x, int y)
{
    static const u8 spread[8] = { 0, 1, 4, 5, 16, 17, 20, 21 };
    return (u32 *)s_tex.data + ((y >> 3) * (TEX_W >> 3) + (x >> 3)) * 64 + spread[x & 7] + spread[y & 7] * 2;
}

static void p_put(int x, int y, u32 color) { *p_texel(x, y) = __builtin_bswap32(color); } /* GPU_RGBA8 */

/* A cell is four threads wide. Not watched (c = 0): one bare thread of the warp.
 * Watched: woven, lit from the left. */
static void p_put_cell(int x, int y, u16 c, int k)
{
    if (!c) {
        const u32 thread = Vid_skin_mix(INK, WARP, 0.42f + 0.58f * (float)((unsigned)k * 7919u % 13u) / 12.0f);
        p_put(x, y, INK);
        p_put(x + 1, y, thread);
        p_put(x + 2, y, INK);
        p_put(x + 3, y, INK);
        return;
    }
    static const float shade[4] = { 0.06f, 0.0f, 0.13f, 0.46f };
    const u32 color = Vid_skin_from565(c);
    for (int i = 0; i < 4; i++) p_put(x + i, y, Vid_skin_mix(color, INK, shade[i]));
}

static bool p_init(void)
{
    if (!s_satin_ready && C3D_TexInit(&s_satin, VID_SATIN_TEX_W, VID_SATIN_TEX_H, GPU_A8)) {
        C3D_TexUpload(&s_satin, vid_satin_tex);
        C3D_TexSetFilter(&s_satin, GPU_NEAREST, GPU_NEAREST);
        C3D_TexSetWrap(&s_satin, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
        s_satin_ready = true;
    }
    if (s_ready) return true;
    if (!C3D_TexInit(&s_tex, TEX_W, TEX_H, GPU_RGBA8)) return false;
    C3D_TexSetFilter(&s_tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&s_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    memset(s_tex.data, 0, s_tex.size);
    memset(s_film_cell, 0xFF, sizeof(s_film_cell));
    memset(s_shelf_cell, 0xFF, sizeof(s_shelf_cell));
    for (int j = 0; j < VID_WATCH_COLS; j++) p_put_cell(j * 4, T_BARE, 0, j);
    s_ready = true;
    return true;
}

void Vid_cloth_exit(void)
{
    if (s_ready) C3D_TexDelete(&s_tex);
    if (s_satin_ready) C3D_TexDelete(&s_satin);
    s_ready = s_satin_ready = false;
}

/* Row `row` of the texture, w pixels of it, as a strip of height h. */
static void p_strip(int row, float y, float w, float h, float alpha)
{
    if (!s_ready || w < 1.0f || h <= 0.0f) return;
    const Tex3DS_SubTexture sub = {
        (u16)w, 1, 0.0f, 1.0f - ((float)row + 0.1f) / TEX_H, w / TEX_W, 1.0f - ((float)row + 0.9f) / TEX_H,
    };
    C2D_ImageTint tint;
    C2D_AlphaImageTint(&tint, alpha);
    C2D_DrawImageAt((C2D_Image){ &s_tex, &sub }, 0.0f, y, Z, &tint, 1.0f, h);
}

static void p_put_stitch(void *film, int64_t start, int64_t end)
{
    const VidWatch *w = film;
    if (start < 0 || start >= w->duration_ms) return;
    const int row = (int)(start / w->unit_ms);
    const double at = (double)(start - (int64_t)row * w->unit_ms);
    const int x0 = (int)(at * (double)W / w->unit_ms);
    int x1 = (int)((at + (double)(end - start)) * (double)W / w->unit_ms) - 1;
    /* One thread stays free between two lines. */
    if (x1 <= x0) x1 = x0 + 1;
    for (int x = x0; x < x1 && x < (int)W; x++) p_put(x, T_STITCH + row, WHITE);
}

/* Only the cells that have changed: while a film plays that is one now and then. */
static void p_update_film(const VidWatch *w)
{
    static unsigned revision, serial, duration;
    const unsigned rev = Vid_watch_revision(), sub = VidSub_serial();
    const bool fresh = s_film_cell[0] == NO_COLOUR;
    if (!s_ready) return;
    if (fresh || revision != rev) {
        revision = rev;
        for (int k = 0; k < w->cells; k++) {
            const u16 c = w->cell[k];
            if (s_film_cell[k] == c) continue;
            s_film_cell[k] = c;
            p_put_cell(k % VID_WATCH_COLS * 4, T_CLOTH + k / VID_WATCH_COLS, c, k);
        }
    }
    if (!fresh && serial == sub && duration == w->duration_ms) return;
    serial   = sub;
    duration = w->duration_ms;
    for (int y = 0; y < VID_WATCH_ROWS; y++)
        for (int x = 0; x < (int)W; x++) p_put(x, T_STITCH + y, 0);
    VidSub_each(p_put_stitch, (void *)(uintptr_t)w);
}

/* The colours of file i. Returns its row of the texture. */
static int p_shelf_cells(int i, const VidWatchBand *band)
{
    const int slot = i % SHELF_ROWS;
    if (s_ready)
        for (int j = 0; j < VID_WATCH_COLS; j++) {
            if (s_shelf_cell[slot][j] == band->band[j]) continue;
            s_shelf_cell[slot][j] = band->band[j];
            p_put_cell(j * 4, T_SHELF + slot, band->band[j], j);
        }
    return T_SHELF + slot;
}

/* ── Small parts ── */

static void p_needle(float x, float y, float h, float alpha)
{
    x = Vid_skin_clamp(floorf(x + 0.5f), 2.0f, W - 2.0f);
    p_box(x - 2.0f, y, 4.0f, h, p_ink(alpha));
    p_box(x - 1.0f, y, 2.0f, h, Vid_skin_fade(WHITE, alpha));
}

/* The scene shines on the ground below its strip. */
static void p_lit_box(float y, float h, u32 color)
{
    const u32 low = Vid_skin_mix(color, INK, 0.72f);
    if (h > 0.0f) C2D_DrawRectangle(0.0f, y, Z, W, h, color, color, low, low);
}

/* Numerals. color 0 = only measure. */
static float p_satin(const char *str, float x, float y, u32 color)
{
    static const char chars[] = VID_SATIN_CHARS;
    const float start = x;
    C2D_ImageTint tint;
    C2D_PlainImageTint(&tint, color, 1.0f);
    x = floorf(x + 0.5f);
    y = floorf(y + 0.5f);
    for (; *str; str++) {
        const char *at = strchr(chars, *str);
        if (!at) continue;
        const VidSatin *g = &vid_satin[at - chars];
        if (color && s_satin_ready) {
            const Tex3DS_SubTexture sub = {
                g->w, VID_SATIN_CAP,
                (float)g->x / VID_SATIN_TEX_W,          1.0f - (float)g->y / VID_SATIN_TEX_H,
                (float)(g->x + g->w) / VID_SATIN_TEX_W, 1.0f - (float)(g->y + VID_SATIN_CAP) / VID_SATIN_TEX_H,
            };
            C2D_DrawImageAt((C2D_Image){ &s_satin, &sub }, x + (float)g->off_x, y, Z, &tint, 1.0f, 1.0f);
        }
        x += g->advance;
    }
    return x - start;
}

static void p_left_text(double ms, char *out, size_t cap)
{
    const unsigned min = (unsigned)(ms / 60000.0 + 0.5);
    if (min < 1) snprintf(out, cap, "less than 1 min");
    else if (min < 60) snprintf(out, cap, "%u min", min);
    else snprintf(out, cap, min % 60 ? "%u h %u min" : "%u h", min / 60, min % 60);
}

/* Dark ground in the colour of the scene. It follows slowly. */
static u32 p_ground(const VidWatch *w, double ms)
{
    static float now[3] = { 30.0f, 32.0f, 40.0f };
    u32 to = Vid_skin_mix(WARP, INK, 0.72f);
    if (w && w->cells) {
        int k = (int)(ms / Vid_watch_cell_ms(w));
        if (k >= w->cells) k = w->cells - 1;
        for (int back = 0; back < 12 && k - back >= 0; back++)
            if (w->cell[k - back]) {
                to = Vid_skin_mix(Vid_skin_from565(w->cell[k - back]), INK, 0.64f);
                break;
            }
    }
    const float t = 1.0f - expf(-vid_skin.dt * 7.0f);
    for (int i = 0; i < 3; i++) {
        const float want = (float)(to >> (8 * i) & 255u);
        if (fabsf(want - now[i]) < 1.0f) now[i] = want;
        else {
            now[i] += (want - now[i]) * t;
            /* While a film plays the next picture is near enough. */
            if (Player_view()->state != PLAYER_STATE_PLAYING) Draw_set_refresh_needed(true);
        }
    }
    return Vid_skin_rgba((int)now[0], (int)now[1], (int)now[2], 1.0f);
}

/* ── Film ── */

/* Rows at round times carry their time, so that the cloth can be read like a ruler. */
static void p_row_marks(const VidWatch *w, const VidClothRow *row)
{
    static const struct { u16 unit, mark; } marks[] = {
        { 15, 60 }, { 30, 120 }, { 60, 300 }, { 120, 600 }, { 300, 900 }, { 600, 1800 }, { 900, 3600 },
        { 1200, 3600 }, { 1800, 7200 }, { 3600, 10800 },
    };
    const bool hours = w->duration_ms >= 3600000u;
    unsigned step = 0;
    for (unsigned i = 0; i < sizeof(marks) / sizeof(marks[0]); i++)
        if (marks[i].unit * 1000u == w->unit_ms) step = marks[i].mark;
    if (!step || vid_skin.light <= 0.0f) return;
    const u32 ground = p_ink(0.86f * vid_skin.light), text = p_white(0.86f * vid_skin.light);
    for (unsigned t = step; t * 1000u < w->duration_ms; t += step) {
        const VidClothRow *r = &row[t * 1000u / w->unit_ms];
        char buf[16];
        if (r->w >= 0.05f) continue;
        if (hours) snprintf(buf, sizeof(buf), "%u:%02u", t / 3600, t / 60 % 60);
        else snprintf(buf, sizeof(buf), "%u:%02u", t / 60, t % 60);
        p_box(0.0f, r->y, 33.0f, r->h - 1.0f, ground);
        Vid_ui_text(buf, 16.0f, r->y + (r->h - 1.0f) * 0.5f, 0.40f, text, VID_UI_CENTER);
    }
}

static void p_film_text(const VidWatch *w, const VidSeekEngineView *v, float y, float h, float alpha)
{
    char big[16], buf[64], title[FS_NAME_LEN], fit[FS_NAME_LEN];
    const bool   right = vid_skin.numbers_right;
    const float  cy = y + h * 0.5f;
    const u32    white = p_white(alpha), soft = p_white(alpha * 0.78f);

    Vid_ui_clock(v->display_pos_ms, w && w->duration_ms >= 3600000u, '\0', big, sizeof(big));
    const float bw = p_satin(big, 0.0f, 0.0f, 0);
    p_satin(big, right ? W - 12.0f - bw : 13.0f, cy - 15.0f, white);

    const float x = right ? 14.0f : 28.0f + bw, room = W - 40.0f - bw;
    if (v->is_drag_active && w) { /* what is said there */
        static char text[SUB_TEXT_CAP];
        static int64_t shown = -1;
        static bool known;
        const int64_t at = (int64_t)v->display_pos_ms;
        if (at != shown) {
            shown = at;
            known = Player_view()->settings.subtitles.enabled && VidSub_snapshot(at, text);
        }
        if (!known) {
            const double by = v->display_pos_ms - vid_skin.origin_ms;
            Vid_ui_clock(fabs(by) + 500.0, false, by < 0.0 ? '-' : '+', buf, sizeof(buf));
            Vid_ui_text(buf, x, cy - 8.0f, 0.52f, white, VID_UI_LEFT);
            Vid_ui_text("from there", x, cy + 9.0f, 0.45f, soft, VID_UI_LEFT);
            return;
        }
        char line[3][96];
        int n = 0;
        for (const char *p = text; *p && n < 3; n++) {
            size_t len = Vid_ui_line(p, 0.52f, room), copy = len < sizeof(line[0]) ? len : sizeof(line[0]) - 1;
            memcpy(line[n], p, copy);
            line[n][copy] = '\0';
            p += len;
            while (*p == ' ' || *p == '\n') p++;
            if (!len) break;
        }
        for (int i = 0; i < n; i++)
            Vid_ui_text(line[i], x, cy + ((float)i - (float)(n - 1) * 0.5f) * 17.0f, 0.52f, white, VID_UI_LEFT);
        return;
    }

    const char *first = Vid_ui_status(buf, sizeof(buf));
    char second[64];
    if (Vid_ui_volume_shown()) {
        snprintf(buf, sizeof(buf), "volume %u", (unsigned)Player_view()->settings.volume);
        first = buf;
    } else if (Vid_ui_subtitle_shown())
        first = Player_view()->settings.subtitles.enabled ? "subtitles on" : "subtitles off";
    else if (vid_skin.undo_ms >= 0.0)
        first = "b: go back to";
    else if (!first[0]) {
        Vid_ui_title(Player_view()->name, title, sizeof(title));
        first = title;
    }
    if (vid_skin.undo_ms >= 0.0)
        Vid_ui_clock(vid_skin.undo_ms, w && w->duration_ms >= 3600000u, '\0', second, sizeof(second));
    else if (v->duration_ms > 0.0) {
        p_left_text(v->duration_ms - v->display_pos_ms, second, sizeof(second) - 8);
        strcat(second, " left");
    } else
        second[0] = '\0';
    Vid_ui_text(Vid_ui_fit(first, 0.54f, room, fit, sizeof(fit)), x, cy - 8.0f, 0.54f, white, VID_UI_LEFT);
    Vid_ui_text(second, x, cy + 10.0f, 0.47f, soft, VID_UI_LEFT);
}

static void p_draw_film(const VidWatch *w, bool leaving)
{
    VidSeekEngineView v = VidSeekEngine_get_view();
    VidClothRow row[VID_WATCH_ROWS];
    float strip[VID_WATCH_ROWS];
    const int   n = w ? w->rows : 1;
    const float closed = Vid_cloth_film_h(n), light = vid_skin.light;
    const float o = Vid_skin_clamp(vid_skin.film_o, 0.0f, (float)(n - 1));
    if (leaving && w) {
        v.display_pos_ms = w->at_ms;
        v.duration_ms = w->duration_ms;
    }
    const double now = v.display_pos_ms;
    const u32 ground = p_ground(w, now);

    p_box(0.0f, 0.0f, W, H, INK);
    if (w) p_update_film(w);
    for (int i = 0; i < n; i++) {
        row[i] = Vid_cloth_row(n, n, closed, o, i);
        strip[i] = fminf(row[i].h, closed + (28.0f - closed) * row[i].w);
        const int cells = !w ? VID_WATCH_COLS : i == n - 1 ? w->cells - i * VID_WATCH_COLS : VID_WATCH_COLS;
        p_strip(w ? T_CLOTH + i : T_BARE, row[i].y, (float)cells * 4.0f, strip[i] - 1.0f, 1.0f);
        if (w && row[i].w > 0.5f) /* where something is said */
            p_strip(T_STITCH + i, row[i].y + strip[i] - 6.0f, W, 2.0f, (row[i].w * 2.0f - 1.0f) * 0.8f);
    }
    if (w) {
        p_row_marks(w, row);
        for (int i = 0; i < w->knots; i++) {
            const int at = (int)(w->knot[i] / w->unit_ms);
            if (at >= n) continue;
            const float x = (float)(w->knot[i] - (u32)at * w->unit_ms) * W / (float)w->unit_ms, y = row[at].y + strip[at] * 0.5f;
            C2D_DrawCircleSolid(x, y, Z, 5.0f, INK);
            C2D_DrawCircleSolid(x, y, Z, 3.4f, WHITE);
        }
    }
    if (light < 1.0f) p_box(0.0f, 0.0f, W, H, p_ink(0.76f * (1.0f - light)));
    for (int i = 0; i < n; i++)
        if (row[i].w > 0.0f) p_lit_box(row[i].y + strip[i] - 1.0f, row[i].h - strip[i], Vid_skin_mix(INK, ground, 0.45f + 0.55f * light));

    if (w) {
        if (vid_skin.undo_ms >= 0.0 && !leaving) { /* an empty needle: where you were */
            const int at = (int)(vid_skin.undo_ms / w->unit_ms);
            if (at < n) {
                const float x = floorf((float)(vid_skin.undo_ms / w->unit_ms - at) * W), y = row[at].y, h = strip[at] - 1.0f;
                p_box(x - 3.0f, y, 6.0f, 1.0f, WHITE);
                p_box(x - 3.0f, y + h - 1.0f, 6.0f, 1.0f, WHITE);
                p_box(x - 3.0f, y, 1.0f, h, WHITE);
                p_box(x + 2.0f, y, 1.0f, h, WHITE);
            }
        }
        int at = (int)(now / w->unit_ms);
        at = at < 0 ? 0 : at >= n ? n - 1 : at;
        p_needle((float)(now / w->unit_ms - at) * W, row[at].y, strip[at] + 5.0f * row[at].w, 0.65f + 0.35f * light);
    }
    const int open = (int)(o + 0.5f);
    const float a = (row[open].w - 0.5f) * 2.0f;
    if (a > 0.0f)
        p_film_text(w, &v, row[open].y + strip[open], row[open].h - strip[open], a * (0.55f + 0.45f * light));
}

/* ── Shelf ── */

/* Width of the strip of cloth in an open row of height h; its text is below. */
static float p_shelf_strip(float h) { return Vid_skin_clamp(h * 0.36f, 0.0f, 64.0f); }

static void p_draw_shelf(void)
{
    const FsListing *list = Vid_ui_list();
    const int   n = list->count;
    const float o = vid_skin.shelf_o;
    p_box(0.0f, 0.0f, W, H, INK);
    if (n <= 0) {
        p_strip(T_BARE, 0.0f, W, 84.0f, 1.0f);
        Vid_ui_text("no videos here", 14.0f, 108.0f, 0.68f, PAPER, VID_UI_LEFT);
        if (Vid_ui_list_can_go_up()) Vid_ui_text("b: back", 14.0f, 131.0f, 0.48f, p_white(0.7f), VID_UI_LEFT);
        return;
    }
    const int playing = Vid_ui_list_playing();
    for (int i = (int)o - VID_CLOTH_SHELF_N; i <= (int)o + VID_CLOTH_SHELF_N + 1; i++) {
        if (i < 0 || i >= n) continue;
        const VidClothRow r = Vid_cloth_row(n, VID_CLOTH_SHELF_N, VID_CLOTH_SHELF_H, o, i);
        if (r.y >= H || r.y + r.h <= 0.0f) continue;
        const FsEntry *e = &list->entries[i];
        const bool  folder = e->type == FS_DIR;
        const float h = r.h - 1.0f, strip = h + (p_shelf_strip(r.h) - h) * r.w, lit = r.w > 0.5f ? r.w * 2.0f - 1.0f : 0.0f;
        const VidWatchBand *band = Vid_skin_list_band(i);
        char name[FS_NAME_LEN], fit[FS_NAME_LEN], sub[96] = "", t1[24], t2[32];
        u32 glow = Vid_skin_mix(INK, WARP, 0.30f);

        if (folder) { /* edges of folded cloths */
            for (int k = 0; k < 4; k++)
                p_fade_box(0.0f, floorf(r.y + strip * ((float)k + 0.5f) / 4.0f), W, 1.0f, Vid_skin_fade(WARP, 0.35f + 0.4f * r.w), Vid_skin_fade(WARP, 0.9f));
        } else {
            p_strip(p_shelf_cells(i, band), r.y, W, strip, 1.0f);
            if (band->known && r.w > 0.0f) {
                const int at = (int)((float)band->at_ms * (VID_WATCH_COLS - 1) / (float)(band->duration_ms ? band->duration_ms : 1u));
                for (int back = 0; back < 8 && at - back >= 0 && at < VID_WATCH_COLS; back++)
                    if (band->band[at - back]) { glow = Vid_skin_mix(Vid_skin_from565(band->band[at - back]), INK, 0.64f); break; }
            }
        }
        Vid_ui_title(e->name, name, sizeof(name));
        const char *title = folder ? e->name : name;
        const float scale = 0.52f + 0.16f * r.w;
        title = Vid_ui_fit(title, scale, 294.0f, fit, sizeof(fit));
        if (r.w < 1.0f) { /* closed: the name lies on the cloth */
            const float tw = Vid_ui_text_width(title, scale) + 22.0f, dark = 0.88f * (1.0f - r.w);
            p_box(0.0f, r.y, tw, strip, p_ink(dark));
            p_fade_box(tw, r.y, 52.0f, strip, p_ink(dark), p_ink(0.0f));
        }
        if (r.w > 0.0f) p_lit_box(r.y + strip, h - strip, Vid_skin_mix(INK, glow, r.w));
        const float below = r.y + strip + 19.0f, ty = r.y + h * 0.5f + (below - r.y - h * 0.5f) * r.w;
        Vid_ui_text(title, 14.0f, ty, scale, p_white(0.80f + 0.20f * r.w), VID_UI_LEFT);
        if (lit <= 0.0f) continue;

        if (folder) snprintf(sub, sizeof(sub), "folder");
        else if (Vid_ui_is_subtitle(e->name)) snprintf(sub, sizeof(sub), "subtitles");
        else if (!band->known) snprintf(sub, sizeof(sub), "not watched yet");
        else {
            p_left_text(band->duration_ms - band->at_ms, t2, sizeof(t2));
            if (band->at_ms) {
                p_needle((float)band->at_ms * W / (float)band->duration_ms, r.y, strip + 5.0f, lit);
                Vid_ui_clock(band->at_ms, band->duration_ms >= 3600000u, '\0', t1, sizeof(t1));
                snprintf(sub, sizeof(sub), "%s%s, %s left", i == playing ? "playing, " : "at ", t1, t2);
            } else snprintf(sub, sizeof(sub), "%s, %s", band->done ? "watched" : "from the start", t2);
        }
        Vid_ui_text(sub, 14.0f, ty + 20.0f, 0.48f, p_white(0.72f * lit), VID_UI_LEFT);
    }
}

/* ── Back of the cloth: settings ── */

static void p_draw_back(void)
{
    const u32 ground = p_ground(Vid_watch_current(), VidSeekEngine_get_view().display_pos_ms);
    const u32 line = Vid_skin_mix(INK, WARP, 0.34f);
    VpSettingsView view;
    vid_panel_settings_fill_view(&view);
    const int n = view.row_count + 1;
    const float o = Vid_skin_clamp(vid_skin.set_o, 0.0f, (float)(n - 1));

    p_box(0.0f, 0.0f, W, H, INK);
    for (int i = 0; i < n; i++) {
        const VidClothRow r = Vid_cloth_row(n, n, VID_CLOTH_SET_H, o, i);
        const VpSettingRowDesc *d = i < view.row_count ? vid_panel_settings_row(i) : NULL;
        const bool  last = i == view.row_count;
        const float h = r.h - 1.0f;
        char value[64] = "", fit[64];
        if (!d && !last) continue;
        const char *label = d ? d->label : view.subpage == VP_SUBPAGE_ROOT ? "about" : "back";
        const char *hint = d ? vid_panel_settings_hint(d->id) : view.subpage == VP_SUBPAGE_ROOT ? "who made this" : "to all settings";
        if (d) (void)vid_panel_settings_value_text(i, value, sizeof(value));

        if (r.w < 0.5f) {
            const float a = 1.0f - r.w * 2.0f;
            p_box(0.0f, r.y + h, W, 1.0f, line); /* the weft */
            Vid_ui_text(label, 14.0f, r.y + 8.0f, 0.48f, p_white(0.84f * a), VID_UI_LEFT);
            const bool page = d && d->kind == VP_SETTING_ROW_SUBMENU;
            if (page) Vid_ui_text(">", W - 14.0f, r.y + 8.0f, 0.48f, p_white(0.58f * a), VID_UI_RIGHT);
            Vid_ui_text(Vid_ui_fit(value, 0.48f, 160.0f, fit, sizeof(fit)), W - (page ? 30.0f : 14.0f), r.y + 8.0f, 0.48f,
                        p_white((page ? 0.46f : 0.58f) * a), VID_UI_RIGHT);
            continue;
        }
        const float a = r.w * 2.0f - 1.0f, y = floorf(r.y + 34.0f), bh = floorf(r.y + h - 31.0f) - y;
        p_lit_box(r.y, h, ground);
        Vid_ui_text(label, 14.0f, r.y + 18.0f, 0.62f, p_white(a), VID_UI_LEFT);
        Vid_ui_text(Vid_ui_fit(hint, 0.47f, 296.0f, fit, sizeof(fit)), 14.0f, r.y + r.h - 15.0f, 0.47f, p_white(0.72f * a), VID_UI_LEFT);
        if (bh < 6.0f) continue;
        if (!d || d->kind == VP_SETTING_ROW_SUBMENU) {
            p_box(0.0f, y, W, bh, p_white(a));
            Vid_ui_text(d ? "open" : view.subpage == VP_SUBPAGE_ROOT ? "show" : "go back", W * 0.5f, y + bh * 0.5f, 0.60f, p_ink(a), VID_UI_CENTER);
        } else if (d->kind == VP_SETTING_ROW_SLIDER) { /* threads */
            const float part = (float)(view.values[i] - d->slider_min) / (float)(d->slider_max - d->slider_min);
            const int on = (int)(part * 80.0f + 0.5f);
            for (int j = 0; j < 80; j++)
                p_box((float)j * 4.0f + 1.0f, y, j < on ? 2.0f : 1.0f, bh, p_white(j < on ? a : 0.26f * a));
            Vid_ui_text(value, W - 14.0f, r.y + 18.0f, 0.62f, p_white(a), VID_UI_RIGHT);
        } else {
            const float ow = W / (float)d->num_opts;
            for (int k = 0; k < d->num_opts; k++) {
                const bool on = k == view.values[i];
                const float x0 = floorf((float)k * ow), x1 = floorf((float)(k + 1) * ow) - (k < d->num_opts - 1 ? 1.0f : 0.0f);
                p_box(x0, y, x1 - x0, bh, p_white(on ? a : 0.10f * a));
                Vid_ui_text(d->opt_labels[k], (x0 + x1) * 0.5f, y + bh * 0.5f, 0.58f, on ? p_ink(a) : p_white(0.9f * a), VID_UI_CENTER);
            }
            if (d->kind == VP_SETTING_ROW_STEPPER)
                Vid_ui_text(Vid_ui_fit(value, 0.54f, 180.0f, fit, sizeof(fit)), W - 14.0f, r.y + 18.0f, 0.54f, p_white(a), VID_UI_RIGHT);
        }
    }
}

/* A cloth of all hues. Its maker's name is where the warp is left bare. */
static void p_draw_about(void)
{
    p_box(0.0f, 0.0f, W, H, INK);
    p_strip(T_BARE, 0.0f, W, H, 0.55f);
    for (int j = 0; j < VID_WATCH_COLS; j++) {
        const u32 color = Vid_skin_hue((float)j / VID_WATCH_COLS, 0.66f, 0.13f, 1.0f);
        p_box((float)j * 4.0f, 0.0f, 3.0f, 62.0f, color);
        p_box((float)j * 4.0f, 178.0f, 3.0f, 62.0f, color);
    }
    p_box(0.0f, 62.0f, W, 116.0f, p_ink(0.8f));
    Vid_ui_text("software created by", W * 0.5f, 101.0f, 0.52f, p_white(0.72f), VID_UI_CENTER);
    Vid_ui_text("William Lawvere", W * 0.5f, 131.0f, 0.95f, WHITE, VID_UI_CENTER);
}

/* ── Screens and the way between them ── */

static void p_draw_panel(Vid_panel panel, bool leaving)
{
    if (panel == VID_PANEL_FILES) p_draw_shelf();
    else if (panel == VID_PANEL_SETTING) {
        if (vid_skin.about && !leaving) p_draw_about();
        else p_draw_back();
    } else {
        const VidWatch *w = Vid_watch_current();
        const bool closed = !w && leaving;
        p_draw_film(closed ? Vid_watch_last() : w, closed);
    }
}

void Vid_cloth_draw_bottom(void)
{
    const VidSkinState *s = &vid_skin;
    const bool flip = !s->reread && (s->before == VID_PANEL_SETTING || s->shown == VID_PANEL_SETTING);
    const float ms = s->reread ? PAGE_MS : flip ? FLIP_MS : FOLD_MS;
    const float v = s->changed ? (float)(osGetTime() - s->changed) / ms : 1.0f;

    Draw_screen_ready(DRAW_SCREEN_BOTTOM, INK);
    (void)p_init();
    if (!(v < 1.0f) || (s->before == s->shown && !s->reread)) {
        p_draw_panel(s->shown, false);
        return;
    }
    Draw_set_refresh_needed(true);
    const float e = Vid_skin_ease(Vid_skin_clamp(v, 0.0f, 1.0f));
    if (flip) {
        const float c = fmaxf(0.01f, fabsf(cosf(e * 3.14159265f)));
        C2D_ViewTranslate(W * 0.5f, 0.0f);
        C2D_ViewScale(c, 1.0f);
        C2D_ViewTranslate(-W * 0.5f, 0.0f);
        p_draw_panel(e < 0.5f ? s->before : s->shown, e < 0.5f);
        p_box(0.0f, 0.0f, W, H, p_ink((1.0f - c) * 0.6f));
        C2D_ViewReset();
        return;
    }
    /* The film is folded into its place on the shelf, or taken out of it. */
    const bool opening = s->reread || s->shown != VID_PANEL_FILES;
    const float q = opening ? e : 1.0f - e;
    float y = 120.0f, h = 1.0f;
    if (!s->reread) {
        const int n = Vid_ui_list()->count;
        p_draw_panel(VID_PANEL_FILES, false);
        if (n > 0) {
            const VidClothRow r = Vid_cloth_row(n, VID_CLOTH_SHELF_N, VID_CLOTH_SHELF_H, s->shelf_o, (int)(s->shelf_o + 0.5f));
            y = r.y;
            h = r.h;
        }
    }
    y *= 1.0f - q;
    h += (H - h) * q;
    C2D_ViewTranslate(0.0f, y);
    C2D_ViewScale(1.0f, h / H);
    p_draw_panel(s->reread ? s->shown : VID_PANEL_PLAYER, !opening);
    C2D_ViewReset();
}

/* A curtain in the colours of the film, dark where nothing is known yet. The depth follows the folds. */
#define CURTAIN 72
void Vid_cloth_draw_top(bool right_eye)
{
    const float e = Vid_skin_ease(vid_skin.cover), width = 200.0f * (1.0f - e), folds = 6.0f + e * 5.0f;
    const VidWatchBand *band = Vid_skin_top_band();
    const u32 bare = Vid_skin_rgba(92, 97, 118, 1.0f);
    float x[CURTAIN + 1], near[CURTAIN + 1], low[CURTAIN + 1], d[CURTAIN + 1];
    if (width < 1.0f) return;
    for (int i = 0; i <= CURTAIN; i++) {
        const float u = (float)i / CURTAIN, ph = u * folds * 6.2831853f + sinf(u * 9.0f) * 1.3f;
        const float z = sinf(ph), t = 0.5f + 0.5f * z;
        x[i]    = u * width;
        near[i] = Vid_ui_depth(right_eye, z * 2.6f) * (1.0f - e);
        low[i]  = 235.0f + z * 3.4f;
        d[i]    = (0.10f + 0.90f * t * t) * (1.0f - 0.34f * fmaxf(0.0f, cosf(ph)));
    }
    x[0] -= 6.0f;
    x[CURTAIN] += 1.0f;
    for (int side = 0; side < 2; side++) {
        u32 last = 0;
        for (int i = 0; i <= CURTAIN; i++) {
            const int at = i * (VID_WATCH_COLS / 2 - 1) / CURTAIN;
            const u16 c = band->band[side ? VID_WATCH_COLS - 1 - at : at];
            const u32 color = Vid_skin_mix(INK, c ? Vid_skin_from565(c) : bare, d[i]);
            if (i) {
                const float h = (low[i] + low[i - 1]) * 0.5f;
                const float x0 = x[i - 1], x1 = x[i], n0 = near[i - 1], n1 = near[i];
                if (side) p_fade_box(400.0f - x1 + n1, 0.0f, x1 - x0 + n0 - n1, h, color, last);
                else p_fade_box(x0 + n0, 0.0f, x1 - x0 + n1 - n0, h, last, color);
            }
            last = color;
        }
    }
    const u32 none = p_ink(0.0f), top = p_ink(0.62f * (1.0f - e)), foot = p_ink(0.70f * (1.0f - e));
    C2D_DrawRectangle(0.0f, 0.0f, Z, 400.0f, 54.0f, top, top, none, none);
    C2D_DrawRectangle(0.0f, 130.0f, Z, 400.0f, 110.0f, none, none, foot, foot);
}
