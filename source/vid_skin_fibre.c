#include "vid_player.h"
/*
 * Fibre skin, drawing only. Input is in vid_skin.c.
 *
 * A Hopf torus, stereographically projected, seen from above on its axis: 12 Villarceau circles.
 * Only the near half of every circle is visible, from the hole to the rim: that is one twelfth of
 * the film and has its own hue, dark until it has been watched. The ring of a selected file is the
 * same dial, seen from further away.
 *
 * The bottom screen's line art is drawn at twice the size into a texture and scaled down, which is
 * the anti-aliasing the GPU can not do by itself. It is expensive, so it is done only when that part
 * of the picture has changed; what moves all the time is drawn on top with soft edges.
 */
#include "vid_skin.h"

#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "system/draw/draw.h"
#include "system/sem.h"
#include "vid_numerals.h"
#include "vid_panel_draw.h"
#include "vid_panel_settings.h"
#include "vid_seek_engine.h"
#include "vid_skin_state.h"

#define WHITE 0xFFFFFFFFu
#define BLACK 0xFF000000u
#define Z     0.5f
#define PI    3.14159265f
#define TAU   6.28318531f
#define CX    VID_FIBRE_CX
#define CY    VID_FIBRE_CY

#define ETA      0.36f
#define FADE_MS  320.0f
#define ZOOM_MS  460.0f             /* film <-> its ring in the list */
#define FILE_R0  8.0f               /* ring of a file */
#define FILE_R1  34.0f              /* of the selected one */
#define FIBRES   12
#define RING     103.0f             /* radius of the torus when its ring is VID_FIBRE_OUTER */
#define ARCS     120                /* steps of the ring of the whole film */
#define HALF     48                 /* steps of the near half of a circle */
#define SEGS     (HALF / 2)         /* parts of a fibre, as in VidWatchBand.seen */
#define TOP_SEGS 36                 /* whole circle, top screen */
#define TARGET   512
#define WINDOW   256.0f             /* screen pixels covered by the target */

static float s_out, s_hole, s_depth;                    /* size of the torus before it is scaled to radius 1 */
static float s_cos[FIBRES][SEGS], s_sin[FIBRES][SEGS];  /* hue */
static struct { float x, y, z; } s_near[FIBRES][HALF + 1], s_ring[FIBRES][TOP_SEGS];
static u16   s_order[FIBRES * SEGS];                    /* far to near */
static bool  s_ready;

static C3D_Tex           s_tex;
static C3D_RenderTarget *s_target;
static bool              s_no_target;                   /* no memory: draw directly, without smoothing */
static enum { HOLDS_NOTHING, HOLDS_DIAL, HOLDS_FILES, HOLDS_SETTINGS, HOLDS_ABOUT } s_holds;

/* Drawing goes through this: target pixels per screen pixel and the corner of the window. */
static float s_k = 1.0f, s_ox, s_oy;

static u32 p_white(float alpha) { return Vid_skin_fade(WHITE, alpha); }

/* ── Geometry ── */

static void p_point(int fibre, float turn, float out[3])
{
    const float so = -PI * 0.5f + TAU * ((float)fibre + 0.5f) / FIBRES, ph = PI * 0.5f - so, s = so + turn * TAU;
    const float q = (1.0f - sinf(ETA) * sinf(ph + s)) * s_out;
    out[0] = cosf(ETA) * cosf(s) / q;
    out[1] = cosf(ETA) * sinf(s) / q;
    out[2] = sinf(ETA) * cosf(ph + s) / q;
}

static void p_init(void)
{
    float depth[FIBRES * SEGS];
    if (s_ready) return;
    s_out   = 1.0f / cosf(ETA) + tanf(ETA);
    s_hole  = (1.0f / cosf(ETA) - tanf(ETA)) / s_out;
    s_depth = sinf(ETA) / s_out * 1.1f;
    for (int i = 0; i < FIBRES; i++) {
        float p[3];
        for (int j = 0; j <= HALF; j++) {
            p_point(i, 0.5f + (float)j / (2.0f * HALF), p);
            s_near[i][j].x = p[0]; s_near[i][j].y = p[1]; s_near[i][j].z = p[2];
        }
        for (int j = 0; j < TOP_SEGS; j++) {
            p_point(i, (float)j / TOP_SEGS, p);
            s_ring[i][j].x = p[0]; s_ring[i][j].y = p[1]; s_ring[i][j].z = p[2];
        }
        for (int k = 0; k < SEGS; k++) {
            const float h = (25.0f / 360.0f + ((float)i + (float)k / SEGS) / FIBRES) * TAU;
            s_cos[i][k] = cosf(h);
            s_sin[i][k] = sinf(h);
            depth[i * SEGS + k] = s_near[i][k * 2 + 1].z;
        }
    }
    for (int i = 0; i < FIBRES * SEGS; i++) {
        int at = i;
        for (; at > 0 && depth[s_order[at - 1]] > depth[i]; at--) s_order[at] = s_order[at - 1];
        s_order[at] = (u16)i;
    }
    s_ready = true;
}

/* ── Shapes ── */

static void p_quad(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy, u32 ab, u32 cd)
{
    C2D_DrawTriangle((ax - s_ox) * s_k, (ay - s_oy) * s_k, ab, (bx - s_ox) * s_k, (by - s_oy) * s_k, ab,
                     (cx - s_ox) * s_k, (cy - s_oy) * s_k, cd, Z);
    C2D_DrawTriangle((bx - s_ox) * s_k, (by - s_oy) * s_k, ab, (cx - s_ox) * s_k, (cy - s_oy) * s_k, cd,
                     (dx - s_ox) * s_k, (dy - s_oy) * s_k, cd, Z);
}

static void p_line(float ax, float ay, float bx, float by, float w, u32 color)
{
    C2D_DrawLine((ax - s_ox) * s_k, (ay - s_oy) * s_k, color, (bx - s_ox) * s_k, (by - s_oy) * s_k, color, w * s_k, Z);
}

static void p_dot(float x, float y, float r, u32 color)
{
    C2D_DrawCircleSolid((x - s_ox) * s_k, (y - s_oy) * s_k, Z, r * s_k, color);
}

typedef u32 (*ArcColor)(float turn, const void *arg);

static u32 p_flat(float turn, const void *arg) { (void)turn; return *(const u32 *)arg; }
static u32 p_rainbow(float turn, const void *arg) { return Vid_skin_hue(turn, *(const float *)arg, 0.165f, 1.0f); }
static u32 p_dusk(float turn, const void *arg) { return Vid_skin_hue(turn, *(const float *)arg, 0.055f, 1.0f); }

/* Part a..b (turns, clockwise from 12 o'clock) of a circle, w wide. */
static void p_arc(float x, float y, float r, float a, float b, float w, ArcColor color, const void *arg)
{
    const float step = r > 70.0f ? 1.0f / ARCS : r > 25.0f ? 1.0f / 72.0f : 1.0f / 36.0f;
    const float r0 = r - w * 0.5f, r1 = r + w * 0.5f;
    float s = sinf(a * TAU), c = cosf(a * TAU);
    while (a < b - 0.0001f) {
        const float next = fminf(a + step, b), s2 = sinf(next * TAU), c2 = cosf(next * TAU);
        const u32 at = color((a + next) * 0.5f, arg);
        p_quad(x + s * r0, y - c * r0, x + s * r1, y - c * r1, x + s2 * r0, y - c2 * r0, x + s2 * r1, y - c2 * r1, at, at);
        a = next; s = s2; c = c2;
    }
}

/* The same directly on the screen: half a pixel on both sides fades out. */
static void p_soft_arc(float x, float y, float r, float a, float b, float w, u32 color)
{
    if (b - a < 0.0001f) return;
    const u32   none = color & 0x00FFFFFFu;
    const int   n = (int)ceilf((b - a) * (r > 70.0f ? 120.0f : 60.0f));
    const float at[4] = { r - w * 0.5f - 0.5f, r - w * 0.5f + 0.5f, r + w * 0.5f - 0.5f, r + w * 0.5f + 0.5f };
    const float ds = sinf((b - a) / (float)n * TAU), dc = cosf((b - a) / (float)n * TAU);
    float s = sinf(a * TAU), c = cosf(a * TAU);
    for (int i = 0; i < n; i++) {
        const float s2 = s * dc + c * ds, c2 = c * dc - s * ds;
        for (int k = 0; k < 3; k++) {
            const u32 in = k == 0 ? none : color, out = k == 2 ? none : color;
            const float ax = x + s * at[k], ay = y - c * at[k], bx = x + s * at[k + 1], by = y - c * at[k + 1];
            const float cx = x + s2 * at[k], cy = y - c2 * at[k], dx = x + s2 * at[k + 1], dy = y - c2 * at[k + 1];
            C2D_DrawTriangle(ax, ay, in, bx, by, out, cx, cy, in, Z);
            C2D_DrawTriangle(bx, by, out, cx, cy, in, dx, dy, out, Z);
        }
        s = s2; c = c2;
    }
}

static void p_circle(float x, float y, float r, float w, u32 color) { p_arc(x, y, r, 0.0f, 1.0f, w, p_flat, &color); }

/* ── The film from above ── */

/* Centre and size of the ring around it; `every` = 1 is the full detail (a divisor of SEGS). cur < 0: none. */
static void p_dial(float cx, float cy, float size, int every, const VidWatchBand *band, int cur)
{
    const float R = RING * size;
    for (int n = 0; n < FIBRES * SEGS; n++) {
        const int   i = s_order[n] / SEGS, k = s_order[n] % SEGS;
        if (k % every) continue;
        const bool  on = Vid_watch_part_seen(band, s_order[n]), c = i == cur;
        const float w = (c ? 6.0f : 5.0f) * size;
        const float L = Vid_skin_clamp(0.5f + s_near[i][k * 2 + 1].z / s_depth * 0.5f, 0.0f, 1.0f);
        const float hc = s_cos[i][k], hs = s_sin[i][k];
        float x[2], y[2], nx[2], ny[2];
        u32 side, mid;
        if (on) {
            const float l = (c ? 0.46f : 0.40f) + 0.32f * L;
            side = Vid_skin_oklab(l, 0.155f * hc, 0.155f * hs, 1.0f);
            mid  = Vid_skin_oklab(fminf(l + 0.06f + 0.16f * L, 0.90f), 0.125f * hc, 0.125f * hs, 1.0f);
        } else {
            const float l = (0.15f + 0.13f * L) * (c ? 1.5f : 1.0f), chroma = c ? 0.07f : 0.045f;
            side = Vid_skin_oklab(l, chroma * hc, chroma * hs, 1.0f);
            mid  = Vid_skin_oklab(l + 0.04f + 0.12f * L, chroma * 1.15f * hc, chroma * 1.15f * hs, 1.0f);
        }
        for (int j = 0; j < 2; j++) {
            const int at = (k + j * every) * 2, a = at ? at - 1 : 0, b = at < HALF ? at + 1 : HALF;
            const float dx = s_near[i][b].x - s_near[i][a].x, dy = s_near[i][b].y - s_near[i][a].y, len = w / sqrtf(dx * dx + dy * dy);
            x[j] = cx + s_near[i][at].x * R;
            y[j] = cy + s_near[i][at].y * R;
            nx[j] = -dy * len;
            ny[j] = dx * len;
        }
        /* The black edge separates it from the fibres below. */
        p_quad(x[0] - nx[0] * 1.4f, y[0] - ny[0] * 1.4f, x[0] + nx[0] * 1.4f, y[0] + ny[0] * 1.4f,
               x[1] - nx[1] * 1.4f, y[1] - ny[1] * 1.4f, x[1] + nx[1] * 1.4f, y[1] + ny[1] * 1.4f, BLACK, BLACK);
        for (int s = -1; s <= 1; s += 2) {
            const float t = (float)s;
            const float ax = x[0] + nx[0] * t, ay = y[0] + ny[0] * t, bx = x[1] + nx[1] * t, by = y[1] + ny[1] * t;
            C2D_DrawTriangle((ax - s_ox) * s_k, (ay - s_oy) * s_k, side, (bx - s_ox) * s_k, (by - s_oy) * s_k, side,
                             (x[0] - s_ox) * s_k, (y[0] - s_oy) * s_k, mid, Z);
            C2D_DrawTriangle((bx - s_ox) * s_k, (by - s_oy) * s_k, side, (x[0] - s_ox) * s_k, (y[0] - s_oy) * s_k, mid,
                             (x[1] - s_ox) * s_k, (y[1] - s_oy) * s_k, mid, Z);
        }
    }
}

/* ── The supersampled window ── */

static bool p_target(void)
{
    if (s_target) return true;
    if (s_no_target) return false;
    s_no_target = true;
    if (!C3D_TexInitVRAM(&s_tex, TARGET, TARGET, GPU_RGBA8)) return false;
    s_target = C3D_RenderTargetCreateFromTex(&s_tex, GPU_TEXFACE_2D, 0, (C3D_DEPTHTYPE){ .__i = -1 });
    if (!s_target) {
        C3D_TexDelete(&s_tex);
        return false;
    }
    /* Half the size on whole pixels: every screen pixel is the mean of 2 x 2. */
    C3D_TexSetFilter(&s_tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&s_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    s_no_target = false;
    s_holds = HOLDS_NOTHING;
    return true;
}

void Vid_fibre_release_target(void)
{
    if (s_target) {
        C3D_RenderTargetDelete(s_target);
        C3D_TexDelete(&s_tex);
    }
    s_target    = NULL;
    s_no_target = false;
    s_holds = HOLDS_NOTHING;
}

void Vid_fibre_exit(void) { Vid_fibre_release_target(); }

/* Everything until p_window_end() goes into the target, with the window's corner at (x, y). */
static void p_window_begin(float x, float y)
{
    s_ox = x;
    s_oy = y;
    s_k  = 2.0f;
    s_holds = HOLDS_NOTHING;
    C2D_TargetClear(s_target, BLACK);
    C2D_SceneBegin(s_target);
}

static void p_window_end(void)
{
    s_ox = s_oy = 0.0f;
    s_k = 1.0f;
}

/* dark: 0..1 towards black */
static void p_window_show(float x, float y, float size, float dark)
{
    static const Tex3DS_SubTexture all = { TARGET, TARGET, 0.0f, 1.0f, 1.0f, 0.0f };
    C2D_ImageTint tint;
    C2D_PlainImageTint(&tint, BLACK, dark);
    C2D_DrawImageAt((C2D_Image){ &s_tex, &all }, x, y, Z, &tint, size * WINDOW / TARGET, size * WINDOW / TARGET);
}

/* ── Film ── */

typedef struct {
    const VidWatch *w;
    VidSeekEngineView v;
    float u;          /* position, 0..1 */
    int   cur;
    double origin;    /* < 0 = none */
    bool  volume;
} Film;

static Film p_film(bool leaving)
{
    Film f = { .w = Vid_watch_current(), .v = VidSeekEngine_get_view(), .origin = -1.0, .volume = Vid_ui_volume_shown() };
    if (!f.w && leaving) f.w = Vid_watch_last();
    if (leaving && f.w && !Vid_watch_current()) {
        f.v.display_pos_ms = f.w->at_ms;
        f.v.duration_ms = f.w->duration_ms;
    }
    if (f.v.duration_ms > 0.0) f.u = Vid_skin_clamp((float)(f.v.display_pos_ms / f.v.duration_ms), 0.0f, 1.0f);
    f.cur = f.w ? (int)fminf(f.u * FIBRES, FIBRES - 1.0f) : -1;
    if (f.v.is_drag_active) f.origin = vid_skin.origin_ms;
    else if (vid_skin.undo_ms >= 0.0) f.origin = vid_skin.undo_ms;
    return f;
}

/* What changes now and then: the torus and the whole steps of the outer ring. */
static void p_draw_rings(const Film *f, const VidWatchBand *band)
{
    const float l = 0.76f;
    p_dial(CX, CY, 1.0f, 1, band, f->cur);
    p_circle(CX, CY, VID_FIBRE_OUTER, 1.5f, Vid_skin_grey(0.32f, 1.0f));
    p_circle(CX, CY, VID_FIBRE_INNER, 1.0f, Vid_skin_grey(0.38f, 1.0f));
    if (f->u > 0.0f) p_arc(CX, CY, VID_FIBRE_OUTER, 0.0f, floorf(f->u * ARCS) / ARCS, 2.5f, p_rainbow, &l);
}

/* Returns whether the dial in the target is up to date; draws it there if not. Before the bottom screen. */
static bool p_prepare_dial(const Film *f)
{
    static const VidWatchBand none;
    static struct { int cur, step; bool film; uint8_t seen[sizeof(none.seen)]; } last;
    const VidWatchBand *band = f->w ? Vid_watch_band_of(f->w) : &none;
    const int step = (int)(f->u * ARCS);
    if (!p_target()) return false;
    if (s_holds == HOLDS_DIAL && last.cur == f->cur && last.step == step && last.film == (f->w != NULL)
        && !memcmp(last.seen, band->seen, sizeof(last.seen))) return true;
    p_window_begin(CX - WINDOW * 0.5f, CY - WINDOW * 0.5f);
    p_draw_rings(f, band);
    p_window_end();
    last.cur  = f->cur;
    last.step = step;
    last.film = f->w != NULL;
    memcpy(last.seen, band->seen, sizeof(last.seen));
    s_holds = HOLDS_DIAL;
    return true;
}

static float p_film_dark(void) { return 0.62f * (1.0f - vid_skin.light); }

/* The hands: cheap, drawn on the screen in every frame. */
static void p_film_hands(const Film *f, float alpha)
{
    const float shine = alpha * (1.0f - p_film_dark()), white = alpha * (0.7f + 0.3f * vid_skin.light);
    if (alpha <= 0.0f) return;
    if (f->w) p_soft_arc(CX, CY, VID_FIBRE_OUTER, floorf(f->u * ARCS) / ARCS, f->u, 2.5f, Vid_skin_hue(f->u, 0.76f, 0.165f, shine));
    if (f->origin >= 0.0 && f->v.duration_ms > 0.0) {
        const float a = (float)(f->origin / f->v.duration_ms) * TAU, s = sinf(a), c = cosf(a);
        p_line(CX + s * 106.0f, CY - c * 106.0f, CX + s * 118.0f, CY - c * 118.0f, 2.0f, p_white(white));
    }
    if (f->w) {
        const float x = CX + sinf(f->u * TAU) * VID_FIBRE_OUTER, y = CY - cosf(f->u * TAU) * VID_FIBRE_OUTER;
        p_dot(x, y, 6.5f, Vid_skin_fade(BLACK, alpha));
        p_dot(x, y, 4.5f, p_white(white));
    }
    const float ri = VID_FIBRE_INNER;
    if (f->volume) p_soft_arc(CX, CY, ri, 0.0f, (float)Player_view()->settings.volume / 100.0f, 2.5f, p_white(white));
    else if (f->w) {
        const double turn = Vid_skin_turn_ms();
        const float  b = (float)(fmod(f->v.display_pos_ms, turn) / turn);
        p_soft_arc(CX, CY, ri, 0.0f, b, 2.5f, Vid_skin_hue(f->u, 0.78f, 0.165f, shine));
        p_dot(CX + sinf(b * TAU) * ri, CY - cosf(b * TAU) * ri, 4.5f, Vid_skin_hue(f->u, 0.82f, 0.165f, shine));
    }
}

/* Lines of text beside the dial, flush right. Returns the number of lines. */
static int p_film_title(float y, u32 color)
{
    char title[FS_NAME_LEN], line[FS_NAME_LEN];
    const char *rest = title;
    int n = 0;
    Vid_ui_title(Player_view()->name, title, sizeof(title));
    for (; n < 4 && *rest; n++, y += 17.0f) {
        const float dy = fmaxf(0.0f, fabsf(CY - y) - 8.0f);
        const float room = 310.0f - 10.0f - CX - sqrtf(116.0f * 116.0f - fminf(dy * dy, 115.0f * 115.0f));
        size_t cut = Vid_ui_line(rest, 0.52f, room);
        if (n == 3) {
            Vid_ui_text(Vid_ui_fit(rest, 0.52f, room, line, sizeof(line)), 310.0f, y, 0.52f, color, VID_UI_RIGHT);
            return 4;
        }
        memcpy(line, rest, cut);
        line[cut] = '\0';
        Vid_ui_text(line, 310.0f, y, 0.52f, color, VID_UI_RIGHT);
        rest += cut;
        while (*rest == ' ') rest++;
    }
    return n;
}

static void p_film_text(const Film *f, float alpha)
{
    const VidSeekEngineView *v = &f->v;
    const bool  hours = v->duration_ms >= 3600e3;
    const float light = vid_skin.light * alpha, centre = alpha * (0.62f + 0.38f * vid_skin.light);
    const double pos = isfinite(v->display_pos_ms) && v->display_pos_ms > 0.0 ? v->display_pos_ms : 0.0;
    const unsigned sec = (unsigned)(pos / 1000.0);
    const u32 hue = Vid_skin_hue(f->u, 0.82f, 0.165f, centre);
    const bool paused = Player_view()->state == PLAYER_STATE_PAUSE && !v->is_drag_active;
    char buf[64], status[48];

    /* Centre */
    if (centre <= 0.0f) return;
    if (f->volume) {
        snprintf(buf, sizeof(buf), "%u", (unsigned)Player_view()->settings.volume);
        Vid_ui_num(buf, CX - Vid_ui_num(buf, 0, 0, 0.5f, 0) * 0.5f, CY - 18.0f, 0.5f, p_white(centre));
        Vid_ui_text("volume", CX, CY + 16.0f, 0.47f, p_white(0.75f * centre), VID_UI_CENTER);
    } else if (f->w || v->duration_ms > 0.0) {
        const float size = hours ? 0.5f : 0.66f, cap = (float)VID_NUMERAL_CAP * size;
        if (hours) snprintf(buf, sizeof(buf), "%u:%02u", sec / 3600, sec / 60 % 60);
        else snprintf(buf, sizeof(buf), "%u", sec / 60);
        Vid_ui_num(buf, CX - Vid_ui_num(buf, 0, 0, size, 0) * 0.5f, CY - (hours ? 5.0f : 8.0f) - cap * 0.5f, size, p_white(centre));
        snprintf(buf, sizeof(buf), "%02u", sec % 60);
        Vid_ui_text(buf, CX, CY + 22.0f, 0.72f, hue, VID_UI_CENTER);
        if (paused) {
            Vid_ui_rect(CX - 4.0f, CY - 34.0f, 3.0f, 8.0f, p_white(0.8f * centre));
            Vid_ui_rect(CX + 2.0f, CY - 34.0f, 3.0f, 8.0f, p_white(0.8f * centre));
        }
    }

    /* Beside the dial: what, and how long still */
    if (light <= 0.02f) return;
    const u32 white = p_white(light), soft = p_white(0.66f * light);
    p_film_title(15.0f, white);
    const char *state = Vid_ui_status(status, sizeof(status));
    if (Vid_ui_subtitle_shown()) state = Player_view()->settings.subtitles.enabled ? "subtitles on" : "subtitles off";
    else if (paused && f->w && !strcmp(state, "paused")) state = ""; /* it is in the centre */
    if (state[0]) Vid_ui_text(state, 310.0f, v->duration_ms > 0.0 ? 188.0f : 226.0f, 0.47f, white, VID_UI_RIGHT);
    if (!(v->duration_ms > 0.0)) return;

    char clock[32];
    Vid_ui_clock(v->duration_ms - pos, v->duration_ms - pos >= 3600e3, '\0', clock, sizeof(clock));
    snprintf(buf, sizeof(buf), "%s left", clock);
    Vid_ui_text(buf, 310.0f, 208.0f, 0.50f, white, VID_UI_RIGHT);
    const double by = pos - vid_skin.origin_ms;
    if (v->is_drag_active) {
        if (fabs(by) < 1000.0) return;
        Vid_ui_clock(fabs(by), false, by < 0.0 ? '-' : '+', buf, sizeof(buf));
        Vid_ui_text(buf, 310.0f, 226.0f, 0.50f, Vid_skin_fade(hue, light), VID_UI_RIGHT);
    } else if (vid_skin.undo_ms >= 0.0) {
        Vid_ui_clock(vid_skin.undo_ms, hours, '\0', clock, sizeof(clock));
        snprintf(buf, sizeof(buf), "b: go back to %s", clock);
        Vid_ui_text(buf, 310.0f, 226.0f, 0.47f, white, VID_UI_RIGHT);
    } else {
        const time_t end = (time_t)(osGetTime() / 1000 + (u64)((v->duration_ms - pos) / 1000.0)) - 2208988800LL;
        struct tm at;
        if (!gmtime_r(&end, &at)) return; /* the console's clock is local time already */
        snprintf(buf, sizeof(buf), "ends %d:%02d", at.tm_hour, at.tm_min);
        Vid_ui_text(buf, 310.0f, 226.0f, 0.47f, soft, VID_UI_RIGHT);
    }
}

/* ── Wheels: files and settings ── */

typedef struct { int i; float x, y, k, a, r; } Node; /* k: 1 = in the middle, a: opacity */

static int p_nodes(Node out[6], int n, float o, float r0, float r1)
{
    int count = 0;
    for (int i = (int)o - 2; i <= (int)o + 3 && count < 6; i++) {
        const float d = (float)i - o, far = fabsf(d);
        if (i < 0 || i >= n || far >= 2.6f) continue;
        Node *p = &out[count++];
        p->i = i;
        Vid_fibre_node(d, &p->x, &p->y);
        p->k = fmaxf(0.0f, 1.0f - far);
        p->a = Vid_skin_clamp(1.1f - far * 0.22f, 0.0f, 1.0f) * Vid_skin_clamp((2.6f - far) * 2.5f, 0.0f, 1.0f);
        p->r = r0 + (r1 - r0) * p->k;
    }
    return count;
}

static void p_rim(void)
{
    const u32 color = Vid_skin_grey(0.3f, 1.0f);
    p_arc(-68.0f, CY, 136.0f, 0.06f, 0.44f, 1.0f, p_flat, &color);
}

static void p_file_rings(const Node *node, int count, bool others_only)
{
    const FsListing *list = Vid_ui_list();
    const float bright = 0.76f;
    p_rim();
    for (int m = 0; m < count; m++) {
        const Node *p = &node[m];
        const float w = 2.0f + 0.8f * p->k, dusk = 0.40f;
        if (p->i >= list->count || (others_only && p->k > 0.5f)) continue;
        p_dot(p->x, p->y, p->r + 5.0f, BLACK);
        if (list->entries[p->i].type == FS_DIR) { /* a link of two circles */
            const u32 grey = Vid_skin_grey(0.6f, 1.0f);
            p_circle(p->x, p->y, p->r, w * 0.8f, grey);
            p_circle(p->x, p->y, p->r * 0.5f, w * 0.8f, grey);
            continue;
        }
        const VidWatchBand *band = Vid_skin_list_band(p->i);
        if (p->r > 14.0f) p_dial(p->x, p->y, p->r / VID_FIBRE_OUTER, 3, band, -1);
        p_arc(p->x, p->y, p->r, 0.0f, 1.0f, w, p_dusk, &dusk);
        if (!band->known || !band->duration_ms) continue;
        const float at = band->done && !band->at_ms ? 1.0f : (float)band->at_ms / (float)band->duration_ms;
        p_arc(p->x, p->y, p->r, 0.0f, at, w, p_rainbow, &bright);
        if (band->at_ms && p->k > 0.3f) p_dot(p->x + sinf(at * TAU) * p->r, p->y - cosf(at * TAU) * p->r, 1.5f + 2.0f * p->k, WHITE);
    }
}

static void p_set_rings(const Node *node, int count, const VpSettingsView *view)
{
    const u32 white = WHITE;
    p_rim();
    for (int m = 0; m < count; m++) {
        const Node *p = &node[m];
        const VpSettingRowDesc *d = vid_panel_settings_row(p->i);
        const float w = 2.5f + 2.5f * p->k;
        if (!d) continue;
        p_dot(p->x, p->y, p->r + 5.0f, BLACK);
        if (d->kind == VP_SETTING_ROW_SUBMENU || d->kind == VP_SETTING_ROW_STEPPER) {
            const u32 grey = Vid_skin_grey(0.6f, 1.0f);
            p_circle(p->x, p->y, p->r, w * 0.6f, grey);
            p_circle(p->x, p->y, p->r * 0.5f, w * 0.6f, grey);
        } else if (d->kind == VP_SETTING_ROW_SLIDER) {
            p_circle(p->x, p->y, p->r, w, Vid_skin_grey(0.36f, 1.0f));
            p_arc(p->x, p->y, p->r, 0.0f, (float)(view->values[p->i] - d->slider_min) / (float)(d->slider_max - d->slider_min),
                  w, p_flat, &white);
        } else {
            const float gap = 0.014f + 0.019f * (1.0f - p->k), part = 1.0f / (float)d->num_opts;
            for (int j = 0; j < d->num_opts; j++) {
                const u32 color = j == view->values[p->i] ? WHITE : Vid_skin_grey(0.36f, 1.0f);
                p_arc(p->x, p->y, p->r, (float)j * part + gap, (float)(j + 1) * part - gap, w, p_flat, &color);
            }
        }
    }
}

static void p_file_text(const Node *node, int count)
{
    const FsListing *list = Vid_ui_list();
    char name[FS_NAME_LEN], fit[FS_NAME_LEN], sub[80], t[24];
    if (Vid_ui_list_can_go_up()) {
        const char *slash = strrchr(Vid_ui_list_path(), '/');
        snprintf(name, sizeof(name), "< %s", slash ? slash + 1 : "");
        Vid_ui_text(Vid_ui_fit(name, 0.47f, 130.0f, fit, sizeof(fit)), 310.0f, 14.0f, 0.47f, p_white(0.72f), VID_UI_RIGHT);
    }
    if (list->count <= 0) Vid_ui_text("no videos here", 92.0f, CY, 0.58f, WHITE, VID_UI_LEFT);
    for (int m = 0; m < count; m++) {
        const Node *p = &node[m];
        if (p->i >= list->count) continue;
        const FsEntry *e = &list->entries[p->i];
        const float x = p->x + p->r + 14.0f;
        float scale = 0.54f + 0.12f * p->k;
        if (e->type == FS_DIR) snprintf(name, sizeof(name), "%s", e->name);
        else Vid_ui_title(e->name, name, sizeof(name));
        /* The selected name may take two lines; a little smaller is better if it needs only one then. */
        size_t cut = Vid_ui_line(name, scale, 310.0f - x);
        if (name[cut]) {
            const float small = 0.54f + 0.04f * p->k;
            const size_t fits = Vid_ui_line(name, small, 310.0f - x);
            if (!name[fits]) { scale = small; cut = fits; }
        }
        const bool two = name[cut] && p->k > 0.5f;
        float low = p->y + 14.0f;
        if (two) {
            const char *rest = name + cut;
            char line[FS_NAME_LEN];
            memcpy(line, name, cut);
            line[cut] = '\0';
            while (*rest == ' ') rest++;
            Vid_ui_text(line, x, p->y - 19.0f, scale, p_white(p->a), VID_UI_LEFT);
            Vid_ui_text(Vid_ui_fit(rest, scale, 310.0f - x, fit, sizeof(fit)), x, p->y + 1.0f, scale, p_white(p->a), VID_UI_LEFT);
            low = p->y + 22.0f;
        } else
            Vid_ui_text(Vid_ui_fit(name, scale, 310.0f - x, fit, sizeof(fit)), x, p->y - p->k * 10.0f, scale, p_white(p->a), VID_UI_LEFT);
        if (p->k < 0.1f) continue;
        const VidWatchBand *band = Vid_skin_list_band(p->i);
        if (e->type == FS_DIR) snprintf(sub, sizeof(sub), "folder");
        else if (Vid_ui_is_subtitle(e->name)) snprintf(sub, sizeof(sub), "subtitles");
        else if (!band->known) snprintf(sub, sizeof(sub), "not watched yet");
        else {
            const u32 left = band->duration_ms - band->at_ms;
            Vid_ui_clock(left, left >= 3600000u, '\0', t, sizeof(t));
            if (band->at_ms) {
                char at[24];
                Vid_ui_clock(band->at_ms, band->at_ms >= 3600000u, '\0', at, sizeof(at));
                snprintf(sub, sizeof(sub), "%s, %s left", at, t);
            } else snprintf(sub, sizeof(sub), "%s, %s", band->done ? "watched" : "from the start", t);
        }
        Vid_ui_text(sub, x, low, 0.48f, p_white(0.72f * p->k * p->k), VID_UI_LEFT);
    }
}

static void p_set_text(const Node *node, int count, const VpSettingsView *view)
{
    char fit[64], value[64];
    int choices = 0;
    snprintf(value, sizeof(value), "%s%s", view->subpage == VP_SUBPAGE_ROOT ? "" : "< ", view->title);
    Vid_ui_text(value, 310.0f, 14.0f, 0.47f, p_white(0.72f), VID_UI_RIGHT);
    Vid_ui_text("\xCE\xA9", 308.0f, 225.0f, 0.62f, p_white(0.85f), VID_UI_RIGHT);
    for (int m = 0; m < count; m++) {
        const Node *p = &node[m];
        const VpSettingRowDesc *d = vid_panel_settings_row(p->i);
        if (!d) continue;
        const float x = p->x + p->r + 14.0f;
        const int v = view->values[p->i];
        (void)vid_panel_settings_value_text(p->i, value, sizeof(value));

        Vid_ui_text(d->label, x, p->y - p->k * 20.0f, 0.54f + 0.12f * p->k, p_white(p->a), VID_UI_LEFT);
        if (p->y > 34.0f && p->y < 205.0f)
            Vid_ui_text(Vid_ui_fit(value, 0.50f, 110.0f, fit, sizeof(fit)), 308.0f, p->y, 0.50f,
                        p_white(0.8f * p->a * Vid_skin_clamp(1.0f - p->k * 2.0f, 0.0f, 1.0f)), VID_UI_RIGHT);
        if (p->k <= 0.4f) continue;
        const float a = (p->k - 0.4f) / 0.6f;
        if (d->kind == VP_SETTING_ROW_SUBMENU) Vid_ui_text("open", x, p->y + 5.0f, 0.58f, p_white(a), VID_UI_LEFT);
        else if (d->kind == VP_SETTING_ROW_SLIDER) {
            const float w = Vid_ui_text("-", x, p->y + 5.0f, 0.64f, p_white(0.55f * a), VID_UI_LEFT);
            Vid_ui_text(value, x + w + 22.0f, p->y + 5.0f, 0.64f, p_white(a), VID_UI_CENTER);
            Vid_ui_text("+", x + w + 44.0f, p->y + 5.0f, 0.64f, p_white(0.55f * a), VID_UI_LEFT);
        } else {
            float ox = x;
            if (d->kind == VP_SETTING_ROW_STEPPER) {
                vid_skin.choice_x[0] = ox;
                ox += Vid_ui_text("<", ox, p->y + 5.0f, 0.58f, p_white(0.55f * a), VID_UI_LEFT) + 12.0f;
                ox += Vid_ui_text(Vid_ui_fit(value, 0.58f, 130.0f, fit, sizeof(fit)), ox, p->y + 5.0f, 0.58f, p_white(a), VID_UI_LEFT) + 12.0f;
                vid_skin.choice_x[1] = ox;
                ox += Vid_ui_text(">", ox, p->y + 5.0f, 0.58f, p_white(0.55f * a), VID_UI_LEFT) + 16.0f;
                choices = 2;
            } else {
                /* Four names need smaller letters to fit beside the ring. */
                float all = 0.0f, scale = 0.58f, gap = 18.0f;
                for (int j = 0; j < d->num_opts; j++) all += Vid_ui_text_width(d->opt_labels[j], scale);
                if (x + all + gap * (float)(d->num_opts - 1) > 314.0f) {
                    gap = 11.0f;
                    scale *= Vid_skin_clamp((314.0f - x - gap * (float)(d->num_opts - 1)) / all, 0.7f, 1.0f);
                }
                for (int j = 0; j < d->num_opts; j++) {
                    const bool on = j == v;
                    const float w = Vid_ui_text(d->opt_labels[j], ox, p->y + 5.0f, scale, p_white(on ? a : 0.55f * a), VID_UI_LEFT);
                    if (on) Vid_ui_rect(floorf(ox), floorf(p->y + 16.0f), floorf(w), 1.0f, p_white(a));
                    vid_skin.choice_x[j] = ox;
                    ox += w + gap;
                }
                choices = d->num_opts;
            }
            vid_skin.choice_x[choices] = ox;
        }
        const char *hint = vid_panel_settings_hint(d->id);
        const size_t cut = Vid_ui_line(hint, 0.45f, 312.0f - x);
        if (cut < sizeof(value)) { /* two lines at most */
            memcpy(value, hint, cut);
            value[cut] = '\0';
            Vid_ui_text(value, x, p->y + 28.0f, 0.45f, p_white(0.66f * a), VID_UI_LEFT);
            hint += cut + (hint[cut] == ' ');
            if (*hint) Vid_ui_text(Vid_ui_fit(hint, 0.45f, 312.0f - x, fit, sizeof(fit)), x, p->y + 41.0f, 0.45f, p_white(0.66f * a), VID_UI_LEFT);
        }
    }
    vid_skin.choices = choices;
}

/* The subobject classifier: what has been seen, as a part of the film, is a map into Omega. */
static void p_arrow(float ax, float ay, float bx, float by, u32 color)
{
    const float len = hypotf(bx - ax, by - ay), dx = (bx - ax) / len, dy = (by - ay) / len;
    p_line(ax, ay, bx, by, 1.5f, color);
    C2D_DrawTriangle((bx - s_ox) * s_k, (by - s_oy) * s_k, color,
                     (bx - dx * 7.0f + dy * 4.0f - s_ox) * s_k, (by - dy * 7.0f - dx * 4.0f - s_oy) * s_k, color,
                     (bx - dx * 7.0f - dy * 4.0f - s_ox) * s_k, (by - dy * 7.0f + dx * 4.0f - s_oy) * s_k, color, Z);
}

static void p_square_lines(void)
{
    const u32 grey = Vid_skin_grey(0.8f, 1.0f);
    p_arrow(92 + 24, 36, 228 - 12, 36, grey);
    p_arrow(92 + 24, 114, 228 - 14, 114, grey);
    p_arrow(92, 36 + 16, 92, 114 - 16, grey);
    p_arrow(228, 36 + 16, 228, 114 - 16, grey);
    p_line(112, 66, 122, 66, 1.5f, WHITE); /* pull-back */
    p_line(122, 56, 122, 66, 1.5f, WHITE);
}

static void p_about_text(void)
{
    const u32 grey = Vid_skin_grey(0.8f, 1.0f);
    Vid_ui_text("seen", 92, 36, 0.64f, Vid_skin_hue(0.9f, 0.76f, 0.165f, 1.0f), VID_UI_CENTER);
    Vid_ui_text("1", 228, 36, 0.64f, WHITE, VID_UI_CENTER);
    Vid_ui_text("film", 92, 114, 0.64f, Vid_skin_hue(0.45f, 0.76f, 0.165f, 1.0f), VID_UI_CENTER);
    Vid_ui_text("\xCE\xA9", 228, 114, 0.68f, WHITE, VID_UI_CENTER);
    Vid_ui_text("true", 238, 75, 0.50f, grey, VID_UI_LEFT);
    Vid_ui_text("\xCF\x87", 160, 126, 0.54f, grey, VID_UI_CENTER);
    Vid_ui_text("software created by", 160, 176, 0.54f, p_white(0.75f), VID_UI_CENTER);
    Vid_ui_text("William Lawvere", 160, 202, 0.95f, WHITE, VID_UI_CENTER);
}

/* ── Bottom screen ── */

/* The rings of a list in the target; drawn again only when one of them looks different. */
static void p_prepare_list(const Node *node, int count, const VpSettingsView *view)
{
    static struct {
        int count;
        struct { Node node; const void *what; int value; VidWatchBand band; } item[6];
    } last, now;
    const int holds = view ? HOLDS_SETTINGS : HOLDS_FILES;
    const FsListing *list = Vid_ui_list();
    memset(&now, 0, sizeof(now));
    now.count = count;
    for (int i = 0; i < count; i++) {
        now.item[i].node = node[i];
        if (view) {
            now.item[i].what  = vid_panel_settings_row(node[i].i);
            now.item[i].value = view->values[node[i].i];
        } else if (node[i].i < list->count) {
            now.item[i].value = (int)list->entries[node[i].i].type;
            now.item[i].band  = *Vid_skin_list_band(node[i].i);
        }
    }
    if ((int)s_holds == holds && !memcmp(&now, &last, sizeof(now))) return;
    memcpy(&last, &now, sizeof(last));
    p_window_begin(0.0f, CY - WINDOW * 0.5f);
    if (view) p_set_rings(node, count, view);
    else p_file_rings(node, count, false);
    p_window_end();
    s_holds = view ? HOLDS_SETTINGS : HOLDS_FILES;
}

static void p_draw_film(const Film *f)
{
    const bool smooth = p_prepare_dial(f);
    static const VidWatchBand none;
    Draw_screen_ready(DRAW_SCREEN_BOTTOM, BLACK);
    if (smooth) p_window_show(CX - WINDOW * 0.5f, CY - WINDOW * 0.5f, 1.0f, p_film_dark());
    else {
        p_draw_rings(f, f->w ? Vid_watch_band_of(f->w) : &none);
        Vid_ui_rect(0, 0, 320, 240, Vid_skin_fade(BLACK, p_film_dark()));
    }
    p_film_hands(f, 1.0f);
    p_film_text(f, 1.0f);
}

/* q: 0 = the dial is the ring of the selected file, 1 = it fills the screen. */
static void p_draw_zoom(const Film *f, const Node *node, int count, float q)
{
    float x = 160.0f, y = CY, r = 2.0f;
    for (int i = 0; i < count; i++)
        if (node[i].k > 0.5f) { x = node[i].x; y = node[i].y; r = node[i].r; }
    const float size = (r + (VID_FIBRE_OUTER - r) * q) / VID_FIBRE_OUTER, late = Vid_skin_clamp(q * 5.0f - 4.0f, 0.0f, 1.0f);
    Draw_screen_ready(DRAW_SCREEN_BOTTOM, BLACK);
    p_file_rings(node, count, true); /* the dial covers the selected one */
    p_file_text(node, count);
    Vid_ui_rect(0, 0, 320, 240, Vid_skin_fade(BLACK, q * 2.5f));
    x += (CX - x) * q;
    y += (CY - y) * q;
    p_window_show(x - WINDOW * 0.5f * size, y - WINDOW * 0.5f * size, size, p_film_dark() * q);
    C2D_ViewTranslate(x - CX * size, y - CY * size);
    C2D_ViewScale(size, size);
    p_film_hands(f, late);
    C2D_ViewReset();
    p_film_text(f, Vid_skin_clamp(q * 12.0f - 11.0f, 0.0f, 1.0f)); /* when the dial stands still */
}

void Vid_fibre_draw_bottom(void)
{
    const VidSkinState *s = &vid_skin;
    const bool  film_list = !s->reread && ((s->before == VID_PANEL_FILES && s->shown == VID_PANEL_PLAYER)
                                        || (s->before == VID_PANEL_PLAYER && s->shown == VID_PANEL_FILES));
    const float v = s->changed ? (float)(osGetTime() - s->changed) / (film_list ? ZOOM_MS : FADE_MS) : 1.0f;
    const bool moving = v < 1.0f && (s->reread || s->before != s->shown);
    const bool leaving = moving && !s->reread && v < 0.5f;
    const Vid_panel panel = leaving ? s->before : s->shown;
    Node node[6];
    int  count = 0;
    VpSettingsView view;

    p_init();
    if (moving) Draw_set_refresh_needed(true);
    if (moving && film_list) {
        const bool  opening = s->shown == VID_PANEL_PLAYER;
        const Film  film = p_film(!opening);
        const float e = Vid_skin_ease(Vid_skin_clamp(v, 0.0f, 1.0f));
        if (p_prepare_dial(&film)) {
            count = p_nodes(node, Vid_ui_list()->count, s->shelf_o, FILE_R0, FILE_R1);
            p_draw_zoom(&film, node, count, opening ? e : 1.0f - e);
            return;
        }
    }
    const float dark = !moving ? 0.0f : s->reread ? 1.0f - v : 1.0f - fabsf(v * 2.0f - 1.0f);
    if (panel == VID_PANEL_PLAYER) {
        const Film film = p_film(leaving);
        p_draw_film(&film);
        Vid_ui_rect(0, 0, 320, 240, Vid_skin_fade(BLACK, dark));
        return;
    }

    /* First the line art, into the target. Without a target the same calls draw on the screen. */
    const bool about = panel == VID_PANEL_SETTING && s->about && !leaving, files = panel == VID_PANEL_FILES;
    const float wx = about ? 160.0f - WINDOW * 0.5f : 0.0f, wy = CY - WINDOW * 0.5f;
    const bool smooth = p_target();
    if (files) count = p_nodes(node, Vid_ui_list()->count, s->shelf_o, FILE_R0, FILE_R1);
    else if (!about) {
        vid_panel_settings_fill_view(&view);
        count = p_nodes(node, view.row_count, s->set_o, 7.0f, 24.0f);
    }
    if (smooth) {
        if (!about) p_prepare_list(node, count, files ? NULL : &view);
        else if (s_holds != HOLDS_ABOUT) {
            p_window_begin(wx, wy);
            p_square_lines();
            p_window_end();
            s_holds = HOLDS_ABOUT;
        }
    }
    Draw_screen_ready(DRAW_SCREEN_BOTTOM, BLACK);
    if (smooth) p_window_show(wx, wy, 1.0f, 0.0f);
    else if (about) p_square_lines();
    else if (files) p_file_rings(node, count, false);
    else p_set_rings(node, count, &view);

    if (about) p_about_text();
    else if (files) p_file_text(node, count);
    else p_set_text(node, count, &view);
    Vid_ui_rect(0, 0, 320, 240, Vid_skin_fade(BLACK, dark));
}

/* ── Top screen: the torus turns while nothing plays, then it stands up and the film is seen through its hole ── */

/* light: 0..256 */
static inline u32 p_shade(u32 color, u32 light)
{
    return ((color & 0x00FF00FFu) * light >> 8 & 0x00FF00FFu) | ((color & 0x0000FF00u) * light >> 8 & 0x0000FF00u) | 0xFF000000u;
}

void Vid_fibre_draw_top(bool right_eye)
{
    static struct { float x, y, d, nx, ny; } pt[FIBRES][TOP_SEGS];
    static u16   order[FIBRES * TOP_SEGS];
    static float depth[FIBRES * TOP_SEGS];
    static bool  ordered;
    static float spin;
    const float e = vid_skin.cover, a = Vid_skin_ease(Vid_skin_clamp(e / 0.45f, 0.0f, 1.0f));
    const float b = Vid_skin_clamp((e - 0.3f) / 0.7f, 0.0f, 1.0f), R = (119.0f + 7.0f * a) * expf(b * b * 1.68f), cy = 112.0f + 8.0f * a;

    p_init();
    /* The film, only inside the hole. */
    const float hole = R * s_hole * 1.02f, seen = a > 0.5f ? (a - 0.5f) * 2.0f : 0.0f;
    if (seen <= 0.0f) Vid_ui_rect(0, 0, 400, 240, BLACK);
    else if (hole < 236.0f) {
        float s0 = 0.0f, c0 = 1.0f;
        for (int i = 1; i <= 48; i++) {
            const float s1 = sinf((float)i * TAU / 48.0f), c1 = cosf((float)i * TAU / 48.0f);
            p_quad(200 + s0 * hole, 120 - c0 * hole, 200 + s0 * 240.0f, 120 - c0 * 240.0f,
                   200 + s1 * hole, 120 - c1 * hole, 200 + s1 * 240.0f, 120 - c1 * 240.0f, BLACK, BLACK);
            s0 = s1; c0 = c1;
        }
        if (seen < 1.0f) p_dot(200, 120, hole + 1.0f, Vid_skin_fade(BLACK, 1.0f - seen));
    }

    if (!right_eye && a < 1.0f) {
        /* In eco mode it comes to rest when the console is left alone. */
        Sem_config config = { 0 };
        Sem_get_config(&config);
        const u64 quiet = osGetTime() - vid_skin.woke;
        const float speed = !config.is_eco ? 1.0f : quiet < 20000 ? 1.0f : quiet < 23000 ? (float)(23000 - quiet) / 3000.0f : 0.0f;
        if (speed > 0.0f) {
            spin = fmodf(spin + vid_skin.dt * 0.35f * speed, TAU);
            Draw_set_refresh_needed(true);
        }
    }

    const float tilt = (90.0f - (48.0f + 42.0f * a)) * PI / 180.0f, ce = cosf(tilt), se = sinf(tilt);
    const float turn = spin * (1.0f - a), cr = cosf(turn), sr = sinf(turn), per = 3.4f + 5.6f * a;
    const float par = Vid_ui_depth(right_eye, 6.3f / 126.0f) * (1.0f - b), zr = s_depth * ce + se, w = R * 0.044f;
    /* Not about one film: the whole torus in colour, as on the banner of topos. */
    static VidWatchBand all = { .known = false };
    if (!all.known) {
        memset(all.seen, 0xFF, sizeof(all.seen));
        all.known = true;
    }
    const FsListing *list = Vid_ui_list();
    const int sel = Vid_ui_list_selected();
    const bool no_film = !Vid_watch_current() && (sel < 0 || sel >= list->count || list->entries[sel].type == FS_DIR);
    const VidWatchBand *band = no_film ? &all : Vid_skin_top_band();

    for (int i = 0; i < FIBRES; i++)
        for (int j = 0; j < TOP_SEGS; j++) {
            const float x = s_ring[i][j].x * cr - s_ring[i][j].y * sr, y = s_ring[i][j].x * sr + s_ring[i][j].y * cr, z = s_ring[i][j].z;
            const float d = y * se + z * ce, f = per / (per - d);
            pt[i][j].x = 200.0f + (x * f + d * par) * R;
            pt[i][j].y = cy + (y * ce - z * se) * f * R;
            pt[i][j].d = d;
        }
    for (int i = 0; i < FIBRES * TOP_SEGS; i++) {
        if (!ordered) order[i] = (u16)i;
        const int f = i / TOP_SEGS, j = i % TOP_SEGS;
        depth[i] = (pt[f][j].d + pt[f][(j + 1) % TOP_SEGS].d) * 0.5f;
    }
    ordered = true;
    for (int i = 1; i < FIBRES * TOP_SEGS; i++) { /* nearly sorted since the last frame */
        const u16 it = order[i];
        int at = i;
        for (; at > 0 && depth[order[at - 1]] > depth[it]; at--) order[at] = order[at - 1];
        order[at] = it;
    }

    for (int i = 0; i < FIBRES; i++)
        for (int j = 0; j < TOP_SEGS; j++) {
            const int p0 = j ? j - 1 : TOP_SEGS - 1, p1 = j < TOP_SEGS - 1 ? j + 1 : 0;
            const float dx = pt[i][p1].x - pt[i][p0].x, dy = pt[i][p1].y - pt[i][p0].y, len = sqrtf(dx * dx + dy * dy);
            const float k = len > 0.01f ? w / len : 0.0f;
            pt[i][j].nx = -dy * k;
            pt[i][j].ny = dx * k;
        }

    /* Colours at full light; only made when another film is shown. */
    static u32  edge_at[FIBRES * TOP_SEGS], mid_at[FIBRES * TOP_SEGS];
    static u8   seen_at[sizeof(band->seen)];
    static bool coloured;
    if (!coloured || memcmp(seen_at, band->seen, sizeof(seen_at))) {
        coloured = true;
        memcpy(seen_at, band->seen, sizeof(seen_at));
        for (int n = 0; n < FIBRES * TOP_SEGS; n++) {
            const int i = n / TOP_SEGS, part = n % TOP_SEGS * SEGS / TOP_SEGS;
            const float hc = s_cos[i][part], hs = s_sin[i][part];
            if (Vid_watch_part_seen(band, i * SEGS + part)) {
                edge_at[n] = Vid_skin_oklab(0.36f, 0.115f * hc, 0.115f * hs, 1.0f);
                mid_at[n]  = Vid_skin_oklab(0.84f, 0.150f * hc, 0.150f * hs, 1.0f);
            } else {
                edge_at[n] = Vid_skin_oklab(0.15f, 0.035f * hc, 0.035f * hs, 1.0f);
                mid_at[n]  = Vid_skin_oklab(0.43f, 0.070f * hc, 0.070f * hs, 1.0f);
            }
        }
    }

    for (int n = 0; n < FIBRES * TOP_SEGS; n++) {
        const int at = order[n], i = at / TOP_SEGS, j = at % TOP_SEGS, j1 = j < TOP_SEGS - 1 ? j + 1 : 0;
        const float x0 = pt[i][j].x, y0 = pt[i][j].y, x1 = pt[i][j1].x, y1 = pt[i][j1].y;
        if (fminf(x0, x1) > 400.0f + w || fmaxf(x0, x1) < -w || fminf(y0, y1) > 240.0f + w || fmaxf(y0, y1) < -w) continue;
        const float L = Vid_skin_clamp(0.5f + depth[at] / zr * 0.5f, 0.0f, 1.0f);
        const u32 light = (u32)(256.0f * (0.30f + 0.70f * L)), edge = p_shade(edge_at[at], light), mid = p_shade(mid_at[at], light);
        const float ax = pt[i][j].nx, ay = pt[i][j].ny, bx = pt[i][j1].nx, by = pt[i][j1].ny;
        C2D_DrawTriangle(x0 - ax, y0 - ay, edge, x1 - bx, y1 - by, edge, x0, y0, mid, Z);
        C2D_DrawTriangle(x1 - bx, y1 - by, edge, x0, y0, mid, x1, y1, mid, Z);
        C2D_DrawTriangle(x0 + ax, y0 + ay, edge, x1 + bx, y1 + by, edge, x0, y0, mid, Z);
        C2D_DrawTriangle(x1 + bx, y1 + by, edge, x0, y0, mid, x1, y1, mid, Z);
    }
}
