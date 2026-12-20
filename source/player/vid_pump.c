#include "playback_session.h"
#include "vid_control.h"
#include "vid_playback.h"
#include "vid_seek_internal.h"
#include "vid_sync.h"
#include "video_player.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/speaker.h"
#include <3ds/os.h>
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>

/* SEEKING: give up on the exact position when nothing at all has moved for this long
 * (damaged file, blocked SD card). Decoding from the keyframe to the target can take
 * longer than this in total, so it is measured from the last progress, not from the start. */
#define VID_SEEK_STALL_TIMEOUT_MS ((uint64_t)5000)

/* Precise seek, audio side: decide about one decoded chunk.
 * Returns false if it ends before the target (drop it). Otherwise *start_pos is the time
 * to cut its beginning at (negative = keep it whole). */
static bool vid_decode_seek_filter_audio(PlaybackSession *session, double pos, uint32_t samples, uint32_t sample_rate, double *start_pos)
{
	double end_pos = pos;

	*start_pos = -1;

	if(!session->seek_audio_cut_pending)
		return true;

	if(sample_rate > 0)
		end_pos += ((double)samples * 1000.0 / sample_rate);

	if(end_pos <= session->plan.target_ms)
	{
		if(Player_phase() == PLAYER_STATE_SEEKING)
			return false;

		/* The video has reached the target and the audio is stored a bit behind it in the file.
		 * If this goes on, its timestamps are unusable: better play it than stay silent. */
		session->seek_late_audio_chunks++;
		if(session->seek_late_audio_chunks < VID_SEEK_MAX_LATE_AUDIO_CHUNKS)
			return false;
	}
	else
		*start_pos = session->plan.target_ms;

	session->seek_audio_cut_pending = false;
	return true;
}

/* End of playback: is there still a decoded video frame the player can show?
 * A frame moves raw image -> in flight (convert thread) -> texture slot, and
 * each move marks the new place before leaving the old one. Reading in that
 * same order (raw, in flight, slots) therefore sees every frame at least once.
 * The old check looked only at raw images, so up to VIDEO_BUFFERS - 1
 * converted frames were never shown when playback ended. */
bool Vid_pump_has_pending_video(void)
{
	uint8_t num_of_tracks = Vid_media_info()->num_of_video_tracks;
	uint16_t raw[EYE_MAX] = {
	    0,
	};
	uint32_t min_pending = UINT32_MAX;

	if(num_of_tracks > EYE_MAX)
		num_of_tracks = EYE_MAX;
	if(num_of_tracks == 0)
		return false;

	if(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING)
		raw[0] = Util_decoder_mvd_get_available_raw_image_num(DEF_VID_DECORDER_SESSION_ID);
	else
	{
		for(uint8_t i = 0; i < num_of_tracks; i++)
			raw[i] = Util_decoder_video_get_available_raw_image_num(i, DEF_VID_DECORDER_SESSION_ID);
	}

	if(Vid_converting())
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
void Vid_pump_request_refill(bool *reader_active, bool is_eof)
{
	if(*reader_active || is_eof || Util_decoder_io_abort_requested(DEF_VID_DECORDER_SESSION_ID))
		return;
	if(Player_phase() != PLAYER_STATE_PLAYING && Player_phase() != PLAYER_STATE_PAUSE &&
	   Player_phase() != PLAYER_STATE_BUFFERING && Player_phase() != PLAYER_STATE_SEEKING)
		return;
	if(Util_decoder_get_available_packet_num(DEF_VID_DECORDER_SESSION_ID) >= VID_PACKET_LOW_WATER_MARK)
		return;

	uint32_t result = VidConveyor_request_read();
	*reader_active = (result == DEF_SUCCESS);
}

static bool dispatch_packet(PlaybackSession *session)
{
	uint32_t result;
	bool key_frame = false;
	uint8_t packet_index = 0;
	Media_packet_type type = MEDIA_PACKET_TYPE_UNKNOWN;
	result = Util_decoder_parse_packet(&type, &packet_index, &key_frame, DEF_VID_DECORDER_SESSION_ID);
	if(result == DEF_ERR_TRY_AGAIN) // Packet is not ready, try again later.
	{
		/* Empty-cache demand also retries a failed refill enqueue. */
		Vid_pump_request_refill(&session->reader_active, Vid_input_ended());
		Util_sleep(5000);
		return true;
	}
	else if(result != DEF_SUCCESS) // For other errors, log error detail.
	{
		DEF_LOG_RESULT(Util_decoder_parse_packet, false, result);
		Util_sleep(10000);
		return true;
	}

	/* A successful parse removed one packet: trigger refill right here. */
	Vid_pump_request_refill(&session->reader_active, Vid_input_ended());

	if(type == MEDIA_PACKET_TYPE_UNKNOWN)
	{
		DEF_LOG_STRING("Unknown packet type!!!!!");
		Util_sleep(10000);
		return true;
	}
	else if(type == MEDIA_PACKET_TYPE_AUDIO)
	{
		if(Vid_media_info()->num_of_audio_tracks > packet_index && packet_index == Vid_media_info()->active_audio_track)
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
					uint32_t rate = Vid_media_info()->audio_info[packet_index].sample_rate;
					if(!isfinite(pos))
						pos = session->next_audio_ms;
					else if(Player_phase() == PLAYER_STATE_SEEKING && pos > session->seek_audio_progress)
					{
						session->seek_audio_progress = pos;
						Vid_session_note_progress();
					}
					session->next_audio_ms = pos + (rate ? (double)audio_samples * 1000.0 / rate : 0);

					/* Hand decoded PCM off to the audio thread (convert+speaker happen there), without
					 * the part before a seek target. While SEEKING the speaker is paused, so audio
					 * from the target on just waits there until the video has got there too. */
					if(vid_decode_seek_filter_audio(session, pos, audio_samples, rate, &start_pos))
					{
						session->pending_audio = malloc(sizeof(*session->pending_audio));
						if(!session->pending_audio)
						{
							free(audio);
							return false;
						}
						*session->pending_audio = (Vid_audio_decoded_data){
							.audio = audio, .audio_samples = audio_samples, .pos = pos,
							.start_pos = start_pos, .packet_index = packet_index, .seek_gen = Vid_seek_id()
						};
						audio = NULL;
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
		if(Vid_media_info()->num_of_video_tracks > packet_index &&
		   (!(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING) ||
		    ((Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING) && packet_index == 0)))
		{
			session->waiting_video = true;
			result = VidConveyor_send_video_packet(Vid_seek_id(), packet_index, key_frame);
			if(result != DEF_SUCCESS)
			{
				/* The conveyor did not take ownership: nobody will ever send
				 * FINISHED_COPYING, so waiting would stall playback for good. */
				session->waiting_video = false;
				Util_decoder_skip_video_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);
			}
		}
		else // This packet is not what we are looking for now, just skip it.
			Util_decoder_skip_video_packet(packet_index, DEF_VID_DECORDER_SESSION_ID);
	}
	return true;
}

/* Retry exactly this chunk before parsing more packets, including at EOF. */
static bool flush_pending_audio(PlaybackSession *session, bool has_video)
{
	uint32_t result = VidConveyor_send_audio_chunk(&session->pending_audio);
	if(result == DEF_ERR_TRY_AGAIN)
		return true; // Return to the control loop, never spin inside the send.
	if(result != DEF_SUCCESS)
		return false;
	if(Player_phase() == PLAYER_STATE_SEEKING && !has_video)
		Vid_session_seek_complete();
	return true;
}

// Keep the final frame and open input available for another seek.
static void hold_at_end(PlaybackSession *session)
{
	if(Vid_media_info()->num_of_audio_tracks > 0)
		Util_speaker_pause(DEF_VID_SPEAKER_SESSION_ID);
	Playback_end();

	session->held = true;
	Vid_timeline_update(true);
	// The session stays open. A drag or queued seek may span the last frame.
}

bool Vid_pump_step(PlaybackSession *session)
{
	uint32_t result;
	if(Player_phase() == PLAYER_STATE_SEEKING && session->seek_progress_ts != 0)
	{
		uint32_t progress = Vid_seek_progress();
		if(progress != session->seen_video_progress)
		{
			session->seen_video_progress = progress;
			Vid_session_note_progress();
		}
		else if(osGetTime() - session->seek_progress_ts > VID_SEEK_STALL_TIMEOUT_MS)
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
	const bool has_video = Vid_media_has_video();
	// Calculate how much free RAM we need and check buffer health.
	// To prevent out of memory on other tasks, make sure we have at least :
	// ram_to_keep_base + (raw image size * 2) for hardware decoding.
	// ram_to_keep_base + (raw image size * (1 + num_of_threads)) for software decoding.
	if(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING) // Hardware decoder only supports 1 track at a time.
	{
		required_free_ram = (session->ram_reserve + (HW_DECODER_RAW_IMAGE_SIZE * 2));
		num_of_video_buffers = Util_decoder_mvd_get_available_raw_image_num(DEF_VID_DECORDER_SESSION_ID);
	}
	else
	{
		uint8_t num_of_active_threads = 1;

		for(uint8_t i = 0; i < Vid_media_info()->num_of_video_tracks; i++)
			num_of_active_threads = Util_max(num_of_active_threads,
			                                 ((Vid_media_info()->video_info[i].thread_type == MEDIA_THREAD_TYPE_FRAME)
			                                      ? Vid_media_info()->num_of_threads
			                                      : 1));

		for(uint8_t i = 0; i < Vid_media_info()->num_of_video_tracks; i++)
		{
			required_free_ram =
			    Util_max(required_free_ram, (session->ram_reserve +
				                             (SW_DECODER_RAW_IMAGE_SIZE(i) * (num_of_active_threads + 1))));
			num_of_video_buffers =
			    Util_max(num_of_video_buffers,
				         Util_decoder_video_get_available_raw_image_num(i, DEF_VID_DECORDER_SESSION_ID));
		}
	}
	num_of_cached_packets = Util_decoder_get_available_packet_num(DEF_VID_DECORDER_SESSION_ID);
	is_speaker_full =
	    (Vid_media_info()->num_of_audio_tracks > 0 &&
		 (Util_speaker_get_available_buffer_num(DEF_VID_SPEAKER_SESSION_ID) + 1) >= DEF_SPEAKER_MAX_BUFFERS);

	// Reuse this controller sample. The renderer must never query a
	// decoder that may be closing or reopening on the controller thread.
	uint64_t now = osGetTime();
	if(now - session->last_buffer_sample >= 100)
	{
		session->last_buffer_sample = now;
		unsigned available = Player_phase() == PLAYER_STATE_BUFFERING
			? num_of_video_buffers + Vid_texture_depth(EYE_LEFT) : 0;
		Vid_timeline_progress(Util_min_d(100.0, 100.0 * available / VID_FIXED_RESTART_PLAYBACK_THRESHOLD));
	}
	Vid_timeline_update(session->held);

	// If file does NOT have normal videos, update bar pos to see if the position has changed
	// so that we can update the screen when it gets changed.
	if(!has_video)
	{
		// We want to update screen every 100ms hence divide by 100.
		//(session->audio_bar_pos has been registerd in watch list.)
		session->audio_bar_pos = (uint32_t)(Vid_timeline().position / 100);
	}

	if(session->pending_audio && !is_speaker_full)
		return flush_pending_audio(session, has_video);

	if(!session->pending_audio && num_of_cached_packets == 0 && Vid_input_ended())
	{
		// We consumed all of packets.
		bool is_audio_done = true;
		bool is_video_done = true;

		// Wait for audio playback.
		if(Vid_media_info()->num_of_audio_tracks > 0)
		{
			/* Decoded audio goes audio thread -> speaker. Look in that order: a chunk is
			 * counted until it is in the speaker queue, so it is seen at least once. */
			if(Vid_audio_pending() > 0)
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
				uint8_t drain_state = Vid_drain_state();

				if(drain_state == VID_DRAIN_NONE && !session->waiting_video)
				{
					// Mark first: the video thread may finish before Util_queue_add() returns.
					Vid_drain_request();
					if(VidConveyor_send_video_drain(Vid_seek_id()) != DEF_SUCCESS)
						Vid_drain_reset(); // Retry next loop.
				}

				if(Vid_drain_state() != VID_DRAIN_DONE)
					is_video_done = false;
			}

			if(Vid_pump_has_pending_video())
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
			Vid_session_seek_complete();
			return true;
		}

		// Stop buffering if we completely reached EOF.
		if(Player_phase() == PLAYER_STATE_BUFFERING)
		{
			// Notify we've done buffering (can't buffer anymore).
			DEF_LOG_RESULT_SMART(result,
			                     VidConveyor_notify(Vid_seek_id(),
			                                        DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION),
			                     (result == DEF_SUCCESS), result);
			Util_sleep(10000);
			return true;
		}

		if(is_audio_done && is_video_done && !session->held &&
		   (Player_phase() == PLAYER_STATE_PLAYING || Player_phase() == PLAYER_STATE_PAUSE))
		{
			hold_at_end(session);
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
		Vid_session_seek_complete();
	}

	// Also apply backpressure in audio-only tails: no more video frames may arrive.
	if(is_speaker_full)
	{
		if(Player_phase() == PLAYER_STATE_BUFFERING)
		{
			// Notify we've done buffering (can't buffer anymore).
			DEF_LOG_RESULT_SMART(result,
			                     VidConveyor_notify(Vid_seek_id(),
			                                        DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION),
			                     (result == DEF_SUCCESS), result);
		}

		Util_sleep(10000);
		return true;
	}

	if(session->waiting_video)
		return true; // Already waited for the video handoff notification above.

	if(vid_decode_wait_for_capacity(num_of_video_buffers, required_free_ram))
	{
		if(Player_phase() == PLAYER_STATE_BUFFERING)
		{
			// Low memory or full ring: resume now so consumption can restart.
			VidConveyor_notify(Vid_seek_id(), DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION);
		}
		else
			session->wait_for_raw_space = true;
		return true;
	}

	if(!dispatch_packet(session))
		return false;
	return !session->pending_audio || flush_pending_audio(session, has_video);
}
