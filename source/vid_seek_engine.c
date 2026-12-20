#include "vid_pipeline.h"
#include "vid_sync.h"
#include "vid_seek_engine.h"
#include "vid_seekbar.h"
#include "vid_state.h"
#include "system/util/err_types.h"
#include <math.h>

// One wakeup per pending target. Never wait for queue space while holding the lock.
typedef enum { PREVIEW_NONE, PREVIEW_KEY, PREVIEW_FREE, PREVIEW_TOUCH } Preview;
typedef struct {
    double preview, target;
    uint64_t started;
    Preview kind;
    int direction;
    bool selected, pending, posted;
} SeekRequest;

static LightLock lock;
static SeekRequest request;

void VidSeekEngine_init(void)
{
    LightLock_Init(&lock);
    VidSeekEngine_reset();
}

void VidSeekEngine_reset(void)
{
    LightLock_Lock(&lock);
    request = (SeekRequest){0};
    LightLock_Unlock(&lock);
}

static bool playable(void)
{
    return Vid_timeline().duration > 0 && !vid_player.playback_not_started &&
           vid_player.state != PLAYER_STATE_IDLE && vid_player.state != PLAYER_STATE_PREPARE_PLAYING;
}

static double clamp_time(double ms)
{
    double duration = Vid_timeline().duration;
    return ms < 0 ? 0 : ms > duration ? duration : ms;
}

static bool busy(void)
{
    return vid_player.state == PLAYER_STATE_SEEKING || vid_player.state == PLAYER_STATE_PREPARE_SEEKING;
}

static void post_locked(void)
{
    if(!request.pending || request.posted || !playable() || vid_player.state == PLAYER_STATE_PREPARE_SEEKING)
        return;
    if(Util_queue_add(Vid_channel(VID_CONTROL), DECODE_THREAD_SEEK_REQUEST,
        NULL, 0, QUEUE_OPTION_SEND_TO_FRONT | QUEUE_OPTION_DO_NOT_ADD_IF_EXIST) == DEF_SUCCESS)
        request.posted = true;
}

void VidSeekEngine_retry(void)
{
    LightLock_Lock(&lock);
    if(request.pending && !request.posted && (!request.started || osGetTime() >= request.started + 100))
        post_locked();
    LightLock_Unlock(&lock);
}

bool VidSeekEngine_take(double *target)
{
    LightLock_Lock(&lock);
    bool accepted = request.pending && request.posted && playable() &&
                    vid_player.state != PLAYER_STATE_PREPARE_SEEKING;
    request.posted = false;
    if(accepted)
    {
        *target = request.target;
        request.pending = false;
        request.started = osGetTime();
    }
    LightLock_Unlock(&lock);
    return accepted;
}

void VidSeekEngine_mark_playback_started(void)
{
    vid_player.playback_not_started = false;
}

void VidSeekEngine_mark_playback_not_started(void)
{
    vid_player.playback_not_started = true;
}

void VidSeekEngine_select_bar(bool selected)
{
    LightLock_Lock(&lock);
    bool changed = request.selected != selected;
    request.selected = selected;
    if(!selected && request.kind == PREVIEW_TOUCH)
        request.kind = PREVIEW_NONE;
    LightLock_Unlock(&lock);
    if(changed)
        Draw_set_refresh_needed(true);
}

bool VidSeekEngine_bar_selected(void)
{
    LightLock_Lock(&lock);
    bool result = request.selected;
    LightLock_Unlock(&lock);
    return result;
}

void VidSeekEngine_cancel_kbd_preview(void)
{
    LightLock_Lock(&lock);
    bool changed = request.kind != PREVIEW_NONE;
    request.kind = PREVIEW_NONE;
    LightLock_Unlock(&lock);
    if(changed)
        Draw_set_refresh_needed(true);
}

static bool preview(Preview kind, double ms)
{
    LightLock_Lock(&lock);
    bool ok = playable() && isfinite(ms);
    request.kind = ok ? kind : PREVIEW_NONE;
    if(ok)
        request.preview = clamp_time(ms);
    LightLock_Unlock(&lock);
    Draw_set_refresh_needed(true);
    return ok;
}

static bool commit(Preview kind)
{
    LightLock_Lock(&lock);
    bool ok = request.kind == kind && playable();
    if(request.kind == kind)
        request.kind = PREVIEW_NONE;
    if(ok)
    {
        request.target = request.preview;
        request.pending = true;
        if(!busy())
            post_locked();
    }
    LightLock_Unlock(&lock);
    Draw_set_refresh_needed(true);
    return ok;
}

static void step(int direction)
{
    double delta = direction * 1000.0 * Vid_settings_read().seek_duration;
    LightLock_Lock(&lock);
    if(playable())
    {
        if(request.kind != PREVIEW_KEY || request.direction != direction)
        {
            bool use_target = request.pending || busy() ||
                (vid_player.state == PLAYER_STATE_BUFFERING &&
                 (vid_player.sub_state & PLAYER_SUB_STATE_POST_SEEK_BUFFERING));
            request.preview = use_target ? request.target : Vid_timeline().position;
        }
        request.preview = clamp_time(request.preview + delta);
        request.direction = direction;
        request.kind = PREVIEW_KEY;
    }
    else
        request.kind = PREVIEW_NONE;
    LightLock_Unlock(&lock);
    Draw_set_refresh_needed(true);
}

void VidSeekEngine_on_bar_drag(int16_t x)
{
    preview(PREVIEW_TOUCH, VidSeekBar_touch_x_to_pos(x, Vid_timeline().duration));
}

void VidSeekEngine_on_bar_commit(void) { commit(PREVIEW_TOUCH); }
void VidSeekEngine_on_kbd_lr_preview_fwd(void) { step(1); }
void VidSeekEngine_on_kbd_lr_preview_back(void) { step(-1); }
bool VidSeekEngine_on_kbd_lr_release(void) { return commit(PREVIEW_KEY); }
bool VidSeekEngine_preview_to(double ms) { return preview(PREVIEW_FREE, ms); }
bool VidSeekEngine_preview_commit(void) { return commit(PREVIEW_FREE); }

VidSeekEngineView VidSeekEngine_get_view(void)
{
    VidSeekEngineView view;
    LightLock_Lock(&lock);
    VidTimeline time = Vid_timeline();
    view.duration_ms = time.duration;
    view.is_seeking = busy() || request.pending;
    view.is_drag_active = request.selected || request.kind != PREVIEW_NONE;
    view.display_pos_ms = view.is_drag_active ? request.preview :
                          view.is_seeking ? request.target : time.position;
    LightLock_Unlock(&lock);
    return view;
}
