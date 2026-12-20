#if !defined(DEF_VID_WORKER_HPP)
#define DEF_VID_WORKER_HPP

#include <stdbool.h>
#include <stdint.h>

#include "vid_state.h"

// Worker threads.
void Vid_decode_video_thread(void* arg);
void Vid_convert_thread(void* arg);

#endif //!defined(DEF_VID_WORKER_HPP)
