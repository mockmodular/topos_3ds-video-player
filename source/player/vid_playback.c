#include "vid_playback.h"
#include "vid_pipeline.h"
#include "video_player.h"
#include "system/draw/draw.h"
#include "system/util/speaker.h"

// Only the controller mutates this word. The speaker can be stopped for three
// independent reasons: the user, HOME, or a temporary buffering/seek barrier.
enum { PHASE_MASK = 255, USER_PAUSED = 256, HOME_PAUSED = 512, AFTER_SEEK = 1024 };
static uint32_t published_state;

PlaybackState Playback_read(void)
{
    uint32_t value = __atomic_load_n(&published_state, __ATOMIC_ACQUIRE);
    return (PlaybackState){ (Vid_player_main_state)(value & PHASE_MASK),
                            (value & USER_PAUSED) != 0, (value & HOME_PAUSED) != 0,
                            (value & AFTER_SEEK) != 0 };
}

Vid_player_main_state Player_phase(void)
{
    return Playback_read().phase;
}

bool Playback_paused(void)
{
    return Playback_read().paused;
}

static void publish(PlaybackState s)
{
    uint32_t value = s.phase | (s.paused ? USER_PAUSED : 0) | (s.home ? HOME_PAUSED : 0) |
                     (s.buffering_after_seek ? AFTER_SEEK : 0);
    __atomic_store_n(&published_state, value, __ATOMIC_RELEASE);
    Draw_set_refresh_needed(true);
}

void Playback_reset(void)
{
    publish((PlaybackState){ .phase = PLAYER_STATE_IDLE, .paused = true });
}

void Player_transition(Vid_player_main_state next)
{
    PlaybackState s = Playback_read();
    s.buffering_after_seek = next == PLAYER_STATE_BUFFERING && s.phase == PLAYER_STATE_SEEKING;
    if(next == PLAYER_STATE_IDLE || next == PLAYER_STATE_PREPARE_PLAYING)
        s.paused = next == PLAYER_STATE_IDLE;
    if(next == PLAYER_STATE_PLAYING && s.home)
    {
        Util_speaker_pause(DEF_VID_SPEAKER_SESSION_ID);
        s.phase = PLAYER_STATE_PAUSE;
    }
    else
        s.phase = next;
    publish(s);
}

static void apply_intent(PlaybackState s)
{
    if(s.phase == PLAYER_STATE_PLAYING && (s.paused || s.home))
    {
        Util_speaker_pause(DEF_VID_SPEAKER_SESSION_ID);
        s.phase = PLAYER_STATE_PAUSE;
    }
    else if(s.phase == PLAYER_STATE_PAUSE && !s.paused && !s.home)
    {
        Util_speaker_resume(DEF_VID_SPEAKER_SESSION_ID);
        s.phase = PLAYER_STATE_PLAYING;
        Vid_wake_converter();
    }
    publish(s);
}

bool Player_apply_pause(bool paused)
{
    PlaybackState s = Playback_read();
    if(s.phase == PLAYER_STATE_IDLE || s.phase == PLAYER_STATE_PREPARE_PLAYING || s.paused == paused)
        return false;
    s.paused = paused;
    apply_intent(s);
    return true;
}

void Playback_home(bool away)
{
    PlaybackState s = Playback_read();
    s.home = away;
    apply_intent(s);
}

void Player_finish_wait(void)
{
    PlaybackState s = Playback_read();
    if(s.phase != PLAYER_STATE_BUFFERING && s.phase != PLAYER_STATE_SEEKING) return;
    s.buffering_after_seek = false;
    s.phase = PLAYER_STATE_PAUSE;
    apply_intent(s);
}

void Playback_end(void)
{
    PlaybackState s = Playback_read();
    s.paused = true;
    s.buffering_after_seek = false;
    s.phase = PLAYER_STATE_PAUSE;
    publish(s);
}
