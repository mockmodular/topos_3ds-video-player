#include "frame_backend.h"
#include "vid_pipeline.h"
#include "video_player.h"
#include "system/util/decoder_demux.h"
#include "vid_texture.h"
#include "vid_settings.h"
#include "vid_layout.h"
#include "vid_decode.h"

#include <math.h>
#include <inttypes.h>
#include <string.h>
#include <stdlib.h>
#include <malloc.h>
#include <time.h>

#include <3ds/os.h>

#include "system/sem.h"
#include "system/util/converter.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/speaker.h"
#include "system/util/sync.h"
#include "vid_media.h"
#include "vid_sync.h"

static VidMediaInfo media;

const VidMediaInfo *Vid_media_info(void) { return &media; }

void Vid_media_init(void)
{
	media = (VidMediaInfo){ .num_of_threads = Vid_get_default_num_of_threads() };
}
static bool open_input(const Vid_file *file, uint8_t *audio, uint8_t *video, bool initial)
{
	char path[MAX_PATH_LENGTH + MAX_FILE_NAME_LENGTH];
	int n = snprintf(path, sizeof(path), "%s%s", file->directory, file->name);
	if(n <= 0 || (size_t)n >= sizeof(path))
		return false;
	if(Util_decoder_open_file(path, audio, video, DEF_VID_DECORDER_SESSION_ID) != DEF_SUCCESS)
		return false;
	if(initial)
		VidSub_open(path, DecoderDemux_format_context(DEF_VID_DECORDER_SESSION_ID));
	return true;
}

static bool init_video(uint8_t tracks)
{
	bool multi = media.use_multi_threaded_decoding;
	return Util_decoder_video_init(0, tracks, multi ? media.num_of_threads : 1,
	                               multi ? MEDIA_THREAD_TYPE_AUTO : MEDIA_THREAD_TYPE_NONE,
	                               DEF_VID_DECORDER_SESSION_ID) == DEF_SUCCESS;
}

static bool init_audio(uint8_t tracks)
{
	return Util_decoder_audio_init(tracks, DEF_VID_DECORDER_SESSION_ID) == DEF_SUCCESS;
}

static void route_audio(void)
{
	DecoderDemux_select_audio(DEF_VID_DECORDER_SESSION_ID,
	                          media.num_of_audio_tracks ? media.active_audio_track : UINT8_MAX);
}

static void open_audio(uint8_t num_of_audio_tracks, uint8_t requested_audio_track)
{
	uint32_t result;
	media.active_audio_track = (requested_audio_track < num_of_audio_tracks) ? requested_audio_track : 0;
	if(num_of_audio_tracks > 0)
	{
		DEF_LOG_RESULT_SMART(result, Util_speaker_init(), (result == DEF_SUCCESS), result);

		if(result != DEF_SUCCESS)
		{
			media.active_audio_track = 0;
			return;
		}
		if(init_audio(num_of_audio_tracks))
		{
			uint8_t playing_ch = 0;

			for(uint8_t i = 0; i < num_of_audio_tracks; i++)
			{
				if(Util_decoder_audio_is_track_initialized(i, DEF_VID_DECORDER_SESSION_ID))
					Util_decoder_audio_get_info(&media.audio_info[i], i, DEF_VID_DECORDER_SESSION_ID);
				else
				{
					// This track's codec is not supported; the other tracks still play.
					memset(&media.audio_info[i], 0x00, sizeof(media.audio_info[i]));
					strcpy(media.audio_info[i].format_name, "Unsupported format");
					strcpy(media.audio_info[i].short_format_name, "unsupported");
				}
			}

			// Selected track unsupported: play the first track that works.
			if(!Util_decoder_audio_is_track_initialized(media.active_audio_track,
			                                            DEF_VID_DECORDER_SESSION_ID))
			{
				for(uint8_t i = 0; i < num_of_audio_tracks; i++)
				{
					if(Util_decoder_audio_is_track_initialized(i, DEF_VID_DECORDER_SESSION_ID))
					{
						media.active_audio_track = i;
						break;
					}
				}
			}

			// 3DS only supports up to 2ch.
			playing_ch = (media.audio_info[media.active_audio_track].ch > 2
			                  ? 2
			                  : media.audio_info[media.active_audio_track].ch);
			DEF_LOG_RESULT_SMART(
			    result,
			    Util_speaker_set_audio_info(DEF_VID_SPEAKER_SESSION_ID, playing_ch,
				                            media.audio_info[media.active_audio_track].sample_rate),
			    (result == DEF_SUCCESS), result);

			if(result != DEF_SUCCESS)
			{
				Util_speaker_exit();
				media.active_audio_track = 0;
				return;
			}
			Vid_clock_format(media.audio_info[media.active_audio_track].sample_rate,playing_ch);
			media.num_of_audio_tracks = num_of_audio_tracks;
		}
		else
		{
			// If audio format is not supported, disable audio so that video can be played without audio.
			Util_speaker_exit();
			media.num_of_audio_tracks = 0;
			for(uint32_t i = 0; i < num_of_audio_tracks; i++)
			{
				strcpy(media.audio_info[i].format_name, "Unsupported format");
				strcpy(media.audio_info[i].short_format_name, "unsupported");
			}

			media.active_audio_track = 0;
		}
	}
}

static bool open_video(uint8_t num_of_video_tracks, bool allow_mvd)
{
	if(!num_of_video_tracks)
		return true;
	num_of_video_tracks = Util_min(num_of_video_tracks, EYE_MAX);
	if(!init_video(num_of_video_tracks))
	{
		// If video format is not supported, disable video so that audio can be played without video.
		media.num_of_video_tracks = 0;
		for(uint8_t i = 0; i < num_of_video_tracks; i++)
		{
			strcpy(media.video_info[i].format_name, "Unsupported format");
			strcpy(media.video_info[i].short_format_name, "unsupported");
			media.video_info[i].is_av1_codec = false;
		}

		return true;
	}
	for(uint8_t i = 0; i < num_of_video_tracks; i++)
	{
		Util_decoder_video_get_info(&media.video_info[i], i, DEF_VID_DECORDER_SESSION_ID);

		if(media.video_info[i].framerate == 0)
			media.video_frametime[i] = 0;
		else
			media.video_frametime[i] = (1000.0 / media.video_info[i].framerate);
	}

	/* Identify the source independently of the output mode so 2D can select either eye. */
	media.is_sbs_3d = false;
	/* Single-track SBS only (the demuxer opens one video track; with two, the SBS
	 * path below would allocate EYE_RIGHT a second time and leak textures). */
	if(num_of_video_tracks == 1)
	{
		uint32_t w, h;

		Vid_video_presentation_wh(&media.video_info[EYE_LEFT], &w, &h);
		media.is_sbs_3d = Vid_display_is_sbs(num_of_video_tracks, w, h);
	}

	Vid_backend_configure(&media, allow_mvd, num_of_video_tracks);
	if(!Vid_textures_allocate(num_of_video_tracks, media.is_sbs_3d, media.video_info))
		return false;
	APT_SetAppCpuTimeLimit(80);
	media.num_of_video_tracks = num_of_video_tracks;
	Vid_display_publish(num_of_video_tracks, media.is_sbs_3d, media.video_info, media.video_frametime);
	return true;
}

bool Vid_media_open(const Vid_file *file)
{
	uint8_t num_of_audio_tracks = 0;
	uint8_t num_of_video_tracks = 0;
	/* Snapshot the in-memory setting only for an explicit open.
	 * Seeking reopens the decoder without changing this selection. */
	VidSettings options = Vid_settings_read();
	uint8_t requested_audio_track = options.audio_track;
	media.use_multi_threaded_decoding = options.use_multi_threaded_decoding;
	media.use_hw_color_conversion = options.use_hw_color_conversion;

	if(!open_input(file, &num_of_audio_tracks, &num_of_video_tracks, true))
		return false;
	// Disabled tracks must stay disabled after a seek.
	if(options.disable_audio)
	{
		num_of_audio_tracks = 0;
		for(uint8_t i = 0; i < DEF_DECODER_MAX_AUDIO_TRACKS; i++)
		{
			strcpy(media.audio_info[i].format_name, "disabled");
			strcpy(media.audio_info[i].short_format_name, "disabled");
		}
	}
	if(options.disable_video)
	{
		num_of_video_tracks = 0;
		for(uint32_t i = 0; i < EYE_MAX; i++)
		{
			strcpy(media.video_info[i].format_name, "disabled");
			strcpy(media.video_info[i].short_format_name, "disabled");
			media.video_info[i].is_av1_codec = false;
		}
	}

	open_audio(num_of_audio_tracks, requested_audio_track);
	if(!open_video(num_of_video_tracks, options.use_hw_decoding))
		return false;
	if(!media.num_of_audio_tracks && !media.num_of_video_tracks)
		return false;
	route_audio();
	return true;
}

bool Vid_media_reopen(const Vid_file *file)
{
	uint8_t audio = 0, video = 0;
	bool mvd = (media.sub_state & PLAYER_SUB_STATE_HW_DECODING) != 0;
	Vid_backend_close(&media);
	Util_converter_ffmpeg_cache_clear();
	Util_decoder_close_file(DEF_VID_DECORDER_SESSION_ID);
	if(!open_input(file, &audio, &video, false) || video < media.num_of_video_tracks ||
	   audio < media.num_of_audio_tracks)
		return false;
	if(media.num_of_audio_tracks &&
	   (!init_audio(audio) ||
	    !Util_decoder_audio_is_track_initialized(media.active_audio_track, DEF_VID_DECORDER_SESSION_ID)))
		return false;
	route_audio();
	if(!init_video(media.num_of_video_tracks))
		return false;
	// The converter may need a different backend after MVD fallback.
	Vid_backend_configure(&media, mvd, media.num_of_video_tracks);
	return true;
}

void Vid_media_close(void)
{
	Vid_clock_format(0,0);
	if(media.num_of_audio_tracks > 0)
		Util_speaker_exit();

	VidSub_close();
	Util_decoder_close_file(DEF_VID_DECORDER_SESSION_ID);
	Vid_backend_close(&media);
	Util_converter_ffmpeg_cache_clear();
}

static void Vid_init_video_data(void)
{
	if(!Vid_textures_lock(UINT64_MAX)) return;
	media.num_of_video_tracks = 0;
	media.is_sbs_3d = false;
	Vid_reset_texture_queue(false);

	for(uint32_t i = 0; i < EYE_MAX; i++)
	{
		media.video_frametime[i] = 0;

		media.video_info[i].width = 0;
		media.video_info[i].height = 0;
		media.video_info[i].codec_width = 0;
		media.video_info[i].codec_height = 0;
		media.video_info[i].framerate = 0;
		memset(media.video_info[i].format_name, 0x0, sizeof(media.video_info[i].format_name));
		memset(media.video_info[i].short_format_name, 0x0, sizeof(media.video_info[i].short_format_name));
		strcpy(media.video_info[i].format_name, "n/a");
		strcpy(media.video_info[i].short_format_name, "n/a");
		media.video_info[i].duration = 0;
		media.video_info[i].thread_type = MEDIA_THREAD_TYPE_NONE;
		media.video_info[i].sar_width = 1;
		media.video_info[i].sar_height = 1;
		media.video_info[i].pixel_format = RAW_PIXEL_INVALID;
	}

	Vid_display_publish(0, false, media.video_info, media.video_frametime);
	Vid_textures_reset_locked();
	Vid_textures_unlock();
	Vid_mark_converting(false);
}

static void Vid_init_audio_data(void)
{
	media.num_of_audio_tracks = 0;
	media.active_audio_track = 0;

	for(uint8_t i = 0; i < DEF_DECODER_MAX_AUDIO_TRACKS; i++)
	{
		media.audio_info[i].bitrate = 0;
		media.audio_info[i].sample_rate = 0;
		media.audio_info[i].ch = 0;
		media.audio_info[i].duration = 0;
		memset(media.audio_info[i].format_name, 0x0, sizeof(media.audio_info[i].format_name));
		memset(media.audio_info[i].short_format_name, 0x0, sizeof(media.audio_info[i].short_format_name));
		memset(media.audio_info[i].track_lang, 0x0, sizeof(media.audio_info[i].track_lang));
		strcpy(media.audio_info[i].format_name, "n/a");
		strcpy(media.audio_info[i].short_format_name, "n/a");
		strcpy(media.audio_info[i].track_lang, "n/a");
		media.audio_info[i].sample_format = RAW_SAMPLE_INVALID;
	}
}


void Vid_media_reset(void)
{
    media.sub_state = PLAYER_SUB_STATE_NONE;
    memset(media.backend, 0, sizeof(media.backend));
    Vid_init_video_data();
    Vid_init_audio_data();
}
