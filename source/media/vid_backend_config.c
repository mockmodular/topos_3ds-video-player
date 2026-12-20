#include "frame_backend.h"
#include "vid_texture.h"
#include "video_player.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/converter.h"
#include <stdlib.h>
#include <string.h>

#include "system/sem.h"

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

void Vid_backend_configure(VidMediaInfo *media, bool allow_mvd, uint8_t num_of_video_tracks)
{
	uint32_t result;
	media->sub_state &= ~(PLAYER_SUB_STATE_HW_DECODING | PLAYER_SUB_STATE_HW_CONVERSION);
	// Hardware decoder only supports 1 track at a time.
	if(num_of_video_tracks == 1 && allow_mvd && !vid_decode_mvd_blocked_real_o3ds_fake_off() &&
	   media->video_info[EYE_LEFT].pixel_format == RAW_PIXEL_YUV420P &&
	   strcmp(media->video_info[EYE_LEFT].format_name, "H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10") == 0)
	{
		/* 先置位再 init：mvdstd 失败（如 O3DS 无可用 MVD）时清位并走软解，不整文件失败 */
		media->sub_state = (Vid_player_sub_state)(media->sub_state | PLAYER_SUB_STATE_HW_DECODING);
		DEF_LOG_RESULT_SMART(result, Util_decoder_mvd_init(DEF_VID_DECORDER_SESSION_ID),
		                     (result == DEF_SUCCESS), result);
		if(result != DEF_SUCCESS)
			media->sub_state = (Vid_player_sub_state)(media->sub_state & ~PLAYER_SUB_STATE_HW_DECODING);
	}

	if(!(media->sub_state & PLAYER_SUB_STATE_HW_DECODING) && media->use_hw_color_conversion)
	{
		bool can_use_hw_color_converter = true;

		// Check if we can use HW color converter (y2r).
		for(uint8_t i = 0; i < num_of_video_tracks; i++)
		{
			if(media->video_info[i].codec_width > DEF_DRAW_MAX_TEXTURE_SIZE ||
			   media->video_info[i].codec_height > DEF_DRAW_MAX_TEXTURE_SIZE ||
			   (media->video_info[i].pixel_format != RAW_PIXEL_YUV420P &&
			    media->video_info[i].pixel_format != RAW_PIXEL_YUVJ420P))
			{
				can_use_hw_color_converter = false;
				break;
			}
		}

		if(can_use_hw_color_converter)
		{
			// We can use hw color converter for this video.
			media->sub_state =
			    (Vid_player_sub_state)(media->sub_state | PLAYER_SUB_STATE_HW_CONVERSION);

			DEF_LOG_RESULT_SMART(result, Util_converter_y2r_init(), (result == DEF_SUCCESS), result);
			if(result != DEF_SUCCESS)
			{
				// Fall back to software color conversion instead of failing playback.
				media->sub_state &= ~PLAYER_SUB_STATE_HW_CONVERSION;
			}
		}
	}

	// Bind only after MVD/Y2R initialization has succeeded or fallen back.
	for(uint8_t i = 0; i < num_of_video_tracks; ++i)
		media->backend[i] = Vid_backend_select(media, i);
}

void Vid_backend_close(VidMediaInfo *media)
{
	if(media->sub_state & PLAYER_SUB_STATE_HW_CONVERSION)
		Util_converter_y2r_exit();
	media->sub_state &= ~PLAYER_SUB_STATE_HW_CONVERSION;
	memset(media->backend, 0, sizeof(media->backend));
}

void Vid_backend_clear(void)
{
	const VidMediaInfo *media = Vid_media_info();
	if(media->sub_state & PLAYER_SUB_STATE_HW_DECODING)
		Util_decoder_mvd_clear_raw_image(DEF_VID_DECORDER_SESSION_ID);
	else
		for(uint8_t i = 0; i < media->num_of_video_tracks; i++)
			Util_decoder_video_clear_raw_image(i, DEF_VID_DECORDER_SESSION_ID);
}

uint16_t Vid_backend_available(uint8_t track)
{
	if(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING)
		return Util_decoder_mvd_get_available_raw_image_num(DEF_VID_DECORDER_SESSION_ID);
	return Util_decoder_video_get_available_raw_image_num(track, DEF_VID_DECORDER_SESSION_ID);
}

uint32_t Vid_backend_peek(uint8_t track, double *pos)
{
	if(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING)
		return Util_decoder_mvd_peek_image_pos(pos, DEF_VID_DECORDER_SESSION_ID);
	return Util_decoder_video_peek_image_pos(pos, track, DEF_VID_DECORDER_SESSION_ID);
}

void Vid_backend_skip(uint8_t track)
{
	double unused = 0;
	if(Vid_media_info()->sub_state & PLAYER_SUB_STATE_HW_DECODING)
		Util_decoder_mvd_skip_image(&unused, DEF_VID_DECORDER_SESSION_ID);
	else
		Util_decoder_video_skip_image(&unused, track, DEF_VID_DECORDER_SESSION_ID);
}
