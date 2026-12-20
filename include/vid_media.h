#pragma once
#include "vid_state.h"

// Private to playback. Read only on the controller or an active worker.
// Workers are stopped before a reopen or reset. The UI uses PlayerView.
typedef struct VidFrameBackend VidFrameBackend;
typedef struct {
    uint8_t use_hw_color_conversion, num_of_threads;
    bool use_multi_threaded_decoding, is_sbs_3d;
    Vid_player_sub_state sub_state;
    uint8_t num_of_video_tracks, num_of_audio_tracks, active_audio_track;
    double video_frametime[EYE_MAX];
    Media_v_info video_info[EYE_MAX];
    const VidFrameBackend *backend[EYE_MAX];
    Media_a_info audio_info[DEF_DECODER_MAX_AUDIO_TRACKS];
} VidMediaInfo;
const VidMediaInfo *Vid_media_info(void) __attribute__((const));
void Vid_media_init(void);
bool Vid_media_has_video(void);
double Vid_media_duration_ms(void);
void Vid_log_media_info(void);

// Controller thread only. Reopen preserves track selection and texture allocations.
bool Vid_media_open(const Vid_file *file);
bool Vid_media_reopen(const Vid_file *file);
void Vid_media_close(void);
void Vid_media_reset(void);
