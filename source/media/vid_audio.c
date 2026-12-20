#include "vid_pipeline.h"
#include "video_player.h"
#include "vid_sync.h"
#include "vid_decode.h"

#include <math.h>
#include <inttypes.h>
#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include <time.h>

#include <3ds/os.h>

#include "system/util/converter.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/speaker.h"
#include "system/util/sync.h"
static void vid_audio_play_chunk(const Vid_audio_decoded_data *audio_data)
{
	uint32_t result = DEF_ERR_OTHER;
	uint32_t skip_samples = 0;
	uint8_t out_ch = (vid_player.audio_info[audio_data->packet_index].ch > 2
	                      ? 2
	                      : vid_player.audio_info[audio_data->packet_index].ch); // 3DS only supports up to 2ch.
	uint32_t sample_rate = vid_player.audio_info[audio_data->packet_index].sample_rate;
	Converter_audio_parameters parameters = {
	    0,
	};

	if(!sample_rate || !out_ch)
		return;

	parameters.source = audio_data->audio;
	parameters.in_ch = vid_player.audio_info[audio_data->packet_index].ch;
	parameters.in_sample_rate = sample_rate;
	parameters.in_sample_format = vid_player.audio_info[audio_data->packet_index].sample_format;
	parameters.in_samples = audio_data->audio_samples;
	parameters.out_ch = out_ch;
	parameters.out_sample_rate = sample_rate;
	parameters.out_sample_format = RAW_SAMPLE_S16;

	result = Util_converter_convert_audio(&parameters);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Util_converter_convert_audio, false, result);
		free(parameters.converted);
		return;
	}

	// First chunk after a seek: cut off the samples before the target.
	if(audio_data->start_pos >= 0 && audio_data->start_pos > audio_data->pos)
	{
		skip_samples = (uint32_t)(((audio_data->start_pos - audio_data->pos) * sample_rate / 1000.0) + 0.5);
		skip_samples = Util_min(skip_samples, parameters.out_samples);
	}

	if(parameters.out_samples > skip_samples)
	{
		/* Queue unscaled PCM, with the end PTS of the untrimmed chunk. */
		double queued_end_pos = audio_data->pos + (double)parameters.out_samples * 1000.0 / sample_rate;
		while(!__atomic_load_n(&vid_player.audio_flush_requested, __ATOMIC_ACQUIRE) && Vid_pipeline_running())
		{
			result = Vid_clock_enqueue((const uint8_t *)parameters.converted + (skip_samples * out_ch * 2),
			                           ((parameters.out_samples - skip_samples) * out_ch * 2), queued_end_pos);
			if(result != DEF_ERR_TRY_AGAIN)
				break;

			/* Full (> 10 s of audio): wait for space as long as it takes, e.g. while paused.
			 * A seek or abort sets audio_flush_requested. */
			result = DEF_ERR_OTHER;
			Util_sleep(5000);
		}
	}

	free(parameters.converted);
}

void Vid_audio_decode_thread(void *arg)
{
	(void)arg;
	DEF_LOG_STRING("Thread started.");
	uint32_t result = DEF_ERR_OTHER;

	while(Vid_pipeline_running())
	{
		Vid_command event = NONE_REQUEST;
		void *message = NULL;

		result =
		    Util_queue_get(Vid_channel(VID_AUDIO), (uint32_t *)&event, &message, DEF_THREAD_ACTIVE_SLEEP_TIME);
		if(result == DEF_SUCCESS)
		{
			switch(event)
			{
				case AUDIO_DECODE_THREAD_DECODE_REQUEST:
				{
					Vid_audio_decoded_data *audio_data = (Vid_audio_decoded_data *)message;
					if(audio_data)
					{
						if(!__atomic_load_n(&vid_player.audio_flush_requested, __ATOMIC_ACQUIRE))
							vid_audio_play_chunk(audio_data);

						free(audio_data->audio);
						free(audio_data);
						// Now it is in the speaker queue (or dropped).
						__atomic_sub_fetch(&vid_player.audio_chunks_in_flight, 1, __ATOMIC_SEQ_CST);
					}
					break;
				}
				case AUDIO_DECODE_THREAD_SEEK_REQUEST:
				case AUDIO_DECODE_THREAD_ABORT_REQUEST:
				{
					/* Drain stale decode requests and free their data.
					 * An ABORT that arrives while a SEEK is being handled must not be thrown
					 * away with the audio data: the decode thread waits for its reply. */
					while(true)
					{
						Vid_command queued_event = NONE_REQUEST;
						void *queued_msg = NULL;

						if(Util_queue_get(Vid_channel(VID_AUDIO), (uint32_t *)&queued_event, &queued_msg, 0) !=
						   DEF_SUCCESS)
							break;

						if(queued_event == AUDIO_DECODE_THREAD_ABORT_REQUEST)
							event = AUDIO_DECODE_THREAD_ABORT_REQUEST;

						if(queued_event == AUDIO_DECODE_THREAD_DECODE_REQUEST)
						{
							Vid_audio_decoded_data *d = (Vid_audio_decoded_data *)queued_msg;
							if(d)
							{
								free(d->audio);
								free(d);
								__atomic_sub_fetch(&vid_player.audio_chunks_in_flight, 1, __ATOMIC_SEQ_CST);
							}
						}
						else
							free(queued_msg);
					}

					/* Empty the speaker here, in the only thread that fills it: a chunk this thread was
					 * working on when the seek began can't be added after the speaker was emptied. */
					Util_speaker_clear_buffer(DEF_VID_SPEAKER_SESSION_ID);
					__atomic_store_n(&vid_player.audio_flush_requested, false, __ATOMIC_RELEASE);

					// decode_thread waits for the reply in both cases.
					if(event == AUDIO_DECODE_THREAD_SEEK_REQUEST)
						Vid_queue_add_control(Vid_channel(VID_NOTICES),
						                      AUDIO_DECODE_THREAD_FINISHED_SEEKING_NOTIFICATION,
						                      QUEUE_OPTION_NONE);
					else
						Vid_queue_add_control(Vid_channel(VID_NOTICES),
						                      AUDIO_DECODE_THREAD_FINISHED_ABORTING_NOTIFICATION,
						                      QUEUE_OPTION_NONE);
					break;
				}
				default:
					free(message);
					break;
			}
			message = NULL;
		}
	}

	DEF_LOG_STRING("Thread exit.");
	threadExit(0);
}
