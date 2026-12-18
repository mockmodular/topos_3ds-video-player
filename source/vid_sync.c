#include "vid_sync.h"

#include <inttypes.h>

#include "vid_state.h"
#include "video_player.h"

#include "system/util/speaker.h"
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

void Vid_reset_texture_queue(bool keep_screen)
{
	LightLock_Lock(&vid_player.texture_index_lock);
	for(unsigned i = 0; i < EYE_MAX; i++)
	{
		if(!keep_screen)
			__atomic_store_n(&vid_player.next_draw_index[i], 0, __ATOMIC_RELEASE);
		uint8_t draw = __atomic_load_n(&vid_player.next_draw_index[i], __ATOMIC_RELAXED);
		__atomic_store_n(&vid_player.next_store_index[i], draw, __ATOMIC_RELEASE);
		for(unsigned b = 0; b < VIDEO_BUFFERS; b++)
			vid_player.video_buffer_pts[b][i] = -1.0;
	}
	__atomic_add_fetch(&vid_player.texture_generation, 1, __ATOMIC_RELEASE);
	LightLock_Unlock(&vid_player.texture_index_lock);
}

// Draw_frame_ready can block while a seek resets the ring. In that case
// redraw the retained slot and leave the first new picture queued.
bool Vid_commit_texture_draw(uint32_t generation, const uint8_t* released, uint8_t* image)
{
	bool advanced = false;
	LightLock_Lock(&vid_player.texture_index_lock);
	bool stale = generation != __atomic_load_n(&vid_player.texture_generation, __ATOMIC_RELAXED);
	for(unsigned i = 0; i < EYE_MAX; i++)
	{
		uint8_t draw = __atomic_load_n(&vid_player.next_draw_index[i], __ATOMIC_RELAXED);
		if(stale)
			image[i] = draw ? (uint8_t)(draw - 1) : (VIDEO_BUFFERS - 1);
		else if(released[i] != draw)
		{
			__atomic_store_n(&vid_player.next_draw_index[i], released[i], __ATOMIC_RELEASE);
			advanced = true;
		}
	}
	if(advanced)
		__atomic_store_n(&vid_player.seek_first_frame_pending, false, __ATOMIC_RELEASE);
	LightLock_Unlock(&vid_player.texture_index_lock);
	return advanced;
}

uint8_t Vid_texture_depth(uint8_t eye)
{
	uint8_t draw = __atomic_load_n(&vid_player.next_draw_index[eye], __ATOMIC_ACQUIRE);
	uint8_t store = __atomic_load_n(&vid_player.next_store_index[eye], __ATOMIC_ACQUIRE);
	return (uint8_t)((VIDEO_BUFFERS + store - draw) % VIDEO_BUFFERS);
}

// Read NDSP only when both the raw and texture queues are empty.
bool Vid_audio_low(void)
{
	uint8_t track = vid_player.active_audio_track;
	if(!vid_player.num_of_audio_tracks || track >= vid_player.num_of_audio_tracks
	|| track >= DEF_DECODER_MAX_AUDIO_TRACKS)
		return false;

	uint32_t channels = vid_player.audio_info[track].ch;
	uint32_t rate = vid_player.audio_info[track].sample_rate;
	if(!rate || !channels)
		return false;
	if(channels > 2)
		channels = 2;

	uint32_t bytes = Util_speaker_get_available_buffer_size(DEF_VID_SPEAKER_SESSION_ID);
	return (uint64_t)bytes * 1000 <= (uint64_t)AUDIO_OUT_OF_BUFFER_THRESHOLD_MS * rate * channels * 2;
}

/* Audio clock: the media time NDSP is playing right now.
 *   last_decoded_audio_pos = END time of the audio queued so far
 *                            (start PTS of the last chunk + its duration)
 *   buffered_ms            = queued audio not played yet (includes that chunk)
 *   audio_current_pos      = last_decoded_audio_pos - buffered_ms
 * Using the chunk's START time here made the clock one audio packet late
 * (~21-26 ms for AAC/MP2/MP3).
 * The draw thread refreshes this right before measuring: the decode thread's
 * own refresh can be up to one video frame old, beyond the 12 ms deadband. */
bool Vid_refresh_audio_current_pos(void)
{
	uint8_t track = vid_player.active_audio_track;
	uint8_t playing_ch = 0;
	uint32_t sample_rate = 0;
	double buffered_ms = 0;

	if(vid_player.num_of_audio_tracks == 0 || track >= DEF_DECODER_MAX_AUDIO_TRACKS)
		return false;

	//3DS only supports up to 2ch.
	playing_ch = (vid_player.audio_info[track].ch > 2 ? 2 : vid_player.audio_info[track].ch);
	sample_rate = vid_player.audio_info[track].sample_rate;
	if(playing_ch == 0 || sample_rate == 0)
		return false;

	//Buffered ms = bytes / 2 (s16) / channels / sample_rate * 1000.
	buffered_ms = DEF_UTIL_S_TO_MS_D(Util_speaker_get_available_buffer_size(DEF_VID_SPEAKER_SESSION_ID) / 2.0 / playing_ch / sample_rate);
	vid_player.audio_current_pos = (vid_player.last_decoded_audio_pos - buffered_ms);

	return (buffered_ms > 0);
}

/* While playback is stopped (pause, seek, buffering) the audio clock stands still at the
 * time that will be heard first. The next frame is due when the clock reaches its PTS
 * (minus the display latency). After a seek that frame is already due, so it is shown
 * at once together with the sound. Never more than one frame time. */
double Vid_get_first_flip_delay(Vid_eye eye_index)
{
	double frametime = vid_player.video_frametime[eye_index];
	double vpts = -1.0;
	double delay = 0;
	uint8_t next_draw_index = __atomic_load_n(&vid_player.next_draw_index[eye_index], __ATOMIC_ACQUIRE);

	if(next_draw_index >= VIDEO_BUFFERS || next_draw_index == __atomic_load_n(&vid_player.next_store_index[eye_index], __ATOMIC_ACQUIRE))
		return frametime;//No frame is ready yet.

	vpts = vid_player.video_buffer_pts[next_draw_index][eye_index];
	if(vpts < 0.0 || !Vid_refresh_audio_current_pos())
		return frametime;

	delay = vpts - (vid_player.audio_current_pos + DEF_VID_DISPLAY_LATENCY_MS);

	return Util_min_d(Util_max_d(delay, 0.0), frametime);
}

void Vid_init_desync_data(void)
{
	for(uint32_t i = 0; i < EYE_MAX; i++)
	{
		vid_player.wait_threshold_exceeded_ts[i] = 0;
		vid_player.last_video_frame_updated_ts[i] = 0;
		vid_player.video_delay_avg_ms[i] = 0;
		for(uint16_t k = 0; k < DELAY_SAMPLES; k++)
			vid_player.video_delay_ms[i][k] = 0;
	}

	/* video_buffer_pts is not touched: this also runs while buffering, when the slots
	 * hold frames that are about to be shown and need their PTS for A/V sync. */
}

/* A/V offset of the frame being flipped now, in ms (> 0: video late, < 0: video early).
 *
 * Vid_main calls this at the moment it flips to the slot at next_draw_index,
 * and only when that slot holds a published frame (buffer health > 0, after
 * the acquire fence). That frame becomes visible at the next display refresh,
 * DEF_VID_DISPLAY_LATENCY_MS later, when the audio clock will have advanced by
 * the same amount. In sync, the two are equal:
 *
 *   delay = (audio_current_pos + DEF_VID_DISPLAY_LATENCY_MS) - PTS(next frame)
 *
 * Earlier versions compared the frame already on screen (one frame time
 * early) with an audio clock one packet late; the two errors partly cancelled
 * and the result moved with frame rate and audio codec. */
void Vid_update_video_delay(Vid_eye eye_index)
{
	uint8_t array_size = DELAY_SAMPLES;
	uint8_t next_draw_index = __atomic_load_n(&vid_player.next_draw_index[eye_index], __ATOMIC_ACQUIRE);
	double vpts = -1.0;
	double total_delay = 0;
	double delay = 0;

	if(next_draw_index < VIDEO_BUFFERS)
		vpts = vid_player.video_buffer_pts[next_draw_index][eye_index];

	/* PTS unknown (cleared by a seek, or a negative start time): do not steer
	 * the schedule on a guess; the next frame with a PTS corrects it. */
	if(vpts >= 0.0)
		delay = ((vid_player.audio_current_pos + DEF_VID_DISPLAY_LATENCY_MS) - vpts);

	for(uint8_t i = 0; i < array_size - 1; i++)
		vid_player.video_delay_ms[eye_index][i] = vid_player.video_delay_ms[eye_index][i + 1];

	vid_player.video_delay_ms[eye_index][array_size - 1] = delay;

	for(uint8_t i = 0; i < array_size; i++)
		total_delay += vid_player.video_delay_ms[eye_index][i];

	vid_player.video_delay_avg_ms[eye_index] = (total_delay / array_size);
}

void Vid_update_decoding_delay(double decoding_time, double* total_delay, Vid_eye eye_index)
{
	(void)decoding_time;
	(void)total_delay;
	(void)eye_index;
}
