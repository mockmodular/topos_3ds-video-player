#pragma once
#include "system/util/queue.h"

// Internal channels for playback workers. Only the pipeline owns storage and threads.
typedef enum {
    VID_CONTROL, VID_NOTICES, VID_READER, VID_VIDEO, VID_CONVERT, VID_AUDIO, VID_CHANNELS
} VidChannel;

Queue_data *Vid_channel(VidChannel channel);
bool Vid_pipeline_start(void);
bool Vid_pipeline_running(void);
void Vid_pipeline_stop(void);
void Vid_pipeline_shutdown(void);
void Vid_wake_converter(void);
void Vid_wait_converter(int64_t timeout_ns);

/** Queue a control message (abort request / abort reply) that must not be lost.
 *  A full queue is retried (each try already waits QUEUE_OP_TIMEOUT_US) instead of
 *  giving up; other errors (queue deleted) are returned so the caller does not wait
 *  for a reply to a message that was never sent. */
uint32_t Vid_queue_add_control(Queue_data* queue, uint32_t event_id, Queue_option option);
