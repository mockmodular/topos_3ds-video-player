
#include <inttypes.h>

#include "vid_state.h"
#include "video_player.h"

#include "vid_pipeline.h"
#include "vid_worker.h"
#include "vid_decode.h"
#include "system/util/err_types.h"
#include "system/util/queue.h"
#include "system/util/log.h"
#include "system/util/util.h"

uint32_t Vid_queue_add_control(Queue_data* queue, uint32_t event_id, Queue_option option)
{
	uint32_t result = DEF_ERR_OTHER;

	while(true)
	{
		result = Util_queue_add(queue, event_id, NULL, QUEUE_OP_TIMEOUT_US, option);
		if(result != DEF_ERR_OUT_OF_MEMORY)
			break;

		DEF_LOG_FORMAT("Queue full, retrying control message %" PRIu32 ".", event_id);
	}

	if(result != DEF_SUCCESS)
		DEF_LOG_RESULT(Util_queue_add, false, result);

	return result;
}

typedef struct {
    ThreadFunc run;
    size_t stack;
    int priority, core;
} WorkerSpec;

static const WorkerSpec workers[] = {
    { Vid_decode_thread,       DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_REALTIME, 0 },
    { Vid_decode_video_thread, 1024 * 1024,          DEF_THREAD_PRIORITY_NORMAL,   1 },
    { Vid_convert_thread,      DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_HIGH,     0 },
    { Vid_read_packet_thread,  DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_REALTIME, 0 },
    { Vid_audio_decode_thread, DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_HIGH,     0 },
};

static Thread handles[DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(workers)];
static Queue_data channels[VID_CHANNELS];
static LightEvent wake;
static bool running;

Queue_data *Vid_channel(VidChannel channel)
{
    return &channels[channel];
}

bool Vid_pipeline_running(void)
{
    return __atomic_load_n(&running, __ATOMIC_ACQUIRE);
}

void Vid_wake_converter(void)
{
    LightEvent_Signal(&wake);
}

void Vid_wait_converter(int64_t timeout_ns)
{
    LightEvent_WaitTimeout(&wake, timeout_ns);
}

void Vid_pipeline_stop(void)
{
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
    Vid_wake_converter();
}

static void join_workers(void)
{
    // Never release a queue or a stack before its consumers have exited.
    for(unsigned i = 0; i < DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(handles); ++i)
    {
        if(!handles[i])
            continue;
        threadJoin(handles[i], UINT64_MAX);
        threadFree(handles[i]);
        handles[i] = NULL;
    }
}

bool Vid_pipeline_start(void)
{
    unsigned created = 0;
    LightEvent_Init(&wake, RESET_ONESHOT);
    for(; created < VID_CHANNELS; ++created)
        if(Util_queue_create(&channels[created], created == VID_NOTICES ? 100 : 200) != DEF_SUCCESS)
            goto rollback;

    // Input remains disabled until all workers have started. With no commands
    // posted yet each worker only waits on a bounded receive timeout.
    __atomic_store_n(&running, true, __ATOMIC_RELEASE);
    for(unsigned i = 0; i < DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(workers); ++i)
    {
        const WorkerSpec *w = &workers[i];
        handles[i] = threadCreate(w->run, NULL, w->stack, w->priority, w->core, false);
        if(!handles[i])
            goto rollback;
    }
    return true;

rollback:
    Vid_pipeline_stop();
    join_workers();
    while(created)
        Util_queue_delete(&channels[--created]);
    return false;
}

void Vid_pipeline_shutdown(void)
{
    if(Vid_pipeline_running() && Vid_queue_add_control(Vid_channel(VID_CONTROL),
       DECODE_THREAD_SHUTDOWN_REQUEST, QUEUE_OPTION_SEND_TO_FRONT) != DEF_SUCCESS)
        Vid_pipeline_stop();
    join_workers();
    for(unsigned i = 0; i < VID_CHANNELS; ++i)
        Util_queue_delete(&channels[i]);
}
