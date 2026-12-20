#include "vid_lifetime.h"
#include "vid_playback.h"
#include "vid_renderer.h"
#include "vid_pipeline.h"
#include "video_player.h"
#include "vid_control.h"
#include "system/util/decoder_demux.h"
#include "vid_settings.h"
#include "vid_sync.h"
#include "vid_worker.h"
#include "vid_decode.h"
#include "vid_seek_internal.h"

#include <math.h>
#include <inttypes.h>
#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include <time.h>

#include <3ds/os.h>

#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/speaker.h"
#include "system/util/sync.h"
#include "system/util/watch.h"
#include "vid_media.h"
/* SEEKING: give up on the exact position when nothing at all has moved for this long
 * (damaged file, blocked SD card). Decoding from the keyframe to the target can take
 * longer than this in total, so it is measured from the last progress, not from the start. */
#define VID_SEEK_STALL_TIMEOUT_MS ((uint64_t)5000)
/* While the video thread still holds the previous packet (it is decoding a
 * frame, ~20-40 ms on O3DS), block on the notification queue: its
 * FINISHED_COPYING notification wakes this thread at once. This replaces a 1 ms
 * sleep poll that woke this REALTIME core-0 thread ~1000 times/s, taking time
 * from the FFmpeg slice worker that shares core 0. The cap bounds command
 * latency (pause/seek/abort). */
#define VID_DECODE_WAIT_VIDEO_DECODER_US ((uint64_t)10000)

// Private to the controller thread. The address of audio_bar_pos is watched until close.
typedef struct
{
	Vid_file file;
	bool exact, reader_active, waiting_video, held, wait_for_raw_space;
	uint32_t audio_bar_pos, ram_reserve;
	uint64_t seek_progress_ts;
	double seek_audio_progress, next_audio_ms;
	uint32_t seen_video_progress;
	bool seek_audio_cut_pending;
	uint16_t seek_late_audio_chunks;
} PlaybackSession;
static PlaybackSession session;
static void vid_decode_seek_mark_progress(void)
{
	session.seek_progress_ts = osGetTime();
}

static void vid_decode_seek_clear_state(void)
{
	session.seek_progress_ts = 0;
	session.seek_audio_cut_pending = false;
	Vid_set_preview_pending(false);
}

// Defines (reference vid_player directly, cannot move to vid_state.h).
#define HW_DECODER_RAW_IMAGE_SIZE                                                                              \
	(uint32_t)(vid_player.video_info[EYE_LEFT].width * vid_player.video_info[EYE_LEFT].height * 4)
#define SW_DECODER_RAW_IMAGE_SIZE(index)                                                                       \
	(uint32_t)(vid_player.video_info[index].width * vid_player.video_info[index].height * 1.5)

/* End of one seek wave: the target was reached (or can not be reached). */
static void vid_decode_seek_wave_complete(void)
{
	session.seek_progress_ts = 0;
	if(Vid_has_video(vid_player.num_of_video_tracks, vid_player.video_frametime))
	{
		Vid_set_preview_pending(true);

		Player_transition(PLAYER_STATE_BUFFERING);
		Vid_wake_converter();
	}
	else
	{
		Player_finish_wait();
		VidSeekEngine_retry();
	}
}

/* Start one seek wave. vid_player.seek_demux_target_ms (what to play) and
 * seek_demux_pos_ms (where the demuxer jumps to) must be set.
 *
 *   audio thread: drop everything that is queued, empty the speaker
 *     -> read thread: stop reading (audio only: jump here)
 *       -> [video] video decode thread, convert thread: drop everything, then reopen
 *         -> SEEKING
 *
 * The steps run one after another. No data from before the seek can slip into the
 * speaker afterwards: the audio thread is the only one that fills the speaker, and it
 * has confirmed that it is empty before the first new packet is even read. */
static void vid_decode_start_seek_wave(void)
{
	Vid_begin_seek();
	Player_transition(PLAYER_STATE_PREPARE_SEEKING);

	Vid_set_input_ended(false);
	__atomic_store_n(&vid_player.video_drain_state, VID_DRAIN_NONE, __ATOMIC_SEQ_CST);
	vid_decode_seek_clear_state();

	if(vid_player.num_of_audio_tracks > 0)
	{
		__atomic_store_n(&vid_player.audio_flush_requested, true, __ATOMIC_RELEASE);
		Vid_queue_add_control(Vid_channel(VID_AUDIO), AUDIO_DECODE_THREAD_SEEK_REQUEST,
		                      QUEUE_OPTION_SEND_TO_FRONT);
	}
	else
		Vid_queue_add_control(Vid_channel(VID_READER), READ_PACKET_THREAD_SEEK_REQUEST,
		                      QUEUE_OPTION_DO_NOT_ADD_IF_EXIST);
}

/* A seek to target_ms requested by the user. */

static void vid_decode_start_seek(double target_ms)
{
	session.exact = Vid_settings_read().seek_exact;
	vid_player.seek_demux_target_ms = target_ms;
	vid_player.seek_demux_pos_ms = target_ms;
	vid_player.seek_retry_count = 0;
	if(!Vid_has_video(vid_player.num_of_video_tracks, vid_player.video_frametime))
		vid_player.seek_demux_pos_ms = Util_max_d(target_ms - VID_SEEK_AUDIO_PREROLL_MS, 0.0);
	// TS/PS seek by DTS, often into the middle of a GOP. Back up on the first
	// exact attempt to avoid reopening again on the next (too late) keyframe.
	else if(session.exact && vid_player.video_info[0].needs_seek_preroll)
	{
		const double video_end = vid_player.video_info[0].stream_end_ms;
		// In an audio-only tail, land before the last GOP so that the final
		// picture is still recoverable. Keep the requested sound time unchanged.
		double start = (video_end > 0 && target_ms >= video_end) ? video_end : target_ms;
		vid_player.seek_retry_count = 1;
		vid_player.seek_demux_pos_ms = Util_max_d(0.0, start - VID_SEEK_MPEG_PREROLL_MS);
	}
	vid_decode_start_seek_wave();
}

/* Keyframe seek: move the target to the keyframe before it, so that nothing has to be decoded
 * and thrown away. Everything else works like an exact seek to that keyframe: the
 * sound is cut at the same time, so picture and sound start together.
 * Call it while no other thread uses the demuxer, and seek to seek_demux_pos_ms afterwards. */
static void vid_decode_move_target_to_keyframe(void)
{
	double target_ms = vid_player.seek_demux_target_ms;

	// This seek has already fallen back to the exact position (see below).
	if(vid_player.seek_retry_count > 0)
		return;

	for(uint8_t i = 0; i <= VID_SEEK_MAX_RETRIES; i++)
	{
		double keyframe_ms = 0;
		double demux_pos_ms = (i == 0) ? target_ms : Util_max_d(target_ms - VID_SEEK_RETRY_BACKOFF_MS(i), 0.0);

		/* Normally the first packet is the keyframe. Some containers jump to a point with no keyframe
		 * between it and the target: try again from an earlier one and take the last keyframe before
		 * the target. At the start of the file, take the first keyframe in any case. */
		if(Util_decoder_seek(demux_pos_ms, MEDIA_SEEK_FLAG_BACKWARD, DEF_VID_DECORDER_SESSION_ID) ==
		       DEF_SUCCESS &&
		   Util_decoder_find_keyframe(&keyframe_ms, (target_ms + VID_SEEK_POS_TOLERANCE_MS), (i > 0),
		                              (demux_pos_ms <= 0), DEF_VID_DECORDER_SESSION_ID) == DEF_SUCCESS)
		{
			vid_player.seek_demux_target_ms = Util_max_d(keyframe_ms, 0.0);
			vid_player.seek_demux_pos_ms = demux_pos_ms;
			// The keyframe was really found after this jump: never jump again, even if its frame gets a
			// slightly later timestamp.
			vid_player.seek_retry_count = VID_SEEK_MAX_RETRIES;
			return;
		}

		if(demux_pos_ms <= 0)
			break;
	}

	DEF_LOG_STRING("No keyframe found before the seek target, seeking to the exact position.");
}

/* All threads are clean and the demuxer is at the new position: start decoding towards the target. */
static void vid_decode_enter_seeking(void)
{
	double target_ms = vid_player.seek_demux_target_ms;

	/* Every position now means "the target". The audio clock too: the speaker is empty,
	 * and the first sample it gets will be the one at the target. */
	Vid_clock_reset(target_ms);

	session.next_audio_ms = vid_player.seek_demux_pos_ms;
	session.seek_audio_progress = -1;
	session.seen_video_progress = __atomic_load_n(&vid_player.seek_video_progress, __ATOMIC_RELAXED);
	session.seek_audio_cut_pending = (vid_player.num_of_audio_tracks > 0);
	session.seek_late_audio_chunks = 0;
	vid_decode_seek_mark_progress();
	Player_transition(PLAYER_STATE_SEEKING);
}

/* Precise seek, audio side: decide about one decoded chunk.
 * Returns false if it ends before the target (drop it). Otherwise *start_pos is the time
 * to cut its beginning at (negative = keep it whole). */
static bool vid_decode_seek_filter_audio(double pos, uint32_t samples, uint32_t sample_rate, double *start_pos)
{
	double end_pos = pos;

	*start_pos = -1;

	if(!session.seek_audio_cut_pending)
		return true;

	if(sample_rate > 0)
		end_pos += ((double)samples * 1000.0 / sample_rate);

	if(end_pos <= vid_player.seek_demux_target_ms)
	{
		if(Player_phase() == PLAYER_STATE_SEEKING)
			return false;

		/* The video has reached the target and the audio is stored a bit behind it in the file.
		 * If this goes on, its timestamps are unusable: better play it than stay silent. */
		session.seek_late_audio_chunks++;
		if(session.seek_late_audio_chunks < VID_SEEK_MAX_LATE_AUDIO_CHUNKS)
			return false;
	}
	else
		*start_pos = vid_player.seek_demux_target_ms;

	session.seek_audio_cut_pending = false;
	return true;
}

/* End of playback: is there still a decoded video frame the player can show?
 * A frame moves raw image -> in flight (convert thread) -> texture slot, and
 * each move marks the new place before leaving the old one. Reading in that
 * same order (raw, in flight, slots) therefore sees every frame at least once.
 * The old check looked only at raw images, so up to VIDEO_BUFFERS - 1
 * converted frames were never shown when playback ended. */
static bool vid_decode_has_pending_video(void)
{
	uint8_t num_of_tracks = vid_player.num_of_video_tracks;
	uint16_t raw[EYE_MAX] = {
	    0,
	};
	uint32_t min_pending = UINT32_MAX;

	if(num_of_tracks > EYE_MAX)
		num_of_tracks = EYE_MAX;
	if(num_of_tracks == 0)
		return false;

	if(vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING)
		raw[0] = Util_decoder_mvd_get_available_raw_image_num(DEF_VID_DECORDER_SESSION_ID);
	else
	{
		for(uint8_t i = 0; i < num_of_tracks; i++)
			raw[i] = Util_decoder_video_get_available_raw_image_num(i, DEF_VID_DECORDER_SESSION_ID);
	}

	if(__atomic_load_n(&vid_player.convert_frame_in_flight, __ATOMIC_ACQUIRE))
		return true;

	/* Decoded (raw) + converted but not yet shown (texture slots). The demuxer
	 * opens one video track only; the minimum over tracks is kept so this stays
	 * correct if that ever changes (a frame is shown only when every track has one). */
	for(uint8_t i = 0; i < num_of_tracks; i++)
	{
		uint32_t pending = (uint32_t)raw[i] + Vid_texture_depth(i);

		if(pending < min_pending)
			min_pending = pending;
	}

	return (min_pending > 0);
}

static bool vid_decode_wait_for_capacity(uint16_t raw, uint32_t reserve)
{
	// During preroll the converter retains the last candidate until a second
	// frame or EOF arrives. Waiting for that one slot would deadlock a seek.
	if(!raw || (raw == 1 && Player_phase() == PLAYER_STATE_SEEKING))
		return false;
	return raw >= DEF_DECODER_MAX_RAW_IMAGE || Util_check_free_linear_space() < reserve;
}

/* Consumer/control-thread only: queue events wake the reader, and the active
 * flag prevents duplicate requests until completion has been processed. */
static void vid_request_packet_refill(bool *reader_active, bool is_eof)
{
	if(*reader_active || is_eof || Util_decoder_io_abort_requested(DEF_VID_DECORDER_SESSION_ID))
		return;
	if(Player_phase() != PLAYER_STATE_PLAYING && Player_phase() != PLAYER_STATE_PAUSE &&
	   Player_phase() != PLAYER_STATE_BUFFERING && Player_phase() != PLAYER_STATE_SEEKING)
		return;
	if(Util_decoder_get_available_packet_num(DEF_VID_DECORDER_SESSION_ID) >= VID_PACKET_LOW_WATER_MARK)
		return;

	uint32_t result = Util_queue_add(Vid_channel(VID_READER), READ_PACKET_THREAD_READ_PACKET_REQUEST, NULL,
	                                 QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_DO_NOT_ADD_IF_EXIST);
	*reader_active = (result == DEF_SUCCESS);
}

static void stop_worker(VidChannel channel, Vid_command stop, Vid_notification done)
{
	Queue_option option = channel == VID_AUDIO ? QUEUE_OPTION_SEND_TO_FRONT : QUEUE_OPTION_NONE;
	if(Vid_queue_add_control(Vid_channel(channel), stop, option) != DEF_SUCCESS)
		return;
	if(channel == VID_CONVERT)
		Vid_wake_converter();
	while(Vid_pipeline_running())
	{
		uint32_t reply = 0;
		if(Util_queue_get(Vid_channel(VID_NOTICES), &reply, NULL, QUEUE_OP_TIMEOUT_US) == DEF_SUCCESS &&
		   reply == done)
			return;
	}
}

void Vid_session_reset(void)
{
	VidSeekEngine_reset();
	Vid_set_input_ended(false);
	Vid_timeline_open(0);
	vid_player.seek_demux_target_ms = 0;
	vid_player.seek_demux_pos_ms = 0;
	vid_player.seek_retry_count = 0;
	vid_player.seek_video_progress = 0;
	Vid_set_preview_pending(false);
}

static void close_session(void)
{
	if(Player_phase() != PLAYER_STATE_IDLE)
	{
		VidSeekEngine_mark_playback_not_started();
		Util_decoder_request_io_abort(DEF_VID_DECORDER_SESSION_ID);
		// Video may send a final cache-clear to conversion. Join in producer order.
		stop_worker(VID_READER, READ_PACKET_THREAD_ABORT_REQUEST,
		            READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION);
		stop_worker(VID_VIDEO, DECODE_VIDEO_THREAD_ABORT_REQUEST,
		            DECODE_VIDEO_THREAD_FINISHED_ABORTING_NOTIFICATION);
		stop_worker(VID_CONVERT, CONVERT_THREAD_ABORT_REQUEST, CONVERT_THREAD_FINISHED_ABORTING_NOTIFICATION);
		if(vid_player.num_of_audio_tracks)
		{
			__atomic_store_n(&vid_player.audio_flush_requested, true, __ATOMIC_RELEASE);
			stop_worker(VID_AUDIO, AUDIO_DECODE_THREAD_ABORT_REQUEST,
			            AUDIO_DECODE_THREAD_FINISHED_ABORTING_NOTIFICATION);
		}
		Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &session.audio_bar_pos);
		Vid_media_close();
		Vid_media_reset();
	}
	Player_transition(PLAYER_STATE_IDLE);

	vid_player.sub_state = PLAYER_SUB_STATE_NONE;
	Player_set_file(NULL);
	Vid_session_reset();
	memset(&session, 0, sizeof(session));
	Player_scene_changed(true);
}

static bool open_session(Vid_file *file)
{
	session.file = *file;
	free(file);
	Player_set_file(&session.file);
	Player_transition(PLAYER_STATE_PREPARE_PLAYING);
	VidSeekEngine_mark_playback_not_started();

	Vid_session_reset();
	session.ram_reserve = RAM_TO_KEEP_BASE;
	__atomic_store_n(&vid_player.video_drain_state, VID_DRAIN_NONE, __ATOMIC_SEQ_CST);
	if(!Vid_media_open(&session.file))
		return false;
	// Set media duration.
	Vid_timeline_open(DEF_UTIL_S_TO_MS_D(Vid_get_media_duration(
	    vid_player.video_info[EYE_LEFT].duration, vid_player.video_info[EYE_RIGHT].duration,
	    vid_player.audio_info[vid_player.active_audio_track].duration)));

	Renderer_refresh_layout();
	Player_transition(PLAYER_STATE_PLAYING);
	/* 初始化完成：仅实际使用 H.264 硬解时继续等待首帧。 */
	if(!(vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING))
		VidSeekEngine_mark_playback_started(Vid_session_id());

	// Initial fill uses the same event path as consumption.
	vid_request_packet_refill(&session.reader_active, Vid_input_ended());

	// Start converting color, this thread keeps running unless we send abort request.
	if(Util_queue_add(Vid_channel(VID_CONVERT), CONVERT_THREAD_CONVERT_REQUEST, NULL, QUEUE_OP_TIMEOUT_US,
	                  QUEUE_OPTION_NONE) != DEF_SUCCESS)
		return false;
	Vid_wake_converter();

	if(!Vid_has_video(vid_player.num_of_video_tracks, vid_player.video_frametime))
		Util_watch_add(WATCH_HANDLE_VIDEO_PLAYER, &session.audio_bar_pos, sizeof(session.audio_bar_pos));

	// Log media info for better debugging.
	Vid_log_media_info();

	Player_notify(PLAYER_OPENED);

	Player_scene_changed(!vid_player.num_of_video_tracks);
	return true;
}

static bool reopen_at_target(void)
{
	if(!Vid_media_reopen(&session.file))
		return false;
	Player_refresh_metadata();
	if(!session.exact && Vid_has_video(vid_player.num_of_video_tracks, vid_player.video_frametime))
		vid_decode_move_target_to_keyframe();

	// A subtitle may begin before the GOP that contains the seek target.
	if(VidSub_reading())
		VidSub_preroll(DecoderDemux_format_context(DEF_VID_DECORDER_SESSION_ID),
		               vid_player.seek_demux_target_ms);

	// Only this final seek positions the reopened decoder. Never commit a failed probe.
	bool reopen_ok = (Util_decoder_seek(vid_player.seek_demux_pos_ms, MEDIA_SEEK_FLAG_BACKWARD,
	                                    DEF_VID_DECORDER_SESSION_ID) == DEF_SUCCESS);
	if(reopen_ok)
	{
		double end = vid_player.video_info[0].stream_end_ms;
		double target = vid_player.seek_demux_target_ms;
		// Keep the final picture even when it is a non-reference frame.
		Util_decoder_video_set_skip_before((end > 0 && target >= end) ? -1.0 : target, 0,
		                                   DEF_VID_DECORDER_SESSION_ID);
		Util_decoder_clear_cache_packet(DEF_VID_DECORDER_SESSION_ID);
	}

	return reopen_ok;
}

static void handle_command(Vid_command event)
{
	switch(event)
	{
		case DECODE_THREAD_TOGGLE_REQUEST:
			if(session.held)
			{
				// Restart through the normal seek barriers before resuming audio.
				session.held = false;
				session.waiting_video = false;
				vid_decode_start_seek(0);
				Player_apply_pause(false);
			}
			else
				Player_apply_pause(!Playback_paused());
			break;
		case DECODE_THREAD_PAUSE_REQUEST:
		case DECODE_THREAD_RESUME_REQUEST:
			Playback_home(event == DECODE_THREAD_PAUSE_REQUEST);
			break;
		case DECODE_THREAD_SEEK_REQUEST:
		{
			double target = 0;
			if(!VidSeekEngine_take(&target))
				break;

			if(Player_phase() == PLAYER_STATE_PLAYING)
				Util_speaker_pause(DEF_VID_SPEAKER_SESSION_ID);
			Vid_set_input_ended(false);
			session.held = false;
			session.waiting_video = false;
			vid_decode_start_seek(target);

			break;
		}

		case DECODE_THREAD_INCREASE_KEEP_RAM_REQUEST:
		{
			uint32_t previous_size = session.ram_reserve;
			uint32_t raw_image_size = 0;

			if(vid_player.sub_state &
			   PLAYER_SUB_STATE_HW_DECODING) // Hardware decoder only supports 1 track at a time.
				raw_image_size = HW_DECODER_RAW_IMAGE_SIZE;
			else
			{
				for(uint8_t i = 0; i < vid_player.num_of_video_tracks; i++)
					raw_image_size = Util_max(raw_image_size, SW_DECODER_RAW_IMAGE_SIZE(i));
			}

			// Increase RAM amount to keep to reduce the chance of out of memory loop.
			session.ram_reserve = (previous_size + raw_image_size);

			DEF_LOG_STRING("Out of memory has been detected!!!!!");
			DEF_LOG_FORMAT("Increasing RAM amount to keep (%.3fMB->%.3fMB)", (previous_size / 1000.0 / 1000.0),
			               ((previous_size + raw_image_size) / 1000.0 / 1000.0));

			break;
		}
		default:
			break;
	}
}

static bool handle_notice(Vid_notification notification)
{
	uint32_t result;
	switch(notification)
	{
		case READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION:
			/* During PREPARE_SEEKING no new reads are requested, so an EOF arriving
			 * now belongs to a read that started before the seek (the reader
			 * reports it before it handles the seek). Keeping it would leave
			 * EOF set after the seek and block every refill (seek back near
			 * the end -> playback stops). */
			if(Player_phase() != PLAYER_STATE_PREPARE_SEEKING)
			{
				Vid_set_input_ended(true);
			}
			else
				DEF_LOG_STRING("Ignoring EOF from a read started before the seek.");

		// Fall through.
		case READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION:
		{
			session.reader_active = false;
			/* Catch consumption below low water before completion arrived. */
			vid_request_packet_refill(&session.reader_active, Vid_input_ended());
			break;
		}

		case AUDIO_DECODE_THREAD_FINISHED_SEEKING_NOTIFICATION:
		{
			// Do nothing if player state is not prepare seeking.
			if(Player_phase() != PLAYER_STATE_PREPARE_SEEKING)
				break;

			// No old audio is left anywhere: move the demuxer (read_packet uses seek_demux_pos_ms).
			Vid_queue_add_control(Vid_channel(VID_READER), READ_PACKET_THREAD_SEEK_REQUEST,
			                      QUEUE_OPTION_DO_NOT_ADD_IF_EXIST);

			break;
		}

		case DECODE_VIDEO_THREAD_OUTPUT_FAILED_NOTIFICATION:
			if(Player_phase() != PLAYER_STATE_IDLE && Player_phase() != PLAYER_STATE_PREPARE_SEEKING)
				return false;
			break;

		case READ_PACKET_THREAD_FAILED_NOTIFICATION:
			session.reader_active = false;
			if(Player_phase() != PLAYER_STATE_IDLE)
				return false;
			break;

		case READ_PACKET_THREAD_QUIESCED_NOTIFICATION:
		case READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION:
		{
			session.reader_active = false;
			// Do nothing if player state is not prepare seeking.
			if(Player_phase() != PLAYER_STATE_PREPARE_SEEKING)
				break;

			if(vid_player.num_of_video_tracks == 0)
			{
				/* Audio only: the file is not reopened, so reset the audio decoder
				 * (this thread is the only one that uses it). */
				Util_decoder_audio_flush(vid_player.active_audio_track, DEF_VID_DECORDER_SESSION_ID);
				vid_decode_enter_seeking();
				vid_request_packet_refill(&session.reader_active, Vid_input_ended());
			}
			else
			{
				// If there are video tracks, clear the video cache first.
				DEF_LOG_RESULT_SMART(result,
				                     Vid_queue_add_control(Vid_channel(VID_VIDEO),
				                                           DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST,
				                                           QUEUE_OPTION_DO_NOT_ADD_IF_EXIST),
				                     (result == DEF_SUCCESS), result);
			}

			break;
		}

		case DECODE_VIDEO_THREAD_FINISHED_COPYING_PACKET_NOTIFICATION:
		{
			session.waiting_video = false;
			break;
		}

		case CONVERT_THREAD_SEEK_TARGET_REACHED_NOTIFICATION:
		{
			// The frame on screen at the target is in a texture slot (a timeout may have ended the seek
			// already).
			if(Player_phase() == PLAYER_STATE_SEEKING)
				vid_decode_seek_wave_complete();

			break;
		}

		case CONVERT_THREAD_SEEK_TARGET_MISSED_NOTIFICATION:
		{
			if(Player_phase() != PLAYER_STATE_SEEKING)
				break;

			// Decoding started after the target: same target, but jump to an earlier point.
			vid_player.seek_retry_count++;
			vid_player.seek_demux_pos_ms = Util_max_d(
			    vid_player.seek_demux_target_ms - VID_SEEK_RETRY_BACKOFF_MS(vid_player.seek_retry_count), 0.0);
			DEF_LOG_FORMAT("Seek started after the target, retry #%" PRIu8 ".", vid_player.seek_retry_count);

			Vid_set_input_ended(false);
			session.waiting_video = false;
			vid_decode_start_seek_wave();

			break;
		}

		case DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION:
		case CONVERT_THREAD_FINISHED_BUFFERING_NOTIFICATION:
		{
			// Do nothing if player state is not buffering.
			if(Player_phase() != PLAYER_STATE_BUFFERING)
				break;


			Player_finish_wait();
			Vid_wake_converter();
			VidSeekEngine_retry();

			break;
		}

		case CONVERT_THREAD_OUT_OF_BUFFER_NOTIFICATION:
		{
			// A frame or audio can arrive between the converter's check and
			// receipt. Never stop a paused session or an EOF tail.
			if(Player_phase() != PLAYER_STATE_PLAYING || Vid_input_ended() || vid_decode_has_pending_video() ||
			   !Vid_audio_low())
				break;

			Util_speaker_pause(DEF_VID_SPEAKER_SESSION_ID);

			Player_transition(PLAYER_STATE_BUFFERING);
			Vid_wake_converter();
			break;
		}

		case CONVERT_THREAD_FINISHED_CLEARING_CACHE:
		{
			// Do nothing if player state is not prepare seeking.
			if(Player_phase() != PLAYER_STATE_PREPARE_SEEKING)
				break;

			if(!reopen_at_target())
				return false;
			// Preserve the visible picture. Reject a delayed pre-seek draw commit.
			Vid_reset_texture_queue(true);

			// After clearing cache start seeking.
			vid_decode_enter_seeking();
			vid_request_packet_refill(&session.reader_active, Vid_input_ended());

			break;
		}

		default:
			break;
	}

	return true;
}

static void dispatch_packet(bool has_video)
{
	uint32_t result;
	bool key_frame = false;
	uint8_t packet_index = 0;
	Media_packet_type type = MEDIA_PACKET_TYPE_UNKNOWN;
	result = Util_decoder_parse_packet(&type, &packet_index, &key_frame, DEF_VID_DECORDER_SESSION_ID);
	if(result == DEF_ERR_TRY_AGAIN) // Packet is not ready, try again later.
	{
		/* Empty-cache demand also retries a failed refill enqueue. */
		vid_request_packet_refill(&session.reader_active, Vid_input_ended());
		Util_sleep(5000);
		return;
	}
	else if(result != DEF_SUCCESS) // For other errors, log error detail.
	{
		DEF_LOG_RESULT(Util_decoder_parse_packet, false, result);
		Util_sleep(10000);
		return;
	}

	/* A successful parse removed one packet: trigger refill right here. */
	vid_request_packet_refill(&session.reader_active, Vid_input_ended());

	if(type == MEDIA_PACKET_TYPE_UNKNOWN)
	{
		DEF_LOG_STRING("Unknown packet type!!!!!");
		Util_sleep(10000);
		return;
	}
	else if(type == MEDIA_PACKET_TYPE_AUDIO)
	{
		if(vid_player.num_of_audio_tracks > packet_index && packet_index == vid_player.active_audio_track)
		{
			result = Util_decoder_ready_audio_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);
			if(result == DEF_SUCCESS)
			{
				uint8_t *audio = NULL;
				uint32_t audio_samples = 0;
				double pos = 0;

				result = Util_decoder_audio_decode(&audio_samples, &audio, &pos, packet_index,
				                                   DEF_VID_DECORDER_SESSION_ID);

				if(result == DEF_SUCCESS)
				{
					double start_pos = -1;
					uint32_t rate = vid_player.audio_info[packet_index].sample_rate;
					if(!isfinite(pos))
						pos = session.next_audio_ms;
					else if(Player_phase() == PLAYER_STATE_SEEKING && pos > session.seek_audio_progress)
					{
						session.seek_audio_progress = pos;
						vid_decode_seek_mark_progress();
					}
					session.next_audio_ms = pos + (rate ? (double)audio_samples * 1000.0 / rate : 0);

					/* Hand decoded PCM off to the audio thread (convert+speaker happen there), without
					 * the part before a seek target. While SEEKING the speaker is paused, so audio
					 * from the target on just waits there until the video has got there too. */
					if(vid_decode_seek_filter_audio(pos, audio_samples, rate, &start_pos))
					{
						Vid_audio_decoded_data *audio_data =
						    (Vid_audio_decoded_data *)malloc(sizeof(Vid_audio_decoded_data));
						if(audio_data)
						{
							audio_data->audio = audio;
							audio_data->audio_samples = audio_samples;
							audio_data->pos = pos;
							audio_data->start_pos = start_pos;
							audio_data->packet_index = packet_index;
							audio = NULL; // Ownership transferred.

							// Count it first: the audio thread may finish it before Util_queue_add() returns.
							__atomic_add_fetch(&vid_player.audio_chunks_in_flight, 1, __ATOMIC_SEQ_CST);
							result = Util_queue_add(Vid_channel(VID_AUDIO), AUDIO_DECODE_THREAD_DECODE_REQUEST,
							                        audio_data, QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_NONE);
							if(result != DEF_SUCCESS)
							{
								DEF_LOG_RESULT(Util_queue_add, false, result);
								free(audio_data->audio);
								free(audio_data);
								__atomic_sub_fetch(&vid_player.audio_chunks_in_flight, 1, __ATOMIC_SEQ_CST);
							}
							else if(Player_phase() == PLAYER_STATE_SEEKING && !has_video)
								vid_decode_seek_wave_complete();
						}
					}

					// last_decoded_audio_pos is now updated by Vid_audio_decode_thread
					// after audio is actually sent to the speaker (Step 7 A/V sync broadcast).
				}
				else
					DEF_LOG_RESULT(Util_decoder_audio_decode, false, result);

				free(audio);
				audio = NULL;
			}
			else
				DEF_LOG_RESULT(Util_decoder_ready_audio_packet, false, result);
		}
		else // This packet is not what we are looking for now, just skip it.
			Util_decoder_skip_audio_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);
	}
	else if(type == MEDIA_PACKET_TYPE_VIDEO)
	{
		if(vid_player.num_of_video_tracks > packet_index &&
		   (!(vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING) ||
		    ((vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING) && packet_index == 0)))
		{
			Vid_video_packet_data *packet_info = (Vid_video_packet_data *)malloc(sizeof(Vid_video_packet_data));

			if(packet_info)
			{
				packet_info->is_key_frame = key_frame;
				packet_info->packet_index = packet_index;

				session.waiting_video = true;
				// Decode the next frame.
				// Too noisy.

				result = Util_queue_add(Vid_channel(VID_VIDEO), DECODE_VIDEO_THREAD_DECODE_REQUEST, packet_info,
				                        QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_NONE);
				if(result != DEF_SUCCESS)
				{
					/* The queue did not take ownership: nobody will ever send
					 * FINISHED_COPYING, so waiting would stall playback for good. */
					DEF_LOG_RESULT(Util_queue_add, false, result);
					free(packet_info);
					session.waiting_video = false;
					Util_decoder_skip_video_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);
				}
			}
			else
				Util_decoder_skip_video_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);
		}
		else // This packet is not what we are looking for now, just skip it.
			Util_decoder_skip_video_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);
	}
}

// Keep the final frame and open input available for another seek.
static void hold_at_end(void)
{
	if(vid_player.num_of_audio_tracks > 0)
		Util_speaker_pause(DEF_VID_SPEAKER_SESSION_ID);
	Playback_end();

	session.held = true;
	Vid_timeline_update(true);
	// The session stays open. A drag or queued seek may span the last frame.
}

static bool pump_media(void)
{
	uint32_t result;
	if(Player_phase() == PLAYER_STATE_SEEKING && session.seek_progress_ts != 0)
	{
		uint32_t progress = __atomic_load_n(&vid_player.seek_video_progress, __ATOMIC_RELAXED);
		if(progress != session.seen_video_progress)
		{
			session.seen_video_progress = progress;
			vid_decode_seek_mark_progress();
		}
		else if(osGetTime() - session.seek_progress_ts > VID_SEEK_STALL_TIMEOUT_MS)
		{
			DEF_LOG_STRING("SEEKING: no timestamp progress.");
			return false;
		}
	}

	uint16_t num_of_cached_packets = 0;
	uint16_t num_of_video_buffers = 0;
	uint32_t audio_buffers_size = 0;
	uint32_t required_free_ram = 0;
	bool is_speaker_full = false;
	const bool has_video = Vid_has_video(vid_player.num_of_video_tracks, vid_player.video_frametime);
	// Calculate how much free RAM we need and check buffer health.
	// To prevent out of memory on other tasks, make sure we have at least :
	// ram_to_keep_base + (raw image size * 2) for hardware decoding.
	// ram_to_keep_base + (raw image size * (1 + num_of_threads)) for software decoding.
	if(vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING) // Hardware decoder only supports 1 track at a time.
	{
		required_free_ram = (session.ram_reserve + (HW_DECODER_RAW_IMAGE_SIZE * 2));
		num_of_video_buffers = Util_decoder_mvd_get_available_raw_image_num(DEF_VID_DECORDER_SESSION_ID);
	}
	else
	{
		uint8_t num_of_active_threads = 1;

		for(uint8_t i = 0; i < vid_player.num_of_video_tracks; i++)
			num_of_active_threads = Util_max(num_of_active_threads,
			                                 ((vid_player.video_info[i].thread_type == MEDIA_THREAD_TYPE_FRAME)
			                                      ? vid_player.num_of_threads
			                                      : 1));

		for(uint8_t i = 0; i < vid_player.num_of_video_tracks; i++)
		{
			required_free_ram =
			    Util_max(required_free_ram, (session.ram_reserve +
				                             (SW_DECODER_RAW_IMAGE_SIZE(i) * (num_of_active_threads + 1))));
			num_of_video_buffers =
			    Util_max(num_of_video_buffers,
				         Util_decoder_video_get_available_raw_image_num(i, DEF_VID_DECORDER_SESSION_ID));
		}
	}
	num_of_cached_packets = Util_decoder_get_available_packet_num(DEF_VID_DECORDER_SESSION_ID);
	is_speaker_full =
	    (vid_player.num_of_audio_tracks > 0 &&
		 (Util_speaker_get_available_buffer_num(DEF_VID_SPEAKER_SESSION_ID) + 1) >= DEF_SPEAKER_MAX_BUFFERS);

	Vid_timeline_update(session.held);

	// If file does NOT have normal videos, update bar pos to see if the position has changed
	// so that we can update the screen when it gets changed.
	if(!Vid_has_video(vid_player.num_of_video_tracks, vid_player.video_frametime))
	{
		// We want to update screen every 100ms hence divide by 100.
		//(session.audio_bar_pos has been registerd in watch list.)
		session.audio_bar_pos = (uint32_t)(Vid_timeline().position / 100);
	}

	if(num_of_cached_packets == 0 && Vid_input_ended())
	{
		// We consumed all of packets.
		bool is_audio_done = true;
		bool is_video_done = true;

		// Wait for audio playback.
		if(vid_player.num_of_audio_tracks > 0)
		{
			/* Decoded audio goes audio thread -> speaker. Look in that order: a chunk is
			 * counted until it is in the speaker queue, so it is seen at least once. */
			if(__atomic_load_n(&vid_player.audio_chunks_in_flight, __ATOMIC_SEQ_CST) > 0)
				is_audio_done = false;

			audio_buffers_size = Util_speaker_get_available_buffer_size(DEF_VID_SPEAKER_SESSION_ID);
			if(audio_buffers_size > 0)
				is_audio_done = false;
		}

		// Wait for video playback.
		if(has_video)
		{
			/* After the last packet, send one drain request to the video thread. It is
			 * handled after all decode requests, so its answer means that the last packet
			 * was decoded (also by MVD), and for software decoding that the frames the
			 * codec still held (B-frame delay) were taken out. Playback is not finished
			 * until that is done AND every frame has been shown. The state is
			 * checked before the pending frames, since draining adds frames. */
			{
				uint8_t drain_state = __atomic_load_n(&vid_player.video_drain_state, __ATOMIC_SEQ_CST);

				if(drain_state == VID_DRAIN_NONE && !session.waiting_video)
				{
					// Mark first: the video thread may finish before Util_queue_add() returns.
					__atomic_store_n(&vid_player.video_drain_state, VID_DRAIN_REQUESTED, __ATOMIC_SEQ_CST);
					if(Util_queue_add(Vid_channel(VID_VIDEO), DECODE_VIDEO_THREAD_DRAIN_REQUEST, NULL,
					                  QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_DO_NOT_ADD_IF_EXIST) != DEF_SUCCESS)
						__atomic_store_n(&vid_player.video_drain_state, VID_DRAIN_NONE,
						                 __ATOMIC_SEQ_CST); // Retry next loop.
				}

				if(__atomic_load_n(&vid_player.video_drain_state, __ATOMIC_SEQ_CST) != VID_DRAIN_DONE)
					is_video_done = false;
			}

			if(vid_decode_has_pending_video())
				is_video_done = false;
		}

		if(Player_phase() == PLAYER_STATE_SEEKING)
		{
			if(!is_video_done)
			{
				// The last frames are still being decoded or checked.
				Util_sleep(2000);
				return true;
			}

			// A shorter video must never reset an already positioned audio stream.
			// The convert thread retains the final decoded picture during preroll.
			vid_decode_seek_wave_complete();
			return true;
		}

		// Stop buffering if we completely reached EOF.
		if(Player_phase() == PLAYER_STATE_BUFFERING)
		{
			// Notify we've done buffering (can't buffer anymore).
			DEF_LOG_RESULT_SMART(result,
			                     Util_queue_add(Vid_channel(VID_NOTICES),
			                                    DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION, NULL,
			                                    QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_NONE),
			                     (result == DEF_SUCCESS), result);
			Util_sleep(10000);
			return true;
		}

		if(is_audio_done && is_video_done && !session.held &&
		   (Player_phase() == PLAYER_STATE_PLAYING || Player_phase() == PLAYER_STATE_PAUSE))
		{
			hold_at_end();
			return true;
		}

		Util_sleep(10000);
		return true;
	}

	/* Seeking: the speaker (paused) is filled with more than 10 s of audio after the target, but
	 * no video frame has reached it. The video can't be decoded; go on instead of losing audio. */
	if(is_speaker_full && has_video && Player_phase() == PLAYER_STATE_SEEKING)
	{
		DEF_LOG_STRING("SEEKING: no video frame at the target, continue from here.");
		vid_decode_seek_wave_complete();
	}

	// Also apply backpressure in audio-only tails: no more video frames may arrive.
	if(is_speaker_full)
	{
		if(Player_phase() == PLAYER_STATE_BUFFERING)
		{
			// Notify we've done buffering (can't buffer anymore).
			DEF_LOG_RESULT_SMART(result,
			                     Util_queue_add(Vid_channel(VID_NOTICES),
			                                    DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION, NULL,
			                                    QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_NONE),
			                     (result == DEF_SUCCESS), result);
		}

		Util_sleep(10000);
		return true;
	}

	if(session.waiting_video)
		return true; // Already waited for the video handoff notification above.

	if(vid_decode_wait_for_capacity(num_of_video_buffers, required_free_ram))
	{
		if(Player_phase() == PLAYER_STATE_BUFFERING)
		{
			// Low memory or full ring: resume now so consumption can restart.
			Util_queue_add(Vid_channel(VID_NOTICES), DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION, NULL,
			               QUEUE_OP_TIMEOUT_US, QUEUE_OPTION_DO_NOT_ADD_IF_EXIST);
		}
		else
			session.wait_for_raw_space = true;
		return true;
	}

	dispatch_packet(has_video);
	return true;
}

void Vid_decode_thread(void *arg)
{
	(void)arg;
	memset(&session, 0, sizeof(session));
	while(Vid_pipeline_running())
	{
		uint64_t wait, timeout_us = DEF_THREAD_ACTIVE_SLEEP_TIME;
		uint32_t event = NONE_REQUEST, notification, message;
		// The controller is the sole command consumer. A raw release also signals
		// its receive event, so a wake without a command just rechecks capacity.
		if(Player_phase() != PLAYER_STATE_IDLE)
			timeout_us = session.wait_for_raw_space ? VID_RAW_SPACE_TIMEOUT_US : 0;
		session.wait_for_raw_space = false;

		if(Util_queue_get(Vid_channel(VID_CONTROL), &message, NULL, timeout_us) == DEF_SUCCESS &&
		   Vid_receive(message, Vid_session_id(), &event))
		{
			if(event == DECODE_THREAD_ABORT_REQUEST || event == DECODE_THREAD_SHUTDOWN_REQUEST)
			{
				close_session();
				if(event == DECODE_THREAD_SHUTDOWN_REQUEST)
					Vid_pipeline_stop();
				continue;
			}
			if(event == DECODE_THREAD_PLAY_REQUEST)
			{
				Vid_file *file = Player_take_request();
				if(!file)
					continue;
				if(Player_phase() != PLAYER_STATE_IDLE)
					close_session();
				if(!open_session(file))
					goto playback_error;
			}
			else
				handle_command(event);
		}
		VidSeekEngine_retry();
		wait = session.waiting_video && event == NONE_REQUEST ? VID_DECODE_WAIT_VIDEO_DECODER_US : 0;
		if(Util_queue_get(Vid_channel(VID_NOTICES), &message, NULL, wait) == DEF_SUCCESS &&
		   Vid_receive(message, Vid_seek_id(), &notification) && !handle_notice(notification))
			goto playback_error;
		if(Player_phase() == PLAYER_STATE_IDLE)
			continue;
		if(Player_phase() == PLAYER_STATE_PREPARE_SEEKING)
		{
			Util_sleep(1000);
			continue;
		}
		if(pump_media())
			continue;
	playback_error:
		if(!Util_decoder_io_abort_requested(DEF_VID_DECORDER_SESSION_ID))
			Player_notify(PLAYER_ERROR);
		close_session();
	}
	threadExit(0);
}
