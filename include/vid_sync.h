#if !defined(DEF_VID_SYNC_HPP)
#define DEF_VID_SYNC_HPP

#include "vid_state.h"

// Call reset after the converter has stopped publishing old frames.
void Vid_reset_texture_queue(bool keep_screen);
bool Vid_commit_texture_draw(uint32_t generation, const uint8_t* released, uint8_t* image);

// Each index has one writer during playback. Read each once across ring wrap.
uint8_t Vid_texture_depth(uint8_t eye);

// Timeout only covers missed signals and changes to available memory.
#define VID_RAW_SPACE_TIMEOUT_US 20000ULL
bool Vid_audio_low(void);
void Vid_init_desync_data(void);
/** Recompute audio_current_pos from the speaker queue now (cheap, lock-free).
 *  Returns false if there is no audio in the speaker queue: the clock stands still
 *  (no audio track, or the audio ended before the video) and must not steer the video. */
bool Vid_refresh_audio_current_pos(void);
/** How long (ms) to wait before flipping to the next frame when playback (re)starts now. */
double Vid_get_first_flip_delay(Vid_eye eye_index);
void Vid_update_video_delay(Vid_eye eye_index);
/** Queue a control message (abort request / abort reply) that must not be lost.
 *  A full queue is retried (each try already waits QUEUE_OP_TIMEOUT_US) instead of
 *  giving up; other errors (queue deleted) are returned so the caller does not wait
 *  for a reply to a message that was never sent. */
uint32_t Vid_queue_add_control(Queue_data* queue, uint32_t event_id, Queue_option option);
void Vid_update_decoding_delay(double decoding_time, double* total_delay, Vid_eye eye_index);

#endif //!defined(DEF_VID_SYNC_HPP)
