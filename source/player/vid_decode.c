#include "playback_session.h"
#include "vid_lifetime.h"
#include "vid_playback.h"
#include "vid_renderer.h"
#include "vid_pipeline.h"
#include "vid_conveyor.h"
#include "video_player.h"
#include "vid_control.h"
#include "system/util/decoder_demux.h"
#include "vid_settings.h"
#include "vid_sync.h"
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
/* While the video thread still holds the previous packet (it is decoding a
 * frame, ~20-40 ms on O3DS), block on the notification queue: its
 * FINISHED_COPYING notification wakes this thread at once. This replaces a 1 ms
 * sleep poll that woke this REALTIME core-0 thread ~1000 times/s, taking time
 * from the FFmpeg slice worker that shares core 0. The cap bounds command
 * latency (pause/seek/abort). */
#define VID_DECODE_WAIT_VIDEO_DECODER_US ((uint64_t)10000)

static PlaybackSession session;
void Vid_session_note_progress(void)
{
	session.seek_progress_ts = osGetTime();
}

static void vid_decode_seek_clear_state(void)
{
	session.seek_progress_ts = 0;
	session.seek_audio_cut_pending = false;
	Vid_set_preview_pending(false);
}

/* End of one seek wave: the target was reached (or can not be reached). */
void Vid_session_seek_complete(void)
{
	session.seek_progress_ts = 0;
	if(Vid_media_has_video())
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

/* Configure target/preroll for a user seek without starting the barrier yet. */
static void vid_decode_configure_seek(double target_ms)
{
	session.exact = Vid_settings_read().seek_exact;
	session.plan.target_ms = target_ms;
	session.plan.demux_ms = target_ms;
	session.plan.retries = 0;
	if(!Vid_media_has_video())
		session.plan.demux_ms = Util_max_d(target_ms - VID_SEEK_AUDIO_PREROLL_MS, 0.0);
	// TS/PS seek by DTS, often into the middle of a GOP. Back up on the first
	// exact attempt to avoid reopening again on the next (too late) keyframe.
	else if(session.exact && Vid_media_info()->video_info[0].needs_seek_preroll)
	{
		const double video_end = Vid_media_info()->video_info[0].stream_end_ms;
		// In an audio-only tail, land before the last GOP so that the final
		// picture is still recoverable. Keep the requested sound time unchanged.
		double start = (video_end > 0 && target_ms >= video_end) ? video_end : target_ms;
		session.plan.retries = 1;
		session.plan.demux_ms = Util_max_d(0.0, start - VID_SEEK_MPEG_PREROLL_MS);
	}
}

/* Start one generation-tagged seek wave.
 * Advances Vid_seek_id() and dispatches quiesce/flush barriers to audio, reader,
 * and video->convert stages in parallel. Stale work/notices from prior generations
 * are automatically dropped by generation mismatch. */
static void vid_decode_start_seek_wave(void)
{
	VidConveyor_discard_audio(&session.pending_audio);
	Player_transition(PLAYER_STATE_PREPARE_SEEKING);

	Vid_set_input_ended(false);
	Vid_drain_reset();
	session.waiting_video = false;
	session.reader_active = false;
	vid_decode_seek_clear_state();

	Vid_publish_seek_plan(session.plan);
	VidConveyor_begin_seek_barrier(&session.seek_barrier,
	                               Vid_media_info()->num_of_audio_tracks > 0,
	                               Vid_media_info()->num_of_video_tracks > 0);
}

/* A seek to target_ms requested by the user. */
static void vid_decode_start_seek(double target_ms)
{
	vid_decode_configure_seek(target_ms);
	vid_decode_start_seek_wave();
}

/* Keyframe seek: move the target to the keyframe before it, so that nothing has to be decoded
 * and thrown away. Everything else works like an exact seek to that keyframe: the
 * sound is cut at the same time, so picture and sound start together.
 * Call it while no other thread uses the demuxer, and seek to seek_demux_pos_ms afterwards. */
static void vid_decode_move_target_to_keyframe(void)
{
	double target_ms = session.plan.target_ms;

	// This seek has already fallen back to the exact position (see below).
	if(session.plan.retries > 0)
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
			session.plan.target_ms = Util_max_d(keyframe_ms, 0.0);
			session.plan.demux_ms = demux_pos_ms;
			// The keyframe was really found after this jump: never jump again, even if its frame gets a
			// slightly later timestamp.
			session.plan.retries = VID_SEEK_MAX_RETRIES;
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
	double target_ms = session.plan.target_ms;

	/* Every position now means "the target". The audio clock too: the speaker is empty,
	 * and the first sample it gets will be the one at the target. */
	Vid_clock_reset(target_ms);

	session.next_audio_ms = session.plan.demux_ms;
	session.seek_audio_progress = -1;
	session.seen_video_progress = Vid_seek_progress();
	session.seek_audio_cut_pending = (Vid_media_info()->num_of_audio_tracks > 0);
	session.seek_late_audio_chunks = 0;
	Vid_session_note_progress();
	Vid_publish_seek_plan(session.plan);
	Player_transition(PLAYER_STATE_SEEKING);
}

void Vid_session_reset(void)
{
	VidSeekEngine_reset();
	Vid_set_input_ended(false);
	Vid_timeline_open(0);
	session.plan.target_ms = 0;
	session.plan.demux_ms = 0;
	session.plan.retries = 0;
	Vid_set_preview_pending(false);
}

static void close_session(void)
{
	VidConveyor_discard_audio(&session.pending_audio);
	if(Player_phase() != PLAYER_STATE_IDLE)
	{
		VidSeekEngine_mark_playback_not_started();
		VidConveyor_cancel_seek_barrier(&session.seek_barrier);
		/* Advance seek generation immediately so in-flight reads, decodes,
		 * conversions, and audio speaker waits bail out before ABORT arrives. */
		Vid_begin_seek();
		Util_decoder_request_io_abort(DEF_VID_DECORDER_SESSION_ID);
		// Video may send a final cache-clear to conversion. Join in producer order.
		VidConveyor_stop_worker(VID_READER);
		VidConveyor_stop_worker(VID_VIDEO);
		VidConveyor_stop_worker(VID_CONVERT);
		if(Vid_media_info()->num_of_audio_tracks)
		{
			VidConveyor_stop_worker(VID_AUDIO);
		}
		Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &session.audio_bar_pos);
		Vid_media_close();
		Vid_media_reset();
	}
	Player_transition(PLAYER_STATE_IDLE);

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
	Vid_drain_reset();
	if(!Vid_media_open(&session.file))
		return false;
	// Set media duration.
	Vid_timeline_open(Vid_media_duration_ms());

	Renderer_refresh_layout();
	Player_transition(PLAYER_STATE_PLAYING);
	/* 初始化完成：仅实际使用 H.264 硬解时继续等待首帧。 */
	if(!(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING))
		VidSeekEngine_mark_playback_started(Vid_session_id());

	// Initial fill uses the same event path as consumption.
	Vid_pump_request_refill(&session.reader_active, Vid_input_ended());

	// Start converting color, this thread keeps running unless we send abort request.
	if(VidConveyor_send_convert_start(Vid_seek_id()) != DEF_SUCCESS)
		return false;

	if(!Vid_media_has_video())
		Util_watch_add(WATCH_HANDLE_VIDEO_PLAYER, &session.audio_bar_pos, sizeof(session.audio_bar_pos));

	// Log media info for better debugging.
	Vid_log_media_info();

	Player_notify(PLAYER_OPENED);

	Player_scene_changed(!Vid_media_info()->num_of_video_tracks);
	return true;
}

static bool reopen_at_target(void)
{
	if(!Vid_media_reopen(&session.file))
		return false;
	Player_refresh_metadata();
	if(!session.exact && Vid_media_has_video())
		vid_decode_move_target_to_keyframe();

	// A subtitle may begin before the GOP that contains the seek target.
	if(VidSub_reading())
		VidSub_preroll(DecoderDemux_format_context(DEF_VID_DECORDER_SESSION_ID),
		               session.plan.target_ms);

	// Only this final seek positions the reopened decoder. Never commit a failed probe.
	bool reopen_ok = (Util_decoder_seek(session.plan.demux_ms, MEDIA_SEEK_FLAG_BACKWARD,
	                                    DEF_VID_DECORDER_SESSION_ID) == DEF_SUCCESS);
	if(reopen_ok)
	{
		double end = Vid_media_info()->video_info[0].stream_end_ms;
		double target = session.plan.target_ms;
		// Keep the final picture even when it is a non-reference frame.
		Util_decoder_video_set_skip_before((end > 0 && target >= end) ? -1.0 : target, 0,
		                                   DEF_VID_DECORDER_SESSION_ID);
		Util_decoder_clear_cache_packet(DEF_VID_DECORDER_SESSION_ID);
	}

	return reopen_ok;
}

/* Finalize a seek wave once all active worker stages have acknowledged the barrier. */
static bool vid_decode_finish_seek_barrier(void)
{
	/* If the user dragged again during PREPARE_SEEKING, adopt the latest target
	 * right before the expensive reopen_at_target() to skip a throwaway reopen. */
	double newer = 0;
	if(VidSeekEngine_take_pending(&newer))
	{
		VidConveyor_diag_inc_seek_coalesced();
		if(Vid_media_info()->num_of_video_tracks > 0)
			vid_decode_configure_seek(newer);
		else
		{
			vid_decode_start_seek(newer);
			return true;
		}
	}

	if(Vid_media_info()->num_of_video_tracks == 0)
	{
		/* Audio only: the file is not reopened, so reset the audio decoder
		 * (this thread is the only one that uses it). */
		Util_decoder_audio_flush(Vid_media_info()->active_audio_track, DEF_VID_DECORDER_SESSION_ID);
	}
	else
	{
		if(!reopen_at_target())
			return false;
		// Preserve the visible picture. Reject a delayed pre-seek draw commit.
		Vid_reset_texture_queue(true);
	}

	vid_decode_enter_seeking();
	Vid_pump_request_refill(&session.reader_active, Vid_input_ended());
	return true;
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

			if(Vid_media_info()->sub_state &
			   PLAYER_SUB_STATE_HW_DECODING) // Hardware decoder only supports 1 track at a time.
				raw_image_size = HW_DECODER_RAW_IMAGE_SIZE;
			else
			{
				for(uint8_t i = 0; i < Vid_media_info()->num_of_video_tracks; i++)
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

static bool handle_notice(uint32_t notice_gen, Vid_notification notification)
{
	switch(notification)
	{
		case READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION:
			/* Generation tagging drops pre-seek EOFs automatically; keep phase guard as defense in depth. */
			if(Player_phase() != PLAYER_STATE_PREPARE_SEEKING)
				Vid_set_input_ended(true);
			else
				DEF_LOG_STRING("Ignoring EOF from a read started before the seek.");

		// Fall through.
		case READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION:
		{
			session.reader_active = false;
			/* Catch consumption below low water before completion arrived. */
			Vid_pump_request_refill(&session.reader_active, Vid_input_ended());
			break;
		}

		case AUDIO_DECODE_THREAD_FINISHED_SEEKING_NOTIFICATION:
		{
			if(Player_phase() == PLAYER_STATE_PREPARE_SEEKING &&
			   VidConveyor_ack_seek_barrier(&session.seek_barrier, notice_gen, VID_SEEK_ACK_AUDIO))
				return vid_decode_finish_seek_barrier();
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
			if(Player_phase() == PLAYER_STATE_PREPARE_SEEKING &&
			   VidConveyor_ack_seek_barrier(&session.seek_barrier, notice_gen, VID_SEEK_ACK_READER))
				return vid_decode_finish_seek_barrier();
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
				Vid_session_seek_complete();

			break;
		}

		case CONVERT_THREAD_SEEK_TARGET_MISSED_NOTIFICATION:
		{
			if(Player_phase() != PLAYER_STATE_SEEKING)
				break;

			// Decoding started after the target: same target, but jump to an earlier point.
			session.plan.retries++;
			session.plan.demux_ms = Util_max_d(
			    session.plan.target_ms - VID_SEEK_RETRY_BACKOFF_MS(session.plan.retries), 0.0);
			VidConveyor_diag_inc_seek_retry();
			DEF_LOG_FORMAT("Seek started after the target, retry #%" PRIu8 ".", session.plan.retries);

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
			if(Player_phase() != PLAYER_STATE_PLAYING || Vid_input_ended() || Vid_pump_has_pending_video() ||
			   !Vid_audio_low())
				break;

			Util_speaker_pause(DEF_VID_SPEAKER_SESSION_ID);

			Player_transition(PLAYER_STATE_BUFFERING);
			Vid_wake_converter();
			break;
		}

		case CONVERT_THREAD_FINISHED_CLEARING_CACHE:
		{
			if(Player_phase() == PLAYER_STATE_PREPARE_SEEKING &&
			   VidConveyor_ack_seek_barrier(&session.seek_barrier, notice_gen, VID_SEEK_ACK_VIDEO))
				return vid_decode_finish_seek_barrier();
			break;
		}

		default:
			break;
	}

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

		if(VidConveyor_receive(VID_CONTROL, &message, NULL, timeout_us) == DEF_SUCCESS &&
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
		wait = (session.waiting_video || Player_phase() == PLAYER_STATE_PREPARE_SEEKING) &&
		       event == NONE_REQUEST ? VID_DECODE_WAIT_VIDEO_DECODER_US : 0;
		if(VidConveyor_receive(VID_NOTICES, &message, NULL, wait) == DEF_SUCCESS)
		{
			if(!Vid_receive(message, Vid_seek_id(), &notification))
				VidConveyor_diag_inc_stale_notice();
			else if(!handle_notice(message & ~255u, (Vid_notification)notification))
				goto playback_error;
		}
		if(Player_phase() == PLAYER_STATE_IDLE || Player_phase() == PLAYER_STATE_PREPARE_SEEKING)
			continue;
		if(Vid_pump_step(&session))
			continue;
	playback_error:
		if(!Util_decoder_io_abort_requested(DEF_VID_DECORDER_SESSION_ID))
			Player_notify(PLAYER_ERROR);
		close_session();
	}
	threadExit(0);
}
