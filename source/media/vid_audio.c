#include "vid_media.h"
#include "vid_pipeline.h"
#include "vid_conveyor.h"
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
	uint8_t out_ch = (Vid_media_info()->audio_info[audio_data->packet_index].ch > 2
	                      ? 2
	                      : Vid_media_info()->audio_info[audio_data->packet_index].ch); // 3DS only supports up to 2ch.
	uint32_t sample_rate = Vid_media_info()->audio_info[audio_data->packet_index].sample_rate;
	Converter_audio_parameters parameters = {
	    0,
	};

	if(!sample_rate || !out_ch)
		return;

	parameters.source = audio_data->audio;
	parameters.in_ch = Vid_media_info()->audio_info[audio_data->packet_index].ch;
	parameters.in_sample_rate = sample_rate;
	parameters.in_sample_format = Vid_media_info()->audio_info[audio_data->packet_index].sample_format;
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
		while(VidConveyor_is_gen_current(audio_data->seek_gen) && Vid_pipeline_running())
		{
			result = Vid_clock_enqueue((const uint8_t *)parameters.converted + (skip_samples * out_ch * 2),
			                           ((parameters.out_samples - skip_samples) * out_ch * 2), queued_end_pos);
			if(result != DEF_ERR_TRY_AGAIN)
				break;

			/* Full (> 10 s of audio): wait for space as long as it takes, e.g. while paused.
			 * A seek or abort advances Vid_seek_id(), immediately breaking this loop. */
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
		uint32_t raw_event = NONE_REQUEST;
		uint32_t msg_gen = 0, op = NONE_REQUEST;
		void *message = NULL;

		result =
		    VidConveyor_receive(VID_AUDIO, &raw_event, &message, DEF_THREAD_ACTIVE_SLEEP_TIME);
		if(result == DEF_SUCCESS)
		{
			VidConveyor_unpack(raw_event, &msg_gen, &op);
			switch((Vid_command)op)
			{
				case AUDIO_DECODE_THREAD_DECODE_REQUEST:
				{
					Vid_audio_decoded_data *audio_data = (Vid_audio_decoded_data *)message;
					if(audio_data)
					{
						if(VidConveyor_is_gen_current(audio_data->seek_gen))
							vid_audio_play_chunk(audio_data);
						else
							VidConveyor_diag_inc_stale_audio();

						VidConveyor_discard_audio(&audio_data);
						// Now it is in the speaker queue (or dropped).
						Vid_audio_finished();
					}
					break;
				}
				case AUDIO_DECODE_THREAD_SEEK_REQUEST:
				case AUDIO_DECODE_THREAD_ABORT_REQUEST:
				{
					/* Drain stale decode requests and free their data.
					 * Preserve any queued ABORT and advance latest_seek_gen if a newer SEEK arrived. */
					bool saw_abort = ((Vid_command)op == AUDIO_DECODE_THREAD_ABORT_REQUEST);
					uint32_t latest_seek_gen = ((Vid_command)op == AUDIO_DECODE_THREAD_SEEK_REQUEST) ? msg_gen : 0u;

					VidConveyor_drain_audio(&saw_abort, &latest_seek_gen);

					/* Empty the speaker here, in the only thread that fills it: a chunk this thread was
					 * working on when the seek began can't be added after the speaker was emptied. */
					Util_speaker_clear_buffer(DEF_VID_SPEAKER_SESSION_ID);

					// decode_thread waits for the reply in both cases.
					if(saw_abort)
						VidConveyor_notify_control(0u, AUDIO_DECODE_THREAD_FINISHED_ABORTING_NOTIFICATION);
					else
						VidConveyor_notify_control(latest_seek_gen, AUDIO_DECODE_THREAD_FINISHED_SEEKING_NOTIFICATION);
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
