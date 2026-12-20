#pragma once
#include <stdbool.h>
#include <stdint.h>

// The controller publishes a complete target before starting the reader or
// entering SEEKING. A worker never combines positions from different requests.
typedef struct {
    double target_ms, demux_ms;
    uint8_t retries;
} VidSeekPlan;
void Vid_progress_init(void);
void Vid_publish_seek_plan(VidSeekPlan plan);
VidSeekPlan Vid_seek_plan(void);
void Vid_note_seek_progress(void);
uint32_t Vid_seek_progress(void);

bool Vid_input_ended(void);
void Vid_set_input_ended(bool value);
void Vid_audio_submitted(void);
void Vid_audio_finished(void);
uint32_t Vid_audio_pending(void);
bool Vid_converting(void);
void Vid_mark_converting(bool active);
void Vid_drain_reset(void);
void Vid_drain_request(void);
void Vid_drain_finish(void);
uint8_t Vid_drain_state(void);
