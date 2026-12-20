#include "vid_control.h"
#include "video_player.h"
#include "system/util/speaker.h"
#include "vid_seek_engine.h"
#include "vid_texture.h"
#include "vid_screen.h"
#include "vid_worker.h"
#include "system/util/err_types.h"
#include <3ds.h>
#include <stdlib.h>
#include <string.h>

static LightLock control_lock;
static Vid_file *pending;
static PlayerEvent notification;
static Thread renderer;
static PlayerView readers[2], published;
static uint32_t revision, seen[2];

void Player_control_init(void)
{
    LightLock_Init(&control_lock);
    renderer = threadGetCurrent();
    notification = PLAYER_NO_EVENT;
    revision = 1;
    memset(seen, 0, sizeof(seen));
    memset(readers, 0, sizeof(readers));
    memset(&published, 0, sizeof(published));
}

Vid_file *Player_take_request(void)
{
    LightLock_Lock(&control_lock);
    Vid_file *file = pending;
    pending = NULL;
    LightLock_Unlock(&control_lock);
    return file;
}

void Player_control_exit(void)
{
    free(Player_take_request());
}

void Player_set_file(const Vid_file *file)
{
    LightLock_Lock(&control_lock);
    if(file)
        vid_player.file = *file;
    else
        memset(&vid_player.file, 0, sizeof(vid_player.file));
    memset(&published, 0, sizeof(published));
    ++revision;
    LightLock_Unlock(&control_lock);
}

static bool command(uint32_t event, Queue_option flags)
{
    return Util_queue_add(&vid_player.decode_thread_command_queue, event, NULL,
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
    bool ok = pending || Util_queue_add(&vid_player.decode_thread_command_queue,
        DECODE_THREAD_PLAY_REQUEST, NULL, 0, QUEUE_OPTION_SEND_TO_FRONT) == DEF_SUCCESS;
    if(ok)
    {
        free(pending);
        pending = file;
        notification = PLAYER_NO_EVENT;
        vid_player.user_playback_paused = false;
        VidSeekEngine_mark_playback_not_started();
    }
    LightLock_Unlock(&control_lock);
    if(!ok)
        free(file);
    return ok;
}

void Player_toggle(void)
{
    Vid_player_main_state state = vid_player.state;
    if(state == PLAYER_STATE_IDLE)
    {
        if(vid_player.file.name[0] && command(DECODE_THREAD_PLAY_REQUEST, QUEUE_OPTION_DO_NOT_ADD_IF_EXIST))
        {
            vid_player.user_playback_paused = false;
            VidSeekEngine_mark_playback_not_started();
        }
        return;
    }
    if(state == PLAYER_STATE_PREPARE_PLAYING)
        return;
    bool pause = state == PLAYER_STATE_PLAYING ||
        (state != PLAYER_STATE_PAUSE && (vid_player.sub_state & PLAYER_SUB_STATE_RESUME_LATER));
    if(command(pause ? DECODE_THREAD_PAUSE_REQUEST : DECODE_THREAD_RESUME_REQUEST,
               QUEUE_OPTION_DO_NOT_ADD_IF_EXIST))
        vid_player.user_playback_paused = pause;
}

void Player_stop(void)
{
    command(DECODE_THREAD_ABORT_REQUEST, QUEUE_OPTION_SEND_TO_FRONT);
}

bool Player_home_pause(void)
{
    bool resume = vid_player.state == PLAYER_STATE_PREPARE_PLAYING ||
                  vid_player.state == PLAYER_STATE_PLAYING ||
                  (vid_player.sub_state & PLAYER_SUB_STATE_RESUME_LATER);
    if(!command(DECODE_THREAD_PAUSE_REQUEST, QUEUE_OPTION_NONE))
        return false;
    while(vid_player.state == PLAYER_STATE_PREPARE_PLAYING || vid_player.state == PLAYER_STATE_PLAYING)
        Util_sleep(10000);
    return resume;
}

void Player_home_resume(void)
{
    command(DECODE_THREAD_RESUME_REQUEST, QUEUE_OPTION_NONE);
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

void Player_notify(PlayerEvent event)
{
    LightLock_Lock(&control_lock);
    if(event == PLAYER_OPENED)
        capture_metadata(&published);
    if(!pending)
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
        strcpy(view->name, vid_player.file.name);
        strcpy(view->directory, vid_player.file.directory);
    }
    LightLock_Unlock(&control_lock);
    view->settings = Vid_settings_read();
    view->state = __atomic_load_n(&vid_player.state, __ATOMIC_ACQUIRE);
    view->user_playback_paused = vid_player.user_playback_paused;
    view->playback_not_started = vid_player.playback_not_started;
    view->media_current_pos = vid_player.media_current_pos;
    view->media_duration = vid_player.media_duration;
    view->buffer_progress = vid_player.buffer_progress;

}

bool Player_linear_filter(void)
{
    return Vid_effective_use_linear_texture_filter(EYE_LEFT);
}

void Player_draw_thumbnail(void)
{
    if(vid_player.state == PLAYER_STATE_IDLE ||
       Util_sync_lock(&vid_player.texture_init_free_lock, 0) != DEF_SUCCESS)
        return;
    uint8_t draw = __atomic_load_n(&vid_player.next_draw_index[EYE_LEFT], __ATOMIC_ACQUIRE);
    uint8_t index = draw ? draw - 1 : VIDEO_BUFFERS - 1;
    Large_image *image = &vid_player.large_image[index][EYE_LEFT];
    const Media_v_info *vi = &vid_player.video_info[EYE_LEFT];
    double zoom = vid_player.video_zoom[EYE_LEFT];
    Vid_large_texture_draw(image, vid_player.video_x_offset[EYE_LEFT] - 36.0,
        vid_player.video_y_offset[EYE_LEFT] - 240.0,
        image->image_width * vi->sar_width * zoom, image->image_height * vi->sar_height * zoom);
    Util_sync_unlock(&vid_player.texture_init_free_lock);
}

void Player_refresh_layout(void)
{
    /* 上屏呈现尺寸与 `VID_PLAYER_TOP_FIT_*` 一致（与底屏亮灭无关）。 */
    uint32_t i;
    uint8_t  bi;

    for (i = 0; i < EYE_MAX; i++)
        Vid_fit_to_screen(VID_PLAYER_TOP_FIT_W, VID_PLAYER_TOP_FIT_H, (Vid_eye)i);
    for (bi = 0; bi < VIDEO_BUFFERS; bi++)
        for (i = 0; i < EYE_MAX; i++)
            Vid_large_texture_set_filter(&vid_player.large_image[bi][i], Vid_effective_use_linear_texture_filter(i));
}

// The decoder thread alone advances the playback state. During buffering or
// seeking, pause/resume changes the intent without starting an empty speaker.
void Player_transition(Vid_player_main_state next)
{
    __atomic_store_n(&vid_player.state, next, __ATOMIC_RELEASE);
}

bool Player_apply_pause(bool paused)
{
    Vid_player_main_state state = vid_player.state;
    if(state == PLAYER_STATE_IDLE || state == PLAYER_STATE_PREPARE_PLAYING ||
       state == (paused ? PLAYER_STATE_PAUSE : PLAYER_STATE_PLAYING))
        return false;
    if(state == PLAYER_STATE_PLAYING || state == PLAYER_STATE_PAUSE)
    {
        if(paused)
            Util_speaker_pause(DEF_VID_SPEAKER_SESSION_ID);
        else
            Util_speaker_resume(DEF_VID_SPEAKER_SESSION_ID);
        Player_transition(paused ? PLAYER_STATE_PAUSE : PLAYER_STATE_PLAYING);
        if(!paused)
            LightEvent_Signal(&vid_player.convert_wakeup_event);
    }
    else if(paused)
        vid_player.sub_state &= ~PLAYER_SUB_STATE_RESUME_LATER;
    else
        vid_player.sub_state |= PLAYER_SUB_STATE_RESUME_LATER;
    return true;
}

void Player_finish_wait(void)
{
    bool resume = (vid_player.sub_state & PLAYER_SUB_STATE_RESUME_LATER) &&
                  !vid_player.user_playback_paused;
    vid_player.sub_state &= ~PLAYER_SUB_STATE_RESUME_LATER;
    if(resume)
        Util_speaker_resume(DEF_VID_SPEAKER_SESSION_ID);
    Player_transition(resume ? PLAYER_STATE_PLAYING : PLAYER_STATE_PAUSE);
}
