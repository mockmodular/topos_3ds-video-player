#include "vid_lifetime.h"

static uint32_t movie = 256, seek = 256;

uint32_t Vid_session_id(void) { return __atomic_load_n(&movie, __ATOMIC_ACQUIRE); }
uint32_t Vid_seek_id(void) { return __atomic_load_n(&seek, __ATOMIC_ACQUIRE); }

// The playback controller is the only writer.
static void advance(uint32_t *id)
{
    uint32_t next = __atomic_load_n(id, __ATOMIC_RELAXED) + 256;
    __atomic_store_n(id, next ? next : 256, __ATOMIC_RELEASE);
}

void Vid_begin_seek(void) { advance(&seek); }
void Vid_begin_session(void)
{
    advance(&movie);
    Vid_begin_seek();
}
