#include "vid_conveyor.h"
#include "vid_lifetime.h"
#include "vid_playback.h"
#include "vid_pipeline.h"
#include "vid_sync.h"
#include "vid_seek_internal.h"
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
static uint32_t ready_session;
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
    return Vid_timeline().duration > 0 && VidSeekEngine_started() &&
           Player_phase() != PLAYER_STATE_IDLE && Player_phase() != PLAYER_STATE_PREPARE_PLAYING;
}

static double clamp_time(double ms)
{
    double duration = Vid_timeline().duration;
    return ms < 0 ? 0 : ms > duration ? duration : ms;
}

static bool busy(void)
{
    return Player_phase() == PLAYER_STATE_SEEKING || Player_phase() == PLAYER_STATE_PREPARE_SEEKING;
}

static void post_locked(void)
{
    if(!request.pending || request.posted || !playable() || Player_phase() == PLAYER_STATE_PREPARE_SEEKING)
        return;
    if(VidConveyor_command(DECODE_THREAD_SEEK_REQUEST, Vid_session_id()))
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
                    Player_phase() != PLAYER_STATE_PREPARE_SEEKING;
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

bool VidSeekEngine_take_pending(double *target)
{
    LightLock_Lock(&lock);
    bool accepted = request.pending && playable();
    if(accepted)
    {
        *target = request.target;
        request.pending = false;
        request.posted = false;
        request.started = osGetTime();
    }
    LightLock_Unlock(&lock);
    return accepted;
}

bool VidSeekEngine_started(void)
{
    return __atomic_load_n(&ready_session, __ATOMIC_ACQUIRE) == Vid_session_id();
}

void VidSeekEngine_mark_playback_started(uint32_t session)
{
    LightLock_Lock(&lock);
    if(session == Vid_session_id())
        __atomic_store_n(&ready_session, session, __ATOMIC_RELEASE);
    LightLock_Unlock(&lock);
}

void VidSeekEngine_mark_playback_not_started(void)
{
    LightLock_Lock(&lock);
    __atomic_store_n(&ready_session, 0, __ATOMIC_RELEASE);
    LightLock_Unlock(&lock);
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
            PlaybackState state = Playback_read();
            bool use_target = request.pending || state.buffering_after_seek ||
                state.phase == PLAYER_STATE_SEEKING || state.phase == PLAYER_STATE_PREPARE_SEEKING;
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

void VidSeekEngine_on_bar_drag(double pos_ms)
{
    preview(PREVIEW_TOUCH, pos_ms);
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
