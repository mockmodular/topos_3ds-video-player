#pragma once
#include "vid_player.h"
#include "vid_state.h"

// Internal lifecycle and decoder side of the command mailbox.
void Player_control_init(void);
void Player_control_exit(void);
Vid_file *Player_take_request(void);
void Player_set_file(const Vid_file *file);
void Player_notify(PlayerEvent event);
void Player_transition(Vid_player_main_state next);
bool Player_apply_pause(bool paused);
void Player_finish_wait(void);
