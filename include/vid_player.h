#pragma once
#include <stdint.h>
#include "vid_settings.h"
#include <stdbool.h>

// Match the watch record's end tolerance. Early EOF alone does not mean a
// truncated movie reached the advertised duration.
static inline bool Player_near_end(double position, double duration)
{
    return duration > 0 && position >= duration - 1500.0;
}

typedef enum
{
	PLAYER_STATE_IDLE,
	PLAYER_STATE_PREPARE_PLAYING,
	PLAYER_STATE_PLAYING,
	PLAYER_STATE_PAUSE,
	PLAYER_STATE_BUFFERING,
	PLAYER_STATE_PREPARE_SEEKING,
	PLAYER_STATE_SEEKING,
} Vid_player_main_state;

// UI commands. Directory may include sdmc: and a trailing slash.
bool Player_open(const char *filename, const char *directory);
void Player_toggle(void);
void Player_stop(void);
bool Player_home_pause(void);
void Player_home_resume(void);

typedef enum { PLAYER_NO_EVENT, PLAYER_OPENED, PLAYER_ERROR } PlayerEvent;
PlayerEvent Player_poll_event(void);
// Consumed by the input loop. Multiple changes may arrive between polls.
typedef enum { PLAYER_SCENE_NONE, PLAYER_SCENE_CHANGED, PLAYER_SCENE_WAKE } PlayerScene;
PlayerScene Player_take_scene(void);

// Each UI reader has a stable view until its next tick. No texture or codec handles.
typedef struct {
    uint32_t session_id; // Changes even if a reader misses IDLE between two opens.
    VidSettings settings;
    Vid_player_main_state state;
    double media_current_pos, media_duration, buffer_progress;
    bool user_playback_paused, playback_not_started;
    char name[256], directory[8192];
    char audio_codec[16], video_codec[16];
    uint32_t width, height;
    double framerate, sar_width, sar_height;
    bool has_video, is_sbs_3d, hardware_decode, hardware_conversion;
} PlayerView;

const PlayerView *Player_view(void);
void Player_capture(void);
