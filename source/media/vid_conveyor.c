#include "vid_conveyor.h"

#include <stdlib.h>
#include <string.h>

#if VID_PIPELINE_DIAG
#include <3ds/os.h>
#endif

#include "vid_pipeline.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/queue.h"

#if VID_PIPELINE_DIAG
static VidConveyorDiag g_conveyor_diag;

static void diag_inc(uint32_t *field)
{
	__atomic_add_fetch(field, 1u, __ATOMIC_RELAXED);
}

/* Reset before starting the workers. During playback the UI may sample
 * counters concurrently, so each read must match the atomic writes. */
void VidConveyor_diag_reset(void)
{
	memset(&g_conveyor_diag, 0, sizeof(g_conveyor_diag));
	Util_queue_peak_depth(Vid_channel(VID_VIDEO), true);
	Util_queue_peak_depth(Vid_channel(VID_AUDIO), true);
	Util_queue_peak_depth(Vid_channel(VID_NOTICES), true);
}

void VidConveyor_diag_get(VidConveyorDiag *out)
{
	if(!out)
		return;
#define READ_COUNTER(name) out->name = __atomic_load_n(&g_conveyor_diag.name, __ATOMIC_RELAXED)
	READ_COUNTER(seek_waves_started);
	READ_COUNTER(seek_waves_completed);
	READ_COUNTER(seek_targets_coalesced);
	READ_COUNTER(seek_retries);
	READ_COUNTER(stale_notices_dropped);
	READ_COUNTER(stale_reads_aborted);
	READ_COUNTER(stale_video_dropped);
	READ_COUNTER(stale_audio_dropped);
	READ_COUNTER(stale_convert_skipped);
	READ_COUNTER(video_packets_sent);
	READ_COUNTER(audio_chunks_sent);
	READ_COUNTER(frames_published);
	READ_COUNTER(audio_queue_retries);
	READ_COUNTER(last_seek_barrier_ms);
#undef READ_COUNTER
	out->max_video_queue_depth = Util_queue_peak_depth(Vid_channel(VID_VIDEO), false);
	out->max_audio_queue_depth = Util_queue_peak_depth(Vid_channel(VID_AUDIO), false);
	out->max_notices_queue_depth = Util_queue_peak_depth(Vid_channel(VID_NOTICES), false);
}

void VidConveyor_diag_inc_seek_coalesced(void)  { diag_inc(&g_conveyor_diag.seek_targets_coalesced); }
void VidConveyor_diag_inc_seek_retry(void)      { diag_inc(&g_conveyor_diag.seek_retries); }
void VidConveyor_diag_inc_stale_notice(void)    { diag_inc(&g_conveyor_diag.stale_notices_dropped); }
void VidConveyor_diag_inc_stale_read(void)      { diag_inc(&g_conveyor_diag.stale_reads_aborted); }
void VidConveyor_diag_inc_stale_video(void)     { diag_inc(&g_conveyor_diag.stale_video_dropped); }
void VidConveyor_diag_inc_stale_audio(void)     { diag_inc(&g_conveyor_diag.stale_audio_dropped); }
void VidConveyor_diag_inc_stale_convert(void)   { diag_inc(&g_conveyor_diag.stale_convert_skipped); }
void VidConveyor_diag_inc_frame_published(void) { diag_inc(&g_conveyor_diag.frames_published); }
#endif

uint32_t VidConveyor_begin_seek_barrier(VidSeekBarrier *barrier, bool has_audio, bool has_video)
{
	Vid_begin_seek();
	uint32_t gen = Vid_seek_id();

	barrier->gen = gen;
	barrier->pending_mask = VID_SEEK_ACK_READER;
	if(has_audio)
		barrier->pending_mask |= VID_SEEK_ACK_AUDIO;
	if(has_video)
		barrier->pending_mask |= VID_SEEK_ACK_VIDEO;
#if VID_PIPELINE_DIAG
	barrier->start_ms = osGetTime();
	diag_inc(&g_conveyor_diag.seek_waves_started);
#endif

	/* Dispatch all stage quiesce/flush barriers in parallel for this generation.
	 * Video forwards CLEAR_CACHE to Convert after flushing its decoder, so the
	 * VID_SEEK_ACK_VIDEO bit covers both video decode and convert stages. */
	if(has_audio)
		Vid_queue_add_control(Vid_channel(VID_AUDIO),
			Vid_tag(gen, AUDIO_DECODE_THREAD_SEEK_REQUEST), QUEUE_OPTION_SEND_TO_FRONT);

	Vid_queue_add_control(Vid_channel(VID_READER),
		Vid_tag(gen, READ_PACKET_THREAD_SEEK_REQUEST), QUEUE_OPTION_NONE);

	if(has_video)
	{
		Vid_queue_add_control(Vid_channel(VID_VIDEO),
			Vid_tag(gen, DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST), QUEUE_OPTION_NONE);
		Util_queue_wake(Vid_channel(VID_VIDEO));
		Vid_wake_converter();
	}

	return gen;
}

bool VidConveyor_ack_seek_barrier(VidSeekBarrier *barrier, uint32_t gen, uint8_t bit)
{
	if(!barrier || !barrier->pending_mask || gen != barrier->gen)
		return false;
	if(!(barrier->pending_mask & bit))
		return false;

	barrier->pending_mask &= (uint8_t)~bit;
	if(barrier->pending_mask != 0)
		return false;

#if VID_PIPELINE_DIAG
	diag_inc(&g_conveyor_diag.seek_waves_completed);
	__atomic_store_n(&g_conveyor_diag.last_seek_barrier_ms,
		(uint32_t)(osGetTime() - barrier->start_ms), __ATOMIC_RELAXED);
#endif
	return true;
}

void VidConveyor_cancel_seek_barrier(VidSeekBarrier *barrier)
{
	if(!barrier)
		return;
	barrier->gen = 0;
	barrier->pending_mask = 0;
}

uint32_t VidConveyor_send_video_packet(uint32_t gen, uint8_t packet_index, bool is_key_frame)
{
	Vid_video_packet_data *packet_info = (Vid_video_packet_data *)malloc(sizeof(Vid_video_packet_data));
	if(!packet_info)
		return DEF_ERR_OUT_OF_MEMORY;

	packet_info->is_key_frame = is_key_frame;
	packet_info->packet_index = packet_index;
	packet_info->seek_gen = gen;

	Queue_data *ch = Vid_channel(VID_VIDEO);
	uint32_t result = Util_queue_add(ch, Vid_tag(gen, DECODE_VIDEO_THREAD_DECODE_REQUEST),
		packet_info, QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_NONE);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Util_queue_add, false, result);
		free(packet_info);
		return result;
	}
#if VID_PIPELINE_DIAG
	diag_inc(&g_conveyor_diag.video_packets_sent);
#endif
	return DEF_SUCCESS;
}

void VidConveyor_discard_audio(Vid_audio_decoded_data **pending)
{
	if(pending && *pending)
	{
		free((*pending)->audio);
		free(*pending);
		*pending = NULL;
	}
}

uint32_t VidConveyor_send_audio_chunk(Vid_audio_decoded_data **pending)
{
	if(!pending || !*pending || !(*pending)->audio)
		return DEF_ERR_INVALID_ARG;

	/* Count before enqueue: the consumer may finish before Util_queue_add returns.
	 * Only wait a short slice so the controller can process seek/stop even if the
	 * speaker is paused. Queue storage is preallocated, so OOM here means full. */
	uint32_t tag = Vid_tag((*pending)->seek_gen, AUDIO_DECODE_THREAD_DECODE_REQUEST);
	Vid_audio_submitted();
	uint32_t result = Util_queue_add(Vid_channel(VID_AUDIO), tag, *pending, 5000, QUEUE_OPTION_NONE);
	if(result != DEF_SUCCESS)
	{
		Vid_audio_finished();
		if(result == DEF_ERR_OUT_OF_MEMORY)
		{
#if VID_PIPELINE_DIAG
			diag_inc(&g_conveyor_diag.audio_queue_retries);
#endif
			return DEF_ERR_TRY_AGAIN;
		}
		DEF_LOG_RESULT(Util_queue_add, false, result);
		return result;
	}

	*pending = NULL;
#if VID_PIPELINE_DIAG
	diag_inc(&g_conveyor_diag.audio_chunks_sent);
#endif
	return DEF_SUCCESS;
}

uint32_t VidConveyor_send_video_drain(uint32_t gen)
{
	return Util_queue_add(Vid_channel(VID_VIDEO), Vid_tag(gen, DECODE_VIDEO_THREAD_DRAIN_REQUEST),
		NULL, QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_DO_NOT_ADD_IF_EXIST);
}

uint32_t VidConveyor_send_convert_start(uint32_t gen)
{
	uint32_t result = Util_queue_add(Vid_channel(VID_CONVERT),
		Vid_tag(gen, CONVERT_THREAD_CONVERT_REQUEST), NULL, QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_NONE);
	if(result == DEF_SUCCESS)
		Vid_wake_converter();
	return result;
}

static Queue_option notice_flags(Vid_notification notice)
{
	switch(notice)
	{
		case DECODE_VIDEO_THREAD_OUTPUT_FAILED_NOTIFICATION:
		case CONVERT_THREAD_OUT_OF_BUFFER_NOTIFICATION:
		case CONVERT_THREAD_FINISHED_BUFFERING_NOTIFICATION:
		case DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION:
			return QUEUE_OPTION_DO_NOT_ADD_IF_EXIST;
		default:
			return QUEUE_OPTION_NONE;
	}
}

uint32_t VidConveyor_notify(uint32_t gen, Vid_notification notice)
{
	return Util_queue_add(Vid_channel(VID_NOTICES), Vid_tag(gen, notice), NULL,
	                      QUEUE_OP_TIMEOUT_US, notice_flags(notice));
}

uint32_t VidConveyor_notify_control(uint32_t gen, Vid_notification notice)
{
	return Vid_queue_add_control(Vid_channel(VID_NOTICES), Vid_tag(gen, notice), notice_flags(notice));
}

void VidConveyor_drain_audio(bool *saw_abort, uint32_t *latest_seek_gen)
{
	while(true)
	{
		uint32_t raw_event = NONE_REQUEST;
		void *queued_msg = NULL;

		if(Util_queue_get(Vid_channel(VID_AUDIO), &raw_event, &queued_msg, 0) != DEF_SUCCESS)
			break;

		uint32_t q_gen = 0, q_op = NONE_REQUEST;
		VidConveyor_unpack(raw_event, &q_gen, &q_op);

		if(q_op == AUDIO_DECODE_THREAD_ABORT_REQUEST)
		{
			if(saw_abort)
				*saw_abort = true;
		}
		else if(q_op == AUDIO_DECODE_THREAD_SEEK_REQUEST)
		{
			/* SEEK is pushed to the front. A later pop can be older,
			 * including across generation wrap. Only accept the active id. */
			if(latest_seek_gen && q_gen && q_gen == Vid_seek_id())
				*latest_seek_gen = q_gen;
		}

		if(q_op == AUDIO_DECODE_THREAD_DECODE_REQUEST)
		{
			Vid_audio_decoded_data *d = (Vid_audio_decoded_data *)queued_msg;
			if(d)
			{
				VidConveyor_discard_audio(&d);
				Vid_audio_finished();
				VidConveyor_diag_inc_stale_audio();
			}
		}
		else
			free(queued_msg);
	}
}

bool VidConveyor_command(Vid_command command, uint32_t session)
{
	Queue_option flags = QUEUE_OPTION_NONE;
	int64_t wait = QUEUE_OP_TIMEOUT_US;
	switch(command)
	{
		case DECODE_THREAD_PLAY_REQUEST:
			wait = 0;
			flags = QUEUE_OPTION_SEND_TO_FRONT;
			session = 0;
			break;
		case DECODE_THREAD_SEEK_REQUEST:
			wait = 0;
			flags = QUEUE_OPTION_SEND_TO_FRONT | QUEUE_OPTION_DO_NOT_ADD_IF_EXIST;
			break;
		case DECODE_THREAD_PAUSE_REQUEST:
			session = 0; // HOME follows the process across movie changes.
			flags = QUEUE_OPTION_SEND_TO_FRONT;
			break;
		case DECODE_THREAD_RESUME_REQUEST:
			session = 0;
			break;
		case DECODE_THREAD_ABORT_REQUEST:
			flags = QUEUE_OPTION_SEND_TO_FRONT;
			break;
		case DECODE_THREAD_INCREASE_KEEP_RAM_REQUEST:
			flags = QUEUE_OPTION_DO_NOT_ADD_IF_EXIST;
			break;
		case DECODE_THREAD_TOGGLE_REQUEST:
			break;
		default:
			return false;
	}
	return Util_queue_add(Vid_channel(VID_CONTROL), Vid_tag(session, command), NULL, wait, flags) == DEF_SUCCESS;
}

uint32_t VidConveyor_receive(VidChannel channel, uint32_t *event, void **payload, int64_t timeout_us)
{
	return Util_queue_get(Vid_channel(channel), event, payload, timeout_us);
}

uint32_t VidConveyor_request_read(void)
{
	return Util_queue_add(Vid_channel(VID_READER), Vid_tag(Vid_seek_id(), READ_PACKET_THREAD_READ_PACKET_REQUEST),
	                      NULL, QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_DO_NOT_ADD_IF_EXIST);
}

bool VidConveyor_reader_interrupted(void)
{
	Queue_data *reader = Vid_channel(VID_READER);
	return Util_queue_check_event_exist(reader, Vid_tag(Vid_seek_id(), READ_PACKET_THREAD_SEEK_REQUEST)) ||
	       Util_queue_check_event_exist(reader, READ_PACKET_THREAD_ABORT_REQUEST);
}

uint32_t VidConveyor_clear_converter(uint32_t gen)
{
	uint32_t result = Vid_queue_add_control(Vid_channel(VID_CONVERT),
		Vid_tag(gen, CONVERT_THREAD_CLEAR_CACHE_REQUEST), QUEUE_OPTION_NONE);
	if(result == DEF_SUCCESS)
		Vid_wake_converter();
	return result;
}

// Only the controller consumes notices. During close ordinary notices belong
// to the old session and may be discarded while awaiting the matching reply.
void VidConveyor_stop_worker(VidChannel channel)
{
	Vid_command stop;
	Vid_notification done;
	switch(channel)
	{
		case VID_READER:
			stop = READ_PACKET_THREAD_ABORT_REQUEST;
			done = READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION;
			break;
		case VID_VIDEO:
			stop = DECODE_VIDEO_THREAD_ABORT_REQUEST;
			done = DECODE_VIDEO_THREAD_FINISHED_ABORTING_NOTIFICATION;
			break;
		case VID_CONVERT:
			stop = CONVERT_THREAD_ABORT_REQUEST;
			done = CONVERT_THREAD_FINISHED_ABORTING_NOTIFICATION;
			break;
		case VID_AUDIO:
			stop = AUDIO_DECODE_THREAD_ABORT_REQUEST;
			done = AUDIO_DECODE_THREAD_FINISHED_ABORTING_NOTIFICATION;
			break;
		default:
			return;
	}
	Queue_option option = channel == VID_AUDIO ? QUEUE_OPTION_SEND_TO_FRONT : QUEUE_OPTION_NONE;
	if(Vid_queue_add_control(Vid_channel(channel), stop, option) != DEF_SUCCESS)
		return;
	if(channel == VID_CONVERT)
		Vid_wake_converter();
	else if(channel == VID_VIDEO)
		VidConveyor_video_space();
	while(Vid_pipeline_running())
	{
		uint32_t reply = 0;
		if(VidConveyor_receive(VID_NOTICES, &reply, NULL, QUEUE_OP_TIMEOUT_US) == DEF_SUCCESS && reply == done)
			return;
	}
}

void VidConveyor_memory_released(void) { Util_queue_wake(Vid_channel(VID_CONTROL)); }
void VidConveyor_video_space(void) { Util_queue_wake(Vid_channel(VID_VIDEO)); }
void VidConveyor_raw_released(void)
{
	VidConveyor_video_space();
	VidConveyor_memory_released();
}

static bool video_interrupted(Queue_data *queue, uint32_t gen)
{
	return !Vid_pipeline_running() || !VidConveyor_is_gen_current(gen) ||
	       Util_queue_check_event_exist(queue, Vid_tag(Vid_seek_id(), DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST)) ||
	       Util_queue_check_event_exist(queue, DECODE_VIDEO_THREAD_ABORT_REQUEST);
}

// ONESHOT retains early signals. Never pop or reorder video messages here.
bool VidConveyor_wait_video_space(uint32_t gen, int64_t timeout_us)
{
	Queue_data *queue = Vid_channel(VID_VIDEO);
	if(video_interrupted(queue, gen))
		return false;
	Util_queue_wait_wake(queue, timeout_us);
	return !video_interrupted(queue, gen);
}
