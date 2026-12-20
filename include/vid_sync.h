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
void Vid_frames_init(void);
uint32_t Vid_frame_generation(void);
uint8_t Vid_frame_read_slot(uint8_t eye);
uint8_t Vid_frame_write_slot(uint8_t eye);
void Vid_publish_frame(uint8_t slot, uint8_t eye, double pts, bool stereo);
double Vid_front_pts(uint8_t eye);
void Vid_set_preview_pending(bool pending);
bool Vid_preview_pending(void);

void Vid_clock_init(void);
void Vid_clock_format(uint32_t rate, uint32_t channels);
void Vid_clock_reset(double position);
uint32_t Vid_clock_enqueue(const uint8_t *pcm, uint32_t bytes, double end);
bool Vid_clock_sample(double *position);
typedef struct { double position, duration, progress; } VidTimeline;
VidTimeline Vid_timeline(void);
void Vid_timeline_open(double duration);
void Vid_timeline_update(bool ended);
void Vid_timeline_video(uint8_t eye, double position);
void Vid_timeline_progress(double percent);
double Vid_get_first_flip_delay(Vid_eye eye, double frame);
double Vid_next_flip(double now, double previous, double frame, double delay);
double Vid_schedule_frame(Vid_eye eye, double now, double previous, double frame);

#endif //!defined(DEF_VID_SYNC_HPP)
