#include "vid_sync.h"

#include <inttypes.h>

#include "vid_state.h"
#include "video_player.h"

#include "system/util/speaker.h"
#include "system/util/err_types.h"
#include "system/util/queue.h"
#include "system/util/log.h"
#include "system/util/util.h"

// NDSP queue publication and the matching end timestamp form one clock sample.
// This also prevents tearing of 64-bit times on the 32-bit CPU.
static LightLock clock_lock;
static double current_ms, end_ms, video_ms[EYE_MAX];
static VidTimeline timeline;

void Vid_clock_init(void)
{
	LightLock_Init(&clock_lock);
}

void Vid_clock_reset(double position)
{
	LightLock_Lock(&clock_lock);
	current_ms = end_ms = timeline.position = position;
	video_ms[EYE_LEFT] = video_ms[EYE_RIGHT] = position;
	LightLock_Unlock(&clock_lock);
}

uint32_t Vid_clock_enqueue(const uint8_t *pcm, uint32_t bytes, double end)
{
	LightLock_Lock(&clock_lock);
	uint32_t result = Util_speaker_add_buffer(DEF_VID_SPEAKER_SESSION_ID, pcm, bytes);
	if(result == DEF_SUCCESS)
		end_ms = end;
	LightLock_Unlock(&clock_lock);
	return result;
}

static uint32_t clock_rate, clock_channels;

// Set on successful speaker setup, clear before teardown. Do not consult a
// decoder track that may already have been released by another thread.
void Vid_clock_format(uint32_t rate, uint32_t channels)
{
	LightLock_Lock(&clock_lock);
	clock_rate = rate;
	clock_channels = channels > 2 ? 2 : channels;
	LightLock_Unlock(&clock_lock);
}

bool Vid_audio_low(void)
{
	LightLock_Lock(&clock_lock);
	bool low = false;
	if(clock_rate && clock_channels)
	{
		uint32_t bytes = Util_speaker_get_available_buffer_size(DEF_VID_SPEAKER_SESSION_ID);
		low = (uint64_t)bytes * 1000 <=
		      (uint64_t)AUDIO_OUT_OF_BUFFER_THRESHOLD_MS * clock_rate * clock_channels * 2;
	}
	LightLock_Unlock(&clock_lock);
	return low;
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
static bool refresh_locked(void)
{
	double buffered_ms;
	if(!clock_rate || !clock_channels)
		return false;
	// Buffered ms = bytes / 2 (s16) / channels / sample_rate * 1000.
	buffered_ms = DEF_UTIL_S_TO_MS_D(Util_speaker_get_available_buffer_size(DEF_VID_SPEAKER_SESSION_ID) / 2.0 /
	                                 clock_channels / clock_rate);
	current_ms = (end_ms - buffered_ms);

	return (buffered_ms > 0);
}

bool Vid_clock_sample(double *position)
{
	LightLock_Lock(&clock_lock);
	bool running = refresh_locked();
	*position = current_ms;
	LightLock_Unlock(&clock_lock);
	return running;
}

VidTimeline Vid_timeline(void)
{
	LightLock_Lock(&clock_lock);
	VidTimeline value = timeline;
	LightLock_Unlock(&clock_lock);
	return value;
}

void Vid_timeline_open(double duration)
{
	LightLock_Lock(&clock_lock);
	timeline = (VidTimeline){.duration = duration};
	video_ms[EYE_LEFT] = video_ms[EYE_RIGHT] = 0;
	current_ms = end_ms = 0;
	LightLock_Unlock(&clock_lock);
}

static double latest_position(void)
{
	return Util_max_d(Util_max_d(video_ms[EYE_LEFT], video_ms[EYE_RIGHT]), current_ms);
}

void Vid_timeline_update(bool ended)
{
	LightLock_Lock(&clock_lock);
	refresh_locked();
	double position = latest_position();
	timeline.position = ended && Player_near_end(position, timeline.duration) ? timeline.duration : position;
	LightLock_Unlock(&clock_lock);
}

void Vid_timeline_video(uint8_t eye, double position)
{
	LightLock_Lock(&clock_lock);
	video_ms[eye] = position;
	timeline.position = latest_position();
	LightLock_Unlock(&clock_lock);
}

void Vid_timeline_progress(double percent)
{
	LightLock_Lock(&clock_lock);
	bool changed = timeline.progress != percent;
	timeline.progress = percent;
	LightLock_Unlock(&clock_lock);
	if(changed)
		Draw_set_refresh_needed(true);
}
