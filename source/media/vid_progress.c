#include "vid_state.h"

static LightLock plan_lock;
static VidSeekPlan target;
static uint32_t video_progress, audio_pending;
static bool input_ended, converting;
static uint8_t drain;

void Vid_progress_init(void)
{
    LightLock_Init(&plan_lock);
    target = (VidSeekPlan){0};
    video_progress = audio_pending = 0;
    input_ended = converting = false;
    drain = VID_DRAIN_NONE;
}

void Vid_publish_seek_plan(VidSeekPlan plan)
{
    LightLock_Lock(&plan_lock);
    target = plan;
    LightLock_Unlock(&plan_lock);
}

VidSeekPlan Vid_seek_plan(void)
{
    LightLock_Lock(&plan_lock);
    VidSeekPlan plan = target;
    LightLock_Unlock(&plan_lock);
    return plan;
}

// Only changes matter, including across wraparound.
void Vid_note_seek_progress(void) { __atomic_add_fetch(&video_progress, 1u, __ATOMIC_RELAXED); }
uint32_t Vid_seek_progress(void) { return __atomic_load_n(&video_progress, __ATOMIC_RELAXED); }

bool Vid_input_ended(void) { return __atomic_load_n(&input_ended, __ATOMIC_ACQUIRE); }
void Vid_set_input_ended(bool value) { __atomic_store_n(&input_ended, value, __ATOMIC_RELEASE); }

// Include time in the queue and in the consumer, until handed to the speaker.
void Vid_audio_submitted(void) { __atomic_add_fetch(&audio_pending, 1u, __ATOMIC_SEQ_CST); }
void Vid_audio_finished(void) { __atomic_sub_fetch(&audio_pending, 1u, __ATOMIC_SEQ_CST); }
uint32_t Vid_audio_pending(void) { return __atomic_load_n(&audio_pending, __ATOMIC_SEQ_CST); }

bool Vid_converting(void) { return __atomic_load_n(&converting, __ATOMIC_ACQUIRE); }
void Vid_mark_converting(bool active) { __atomic_store_n(&converting, active, __ATOMIC_SEQ_CST); }

void Vid_drain_reset(void) { __atomic_store_n(&drain, VID_DRAIN_NONE, __ATOMIC_SEQ_CST); }
void Vid_drain_request(void) { __atomic_store_n(&drain, VID_DRAIN_REQUESTED, __ATOMIC_SEQ_CST); }
uint8_t Vid_drain_state(void) { return __atomic_load_n(&drain, __ATOMIC_SEQ_CST); }
void Vid_drain_finish(void)
{
    // A reset issued by the controller while decoding must win.
    uint8_t expected = VID_DRAIN_REQUESTED;
    __atomic_compare_exchange_n(&drain, &expected, VID_DRAIN_DONE, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
