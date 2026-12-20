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
/* fake_model off(255) 且 console_model 为「四核探测下的 O3DS 档」：永不尝试 MVD。
 * fake 强制 O3DS(0)/N3DS(1) 时仍按 use_hw_decoding 尝试 MVD（新机上模拟老机等）。 */
static bool vid_decode_mvd_blocked_real_o3ds_fake_off(void)
{
	uint8_t fm = Sem_query_fake_model();
	if(fm < (uint8_t)DEF_SEM_MODEL_MAX)
		return false;
	{
		Sem_state st = {
		    0,
		};
		Sem_get_state(&st);
		return !DEF_SEM_MODEL_IS_NEW(st.console_model);
	}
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
	bool multi = vid_player.use_multi_threaded_decoding;
	return Util_decoder_video_init(0, tracks, multi ? vid_player.num_of_threads : 1,
	                               multi ? vid_player.thread_mode : MEDIA_THREAD_TYPE_NONE,
	                               DEF_VID_DECORDER_SESSION_ID) == DEF_SUCCESS;
}

static bool init_audio(uint8_t tracks)
{
	return Util_decoder_audio_init(tracks, DEF_VID_DECORDER_SESSION_ID) == DEF_SUCCESS;
}

static void route_audio(void)
{
	DecoderDemux_select_audio(DEF_VID_DECORDER_SESSION_ID,
	                          vid_player.num_of_audio_tracks ? vid_player.active_audio_track : UINT8_MAX);
}

static void open_audio(uint8_t num_of_audio_tracks, uint8_t requested_audio_track)
{
	uint32_t result;
	vid_player.active_audio_track = (requested_audio_track < num_of_audio_tracks) ? requested_audio_track : 0;
	if(num_of_audio_tracks > 0)
	{
		DEF_LOG_RESULT_SMART(result, Util_speaker_init(), (result == DEF_SUCCESS), result);

		if(result != DEF_SUCCESS)
		{
			vid_player.active_audio_track = 0;
			return;
		}
		if(init_audio(num_of_audio_tracks))
		{
			uint8_t playing_ch = 0;

			for(uint8_t i = 0; i < num_of_audio_tracks; i++)
			{
				if(Util_decoder_audio_is_track_initialized(i, DEF_VID_DECORDER_SESSION_ID))
					Util_decoder_audio_get_info(&vid_player.audio_info[i], i, DEF_VID_DECORDER_SESSION_ID);
				else
				{
					// This track's codec is not supported; the other tracks still play.
					memset(&vid_player.audio_info[i], 0x00, sizeof(vid_player.audio_info[i]));
					strcpy(vid_player.audio_info[i].format_name, "Unsupported format");
					strcpy(vid_player.audio_info[i].short_format_name, "unsupported");
				}
			}

			// Selected track unsupported: play the first track that works.
			if(!Util_decoder_audio_is_track_initialized(vid_player.active_audio_track,
			                                            DEF_VID_DECORDER_SESSION_ID))
			{
				for(uint8_t i = 0; i < num_of_audio_tracks; i++)
				{
					if(Util_decoder_audio_is_track_initialized(i, DEF_VID_DECORDER_SESSION_ID))
					{
						vid_player.active_audio_track = i;
						break;
					}
				}
			}

			// 3DS only supports up to 2ch.
			playing_ch = (vid_player.audio_info[vid_player.active_audio_track].ch > 2
			                  ? 2
			                  : vid_player.audio_info[vid_player.active_audio_track].ch);
			DEF_LOG_RESULT_SMART(
			    result,
			    Util_speaker_set_audio_info(DEF_VID_SPEAKER_SESSION_ID, playing_ch,
				                            vid_player.audio_info[vid_player.active_audio_track].sample_rate),
			    (result == DEF_SUCCESS), result);

			if(result != DEF_SUCCESS)
			{
				Util_speaker_exit();
				vid_player.active_audio_track = 0;
				return;
			}
			Vid_clock_format(vid_player.audio_info[vid_player.active_audio_track].sample_rate,playing_ch);
			vid_player.num_of_audio_tracks = num_of_audio_tracks;
		}
		else
		{
			// If audio format is not supported, disable audio so that video can be played without audio.
			Util_speaker_exit();
			vid_player.num_of_audio_tracks = 0;
			for(uint32_t i = 0; i < num_of_audio_tracks; i++)
			{
				strcpy(vid_player.audio_info[i].format_name, "Unsupported format");
				strcpy(vid_player.audio_info[i].short_format_name, "unsupported");
			}

			vid_player.active_audio_track = 0;
		}
	}
}

static bool configure_output(bool allow_mvd, uint8_t num_of_video_tracks)
{
	uint32_t result;
	vid_player.sub_state &= ~(PLAYER_SUB_STATE_HW_DECODING | PLAYER_SUB_STATE_HW_CONVERSION);
	// Hardware decoder only supports 1 track at a time.
	if(num_of_video_tracks == 1 && allow_mvd && !vid_decode_mvd_blocked_real_o3ds_fake_off() &&
	   vid_player.video_info[EYE_LEFT].pixel_format == RAW_PIXEL_YUV420P &&
	   strcmp(vid_player.video_info[EYE_LEFT].format_name, "H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10") == 0)
	{
		/* 先置位再 init：mvdstd 失败（如 O3DS 无可用 MVD）时清位并走软解，不整文件失败 */
		vid_player.sub_state = (Vid_player_sub_state)(vid_player.sub_state | PLAYER_SUB_STATE_HW_DECODING);
		DEF_LOG_RESULT_SMART(result, Util_decoder_mvd_init(DEF_VID_DECORDER_SESSION_ID),
		                     (result == DEF_SUCCESS), result);
		if(result != DEF_SUCCESS)
			vid_player.sub_state = (Vid_player_sub_state)(vid_player.sub_state & ~PLAYER_SUB_STATE_HW_DECODING);
	}

	if(!(vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING) && vid_player.use_hw_color_conversion)
	{
		bool can_use_hw_color_converter = true;

		// Check if we can use HW color converter (y2r).
		for(uint8_t i = 0; i < num_of_video_tracks; i++)
		{
			if(vid_player.video_info[i].codec_width > DEF_DRAW_MAX_TEXTURE_SIZE ||
			   vid_player.video_info[i].codec_height > DEF_DRAW_MAX_TEXTURE_SIZE ||
			   (vid_player.video_info[i].pixel_format != RAW_PIXEL_YUV420P &&
			    vid_player.video_info[i].pixel_format != RAW_PIXEL_YUVJ420P))
			{
				can_use_hw_color_converter = false;
				break;
			}
		}

		if(can_use_hw_color_converter)
		{
			// We can use hw color converter for this video.
			vid_player.sub_state =
			    (Vid_player_sub_state)(vid_player.sub_state | PLAYER_SUB_STATE_HW_CONVERSION);

			DEF_LOG_RESULT_SMART(result, Util_converter_y2r_init(), (result == DEF_SUCCESS), result);
			if(result != DEF_SUCCESS)
			{
				vid_player.sub_state &= ~PLAYER_SUB_STATE_HW_CONVERSION;
				return false;
			}
		}
	}

	return true;
}

static bool open_video(uint8_t num_of_video_tracks, bool allow_mvd)
{
	if(!num_of_video_tracks)
		return true;
	num_of_video_tracks = Util_min(num_of_video_tracks, EYE_MAX);
	if(!init_video(num_of_video_tracks))
	{
		// If video format is not supported, disable video so that audio can be played without video.
		vid_player.num_of_video_tracks = 0;
		for(uint8_t i = 0; i < num_of_video_tracks; i++)
		{
			strcpy(vid_player.video_info[i].format_name, "Unsupported format");
			strcpy(vid_player.video_info[i].short_format_name, "unsupported");
			vid_player.video_info[i].is_av1_codec = false;
		}

		return true;
	}
	for(uint8_t i = 0; i < num_of_video_tracks; i++)
	{
		Util_decoder_video_get_info(&vid_player.video_info[i], i, DEF_VID_DECORDER_SESSION_ID);

		if(vid_player.video_info[i].framerate == 0)
			vid_player.video_frametime[i] = 0;
		else
			vid_player.video_frametime[i] = (1000.0 / vid_player.video_info[i].framerate);
	}

	/* Identify the source independently of the output mode so 2D can select either eye. */
	vid_player.is_sbs_3d = false;
	/* Single-track SBS only (the demuxer opens one video track; with two, the SBS
	 * path below would allocate EYE_RIGHT a second time and leak textures). */
	if(num_of_video_tracks == 1)
	{
		uint32_t w, h;

		Vid_video_presentation_wh(EYE_LEFT, &w, &h);
		vid_player.is_sbs_3d = Vid_display_is_sbs(num_of_video_tracks, w, h);
	}

	if(!configure_output(allow_mvd, num_of_video_tracks))
		return false;
	if(!Vid_textures_allocate(num_of_video_tracks))
		return false;
	APT_SetAppCpuTimeLimit(80);
	vid_player.num_of_video_tracks = num_of_video_tracks;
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
	vid_player.use_multi_threaded_decoding = options.use_multi_threaded_decoding;
	vid_player.use_hw_color_conversion = options.use_hw_color_conversion;

	if(!open_input(file, &num_of_audio_tracks, &num_of_video_tracks, true))
		return false;
	// Disabled tracks must stay disabled after a seek.
	if(options.disable_audio)
	{
		num_of_audio_tracks = 0;
		for(uint8_t i = 0; i < DEF_DECODER_MAX_AUDIO_TRACKS; i++)
		{
			strcpy(vid_player.audio_info[i].format_name, "disabled");
			strcpy(vid_player.audio_info[i].short_format_name, "disabled");
		}
	}
	if(options.disable_video)
	{
		num_of_video_tracks = 0;
		for(uint32_t i = 0; i < EYE_MAX; i++)
		{
			strcpy(vid_player.video_info[i].format_name, "disabled");
			strcpy(vid_player.video_info[i].short_format_name, "disabled");
			vid_player.video_info[i].is_av1_codec = false;
		}
	}

	open_audio(num_of_audio_tracks, requested_audio_track);
	if(!open_video(num_of_video_tracks, options.use_hw_decoding))
		return false;
	if(!vid_player.num_of_audio_tracks && !vid_player.num_of_video_tracks)
		return false;
	route_audio();
	return true;
}

bool Vid_media_reopen(const Vid_file *file)
{
	uint8_t audio = 0, video = 0;
	bool mvd = (vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING) != 0;
	if(vid_player.sub_state & PLAYER_SUB_STATE_HW_CONVERSION)
		Util_converter_y2r_exit();
	vid_player.sub_state &= ~PLAYER_SUB_STATE_HW_CONVERSION;
	Util_converter_ffmpeg_cache_clear();
	Util_decoder_close_file(DEF_VID_DECORDER_SESSION_ID);
	if(!open_input(file, &audio, &video, false) || video < vid_player.num_of_video_tracks ||
	   audio < vid_player.num_of_audio_tracks)
		return false;
	if(vid_player.num_of_audio_tracks &&
	   (!init_audio(audio) ||
	    !Util_decoder_audio_is_track_initialized(vid_player.active_audio_track, DEF_VID_DECORDER_SESSION_ID)))
		return false;
	route_audio();
	if(!init_video(vid_player.num_of_video_tracks))
		return false;
	// The converter may need a different backend after MVD fallback.
	if(!configure_output(mvd, vid_player.num_of_video_tracks))
		return false;
	return true;
}

void Vid_media_close(void)
{
	Vid_clock_format(0,0);
	if(vid_player.num_of_audio_tracks > 0)
		Util_speaker_exit();

	VidSub_close();
	Util_decoder_close_file(DEF_VID_DECORDER_SESSION_ID);
	if(vid_player.sub_state & PLAYER_SUB_STATE_HW_CONVERSION)
		Util_converter_y2r_exit();
	Util_converter_ffmpeg_cache_clear();
}

static void Vid_init_video_data(void)
{
	u64 current_ts = osGetTime();

	if(!Vid_textures_lock(UINT64_MAX)) return;
	vid_player.num_of_video_tracks = 0;
	vid_player.is_sbs_3d = false;
	Vid_reset_texture_queue(false);

	for(uint32_t i = 0; i < EYE_MAX; i++)
	{
		vid_player.next_frame_update_time[i] = current_ts;
		vid_player.video_frametime[i] = 0;

		vid_player.video_info[i].width = 0;
		vid_player.video_info[i].height = 0;
		vid_player.video_info[i].codec_width = 0;
		vid_player.video_info[i].codec_height = 0;
		vid_player.video_info[i].framerate = 0;
		memset(vid_player.video_info[i].format_name, 0x0, sizeof(vid_player.video_info[i].format_name));
		memset(vid_player.video_info[i].short_format_name, 0x0, sizeof(vid_player.video_info[i].short_format_name));
		strcpy(vid_player.video_info[i].format_name, "n/a");
		strcpy(vid_player.video_info[i].short_format_name, "n/a");
		vid_player.video_info[i].duration = 0;
		vid_player.video_info[i].thread_type = MEDIA_THREAD_TYPE_NONE;
		vid_player.video_info[i].sar_width = 1;
		vid_player.video_info[i].sar_height = 1;
		vid_player.video_info[i].pixel_format = RAW_PIXEL_INVALID;
	}

	Vid_textures_reset_locked();
	Vid_textures_unlock();
	__atomic_store_n(&vid_player.convert_frame_in_flight, false, __ATOMIC_RELEASE);
}

static void Vid_init_audio_data(void)
{
	vid_player.num_of_audio_tracks = 0;
	vid_player.active_audio_track = 0;

	for(uint8_t i = 0; i < DEF_DECODER_MAX_AUDIO_TRACKS; i++)
	{
		vid_player.audio_info[i].bitrate = 0;
		vid_player.audio_info[i].sample_rate = 0;
		vid_player.audio_info[i].ch = 0;
		vid_player.audio_info[i].duration = 0;
		memset(vid_player.audio_info[i].format_name, 0x0, sizeof(vid_player.audio_info[i].format_name));
		memset(vid_player.audio_info[i].short_format_name, 0x0, sizeof(vid_player.audio_info[i].short_format_name));
		memset(vid_player.audio_info[i].track_lang, 0x0, sizeof(vid_player.audio_info[i].track_lang));
		strcpy(vid_player.audio_info[i].format_name, "n/a");
		strcpy(vid_player.audio_info[i].short_format_name, "n/a");
		strcpy(vid_player.audio_info[i].track_lang, "n/a");
		vid_player.audio_info[i].sample_format = RAW_SAMPLE_INVALID;
	}
}


void Vid_media_reset(void)
{
    Vid_init_video_data();
    Vid_init_audio_data();
}
