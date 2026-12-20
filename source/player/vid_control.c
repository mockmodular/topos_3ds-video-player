#include "vid_lifetime.h"
#include "vid_playback.h"
#include "vid_pipeline.h"
#include "vid_control.h"
#include "vid_sync.h"
#include "video_player.h"
#include "vid_seek_internal.h"
#include "system/util/err_types.h"
#include <3ds.h>
#include <stdlib.h>
#include <string.h>

static LightLock control_lock;
static Vid_file *pending;
static PlayerEvent notification;
static bool stop_requested;
static Thread renderer;
static PlayerView readers[2], published;
static uint32_t revision, seen[2];
static unsigned scene;

void Player_control_init(void)
{
    LightLock_Init(&control_lock);
    renderer = threadGetCurrent();
    notification = PLAYER_NO_EVENT;
    stop_requested = false;
    revision = 1;
    scene = 0;
    memset(seen, 0, sizeof(seen));
    memset(readers, 0, sizeof(readers));
    memset(&published, 0, sizeof(published));
}

Vid_file *Player_take_request(void)
{
    LightLock_Lock(&control_lock);
    Vid_file *file = pending;
    if(file)
    {
        Vid_begin_session();
        stop_requested = false;
    }
    pending = NULL;
    LightLock_Unlock(&control_lock);
    return file;
}

void Player_control_exit(void)
{
    free(pending);
    pending = NULL;
}

void Player_set_file(const Vid_file *file)
{
    LightLock_Lock(&control_lock);
    memset(&published, 0, sizeof(published));
    if(file)
    {
        published.session_id = Vid_session_id();
        strcpy(published.name, file->name);
        strcpy(published.directory, file->directory);
    }
    ++revision;
    LightLock_Unlock(&control_lock);
}

static bool command(uint32_t event, Queue_option flags)
{
    return Util_queue_add(Vid_channel(VID_CONTROL), event, NULL,
                          QUEUE_OP_TIMEOUT_US, flags) == DEF_SUCCESS;
}

bool Player_open(const char *filename, const char *directory)
{
    if(!filename || !*filename || !directory)
        return false;
    if(!strncmp(directory, "sdmc:", 5))
        directory += 5;
    size_t n = strlen(directory);
    bool slash = !n || directory[n-1] != '/';
    if(n + slash >= MAX_PATH_LENGTH || strlen(filename) >= MAX_FILE_NAME_LENGTH)
        return false;
    Vid_file *file = calloc(1, sizeof(*file));
    if(!file)
        return false;
    strcpy(file->name, filename);
    memcpy(file->directory, directory, n);
    if(slash)
        file->directory[n] = '/';

    // Never wait for a queue slot while holding the mailbox lock.
    LightLock_Lock(&control_lock);
    bool ok = pending || Util_queue_add(Vid_channel(VID_CONTROL),
        DECODE_THREAD_PLAY_REQUEST, NULL, 0, QUEUE_OPTION_SEND_TO_FRONT) == DEF_SUCCESS;
    if(ok)
    {
        free(pending);
        pending = file;
        notification = PLAYER_NO_EVENT;
    }
    LightLock_Unlock(&control_lock);
    if(!ok)
        free(file);
    return ok;
}

void Player_toggle(void)
{
    // Interpret consecutive taps in order, on the controller thread.
    command(Vid_tag(Vid_session_id(), DECODE_THREAD_TOGGLE_REQUEST), QUEUE_OPTION_NONE);
}

void Player_stop(void)
{
    LightLock_Lock(&control_lock);
    free(pending);
    pending = NULL;
    notification = PLAYER_NO_EVENT;
    stop_requested = true;
    uint32_t id = Vid_session_id();
    LightLock_Unlock(&control_lock);
    command(Vid_tag(id, DECODE_THREAD_ABORT_REQUEST), QUEUE_OPTION_SEND_TO_FRONT);
}

static uint32_t home_session;

bool Player_home_pause(void)
{
    home_session = Vid_session_id();
    if(!command(Vid_tag(home_session, DECODE_THREAD_PAUSE_REQUEST), QUEUE_OPTION_NONE))
        return false;
    while(home_session == Vid_session_id() && Vid_pipeline_running() &&
          (Player_phase() == PLAYER_STATE_PREPARE_PLAYING || Player_phase() == PLAYER_STATE_PLAYING))
        Util_sleep(10000);
    return true;
}

void Player_home_resume(void)
{
    command(Vid_tag(home_session, DECODE_THREAD_RESUME_REQUEST), QUEUE_OPTION_NONE);
}

static void capture_metadata(PlayerView *view)
{
    const Media_v_info *vi = &vid_player.video_info[EYE_LEFT];
    bool visible = vi->is_av1_codec && vi->width && vi->height;
    view->width = visible ? vi->width : vi->codec_width;
    view->height = visible ? vi->height : vi->codec_height;
    view->framerate = vi->framerate;
    view->sar_width = vi->sar_width;
    view->sar_height = vi->sar_height;
    view->has_video = vid_player.num_of_video_tracks != 0;
    view->is_sbs_3d = vid_player.is_sbs_3d;
    view->hardware_decode = (vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING) != 0;
    view->hardware_conversion = (vid_player.sub_state & PLAYER_SUB_STATE_HW_CONVERSION) != 0;
    memcpy(view->video_codec, vi->short_format_name, sizeof(view->video_codec));
    uint8_t track = vid_player.active_audio_track;
    if(track >= DEF_DECODER_MAX_AUDIO_TRACKS)
        track = 0;
    memcpy(view->audio_codec, vid_player.audio_info[track].short_format_name, sizeof(view->audio_codec));
}

void Player_refresh_metadata(void)
{
    LightLock_Lock(&control_lock);
    capture_metadata(&published);
    ++revision;
    LightLock_Unlock(&control_lock);
}

void Player_scene_changed(bool light_bottom)
{
    // A wake request survives a subsequent change before the UI polls.
    __atomic_fetch_or(&scene, light_bottom ? PLAYER_SCENE_WAKE : PLAYER_SCENE_CHANGED, __ATOMIC_RELEASE);
}

PlayerScene Player_take_scene(void)
{
    unsigned flags = __atomic_exchange_n(&scene, PLAYER_SCENE_NONE, __ATOMIC_ACQUIRE);
    if(flags & PLAYER_SCENE_WAKE)
        return PLAYER_SCENE_WAKE;
    return flags ? PLAYER_SCENE_CHANGED : PLAYER_SCENE_NONE;
}

void Player_notify(PlayerEvent event)
{
    LightLock_Lock(&control_lock);
    if(event == PLAYER_OPENED)
        capture_metadata(&published);
    // An in-flight open may finish after the UI has already stopped it.
    if(!pending && !stop_requested)
        notification = event;
    ++revision;
    LightLock_Unlock(&control_lock);
}

PlayerEvent Player_poll_event(void)
{
    LightLock_Lock(&control_lock);
    PlayerEvent event = notification;
    notification = PLAYER_NO_EVENT;
    LightLock_Unlock(&control_lock);
    return event;
}

static unsigned reader(void)
{
    return threadGetCurrent() == renderer ? 0 : 1;
}

const PlayerView *Player_view(void)
{
    return &readers[reader()];
}

void Player_capture(void)
{
    unsigned slot = reader();
    PlayerView *view = &readers[slot];
    LightLock_Lock(&control_lock);
    if(seen[slot] != revision)
    {
        seen[slot] = revision;
        *view = published;
    }
    // Keep the file identity fixed while sampling readiness and its clock.
    PlaybackState state = Playback_read();
    view->state = state.phase;
    view->user_playback_paused = state.paused;
    view->playback_not_started = !VidSeekEngine_started();
    VidTimeline time = Vid_timeline();
    view->media_current_pos = time.position;
    view->media_duration = time.duration;
    view->buffer_progress = time.progress;
    LightLock_Unlock(&control_lock);
    view->settings = Vid_settings_read();
}
