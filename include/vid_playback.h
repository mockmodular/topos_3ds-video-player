#pragma once
#include "vid_player.h"

// Publication is a single 32-bit operation, including intent and phase.
typedef struct {
    Vid_player_main_state phase;
    bool paused, home, buffering_after_seek;
} PlaybackState;

PlaybackState Playback_read(void);
Vid_player_main_state Player_phase(void);
bool Playback_paused(void);
void Playback_reset(void);
void Player_transition(Vid_player_main_state next);
bool Player_apply_pause(bool paused);
void Playback_home(bool away);
void Player_finish_wait(void);
void Playback_end(void);
