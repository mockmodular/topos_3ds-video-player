#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "vid_lifetime.h"
#include "vid_state.h"
#include "vid_pipeline.h"

#ifndef VID_PIPELINE_DIAG
#define VID_PIPELINE_DIAG 0
#endif

/* Generation-aware stage conveyor & parallel seek barrier.
 * Owns typed handoffs between controller and worker stages without replacing
 * the underlying 3DS zero-copy Y2R / MVD / demuxer memory pools. */

enum
{
	VID_SEEK_ACK_AUDIO  = (1u << 0),
	VID_SEEK_ACK_READER = (1u << 1),
	VID_SEEK_ACK_VIDEO  = (1u << 2),
};

typedef struct
{
	uint32_t gen;
	uint8_t pending_mask;
#if VID_PIPELINE_DIAG
	uint64_t start_ms;
#endif
} VidSeekBarrier;

typedef struct
{
	uint32_t seek_waves_started;
	uint32_t seek_waves_completed;
	uint32_t seek_targets_coalesced;
	uint32_t seek_retries;
	uint32_t stale_notices_dropped;
	uint32_t stale_reads_aborted;
	uint32_t stale_video_dropped;
	uint32_t stale_audio_dropped;
	uint32_t stale_convert_skipped;
	uint32_t video_packets_sent;
	uint32_t audio_chunks_sent;
	uint32_t frames_published;
	uint32_t max_video_queue_depth;
	uint32_t max_audio_queue_depth;
	uint32_t max_notices_queue_depth;
	uint32_t audio_queue_retries;
	uint32_t last_seek_barrier_ms;
} VidConveyorDiag;

static inline void VidConveyor_unpack(uint32_t raw_msg, uint32_t *out_gen, uint32_t *out_opcode)
{
	if(out_gen)
		*out_gen = raw_msg & ~255u;
	if(out_opcode)
		*out_opcode = raw_msg & 255u;
}

/* Zero generation is reserved for untagged lifecycle/legacy messages. */
static inline bool VidConveyor_is_gen_current(uint32_t gen)
{
	return (gen == 0u || gen == Vid_seek_id());
}

/* Parallel seek barrier: advances seek generation and dispatches quiesce/flush
 * commands to all active worker stages in one wave. */
uint32_t VidConveyor_begin_seek_barrier(VidSeekBarrier *barrier, bool has_audio, bool has_video);

/* Acknowledge one stage (VID_SEEK_ACK_*). Returns true on the final ACK that
 * completes the barrier for barrier->gen. */
bool VidConveyor_ack_seek_barrier(VidSeekBarrier *barrier, uint32_t gen, uint8_t bit);

void VidConveyor_cancel_seek_barrier(VidSeekBarrier *barrier);

// PLAY and SEEK are nonblocking: callers may hold the request lock.
// For ABORT pass the session captured while cancelling the pending open.
bool VidConveyor_command(Vid_command command, uint32_t session);
uint32_t VidConveyor_receive(VidChannel channel, uint32_t *event, void **payload, int64_t timeout_us);
uint32_t VidConveyor_request_read(void);
bool VidConveyor_reader_interrupted(void);
uint32_t VidConveyor_clear_converter(uint32_t gen);
void VidConveyor_stop_worker(VidChannel channel);
void VidConveyor_raw_released(void);
void VidConveyor_memory_released(void);
void VidConveyor_video_space(void);
bool VidConveyor_wait_video_space(uint32_t gen, int64_t timeout_us);

/* Controller -> worker typed stage sends. */
uint32_t VidConveyor_send_video_packet(uint32_t gen, uint8_t packet_index, bool is_key_frame);
/* Success consumes *pending. On TRY_AGAIN the controller keeps it and
 * services commands before retrying. Discard only on cancellation/error. */
uint32_t VidConveyor_send_audio_chunk(Vid_audio_decoded_data **pending);
void VidConveyor_discard_audio(Vid_audio_decoded_data **pending);
uint32_t VidConveyor_send_video_drain(uint32_t gen);
uint32_t VidConveyor_send_convert_start(uint32_t gen);

/* Worker -> controller generation-tagged notices. */
uint32_t VidConveyor_notify(uint32_t gen, Vid_notification notice);
uint32_t VidConveyor_notify_control(uint32_t gen, Vid_notification notice);

/* Audio worker queue drain: frees queued PCM chunks, updates audio_chunks_in_flight,
 * preserves any queued ABORT, and advances latest_seek_gen if a newer SEEK arrived. */
void VidConveyor_drain_audio(bool *saw_abort, uint32_t *latest_seek_gen);

/* Optional compile-time telemetry (zero cost when VID_PIPELINE_DIAG == 0). */
#if VID_PIPELINE_DIAG
void VidConveyor_diag_reset(void);
void VidConveyor_diag_get(VidConveyorDiag *out);
void VidConveyor_diag_inc_seek_coalesced(void);
void VidConveyor_diag_inc_seek_retry(void);
void VidConveyor_diag_inc_stale_notice(void);
void VidConveyor_diag_inc_stale_read(void);
void VidConveyor_diag_inc_stale_video(void);
void VidConveyor_diag_inc_stale_audio(void);
void VidConveyor_diag_inc_stale_convert(void);
void VidConveyor_diag_inc_frame_published(void);
#else
#define VidConveyor_diag_reset()               ((void)0)
#define VidConveyor_diag_get(out)              ((void)(out))
#define VidConveyor_diag_inc_seek_coalesced()  ((void)0)
#define VidConveyor_diag_inc_seek_retry()      ((void)0)
#define VidConveyor_diag_inc_stale_notice()    ((void)0)
#define VidConveyor_diag_inc_stale_read()      ((void)0)
#define VidConveyor_diag_inc_stale_video()     ((void)0)
#define VidConveyor_diag_inc_stale_audio()     ((void)0)
#define VidConveyor_diag_inc_stale_convert()   ((void)0)
#define VidConveyor_diag_inc_frame_published() ((void)0)
#endif
