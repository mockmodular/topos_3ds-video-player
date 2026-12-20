#include "system/util/speaker.h"
#include "system/util/converter.h"
#include "vid_media.h"
#include "vid_playback.h"
#include "vid_worker.h"
#include "vid_sync.h"
#include "video_player.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include <inttypes.h>
#include <math.h>
#include <stdlib.h>

double Vid_media_duration_ms(void)
{
	const VidMediaInfo *m = Vid_media_info();
	double video = Util_max_d(m->video_info[EYE_LEFT].duration, m->video_info[EYE_RIGHT].duration);
	return DEF_UTIL_S_TO_MS_D(Util_max_d(video, m->audio_info[m->active_audio_track].duration));
}

bool Vid_media_has_video(void)
{
	// A still image with no frame clock is not a moving video.
	const VidMediaInfo *m = Vid_media_info();
	for(uint8_t i = 0; i < m->num_of_video_tracks; ++i)
		if(m->video_frametime[i] != 0)
			return true;
	return false;
}

void Vid_log_media_info(void)
{
	const VidMediaInfo *m = Vid_media_info();
	//Video.
	DEF_LOG_STRING(" ");//New line.
	DEF_LOG_STRING("Video:");
	DEF_LOG_UINT(m->num_of_video_tracks);
	for(uint32_t i = 0; i < Util_min(m->num_of_video_tracks, EYE_MAX); i++)
	{
		Str_data time = { 0, };

		Util_convert_seconds_to_time(m->video_info[i].duration, &time);

		DEF_LOG_STRING(" ");//New line.
		DEF_LOG_FORMAT("Video[%" PRIu32 "]:", i);
		DEF_LOG_DOUBLE(m->video_frametime[i]);



		DEF_LOG_UINT(m->video_info[i].width);
		DEF_LOG_UINT(m->video_info[i].height);
		DEF_LOG_UINT(m->video_info[i].codec_width);
		DEF_LOG_UINT(m->video_info[i].codec_height);
		DEF_LOG_DOUBLE(m->video_info[i].framerate);
		DEF_LOG_STRING(m->video_info[i].format_name);
		DEF_LOG_STRING(m->video_info[i].short_format_name);
		DEF_LOG_STRING(DEF_STR_NEVER_NULL(&time));
		DEF_LOG_STRING(Media_thread_type_get_name(m->video_info[i].thread_type));
		DEF_LOG_DOUBLE(m->video_info[i].sar_width);
		DEF_LOG_DOUBLE(m->video_info[i].sar_height);
		DEF_LOG_STRING(Raw_pixel_get_name(m->video_info[i].pixel_format));

		Util_str_free(&time);
	}

	//Audio.
	DEF_LOG_STRING(" ");//New line.
	DEF_LOG_STRING("Audio:");
	DEF_LOG_UINT(m->num_of_audio_tracks);
	for(uint8_t i = 0; i < Util_min(m->num_of_audio_tracks, DEF_DECODER_MAX_AUDIO_TRACKS); i++)
	{
		Str_data time = { 0, };

		Util_convert_seconds_to_time(m->audio_info[i].duration, &time);

		DEF_LOG_STRING(" ");//New line.
		DEF_LOG_FORMAT("Audio[%" PRIu32 "]:", i);
		DEF_LOG_UINT(m->audio_info[i].bitrate);
		DEF_LOG_UINT(m->audio_info[i].sample_rate);
		DEF_LOG_UINT(m->audio_info[i].ch);
		DEF_LOG_STRING(DEF_STR_NEVER_NULL(&time));
		DEF_LOG_STRING(m->audio_info[i].format_name);
		DEF_LOG_STRING(m->audio_info[i].short_format_name);
		DEF_LOG_STRING(m->audio_info[i].track_lang);
		DEF_LOG_STRING(Raw_sample_get_name(m->audio_info[i].sample_format));

		Util_str_free(&time);
	}

	DEF_LOG_STRING(" ");//New line.
}
