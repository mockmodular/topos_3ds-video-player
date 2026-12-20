#include "frame_backend.h"
#include "vid_conveyor.h"
#include "vid_playback.h"
#include "vid_worker.h"
#include "vid_sync.h"
#include "video_player.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include <math.h>
#include <string.h>

/* Convert thread with no decoded frame: the video decode thread signals
 * convert_wakeup_event for every new frame, so this timeout is only a fallback
 * (state changes, audio-buffer checks). It replaces a blind 5 ms poll that
 * added up to 5 ms of latency per frame and ~200 wakeups/s on core 0. */
#define VID_CONVERT_STARVED_WAIT_NS		((s64)10 * 1000 * 1000)

/* Precise seek, convert thread side (one seek = from one CLEAR_CACHE request to the next). */
typedef struct
{
	uint32_t generation;
	bool target_reached;		//The frame on screen at the target was found; it and all later ones are shown.
	bool reached_unreported;	//It is not in a texture slot yet, so the decode thread was not told.
	bool missed;				//Decoding started after the target; waiting for the decode thread to jump again.
	bool has_last_pos;			//last_pos is valid.
	bool has_dropped;			//At least one frame was dropped.
	uint8_t num_of_unknown;		//Frames without a timestamp before the first one with a timestamp.
	double last_pos;			//Position of the previous frame (ms).
} Vid_convert_seek;

/* While SEEKING: look at the next decoded frame and drop it if it ends before the target.
 * Returns true if the frame is to be shown, false if there is nothing to show yet. */
static bool vid_convert_seek_filter(Vid_convert_seek* seek, uint8_t packet_index, uint16_t available)
{
	bool drop = false;
	uint32_t result = DEF_ERR_OTHER;
	double pos = 0;
	VidSeekPlan plan = Vid_seek_plan();
	double target = plan.target_ms;
	double frametime = Vid_media_info()->video_frametime[packet_index];

	if(seek->target_reached)
		return true;

	if(seek->missed)
	{
		Vid_wait_converter(VID_CONVERT_STARVED_WAIT_NS);
		return false;
	}

	result = Vid_backend_peek(packet_index, &pos);

	/* Keep one candidate in its existing raw slot until the next frame arrives.
	 * If video ends first, publish that frame without rewinding the sound.
	 * Wait only while dropping preroll, never on ordinary playback. */
	if(result == DEF_SUCCESS && pos + frametime <= target + VID_SEEK_POS_TOLERANCE_MS && available == 1)
	{
		if(Vid_drain_state() != VID_DRAIN_DONE)
		{
			Vid_wait_converter(VID_CONVERT_STARVED_WAIT_NS);
			return false;
		}
		// Drain may have appended more frames after the caller counted them.
		available = Vid_backend_available(packet_index);
		if(available == 1)
		{
			seek->target_reached = true;
			seek->reached_unreported = true;
			return true;
		}
	}
	if(result == DEF_SUCCESS && (!seek->has_last_pos || pos > seek->last_pos))
		Vid_note_seek_progress();

	//No timestamp: it directly follows the previous frame.
	if(result != DEF_SUCCESS && seek->has_last_pos)
	{
		pos = seek->last_pos + frametime;
		result = DEF_SUCCESS;
	}

	if(result == DEF_SUCCESS)
	{
		seek->has_last_pos = true;
		seek->last_pos = pos;
		drop = ((pos + frametime) <= (target + VID_SEEK_POS_TOLERANCE_MS));

		//The very first frame is already after the target: we have to start decoding earlier.
		if(!drop && !seek->has_dropped && pos > (target + VID_SEEK_POS_TOLERANCE_MS)
		&& plan.demux_ms > 0 && plan.retries < VID_SEEK_MAX_RETRIES)
		{
			seek->missed = true;
			VidConveyor_notify_control(seek->generation, CONVERT_THREAD_SEEK_TARGET_MISSED_NOTIFICATION);
			return false;
		}
	}
	else
	{
		//Nothing to judge it by: wait a little for a timestamp, then play from here.
		seek->num_of_unknown++;
		drop = (seek->num_of_unknown <= VID_SEEK_MAX_UNKNOWN_FRAMES);
	}

	if(drop)
	{
		seek->has_dropped = true;

		Vid_backend_skip(packet_index);
		VidConveyor_raw_released();

		return false;
	}

	seek->target_reached = true;
	seek->reached_unreported = true;
	return true;
}

void Vid_convert_thread(void* arg)
{
	(void)arg;
	DEF_LOG_STRING("Thread started.");
	bool should_convert = false;
	uint8_t packet_index = 0;
	uint32_t result = DEF_ERR_OTHER;
	Vid_convert_seek seek = { 0, };
	double next_video_ms = 0;
	/* Reuse the container; decoded pixels remain owned by FFmpeg references. */
	AVFrame* direct_frame = av_frame_alloc();

	while (Vid_pipeline_running())
	{
		uint16_t num_of_cached_raw_images = 0;
		uint64_t timeout_us = DEF_THREAD_ACTIVE_SLEEP_TIME;
		uint32_t raw_event = NONE_REQUEST;
		uint32_t msg_gen = 0, op = NONE_REQUEST;


		// Once started, wait on the converter event for data, control or state changes.
		if(should_convert)
			timeout_us = 0;

		result = VidConveyor_receive(VID_CONVERT, &raw_event, NULL, timeout_us);
		if(result == DEF_SUCCESS)
		{
			VidConveyor_unpack(raw_event, &msg_gen, &op);
			switch ((Vid_command)op)
			{
				case CONVERT_THREAD_CONVERT_REQUEST:
				{
					//Do nothing if player state is idle or prepare playing or file doesn't have video tracks.
					if(Player_phase() == PLAYER_STATE_IDLE || Player_phase() == PLAYER_STATE_PREPARE_PLAYING
					|| Vid_media_info()->num_of_video_tracks <= 0)
						break;

					should_convert = true;
					packet_index = 0;
					next_video_ms = 0;
					memset(&seek, 0, sizeof(seek));
					seek.generation = msg_gen ? msg_gen : Vid_seek_id();

					break;
				}

				case CONVERT_THREAD_CLEAR_CACHE_REQUEST:
				{
					if(!VidConveyor_is_gen_current(msg_gen))
						break;

					//Do nothing if player state is idle or prepare playing or file doesn't have video tracks.
					if(Player_phase() == PLAYER_STATE_IDLE || Player_phase() == PLAYER_STATE_PREPARE_PLAYING
					|| Vid_media_info()->num_of_video_tracks <= 0)
						break;

					//Clear cache.
					Vid_backend_clear();

					//A new seek starts after this: nothing of it has been seen yet.
					memset(&seek, 0, sizeof(seek));
					seek.generation = msg_gen ? msg_gen : Vid_seek_id();
					next_video_ms = 0;

					//Notify we've done clearing cache for this exact generation.
					DEF_LOG_RESULT_SMART(result, VidConveyor_notify_control(seek.generation, CONVERT_THREAD_FINISHED_CLEARING_CACHE), (result == DEF_SUCCESS), result);

					break;
				}

				case CONVERT_THREAD_ABORT_REQUEST:
				{
					should_convert = false;
					packet_index = 0;

					//Flush the command queue.
					while(true)
					{
						result = VidConveyor_receive(VID_CONVERT, &raw_event, NULL, 0);
						if(result != DEF_SUCCESS)
							break;
					}

					//Clear cache (the video decode thread has stopped already).
					Vid_backend_clear();

					//Notify we've done aborting.
					VidConveyor_notify_control(0u, CONVERT_THREAD_FINISHED_ABORTING_NOTIFICATION);

					break;
				}

				default:
					break;
			}
		}

		//Do nothing if player state is idle, prepare playing, prepare seeking, paused, or superseded generation.
		if(!should_convert)
			continue;
		if(Player_phase() == PLAYER_STATE_IDLE || Player_phase() == PLAYER_STATE_PREPARE_PLAYING
		|| Player_phase() == PLAYER_STATE_PREPARE_SEEKING || Player_phase() == PLAYER_STATE_PAUSE
		|| !VidConveyor_is_gen_current(seek.generation))
		{
			if(!VidConveyor_is_gen_current(seek.generation))
				VidConveyor_diag_inc_stale_convert();
			Vid_wait_converter(DEF_THREAD_ACTIVE_SLEEP_TIME * 1000);
			continue;
		}

		//Check if we have cached raw images.
		num_of_cached_raw_images = Vid_backend_available(packet_index);

		if(Player_phase() == PLAYER_STATE_PLAYING || Player_phase() == PLAYER_STATE_SEEKING)
		{
			if(num_of_cached_raw_images == 0)
			{
				if(Player_phase() == PLAYER_STATE_PLAYING && !Vid_input_ended()
				&& Vid_media_info()->video_frametime[packet_index] > 0 && !Vid_texture_depth(packet_index)
				&& Vid_audio_low())
				{
					VidConveyor_notify(seek.generation, CONVERT_THREAD_OUT_OF_BUFFER_NOTIFICATION);
				}
				Vid_wait_converter(VID_CONVERT_STARVED_WAIT_NS);
				continue;
			}
			else if(Player_phase() == PLAYER_STATE_SEEKING && Vid_media_info()->video_frametime[packet_index] != 0
			&& !vid_convert_seek_filter(&seek, packet_index, num_of_cached_raw_images))
			{
				//Seeking: the frame on screen at the target has not come yet.
				continue;
			}
			else
			{
				uint8_t buffer_health = Vid_texture_depth(packet_index);
				uint8_t next_store_index = Vid_frame_write_slot(packet_index);
				if((buffer_health + 1) >= VIDEO_BUFFERS)
				{
					/* ONESHOT retains early signals; do not clear before waiting.
					 * Wait at most one video frame; unknown frametime falls back to 1/60 s.
					 * Recheck commands and queue state after waking. */
					s64 wait_ns = (Vid_media_info()->video_frametime[packet_index] > 0.0)
						? (s64)(Vid_media_info()->video_frametime[packet_index] * 1000000.0)
						: (1000000000LL / 60);
					Vid_wait_converter(wait_ns);

					continue;
				}

				/* Mark the frame in flight before taking it, so the end-of-playback
				 * check never sees it as neither raw nor texture. Cleared below
				 * after the slot is published (release fence) or the frame dropped. */
				Vid_mark_converting(true);

				VidFrameJob job;
				result = Vid_backend_acquire(&job, direct_frame, packet_index, next_store_index);
				if(result == DEF_SUCCESS)
				{
					// The raw slot is vacant even if the pixels are still owned by conversion.
					VidConveyor_video_space();
					// Never feed AV_NOPTS_VALUE or NaN into the UI or A/V clock.
					if(!isfinite(job.pos))
					{
						if(seek.reached_unreported)
							job.pos = seek.has_last_pos ? seek.last_pos : Vid_seek_plan().target_ms;
						else
							job.pos = next_video_ms;
					}
					next_video_ms = job.pos + Vid_media_info()->video_frametime[packet_index];
					Vid_timeline_video(packet_index, job.pos - Vid_media_info()->video_frametime[packet_index] * buffer_health);

					result = Vid_backend_convert(&job);

					if(result == DEF_SUCCESS)
					{
						if(VidConveyor_is_gen_current(seek.generation))
							result = Vid_backend_upload(&job);
					}
					else
						DEF_LOG_RESULT(Vid_backend_convert, false, result);
				}
				else
				{
					DEF_LOG_RESULT(Vid_backend_acquire, false, result);
				}

				if(result == DEF_SUCCESS)
				{
					if(VidConveyor_is_gen_current(seek.generation))
					{
						Vid_publish_frame(next_store_index, packet_index, job.pos, Vid_media_info()->is_sbs_3d);
						VidConveyor_diag_inc_frame_published();

						//Seeking: the first frame to show is ready.
						if(seek.reached_unreported)
						{
							seek.reached_unreported = false;
							VidConveyor_notify_control(seek.generation, CONVERT_THREAD_SEEK_TARGET_REACHED_NOTIFICATION);
						}
					}
					else
						VidConveyor_diag_inc_stale_convert();
				}
				else
				{
					if(result == DEF_ERR_MVD_OUTPUT_FAILED)
						VidConveyor_notify_control(seek.generation,
							DECODE_VIDEO_THREAD_OUTPUT_FAILED_NOTIFICATION);
					else if(result == DEF_ERR_OUT_OF_MEMORY || result == DEF_ERR_OUT_OF_LINEAR_MEMORY)
					{
						//Request to increase amount of RAM to keep.
						VidConveyor_command(DECODE_THREAD_INCREASE_KEEP_RAM_REQUEST, Vid_session_id());
					}

					Util_sleep(1000);
				}

				/* Slot (if any) is already published above. */
				Vid_mark_converting(false);

				Vid_backend_release(&job);
				// Recheck the linear-memory reserve after returning the pixels.
				VidConveyor_memory_released();

				if((packet_index + 1) < Vid_media_info()->num_of_video_tracks)
					packet_index++;
				else
					packet_index = 0;
			}
		}
		else if(Player_phase() == PLAYER_STATE_BUFFERING)
		{
			// The controller already handles a full speaker, EOF and low memory.
			if(num_of_cached_raw_images + Vid_texture_depth(packet_index) >= VID_FIXED_RESTART_PLAYBACK_THRESHOLD)
			{
				//Notify we've finished buffering.
				DEF_LOG_RESULT_SMART(result, VidConveyor_notify(seek.generation, CONVERT_THREAD_FINISHED_BUFFERING_NOTIFICATION), (result == DEF_SUCCESS), result);
			}
			Vid_wait_converter(DEF_THREAD_ACTIVE_SLEEP_TIME * 1000);
		}
		else
			Vid_wait_converter(DEF_THREAD_ACTIVE_SLEEP_TIME * 1000);
	}

	av_frame_free(&direct_frame);
	DEF_LOG_STRING("Thread exit.");
	threadExit(0);
}
