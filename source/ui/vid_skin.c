#include "vid_player.h"
#include "vid_skin.h"

#include <3ds.h>
#include <math.h>
#include <string.h>

#include "system/draw/draw.h"
#include "system/util/util.h"
#include "system/sem.h"
#include "system/util/hid.h"
#include "vid_cmd.h"
#include "vid_panel_draw.h"
#include "vid_panel_layout.h"
#include "vid_panel_settings.h"
#include "vid_seek_engine.h"
#include "vid_skin_state.h"

#define PI  3.14159265f
#define TAU 6.28318531f

#define REPEAT_FIRST_MS  400u
#define REPEAT_MS        110u
#define KEY_WAIT_MS      600u    /* after the last press the previewed position is taken */
#define PAD_WAIT_MS      450u    /* after the pad is let go */
#define OPENING_MS       10000u
#define MOVE_PX          5
#define PAD_ON           60.0f   /* the angle is not usable nearer to the centre */
#define PAD_OFF          40.0f

VidSkinState vid_skin = { .undo_ms = -1.0, .light = 1.0f };

static struct { bool down, moved, across, ring; int x, y, lx, ly, row; float o, angle; u64 since; } s_touch;
static struct { bool on; float angle, turned, sum; u64 since; float x, y; } s_pad;
static u64 s_opening_until;      /* one film follows another: do not show the list in between */
static bool s_has_picture;

bool Vid_skin_on(void)
{
    return Player_view()->settings.skin == VID_SKIN_CLOTH || Player_view()->settings.skin == VID_SKIN_FIBRE;
}

static bool p_cloth(void) { return Player_view()->settings.skin == VID_SKIN_CLOTH; }

double Vid_skin_turn_ms(void)
{
    static const double ms[VID_TURN_COUNT] = { 30e3, 60e3, 300e3 };
    return ms[Player_view()->settings.pad_turn < VID_TURN_COUNT ? Player_view()->settings.pad_turn : VID_TURN_1MIN];
}

static void p_push(VidCmdId id) { (void)Vid_cmd_push((VidCmd){ .id = id }); }

static bool p_film_open(void)
{
    return Player_view()->state != PLAYER_STATE_IDLE && !Player_view()->playback_not_started && Player_view()->media_duration > 0.0;
}

/* ── Position ── */

static void p_cancel(void)
{
    VidSeekEngine_cancel_kbd_preview();
    vid_skin.due = 0;
}

static void p_commit(void)
{
    const VidSeekEngineView v = VidSeekEngine_get_view();
    vid_skin.due = 0;
    if (!v.is_drag_active) return;
    if (!VidSeekEngine_preview_commit()) return;
    if (fabs(v.display_pos_ms - vid_skin.origin_ms) > (p_cloth() ? 20e3 : 30e3)) {
        vid_skin.undo_ms    = vid_skin.origin_ms;
        vid_skin.undo_until = osGetTime() + VID_SKIN_UNDO_MS;
    }
}

/* Show a position; it is taken when nothing has happened for wait_ms. */
static void p_seek(double ms, u64 wait_ms)
{
    const VidSeekEngineView v = VidSeekEngine_get_view();
    if (!p_film_open()) return;
    if (!v.is_drag_active) vid_skin.origin_ms = v.display_pos_ms;
    /* Not the very end: that would only end the film. */
    const double last = Util_max_d(v.duration_ms - 1000.0, 0.0);
    if (!VidSeekEngine_preview_to(ms < 0.0 ? 0.0 : ms > last ? last : ms)) vid_skin.due = 0;
    else vid_skin.due = wait_ms == UINT64_MAX ? UINT64_MAX : osGetTime() + wait_ms;
}

static double p_position(void) { return VidSeekEngine_get_view().display_pos_ms; }

static bool p_undo(void)
{
    if (vid_skin.undo_ms < 0.0) return false;
    const double to = vid_skin.undo_ms;
    vid_skin.undo_ms = -1.0;
    if (VidSeekEngine_preview_to(to)) (void)VidSeekEngine_preview_commit();
    return true;
}

/* Cloth, left and right: one subtitle line, or the seek step where no line is known. */
static void p_line(int dir)
{
    const double pos = p_position();
    int64_t start;
    if (Player_view()->settings.subtitles.enabled && VidSub_neighbour((int64_t)pos, dir, &start) && fabs((double)start - pos) < 120e3)
        p_seek((double)start + 30.0, KEY_WAIT_MS);
    else
        p_seek(pos + dir * Player_view()->settings.seek_duration * 1000.0, KEY_WAIT_MS);
}

/* ── Files ── */

static void p_list_move(int step)
{
    const int n = Vid_ui_list()->count;
    if (n <= 0) return;
    const int to = Vid_ui_list_selected() + step;
    Vid_ui_list_select(to < 0 ? 0 : to >= n ? n - 1 : to);
}

static void p_list_open(bool from_start)
{
    const int at = Vid_ui_list_selected();
    const FsListing *list = Vid_ui_list();
    if (at < 0 || at >= list->count) return;
    if (at == Vid_ui_list_playing() && !from_start) { /* it is open already */
        Vid_panel_go_player();
        return;
    }
    Vid_watch_from_start(from_start);
    Vid_ui_list_open(at);
}

/* To the parent folder, with the cursor on the folder we come from. */
static void p_list_up(void)
{
    char from[FS_NAME_LEN] = "";
    if (!Vid_ui_list_can_go_up()) return;
    const char *slash = strrchr(Vid_ui_list_path(), '/');
    if (slash) strncat(from, slash + 1, sizeof(from) - 1);
    Vid_panel_back();
    (void)Vid_ui_list_select_name(from);
}

static void p_next_film(int dir)
{
    const FsListing *list = Vid_ui_list();
    const int at = Vid_ui_list_playing();
    for (int i = at + dir; at >= 0 && i >= 0 && i < list->count; i += dir) {
        if (list->entries[i].type != FS_FILE) continue;
        s_opening_until = osGetTime() + OPENING_MS;
        Vid_watch_from_start(false);
        Vid_ui_list_open(i);
        return;
    }
}

/* ── Settings. The cloth has one more row at the end: "about", or "back" in a sub-page. ── */

int Vid_skin_set_count(void)
{
    return vid_panel_settings_row_count() + (p_cloth() ? 1 : 0);
}

int Vid_skin_set_selected(void)
{
    return (p_cloth() && vid_skin.extra) ? vid_panel_settings_row_count() : vid_panel_settings_get_selected();
}

static void p_set_select(int row)
{
    const int n = vid_panel_settings_row_count(), last = Vid_skin_set_count() - 1;
    row = row < 0 ? 0 : row > last ? last : row;
    vid_skin.extra = row >= n;
    if (!vid_skin.extra) vid_panel_settings_select(row);
}

static const VpSettingRowDesc *p_set_row(void)
{
    return (p_cloth() && vid_skin.extra) ? NULL : vid_panel_settings_row(vid_panel_settings_get_selected());
}

static void p_set_leave_page(void)
{
    vid_skin.extra = false;
    if (vid_panel_settings_can_go_back()) vid_panel_settings_go_back();
    else p_push(VID_CMD_PANEL_LEAVE_SETTING);
}

/* A, or a tap on the selected row. */
static void p_set_use(void)
{
    const VpSettingRowDesc *d = p_set_row();
    if (!d) {
        if (vid_panel_settings_can_go_back()) p_set_leave_page();
        else vid_skin.about = true;
    } else
        vid_panel_settings_use(vid_panel_settings_get_selected());
}

static void p_set_change(int step)
{
    if (p_set_row()) vid_panel_settings_adjust(vid_panel_settings_get_selected(), step);
}

/* Cloth: the whole width of the open row is the control. */
static void p_set_pick_at(int x)
{
    const VpSettingRowDesc *d = p_set_row();
    if (!d) return;
    if (d->kind == VP_SETTING_ROW_SLIDER) vid_panel_settings_slide(vid_panel_settings_get_selected(), ((float)x - 8.0f) / 303.0f);
    else vid_panel_settings_choose(vid_panel_settings_get_selected(), x * d->num_opts / VP_SCREEN_W);
}

/* ── Touch ── */

static int p_cloth_row_at(int y)
{
    int n, fit;
    float closed, o;
    if (Vid_panel_current() == VID_PANEL_FILES) {
        n = Vid_ui_list()->count; fit = VID_CLOTH_SHELF_N; closed = VID_CLOTH_SHELF_H; o = vid_skin.shelf_o;
    } else if (Vid_panel_current() == VID_PANEL_SETTING) {
        n = fit = Vid_skin_set_count(); closed = VID_CLOTH_SET_H; o = vid_skin.set_o;
    } else {
        const VidWatch *w = Vid_watch_current();
        n = fit = w ? w->rows : 1; closed = Vid_cloth_film_h(n); o = vid_skin.film_o;
    }
    for (int i = 0; i < n; i++) {
        const VidClothRow r = Vid_cloth_row(n, fit, closed, o, i);
        if ((float)y < r.y + r.h) return i;
    }
    return n - 1;
}

/* Follow the finger: rows are evenly spread over the screen, so the open one stays under it. */
static void p_cloth_drag(void)
{
    const int n = Vid_panel_current() == VID_PANEL_FILES ? Vid_ui_list()->count
                : Vid_panel_current() == VID_PANEL_SETTING ? Vid_skin_set_count() : 0;
    const float dy = (float)(s_touch.ly - s_touch.y);
    const int x = s_touch.lx < 0 ? 0 : s_touch.lx >= VP_SCREEN_W ? VP_SCREEN_W - 1 : s_touch.lx;

    if (Vid_panel_current() == VID_PANEL_PLAYER) {
        const VidWatch *w = Vid_watch_current();
        if (!w) return;
        const float row = Vid_skin_clamp(floorf((float)s_touch.row + 0.5f + dy * (float)w->rows / 240.0f), 0.0f,
                                         (float)(w->rows - 1));
        double t = ((double)row + (double)x / VP_SCREEN_W) * w->unit_ms;
        for (int i = 0; i < w->knots; i++)
            if (fabs((double)w->knot[i] - t) < w->unit_ms * 6.0 / VP_SCREEN_W) t = w->knot[i];
        vid_skin.numbers_right = vid_skin.numbers_right ? x < 190 : x < 150;
        p_seek(t, UINT64_MAX);
        return;
    }
    if (Vid_panel_current() == VID_PANEL_SETTING && s_touch.across && s_touch.row == Vid_skin_set_selected()) {
        const VpSettingRowDesc *d = p_set_row();
        if (d && d->kind == VP_SETTING_ROW_SLIDER) p_set_pick_at(x);
        return;
    }
    const float per_px = (float)(n < 12 ? n : 12) / 240.0f;
    const int row = (int)floorf((float)s_touch.row + 0.5f + dy * per_px);
    if (Vid_panel_current() == VID_PANEL_FILES) Vid_ui_list_select(row < 0 ? 0 : row >= n ? n - 1 : row);
    else p_set_select(row);
}

static float p_wrap_angle(float a)
{
    while (a > PI) a -= TAU;
    while (a < -PI) a += TAU;
    return a;
}

/* 0 at 12 o'clock, clockwise; y down */
static float p_clock_angle(float x, float y)
{
    const float a = atan2f(x, -y);
    return a < 0.0f ? a + TAU : a;
}

static void p_turn(float by);

static void p_fibre_drag(void)
{
    if (Vid_panel_current() == VID_PANEL_PLAYER) {
        const float a = p_clock_angle((float)s_touch.lx - VID_FIBRE_CX, (float)s_touch.ly - VID_FIBRE_CY);
        const float by = p_wrap_angle(a - s_touch.angle);
        s_touch.angle = a;
        if (s_touch.ring)
            p_seek(p_position() + (double)(by / TAU) * Player_view()->media_duration, UINT64_MAX);
        else if (hypotf((float)s_touch.x - VID_FIBRE_CX, (float)s_touch.y - VID_FIBRE_CY) < 50.0f) {
            p_turn(by);
            if (vid_skin.due) vid_skin.due = UINT64_MAX;
        }
        return;
    }
    const int to = (int)floorf(s_touch.o - (float)(s_touch.ly - s_touch.y) / 45.0f + 0.5f);
    if (Vid_panel_current() == VID_PANEL_FILES) p_list_move(to - Vid_ui_list_selected());
    else p_set_select(to);
}

static void p_touch_down(int x, int y)
{
    memset(&s_touch, 0, sizeof(s_touch));
    s_touch.down  = true;
    s_touch.x = s_touch.lx = x;
    s_touch.y = s_touch.ly = y;
    s_touch.since = osGetTime();
    if (p_cloth()) {
        s_touch.row = p_cloth_row_at(y);
        return;
    }
    s_touch.o = Vid_panel_current() == VID_PANEL_FILES ? vid_skin.shelf_o : vid_skin.set_o;
    if (Vid_panel_current() != VID_PANEL_PLAYER) return;
    const float dx = (float)x - VID_FIBRE_CX, dy = (float)y - VID_FIBRE_CY, r = hypotf(dx, dy);
    s_touch.angle = p_clock_angle(dx, dy);
    if (r >= 50.0f && r < 130.0f && p_film_open()) {
        s_touch.ring = true;
        p_seek((double)(s_touch.angle / TAU) * Player_view()->media_duration, UINT64_MAX);
    }
}

static void p_touch_move(int x, int y)
{
    if (!s_touch.down) return;
    if (x >= 0 && y >= 0) { s_touch.lx = x; s_touch.ly = y; }
    if (!s_touch.moved) {
        const int dx = s_touch.lx - s_touch.x, dy = s_touch.ly - s_touch.y;
        /* Cloth: holding still also picks up the needle, to look before going there. */
        const bool held = p_cloth() && Vid_panel_current() == VID_PANEL_PLAYER && osGetTime() - s_touch.since > 240;
        if (dx * dx + dy * dy < MOVE_PX * MOVE_PX && !held) return;
        s_touch.moved  = true;
        s_touch.across = dx * dx > dy * dy;
    }
    if (p_cloth()) p_cloth_drag();
    else p_fibre_drag();
}

static void p_cloth_tap(void)
{
    if (Vid_panel_current() == VID_PANEL_PLAYER) p_push(VID_CMD_TOGGLE_PLAY);
    else if (Vid_panel_current() == VID_PANEL_FILES) {
        if (s_touch.row == Vid_ui_list_selected()) p_list_open(false);
        else Vid_ui_list_select(s_touch.row);
    } else if (s_touch.row != Vid_skin_set_selected()) p_set_select(s_touch.row);
    else {
        const VpSettingRowDesc *d = p_set_row();
        if (!d || d->kind == VP_SETTING_ROW_SUBMENU) p_set_use();
        else p_set_pick_at(s_touch.x);
    }
}

static void p_fibre_tap(void)
{
    const int x = s_touch.x, y = s_touch.y;
    if (Vid_panel_current() == VID_PANEL_PLAYER) {
        if (hypotf((float)x - VID_FIBRE_CX, (float)y - VID_FIBRE_CY) < 50.0f) p_push(VID_CMD_TOGGLE_PLAY);
        else if (x > 220 && y > 200) (void)p_undo();
        return;
    }
    const bool files = Vid_panel_current() == VID_PANEL_FILES;
    if (!files && x > 280 && y > 205) { vid_skin.about = true; return; }
    if (y < 30 && x > 200) { /* name of the folder or of the page */
        if (files) p_list_up();
        else p_set_leave_page();
        return;
    }
    const int   n = files ? Vid_ui_list()->count : Vid_skin_set_count();
    const float o = files ? vid_skin.shelf_o : vid_skin.set_o;
    int best = -1;
    float gap = 40.0f;
    for (int i = (int)o - 2; i <= (int)o + 3; i++) {
        float nx, ny;
        if (i < 0 || i >= n) continue;
        Vid_fibre_node((float)i - o, &nx, &ny);
        if (fabsf(ny - (float)y) < gap) { gap = fabsf(ny - (float)y); best = i; }
    }
    if (best < 0) return;
    if (files) {
        if (best == Vid_ui_list_selected()) p_list_open(false);
        else Vid_ui_list_select(best);
    } else if (best != Vid_skin_set_selected()) p_set_select(best);
    else {
        const VpSettingRowDesc *d = p_set_row();
        if (d && d->kind == VP_SETTING_ROW_SLIDER) {
            const int step = d->slider_max - d->slider_min >= 50 ? 5 : 1;
            p_set_change(x > 200 ? step : -step);
        } else if (d && d->kind != VP_SETTING_ROW_SUBMENU && vid_skin.choices > 0) {
            for (int k = 0; k < vid_skin.choices; k++)
                if ((float)x >= vid_skin.choice_x[k] - 9.0f && (float)x < vid_skin.choice_x[k + 1] - 9.0f)
                    vid_panel_settings_choose(best, k);
        } else
            p_set_use();
    }
}

static void p_touch_up(void)
{
    if (!s_touch.down) return;
    s_touch.down = false;
    vid_skin.numbers_right = false;
    if (Vid_panel_current() == VID_PANEL_PLAYER && (s_touch.moved || s_touch.ring)) {
        p_commit();
        return;
    }
    if (s_touch.moved) return;
    if (p_cloth()) p_cloth_tap();
    else p_fibre_tap();
}

/* ── Circle pad of the fibre skin: turning is time, or the wheel of a list ── */

static void p_turn(float by)
{
    if (Vid_panel_current() == VID_PANEL_PLAYER) {
        if (by != 0.0f) p_seek(p_position() + (double)(by / TAU) * Vid_skin_turn_ms(), UINT64_MAX);
        return;
    }
    if (vid_skin.about) return;
    s_pad.sum += by;
    while (fabsf(s_pad.sum) >= PI / 3.0f) {
        const int dir = s_pad.sum > 0.0f ? 1 : -1;
        s_pad.sum -= (float)dir * PI / 3.0f;
        if (Vid_panel_current() == VID_PANEL_FILES) p_list_move(dir);
        else p_set_select(Vid_skin_set_selected() + dir);
    }
}

static void p_arrow(int dx, int dy);

static void p_pad(const Hid_info *k)
{
    const float x = (float)k->cpad_x, y = (float)-k->cpad_y, r = hypotf(x, y);
    const u64 now = osGetTime();
    if (!s_pad.on) {
        if (r < PAD_ON) return;
        memset(&s_pad, 0, sizeof(s_pad));
        s_pad.on = true;
        s_pad.angle = p_clock_angle(x, y);
        s_pad.since = now;
        s_pad.x = x; s_pad.y = y;
        return;
    }
    if (r >= PAD_ON) {
        const float a = p_clock_angle(x, y), by = p_wrap_angle(a - s_pad.angle);
        s_pad.angle = a;
        s_pad.turned += fabsf(by);
        /* A push shakes a little; only a real turn moves the time. */
        if (s_pad.turned > 0.35f) p_turn(by);
        return;
    }
    if (r >= PAD_OFF) return;
    s_pad.on = false;
    if (s_pad.turned <= 0.35f) { /* pushed and let go: like the +Control Pad */
        if (now - s_pad.since < 400) {
            if (fabsf(s_pad.x) > fabsf(s_pad.y)) p_arrow(s_pad.x > 0.0f ? 1 : -1, 0);
            else p_arrow(0, s_pad.y > 0.0f ? 1 : -1);
        }
    } else if (vid_skin.due == UINT64_MAX && !s_touch.down)
        vid_skin.due = now + PAD_WAIT_MS;
}

/* ── Buttons ── */

static void p_arrow(int dx, int dy)
{
    if (Vid_panel_current() == VID_PANEL_PLAYER) {
        if (p_cloth()) {
            const VidWatch *w = Vid_watch_current();
            if (dx) p_line(dx);
            else if (w) p_seek(p_position() + (double)dy * w->unit_ms, KEY_WAIT_MS);
        } else if (dx) p_seek(p_position() + dx * Player_view()->settings.seek_duration * 1000.0, KEY_WAIT_MS);
        else p_push(dy < 0 ? VID_CMD_VOLUME_UP : VID_CMD_VOLUME_DOWN);
    } else if (Vid_panel_current() == VID_PANEL_FILES) {
        if (dy) p_list_move(dy);
        else if (dx < 0) p_list_up();
        else {
            const int at = Vid_ui_list_selected();
            if (at >= 0 && at < Vid_ui_list()->count && Vid_ui_list()->entries[at].type == FS_DIR) p_list_open(false);
        }
    } else if (dy) p_set_select(Vid_skin_set_selected() + dy);
    else p_set_change(dx);
}

/* Pressed now, or repeated while held. */
static bool p_repeat(Hid_key key, int slot)
{
    static u64 next[4];
    const u64 now = osGetTime();
    if (DEF_HID_PHY_PR(key)) {
        next[slot] = now + REPEAT_FIRST_MS;
        return true;
    }
    if (!DEF_HID_PHY_HE(key)) next[slot] = 0;
    else if (next[slot] && now >= next[slot]) {
        next[slot] = now + REPEAT_MS;
        return true;
    }
    return false;
}

static void p_film_key(const Hid_info *k)
{
    if (DEF_HID_PHY_PR(k->a)) {
        p_commit();
        p_push(VID_CMD_TOGGLE_PLAY);
    } else if (DEF_HID_PHY_PR(k->b)) {
        if (VidSeekEngine_get_view().is_drag_active) p_cancel();
        else if (!p_undo()) p_push(VID_CMD_ABORT);
    } else if (DEF_HID_PHY_PR(k->x)) {
        if (p_cloth()) Vid_watch_toggle_knot(p_position());
        else p_push(VID_CMD_PANEL_GO_FILES);
    } else if (DEF_HID_PHY_PR(k->y)) p_push(VID_CMD_TOGGLE_SUBTITLES);
    else if (DEF_HID_PHY_PR(k->start)) p_push(VID_CMD_PANEL_GO_SETTING);
    else if (DEF_HID_PHY_PR(k->l) || DEF_HID_PHY_PR(k->r)) {
        const int dir = DEF_HID_PHY_PR(k->r) ? 1 : -1;
        if (p_cloth()) p_next_film(dir);
        else p_seek(p_position() + dir * Player_view()->media_duration / 12.0, KEY_WAIT_MS);
    }
}

static void p_list_key(const Hid_info *k)
{
    const bool playing = Player_view()->state != PLAYER_STATE_IDLE;
    if (DEF_HID_PHY_PR(k->a)) p_list_open(false);
    else if (DEF_HID_PHY_PR(k->b)) p_list_up();
    else if (DEF_HID_PHY_PR(k->x)) {
        const int at = Vid_ui_list_selected();
        if (!p_cloth()) {
            if (playing) p_push(VID_CMD_PANEL_GO_PLAYER);
        } else if (at >= 0 && at < Vid_ui_list()->count && Vid_ui_list()->entries[at].type == FS_FILE) p_list_open(true);
    } else if (DEF_HID_PHY_PR(k->start)) p_push(VID_CMD_PANEL_GO_SETTING);
    else if (DEF_HID_PHY_PR(k->l)) p_list_move(-VID_CLOTH_SHELF_N);
    else if (DEF_HID_PHY_PR(k->r)) p_list_move(VID_CLOTH_SHELF_N);
}

static void p_set_key(const Hid_info *k)
{
    if (DEF_HID_PHY_PR(k->a)) p_set_use();
    else if (DEF_HID_PHY_PR(k->b)) p_set_leave_page();
    else if (DEF_HID_PHY_PR(k->y)) vid_skin.about = true;
    else if (DEF_HID_PHY_PR(k->start)) p_push(VID_CMD_PANEL_LEAVE_SETTING);
}

void Vid_skin_hid(const Hid_info *k)
{
    const bool pad = !p_cloth() && (s_pad.on || hypotf((float)k->cpad_x, (float)k->cpad_y) > DEF_HID_CPAD_DEADZONE_AX);
    const bool any = k->touch.is_active || k->a.is_active || k->b.is_active || k->x.is_active || k->y.is_active
        || k->l.is_active || k->r.is_active || k->start.is_active || k->d_up.is_active || k->d_down.is_active
        || k->d_left.is_active || k->d_right.is_active || pad;

    if (any) {
        vid_skin.woke = osGetTime();
        Sem_reset_bottom_lcd_idle_timer();
        Draw_set_refresh_needed(true);
    }
    if (Vid_panel_current() == VID_PANEL_FILES && Vid_panel_files_play_error_is_visible()) {
        Vid_panel_files_play_error_hid(k);
        return;
    }
    if (vid_skin.about) {
        if (DEF_HID_PHY_PR(k->touch) || DEF_HID_PHY_PR(k->a) || DEF_HID_PHY_PR(k->b) || DEF_HID_PHY_PR(k->y)
        || DEF_HID_PHY_PR(k->start)) {
            vid_skin.about = false;
            Util_hid_reset_key_state(HID_KEY_BIT_ALL);
        }
        return;
    }

    if (DEF_HID_PHY_PR(k->touch)) p_touch_down(k->touch_x, k->touch_y);
    else if (DEF_HID_PHY_HE(k->touch)) p_touch_move(k->touch_x, k->touch_y);
    else if (!k->touch.is_active) p_touch_up();

    if (!p_cloth()) p_pad(k);
    if (!pad) {
        static const int8_t arrow[4][2] = { { 0, -1 }, { 0, 1 }, { -1, 0 }, { 1, 0 } };
        const Hid_key keys[4] = { k->d_up, k->d_down, k->d_left, k->d_right };
        for (int i = 0; i < 4; i++)
            if (p_repeat(keys[i], i)) { p_arrow(arrow[i][0], arrow[i][1]); break; }
    }

    switch (Vid_panel_current()) {
        case VID_PANEL_FILES:   p_list_key(k); break;
        case VID_PANEL_SETTING: p_set_key(k);  break;
        default:                p_film_key(k); break;
    }
}

void Vid_skin_tick(void)
{
    static Vid_panel last_panel;
    const u64 now = osGetTime();
    if (!Vid_skin_on()) return;

    /* Nothing to show on the film panel: go where a film can be chosen. */
    if (Vid_panel_current() == VID_PANEL_PLAYER && Player_view()->state == PLAYER_STATE_IDLE && now >= s_opening_until)
        Vid_panel_go_files();
    if (p_film_open() && s_opening_until) s_opening_until = 0;

    if (Vid_panel_current() != last_panel) { /* a finger or the pad belongs to the panel it started on */
        last_panel = Vid_panel_current();
        s_touch.down = false;
        s_pad.on = false;
        vid_skin.numbers_right = false;
        if (Vid_panel_current() != VID_PANEL_SETTING) vid_skin.about = false;
        if (Vid_panel_current() != VID_PANEL_PLAYER) p_cancel();
        vid_skin.woke = now;
    }
    if (vid_skin.due && !VidSeekEngine_get_view().is_drag_active) vid_skin.due = 0;
    if (vid_skin.due && now >= vid_skin.due) p_commit();
    if (vid_skin.undo_ms >= 0.0 && (now >= vid_skin.undo_until || !p_film_open())) {
        vid_skin.undo_ms = -1.0;
        Draw_set_refresh_needed(true);
    }
}

/* ── Draw thread ── */

/* Move towards the target; asks for another frame until it is there. */
static float p_glide(float at, float target, float rate)
{
    if (fabsf(target - at) < 0.004f) return target;
    Draw_set_refresh_needed(true);
    return at + (target - at) * (1.0f - expf(-vid_skin.dt * rate));
}

static float p_step(float at, float target, float up, float down)
{
    if (at == target) return at;
    Draw_set_refresh_needed(true);
    return at < target ? Util_min_d(at + vid_skin.dt * up, target) : Util_max_d(at - vid_skin.dt * down, target);
}

void Vid_skin_frame(bool has_picture)
{
    static u64 last;
    static unsigned generation;
    static uint8_t skin;
    static bool had_film;
    const u64 now = osGetTime();
    VidSkinState *s = &vid_skin;
    const VidSeekEngineView v = VidSeekEngine_get_view();
    const VidWatch *w = Vid_watch_current();

    s->dt = (float)(now - last) / 1000.0f;
    if (s->dt > 0.05f) s->dt = 0.05f; /* also after a pause in eco mode */
    last = now;

    Vid_ui_list_lock();
    const bool first = skin != Player_view()->settings.skin;
    skin = Player_view()->settings.skin;
    if (first) {
        s->shown = s->before = Vid_panel_current();
        s->changed = 0;
        s->extra = false;
        generation = Vid_ui_list_generation();
    }
    if (Vid_panel_current() != s->shown) {
        s->before  = s->shown;
        s->shown   = Vid_panel_current();
        s->changed = now;
        s->reread  = false;
        if (s->shown == VID_PANEL_FILES) s->shelf_o = (float)Vid_ui_list_selected();
        if (s->shown == VID_PANEL_SETTING) s->set_o = (float)Vid_skin_set_selected();
    }
    if (generation != Vid_ui_list_generation()) {
        generation = Vid_ui_list_generation();
        s->shelf_o = (float)Vid_ui_list_selected();
        if (s->shown == VID_PANEL_FILES) {
            s->before  = VID_PANEL_FILES;
            s->changed = now;
            s->reread  = true;
        }
    }

    const int files = Vid_ui_list()->count, rows = Vid_skin_set_count();
    const int selected = Vid_ui_list_selected();
    Vid_ui_list_unlock();
    s->shelf_o = Vid_skin_clamp(p_glide(s->shelf_o, (float)selected, 17.0f), 0.0f, files > 0 ? (float)(files - 1) : 0.0f);
    s->set_o   = Vid_skin_clamp(p_glide(s->set_o, (float)Vid_skin_set_selected(), 17.0f), 0.0f, (float)(rows - 1));
    if (w) {
        const float row = Vid_skin_clamp((float)(int)(v.display_pos_ms / w->unit_ms), 0.0f, (float)(w->rows - 1));
        s->film_o = Vid_skin_clamp(first || !had_film ? row : p_glide(s->film_o, row, 17.0f), 0.0f, (float)(w->rows - 1));
    } /* else it stays: the closed film is still seen while it is folded */
    had_film = w != NULL;

    const bool dim = s->shown == VID_PANEL_PLAYER && Player_view()->state == PLAYER_STATE_PLAYING && !v.is_drag_active
        && !Vid_ui_volume_shown() && now - s->woke > VID_SKIN_DIM_MS;
    s->light = p_step(s->light, dim ? 0.0f : 1.0f, 6.0f, 0.8f);

    if (Player_view()->state == PLAYER_STATE_IDLE || !Player_view()->has_video) s_has_picture = false;
    else if (has_picture && !Player_view()->playback_not_started) s_has_picture = true;
    s->cover = first ? (s_has_picture ? 1.0f : 0.0f) : p_step(s->cover, s_has_picture ? 1.0f : 0.0f, 0.95f, 1.6f);
    if (Vid_ui_volume_shown() || Vid_ui_subtitle_shown()) Draw_set_refresh_needed(true);
}

const VidWatchBand *Vid_skin_list_band(int index)
{
    static const VidWatchBand none;
    const FsListing *list = Vid_ui_list();
    if (index < 0 || index >= list->count || list->entries[index].type == FS_DIR) return &none;
    return Vid_watch_band(Vid_ui_list_path(), list->entries[index].name);
}

const VidWatchBand *Vid_skin_top_band(void)
{
    const VidWatch *w = Vid_watch_current();
    if (w) return Vid_watch_band_of(w);
    return Vid_skin_list_band(Vid_ui_list_selected());
}

void Vid_skin_draw_bottom(void)
{
    if (p_cloth()) Vid_cloth_draw_bottom();
    else Vid_fibre_draw_bottom();
}

void Vid_skin_draw_top(bool right_eye)
{
    if (vid_skin.cover >= 1.0f) return;
    Vid_ui_list_lock();
    if (p_cloth()) Vid_cloth_draw_top(right_eye);
    else Vid_fibre_draw_top(right_eye);
    Vid_ui_list_unlock();
}

bool Vid_skin_film_visible(void)
{
    return vid_skin.cover >= 1.0f;
}

void Vid_skin_release_targets(void)
{
    Vid_fibre_release_target();
}

void Vid_skin_exit(void)
{
    Vid_watch_flush();
    Vid_cloth_exit();
    Vid_fibre_exit();
}
