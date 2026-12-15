//Includes.
#include "system/util/converter.h"

#if (DEF_CONVERTER_HW_API_ENABLE || DEF_CONVERTER_SW_ASM_API_ENABLE || DEF_CONVERTER_SW_API_ENABLE || DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE || DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE)
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "3ds.h"

#if DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE
#include "libswscale/swscale.h"
#include "libavutil/imgutils.h"
#endif //DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE

#if DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE
#include "libswresample/swresample.h"
#endif //DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE

#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/util.h"

//Defines.
#if DEF_CONVERTER_SW_API_ENABLE
#define CLIP(x) ((x) > 255 ? 255 : (x) < 0 ? 0 : x)
// YUV -> RGB
#define C(y) ((y) - 16)
#define D(u) ((u) - 128)
#define E(v) ((v) - 128)

#define YUV2R(y, v) 	CLIP((298 * C(y) + 409 * E(v) + 128) >> 8)
#define YUV2G(y, u, v) 	CLIP((298 * C(y) - 100 * D(u) - 208 * E(v) + 128) >> 8)
#define YUV2B(y, u) 	CLIP((298 * C(y) + 516 * D(u) + 128) >> 8)
#endif //DEF_CONVERTER_SW_API_ENABLE

//Typedefs.
//N/A.

//Prototypes.
#if DEF_CONVERTER_SW_ASM_API_ENABLE
extern void yuv420p_to_rgb565le_asm(const uint8_t* yuv420p, uint8_t* rgb565, uint32_t width, uint32_t height);
extern void yuv420p_to_rgb888le_asm(const uint8_t* yuv420p, uint8_t* rgb888, uint32_t width, uint32_t height);
#endif //DEF_CONVERTER_SW_ASM_API_ENABLE

//Variables.
#if DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE
//Translation table for Raw_pixel -> AVPixelFormat.
static enum AVPixelFormat util_converter_pixel_format_table[RAW_PIXEL_MAX] =
{
	//YUV*
	AV_PIX_FMT_YUV410P,
	AV_PIX_FMT_YUV411P,
	AV_PIX_FMT_YUV420P,
	AV_PIX_FMT_YUV420P9BE,
	AV_PIX_FMT_YUV420P9LE,
	AV_PIX_FMT_YUV420P10BE,
	AV_PIX_FMT_YUV420P10LE,
	AV_PIX_FMT_YUV420P12BE,
	AV_PIX_FMT_YUV420P12LE,
	AV_PIX_FMT_YUV420P14BE,
	AV_PIX_FMT_YUV420P14LE,
	AV_PIX_FMT_YUV420P16BE,
	AV_PIX_FMT_YUV420P16LE,
	AV_PIX_FMT_YUV422P,
	AV_PIX_FMT_YUV422P9BE,
	AV_PIX_FMT_YUV422P9LE,
	AV_PIX_FMT_YUV422P10BE,
	AV_PIX_FMT_YUV422P10LE,
	AV_PIX_FMT_YUV422P12BE,
	AV_PIX_FMT_YUV422P12LE,
	AV_PIX_FMT_YUV422P14BE,
	AV_PIX_FMT_YUV422P14LE,
	AV_PIX_FMT_YUV422P16BE,
	AV_PIX_FMT_YUV422P16LE,
	AV_PIX_FMT_YUV440P,
	AV_PIX_FMT_YUV440P10BE,
	AV_PIX_FMT_YUV440P10LE,
	AV_PIX_FMT_YUV440P12BE,
	AV_PIX_FMT_YUV440P12LE,
	AV_PIX_FMT_YUV444P,
	AV_PIX_FMT_YUV444P9BE,
	AV_PIX_FMT_YUV444P9LE,
	AV_PIX_FMT_YUV444P10BE,
	AV_PIX_FMT_YUV444P10LE,
	AV_PIX_FMT_YUV444P12BE,
	AV_PIX_FMT_YUV444P12LE,
	AV_PIX_FMT_YUV444P14BE,
	AV_PIX_FMT_YUV444P14LE,
	AV_PIX_FMT_YUV444P16BE,
	AV_PIX_FMT_YUV444P16LE,
	//YUVJ*
	AV_PIX_FMT_YUVJ411P,
	AV_PIX_FMT_YUVJ420P,
	AV_PIX_FMT_YUVJ422P,
	AV_PIX_FMT_YUVJ440P,
	AV_PIX_FMT_YUVJ444P,
	//YUVA*
	AV_PIX_FMT_YUVA420P,
	AV_PIX_FMT_YUVA420P9BE,
	AV_PIX_FMT_YUVA420P9LE,
	AV_PIX_FMT_YUVA420P10BE,
	AV_PIX_FMT_YUVA420P10LE,
	AV_PIX_FMT_YUVA420P16BE,
	AV_PIX_FMT_YUVA420P16LE,
	AV_PIX_FMT_YUVA422P,
	AV_PIX_FMT_YUVA422P9BE,
	AV_PIX_FMT_YUVA422P9LE,
	AV_PIX_FMT_YUVA422P10BE,
	AV_PIX_FMT_YUVA422P10LE,
	AV_PIX_FMT_YUVA422P16BE,
	AV_PIX_FMT_YUVA422P16LE,
	AV_PIX_FMT_YUVA444P,
	AV_PIX_FMT_YUVA444P9BE,
	AV_PIX_FMT_YUVA444P9LE,
	AV_PIX_FMT_YUVA444P10BE,
	AV_PIX_FMT_YUVA444P10LE,
	AV_PIX_FMT_YUVA444P16BE,
	AV_PIX_FMT_YUVA444P16LE,
	//UYVY*
	AV_PIX_FMT_UYVY422,
	//YUYV*
	AV_PIX_FMT_YUYV422,
	//YVYU*
	AV_PIX_FMT_YVYU422,
	//UYYVYY*
	AV_PIX_FMT_UYYVYY411,
	//RGB* (exclude RGBA)
	AV_PIX_FMT_RGB4,
	AV_PIX_FMT_RGB4_BYTE,
	AV_PIX_FMT_RGB8,
	AV_PIX_FMT_RGB444BE,
	AV_PIX_FMT_RGB444LE,
	AV_PIX_FMT_RGB555BE,
	AV_PIX_FMT_RGB555LE,
	AV_PIX_FMT_RGB565BE,
	AV_PIX_FMT_RGB565LE,
	AV_PIX_FMT_RGB24,
	AV_PIX_FMT_RGB48BE,
	AV_PIX_FMT_RGB48LE,
	//BGR* (exclude BGRA)
	AV_PIX_FMT_BGR4,
	AV_PIX_FMT_BGR4_BYTE,
	AV_PIX_FMT_BGR8,
	AV_PIX_FMT_BGR444BE,
	AV_PIX_FMT_BGR444LE,
	AV_PIX_FMT_BGR555BE,
	AV_PIX_FMT_BGR555LE,
	AV_PIX_FMT_BGR565BE,
	AV_PIX_FMT_BGR565LE,
	AV_PIX_FMT_BGR24,
	AV_PIX_FMT_BGR48BE,
	AV_PIX_FMT_BGR48LE,
	//GRB* (exclude GRBA)
	AV_PIX_FMT_GBRP,
	AV_PIX_FMT_GBRP9BE,
	AV_PIX_FMT_GBRP9LE,
	AV_PIX_FMT_GBRP10BE,
	AV_PIX_FMT_GBRP10LE,
	AV_PIX_FMT_GBRP12BE,
	AV_PIX_FMT_GBRP12LE,
	AV_PIX_FMT_GBRP14BE,
	AV_PIX_FMT_GBRP14LE,
	AV_PIX_FMT_GBRP16BE,
	AV_PIX_FMT_GBRP16LE,
	//ARGB*
	AV_PIX_FMT_ARGB,
	//ABGR*
	AV_PIX_FMT_ABGR,
	//RGBA*
	AV_PIX_FMT_RGBA,
	AV_PIX_FMT_RGBA64BE,
	AV_PIX_FMT_RGBA64LE,
	//BGRA*
	AV_PIX_FMT_BGRA,
	AV_PIX_FMT_BGRA64BE,
	AV_PIX_FMT_BGRA64LE,
	//GBRA*
	AV_PIX_FMT_GBRAP,
	AV_PIX_FMT_GBRAP10BE,
	AV_PIX_FMT_GBRAP10LE,
	AV_PIX_FMT_GBRAP12BE,
	AV_PIX_FMT_GBRAP12LE,
	AV_PIX_FMT_GBRAP16BE,
	AV_PIX_FMT_GBRAP16LE,
	//GRAY*
	AV_PIX_FMT_GRAY8,
	AV_PIX_FMT_GRAY10BE,
	AV_PIX_FMT_GRAY10LE,
	AV_PIX_FMT_GRAY12BE,
	AV_PIX_FMT_GRAY12LE,
	AV_PIX_FMT_GRAY16BE,
	AV_PIX_FMT_GRAY16LE,
	//GRAYALPHA*
	AV_PIX_FMT_YA8,
	AV_PIX_FMT_YA16BE,
	AV_PIX_FMT_YA16LE,
};
#endif //DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE

#if DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE
//Translation table for Raw_sample -> AVSampleFormat.
static enum AVSampleFormat util_converter_sample_format_table[RAW_SAMPLE_MAX] =
{
	AV_SAMPLE_FMT_U8,
	AV_SAMPLE_FMT_U8P,
	AV_SAMPLE_FMT_S16,
	AV_SAMPLE_FMT_S16P,
	AV_SAMPLE_FMT_S32,
	AV_SAMPLE_FMT_S32P,
	AV_SAMPLE_FMT_S64,
	AV_SAMPLE_FMT_S64P,
	AV_SAMPLE_FMT_FLT,
	AV_SAMPLE_FMT_FLTP,
	AV_SAMPLE_FMT_DBL,
	AV_SAMPLE_FMT_DBLP,
};
static uint8_t util_converter_sample_format_size_table[] =
{
	sizeof(uint8_t),
	sizeof(uint8_t),
	sizeof(int16_t),
	sizeof(int16_t),
	sizeof(int32_t),
	sizeof(int32_t),
	sizeof(int64_t),
	sizeof(int64_t),
	sizeof(float),
	sizeof(float),
	sizeof(double),
	sizeof(double),
};
#endif //DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE

#if DEF_CONVERTER_HW_API_ENABLE
static bool util_y2r_init = false;
#endif //DEF_CONVERTER_HW_API_ENABLE

//Cached SwsContext: avoids per-frame recreation during video playback.
#if DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE
static struct SwsContext* cached_sws_context = NULL;
static uint32_t cached_sws_in_width = 0;
static uint32_t cached_sws_in_height = 0;
static uint32_t cached_sws_out_width = 0;
static uint32_t cached_sws_out_height = 0;
static Raw_pixel cached_sws_in_fmt = RAW_PIXEL_INVALID;
static Raw_pixel cached_sws_out_fmt = RAW_PIXEL_INVALID;
#endif //DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE

//Cached SwrContext: avoids per-frame recreation during audio playback.
#if DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE
static SwrContext* cached_swr_context = NULL;
static uint8_t cached_swr_in_ch = 0;
static uint32_t cached_swr_in_sample_rate = 0;
static uint8_t cached_swr_out_ch = 0;
static uint32_t cached_swr_out_sample_rate = 0;
static Raw_sample cached_swr_in_fmt = RAW_SAMPLE_INVALID;
static Raw_sample cached_swr_out_fmt = RAW_SAMPLE_INVALID;
/* The audio thread uses this context while the decode thread may clear it
 * (seek reopen / abort). Without the lock, swr_free() can run while the
 * preempted audio thread is still inside swr_convert() on the same context. */
static LightLock cached_swr_lock = 1;//Initially unlocked state.
#endif //DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE

//Code.
#if DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE
uint32_t Util_converter_convert_color(Converter_color_parameters* parameters)
{
	//We can't get rid of this "int" because library uses "int" type as args.
	int src_line_size[4] = { 0, 0, 0, 0, };
	int dst_line_size[4] = { 0, 0, 0, 0, };
	uint8_t* src_data[4] = { NULL, NULL, NULL, NULL, };
	uint8_t* dst_data[4] = { NULL, NULL, NULL, NULL, };
	int32_t converted_image_size = 0;
	int32_t ffmpeg_result = 0;

	if(!parameters || !parameters->source || parameters->in_width == 0 || parameters->in_height == 0 || parameters->out_width == 0 || parameters->out_height == 0
	|| parameters->in_color_format <= RAW_PIXEL_INVALID || parameters->in_color_format >= RAW_PIXEL_MAX || parameters->out_color_format <= RAW_PIXEL_INVALID || parameters->out_color_format >= RAW_PIXEL_MAX)
		goto invalid_arg;

	//Reuse cached SwsContext if parameters match, otherwise recreate.
	if(!cached_sws_context || cached_sws_in_width != parameters->in_width || cached_sws_in_height != parameters->in_height
	|| cached_sws_out_width != parameters->out_width || cached_sws_out_height != parameters->out_height
	|| cached_sws_in_fmt != parameters->in_color_format || cached_sws_out_fmt != parameters->out_color_format)
	{
		sws_freeContext(cached_sws_context);
		cached_sws_context = sws_getContext(parameters->in_width, parameters->in_height, util_converter_pixel_format_table[parameters->in_color_format],
		parameters->out_width, parameters->out_height, util_converter_pixel_format_table[parameters->out_color_format], 0, 0, 0, 0);
		if(!cached_sws_context)
		{
			DEF_LOG_RESULT(sws_getContext, false, DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS);
			goto ffmpeg_api_failed;
		}
		cached_sws_in_width = parameters->in_width;
		cached_sws_in_height = parameters->in_height;
		cached_sws_out_width = parameters->out_width;
		cached_sws_out_height = parameters->out_height;
		cached_sws_in_fmt = parameters->in_color_format;
		cached_sws_out_fmt = parameters->out_color_format;
	}

	//Get required buffer size for output data.
	converted_image_size = av_image_get_buffer_size(util_converter_pixel_format_table[parameters->out_color_format], parameters->out_width, parameters->out_height, 1);
	if(converted_image_size <= 0)
	{
		DEF_LOG_RESULT(av_image_get_buffer_size, false, converted_image_size);
		goto ffmpeg_api_failed;
	}

	free(parameters->converted);
	parameters->converted = (uint8_t*)linearAlloc(converted_image_size);
	if(!parameters->converted)
		goto out_of_memory;

	//Set linesizes and pointers.
	ffmpeg_result = av_image_fill_arrays(src_data, src_line_size, parameters->source, util_converter_pixel_format_table[parameters->in_color_format], parameters->in_width, parameters->in_height, 1);
	if(ffmpeg_result <= 0)
	{
		DEF_LOG_RESULT(av_image_fill_arrays, false, ffmpeg_result);
		goto ffmpeg_api_failed;
	}

	ffmpeg_result = av_image_fill_arrays(dst_data, dst_line_size, parameters->converted, util_converter_pixel_format_table[parameters->out_color_format], parameters->out_width, parameters->out_height, 1);
	if(ffmpeg_result <= 0)
	{
		DEF_LOG_RESULT(av_image_fill_arrays, false, ffmpeg_result);
		goto ffmpeg_api_failed;
	}

	ffmpeg_result = sws_scale(cached_sws_context, (const uint8_t* const*)src_data, src_line_size, 0, parameters->in_height, dst_data, dst_line_size);
	if(ffmpeg_result < 0)
	{
		DEF_LOG_RESULT(sws_scale, false, ffmpeg_result);
		goto ffmpeg_api_failed;
	}

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;

	ffmpeg_api_failed:
	free(parameters->converted);
	parameters->converted = NULL;
	return DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS;
}
#endif //DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE

#if DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE
static uint32_t converter_convert_audio_locked(Converter_audio_parameters* parameters)
{
	uint8_t* src_data[AV_NUM_DATA_POINTERS] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, };
	uint8_t* dst_data[AV_NUM_DATA_POINTERS] = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, };
	int32_t ffmpeg_result = 0;

	if(!parameters || !parameters->source || parameters->in_ch == 0 || parameters->in_ch > 8 || parameters->in_sample_rate == 0 || parameters->in_samples == 0
	|| parameters->in_sample_format <= RAW_SAMPLE_INVALID || parameters->in_sample_format >= RAW_SAMPLE_MAX || parameters->out_ch == 0 || parameters->out_ch > 8
	|| parameters->out_sample_rate == 0 || parameters->out_sample_format <= RAW_SAMPLE_INVALID || parameters->out_sample_format >= RAW_SAMPLE_MAX)
		goto invalid_arg;

	parameters->out_samples = 0;

	//Reuse cached SwrContext if parameters match, otherwise recreate.
	if(!cached_swr_context || cached_swr_in_ch != parameters->in_ch || cached_swr_in_sample_rate != parameters->in_sample_rate
	|| cached_swr_out_ch != parameters->out_ch || cached_swr_out_sample_rate != parameters->out_sample_rate
	|| cached_swr_in_fmt != parameters->in_sample_format || cached_swr_out_fmt != parameters->out_sample_format)
	{
		AVChannelLayout out_ch_layout = AV_CHANNEL_LAYOUT_MONO;
		AVChannelLayout in_ch_layout = AV_CHANNEL_LAYOUT_MONO;

		swr_free(&cached_swr_context);

		av_channel_layout_default(&out_ch_layout, parameters->out_ch);
		av_channel_layout_default(&in_ch_layout, parameters->in_ch);

		ffmpeg_result = swr_alloc_set_opts2(&cached_swr_context, &out_ch_layout, util_converter_sample_format_table[parameters->out_sample_format], parameters->out_sample_rate,
		&in_ch_layout, util_converter_sample_format_table[parameters->in_sample_format], parameters->in_sample_rate, 0, NULL);

		av_channel_layout_uninit(&out_ch_layout);
		av_channel_layout_uninit(&in_ch_layout);

		if(ffmpeg_result != 0)
		{
			DEF_LOG_RESULT(swr_alloc_set_opts2, false, ffmpeg_result);
			goto ffmpeg_api_failed;
		}

		ffmpeg_result = swr_init(cached_swr_context);
		if(ffmpeg_result != 0)
		{
			DEF_LOG_RESULT(swr_init, false, ffmpeg_result);
			goto ffmpeg_api_failed;
		}

		cached_swr_in_ch = parameters->in_ch;
		cached_swr_in_sample_rate = parameters->in_sample_rate;
		cached_swr_out_ch = parameters->out_ch;
		cached_swr_out_sample_rate = parameters->out_sample_rate;
		cached_swr_in_fmt = parameters->in_sample_format;
		cached_swr_out_fmt = parameters->out_sample_format;
	}

	free(parameters->converted);
	parameters->converted = NULL;
	parameters->converted = (uint8_t*)linearAlloc(parameters->in_samples * util_converter_sample_format_size_table[parameters->out_sample_format] * parameters->out_ch);
	if(!parameters->converted)
		goto out_of_memory;

	parameters->out_samples = parameters->in_samples;

	src_data[0] = parameters->source;
	dst_data[0] = parameters->converted;

	if(parameters->in_sample_format == RAW_SAMPLE_U8P || parameters->in_sample_format == RAW_SAMPLE_S16P
	|| parameters->in_sample_format == RAW_SAMPLE_S32P || parameters->in_sample_format == RAW_SAMPLE_S64P
	|| parameters->in_sample_format == RAW_SAMPLE_FLOAT32P || parameters->in_sample_format == RAW_SAMPLE_DOUBLE64P)
	{
		for(uint8_t i = 1; i < parameters->in_ch; i++)
			src_data[i] = parameters->source + (parameters->in_samples * util_converter_sample_format_size_table[parameters->in_sample_format] * i);
	}
	if(parameters->out_sample_format == RAW_SAMPLE_U8P || parameters->out_sample_format == RAW_SAMPLE_S16P
	|| parameters->out_sample_format == RAW_SAMPLE_S32P || parameters->out_sample_format == RAW_SAMPLE_S64P
	|| parameters->out_sample_format == RAW_SAMPLE_FLOAT32P || parameters->out_sample_format == RAW_SAMPLE_DOUBLE64P)
	{
		for(uint8_t i = 1; i < parameters->out_ch; i++)
			dst_data[i] = parameters->converted + (parameters->out_samples * util_converter_sample_format_size_table[parameters->out_sample_format] * i);
	}

	ffmpeg_result = swr_convert(cached_swr_context, dst_data, parameters->out_samples, (const uint8_t* const*)src_data, parameters->in_samples);
	if(ffmpeg_result <= 0)
	{
		DEF_LOG_RESULT(swr_convert, false, ffmpeg_result);
		goto ffmpeg_api_failed;
	}
	parameters->out_samples = ffmpeg_result;

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;

	ffmpeg_api_failed:
	free(parameters->converted);
	parameters->converted = NULL;
	return DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS;
}

uint32_t Util_converter_convert_audio(Converter_audio_parameters* parameters)
{
	uint32_t result = DEF_ERR_OTHER;

	LightLock_Lock(&cached_swr_lock);
	result = converter_convert_audio_locked(parameters);
	LightLock_Unlock(&cached_swr_lock);
	return result;
}
#endif //DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE

#if DEF_CONVERTER_SW_API_ENABLE
uint32_t Util_converter_yuv420p_to_rgb565le(const uint8_t* yuv420p, uint8_t** rgb565, uint32_t width, uint32_t height)
{
	uint32_t index = 0;
	uint8_t y[4] = { 0, }, u = 0, v = 0, r[4] = { 0, }, g[4] = { 0, }, b[4] = { 0, };
	const uint8_t* ybase = NULL;
	const uint8_t* ubase = NULL;
	const uint8_t* vbase = NULL;

	if(!yuv420p || !rgb565 || width == 0 || height == 0 || width % 2 != 0 || height % 2 != 0)
		goto invalid_arg;

	free(*rgb565);
	*rgb565 = (uint8_t*)linearAlloc(width * height * 2);
	if(!*rgb565)
		goto out_of_memory;

	ybase = yuv420p;
	ubase = yuv420p + width * height;
	vbase = yuv420p + width * height + width * height / 4;

	for (uint32_t h = 0; h < height; h++)
	{
		for (uint32_t w = 0; w < width; w++)
		{
			//YYYYYYYYUUVV
			y[0] = ybase[w + h * width];
			u = ubase[h / 2 * width / 2 + (w / 2)];
			v = vbase[h / 2 * width / 2 + (w / 2)];
			b[0] = YUV2B(y[0], u);
			g[0] = YUV2G(y[0], u, v);
			r[0] = YUV2R(y[0], v);
			b[0] = b[0] >> 3;
			g[0] = g[0] >> 2;
			r[0] = r[0] >> 3;
			*(*rgb565 + index++) = (g[0] & 0x07) << 5 | b[0];
			*(*rgb565 + index++) = (g[0] & 0x38) >> 3 | (r[0] & 0x1F) << 3;
		}
	}

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;
}

uint32_t Util_converter_yuv420p_to_rgb888le(const uint8_t* yuv420p, uint8_t** rgb888, uint32_t width, uint32_t height)
{
	uint32_t index = 0;
	uint8_t y[4] = { 0, }, u = 0, v = 0;
	const uint8_t* ybase = NULL;
	const uint8_t* ubase = NULL;
	const uint8_t* vbase = NULL;

	if(!yuv420p || !rgb888 || width == 0 || height == 0 || width % 2 != 0 || height % 2 != 0)
		goto invalid_arg;

	free(*rgb888);
	*rgb888 = (uint8_t*)linearAlloc(width * height * 3);
	if(!*rgb888)
		goto out_of_memory;

	ybase = yuv420p;
	ubase = yuv420p + width * height;
	vbase = yuv420p + width * height + width * height / 4;

	for (uint32_t h = 0; h < height; h++)
	{
		for (uint32_t w = 0; w < width; w++)
		{
			//YYYYYYYYUUVV
			y[0] = *ybase++;
			u = ubase[h / 2 * width / 2 + (w / 2)];
			v = vbase[h / 2 * width / 2 + (w / 2)];

			*(*rgb888 + index++) = YUV2B(y[0], u);
			*(*rgb888 + index++) = YUV2G(y[0], u, v);
			*(*rgb888 + index++) = YUV2R(y[0], v);
		}
	}

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;
}

uint32_t Util_converter_rgba8888be_to_rgba8888le(uint8_t* rgba8888, uint32_t width, uint32_t height)
{
	uint32_t offset = 0;

	if(!rgba8888 || width == 0 || height == 0)
		goto invalid_arg;

	for (uint32_t w = 0; w < width; w++)
	{
		for (uint32_t h = 0; h < height; h++)
		{
			uint8_t r = *(rgba8888 + offset);
			uint8_t g = *(rgba8888 + offset + 1);
			uint8_t b = *(rgba8888 + offset + 2);
			uint8_t a = *(rgba8888 + offset + 3);

			*(rgba8888 + offset) = a;
			*(rgba8888 + offset + 1) = b;
			*(rgba8888 + offset + 2) = g;
			*(rgba8888 + offset + 3) = r;
			offset += 4;
		}
	}

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;
}

uint32_t Util_converter_rgb888be_to_rgb888le(uint8_t* rgb888, uint32_t width, uint32_t height)
{
	uint32_t offset = 0;

	if(!rgb888 || width == 0 || height == 0)
		goto invalid_arg;

	for (uint32_t w = 0; w < width; w++)
	{
		for (uint32_t h = 0; h < height; h++)
		{
			uint8_t r = *(rgb888 + offset);
			uint8_t g = *(rgb888 + offset + 1);
			uint8_t b = *(rgb888 + offset + 2);

			*(rgb888 + offset) = b;
			*(rgb888 + offset + 1) = g;
			*(rgb888 + offset + 2) = r;
			offset += 3;
		}
	}

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;
}

uint32_t Util_converter_rgb888_rotate_90_degree(const uint8_t* rgb888, uint8_t** rotated_rgb888, uint32_t width, uint32_t height, uint32_t* rotated_width, uint32_t* rotated_height)
{
	uint32_t offset = 0;
	uint32_t rotated_offset = 0;

	if(!rgb888 || !rotated_rgb888 || width == 0 || height == 0 || !rotated_width || !rotated_height)
		goto invalid_arg;

	free(*rotated_rgb888);
	*rotated_rgb888 = (uint8_t*)linearAlloc(width * height * 3);
	if(!*rotated_rgb888)
		goto out_of_memory;

	*rotated_width = height;
	*rotated_height = width;

	for(int32_t i = width - 1; i >= 0; i--)
	{
		offset = i * 3;
		for(uint32_t k = 0; k < height; k++)
		{
			memcpy(*rotated_rgb888 + rotated_offset, rgb888 + offset, 0x3);
			rotated_offset += 3;
			offset += width * 3;
		}
	}

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;
}
#endif //DEF_CONVERTER_SW_API_ENABLE

#if DEF_CONVERTER_SW_ASM_API_ENABLE
uint32_t Util_converter_yuv420p_to_rgb565le_asm(const uint8_t* yuv420p, uint8_t** rgb565, uint32_t width, uint32_t height)
{
	if(!yuv420p || !rgb565 || width == 0 || height == 0 || width % 2 != 0 || height % 2 != 0)
		goto invalid_arg;

	free(*rgb565);
	*rgb565 = (uint8_t*)linearAlloc(width * height * 2);
	if(!*rgb565)
		goto out_of_memory;

	yuv420p_to_rgb565le_asm(yuv420p, *rgb565, width, height);
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;
}

uint32_t Util_converter_yuv420p_to_rgb888le_asm(const uint8_t* yuv420p, uint8_t** rgb888, uint32_t width, uint32_t height)
{
	if(!yuv420p || !rgb888 || width == 0 || height == 0 || width % 2 != 0 || height % 2 != 0)
		goto invalid_arg;

	free(*rgb888);
	*rgb888 = (uint8_t*)linearAlloc(width * height * 3);
	if(!*rgb888)
		goto out_of_memory;

	yuv420p_to_rgb888le_asm(yuv420p, *rgb888, width, height);
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;
}
#endif //DEF_CONVERTER_SW_ASM_API_ENABLE

#if DEF_CONVERTER_HW_API_ENABLE
uint32_t Util_converter_y2r_init(void)
{
	uint32_t result = DEF_ERR_OTHER;

	if(util_y2r_init)
		goto already_inited;

	result = y2rInit();
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(y2rInit, false, result);
		goto nintendo_api_failed;
	}

	util_y2r_init = true;
	return DEF_SUCCESS;

	already_inited:
	return DEF_ERR_ALREADY_INITIALIZED;

	nintendo_api_failed:
	return result;
}

static uint32_t converter_y2r_wait_for_frame(Handle event);
static void converter_y2r_cancel_frame(void);

/* Legacy single-call paths used to ignore the wait result and always report
 * success. On a timeout the caller then freed or reused buffers that Y2R DMA
 * could still be writing. Confirm completion, otherwise stop the transfer. */
static uint32_t converter_y2r_finish_legacy(Handle event)
{
	uint32_t result = converter_y2r_wait_for_frame(event);

	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(converter_y2r_wait_for_frame, false, result);
		converter_y2r_cancel_frame();
	}
	svcCloseHandle(event);
	return result;
}

uint32_t Util_converter_y2r_yuv420p_to_rgb565le(const uint8_t* yuv420p, uint8_t** rgb565, uint16_t width, uint16_t height, bool texture_format)
{
	uint32_t result = DEF_ERR_OTHER;
	Y2RU_ConversionParams y2r_parameters;
	Handle conversion_finish_event_handle = 0;

	if(!util_y2r_init)
		goto not_inited;

	if(!yuv420p || !rgb565 || width == 0 || height == 0 || width % 2 != 0 || height % 2 != 0)
		goto invalid_arg;

	free(*rgb565);
	*rgb565 = (uint8_t*)linearAlloc(width * height * 2);
	if(!*rgb565)
		goto out_of_memory;

	memset(&y2r_parameters, 0x0, sizeof(y2r_parameters));
	y2r_parameters.input_format = INPUT_YUV420_INDIV_8;
	y2r_parameters.output_format = OUTPUT_RGB_16_565;
	y2r_parameters.rotation = ROTATION_NONE;
	y2r_parameters.block_alignment = texture_format ? BLOCK_8_BY_8 : BLOCK_LINE;
	y2r_parameters.input_line_width = width;
	y2r_parameters.input_lines = height;
	y2r_parameters.standard_coefficient = COEFFICIENT_ITU_R_BT_709_SCALING;
	y2r_parameters.alpha = 0xFF;

	result = Y2RU_SetConversionParams(&y2r_parameters);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetConversionParams, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_SetSendingY(yuv420p, width * height, width, 0);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetSendingY, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_SetSendingU(yuv420p + (width * height), width * height / 4, width / 2, 0);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetSendingU, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_SetSendingV(yuv420p + ((width * height) + (width * height / 4)), width * height / 4, width / 2, 0);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetSendingV, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_SetReceiving(*rgb565, width * height * 2, width * 2 * 4, 0);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetReceiving, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_StartConversion();
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_StartConversion, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_GetTransferEndEvent(&conversion_finish_event_handle);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_GetTransferEndEvent, false, result);
		goto nintendo_api_failed;
	}

	result = converter_y2r_finish_legacy(conversion_finish_event_handle);
	conversion_finish_event_handle = 0;
	if(result != DEF_SUCCESS)
		return result;

	return DEF_SUCCESS;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;

	nintendo_api_failed:
	return result;
}

uint32_t Util_converter_y2r_yuv420p_to_rgba8888(const uint8_t* yuv420p, uint8_t** rgba8888, uint16_t width, uint16_t height, bool texture_format)
{
	uint32_t result = DEF_ERR_OTHER;
	Y2RU_ConversionParams y2r_parameters;
	Handle conversion_finish_event_handle = 0;

	if(!util_y2r_init)
		goto not_inited;

	if(!yuv420p || !rgba8888 || width == 0 || height == 0 || width % 2 != 0 || height % 2 != 0)
		goto invalid_arg;

	free(*rgba8888);
	*rgba8888 = (uint8_t*)linearAlloc(width * height * 4);
	if(!*rgba8888)
		goto out_of_memory;

	memset(&y2r_parameters, 0x0, sizeof(y2r_parameters));
	y2r_parameters.input_format = INPUT_YUV420_INDIV_8;
	y2r_parameters.output_format = OUTPUT_RGB_32;
	y2r_parameters.rotation = ROTATION_NONE;
	y2r_parameters.block_alignment = texture_format ? BLOCK_8_BY_8 : BLOCK_LINE;
	y2r_parameters.input_line_width = width;
	y2r_parameters.input_lines = height;
	y2r_parameters.standard_coefficient = COEFFICIENT_ITU_R_BT_709_SCALING;
	y2r_parameters.alpha = 0xFF;

	result = Y2RU_SetConversionParams(&y2r_parameters);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetConversionParams, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_SetSendingY(yuv420p, width * height, width, 0);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetSendingY, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_SetSendingU(yuv420p + (width * height), width * height / 4, width / 2, 0);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetSendingU, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_SetSendingV(yuv420p + ((width * height) + (width * height / 4)), width * height / 4, width / 2, 0);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetSendingV, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_SetReceiving(*rgba8888, width * height * 4, width * 4 * 4, 0);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_SetReceiving, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_StartConversion();
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_StartConversion, false, result);
		goto nintendo_api_failed;
	}

	result = Y2RU_GetTransferEndEvent(&conversion_finish_event_handle);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Y2RU_GetTransferEndEvent, false, result);
		goto nintendo_api_failed;
	}

	result = converter_y2r_finish_legacy(conversion_finish_event_handle);
	conversion_finish_event_handle = 0;
	if(result != DEF_SUCCESS)
		return result;

	return DEF_SUCCESS;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;

	nintendo_api_failed:
	return result;
}

uint32_t Util_converter_y2r_yuv420p_to_rgba8888_direct(const uint8_t* yuv420p, uint8_t* dst, uint16_t tex_width, uint16_t width, uint16_t height)
{
	uint32_t result = DEF_ERR_OTHER;
	Y2RU_ConversionParams y2r_parameters;
	Handle conversion_finish_event_handle = 0;

	if(!util_y2r_init)
		goto not_inited;

	/* Y2RU hardware constraint: transfer_unit + transfer_gap < 0x8000.
	 * transfer_unit = width*4*8, transfer_gap = (tex_width-width)*4*8.
	 * Combined: tex_width * 32 < 32768  →  tex_width < 1024.
	 * When tex_width == 1024 the sum exactly hits 0x8000, which is illegal.
	 * Caller must fall back to the non-direct Y2R path in that case. */
	if(!yuv420p || !dst || tex_width < width || width == 0 || height == 0 || width % 2 != 0 || height % 2 != 0
	|| (uint32_t)tex_width * 32u >= 0x8000u)
		goto invalid_arg;

	memset(&y2r_parameters, 0x0, sizeof(y2r_parameters));
	y2r_parameters.input_format = INPUT_YUV420_INDIV_8;
	y2r_parameters.output_format = OUTPUT_RGB_32;
	y2r_parameters.rotation = ROTATION_NONE;
	y2r_parameters.block_alignment = BLOCK_8_BY_8;
	y2r_parameters.input_line_width = width;
	y2r_parameters.input_lines = height;
	y2r_parameters.standard_coefficient = COEFFICIENT_ITU_R_BT_709_SCALING;
	y2r_parameters.alpha = 0xFF;

	result = Y2RU_SetConversionParams(&y2r_parameters);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetConversionParams, false, result); goto nintendo_api_failed; }

	result = Y2RU_SetSendingY(yuv420p, width * height, width, 0);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingY, false, result); goto nintendo_api_failed; }

	result = Y2RU_SetSendingU(yuv420p + (width * height), width * height / 4, width / 2, 0);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingU, false, result); goto nintendo_api_failed; }

	result = Y2RU_SetSendingV(yuv420p + (width * height) + (width * height / 4), width * height / 4, width / 2, 0);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingV, false, result); goto nintendo_api_failed; }

	// transfer_unit = one full tile-row (width * 4 bytes/pixel * 8 rows)
	// transfer_gap  = padding to match tex_width stride
	result = Y2RU_SetReceiving(dst, (uint32_t)width * height * 4, (uint32_t)width * 4 * 8, (uint32_t)(tex_width - width) * 4 * 8);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetReceiving, false, result); goto nintendo_api_failed; }

	result = Y2RU_StartConversion();
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_StartConversion, false, result); goto nintendo_api_failed; }

	result = Y2RU_GetTransferEndEvent(&conversion_finish_event_handle);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_GetTransferEndEvent, false, result); goto nintendo_api_failed; }

	result = converter_y2r_finish_legacy(conversion_finish_event_handle);
	conversion_finish_event_handle = 0;
	if(result != DEF_SUCCESS)
		return result;
	return DEF_SUCCESS;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	nintendo_api_failed:
	if(conversion_finish_event_handle)
		svcCloseHandle(conversion_finish_event_handle);
	return result;
}

uint32_t Util_converter_y2r_yuv420p_sbs_to_rgba8888(const uint8_t* yuv420p, uint8_t* dst_left, uint8_t* dst_right, uint16_t tex_width, uint16_t full_width, uint16_t height)
{
	uint32_t result = DEF_ERR_OTHER;
	Y2RU_ConversionParams y2r_parameters;
	Handle conversion_finish_event_handle = 0;
	uint16_t half_w = full_width / 2;
	uint32_t y_size = (uint32_t)full_width * height;          // Y plane bytes (full width)
	uint32_t uv_size = y_size / 4;                            // U or V plane bytes (full width)
	uint16_t half_uv_w = half_w / 2;                         // U/V half-eye pixel width

	if(!util_y2r_init)
		goto not_inited;

	if(!yuv420p || !dst_left || !dst_right || tex_width < half_w || full_width == 0 || height == 0
		|| full_width % 16 != 0 || height % 8 != 0)
		goto invalid_arg;

	memset(&y2r_parameters, 0x0, sizeof(y2r_parameters));
	y2r_parameters.input_format = INPUT_YUV420_INDIV_8;
	y2r_parameters.output_format = OUTPUT_RGB_32;
	y2r_parameters.rotation = ROTATION_NONE;
	y2r_parameters.block_alignment = BLOCK_8_BY_8;
	y2r_parameters.input_line_width = half_w;   // half-eye width, not full_width
	y2r_parameters.input_lines = height;
	y2r_parameters.standard_coefficient = COEFFICIENT_ITU_R_BT_709_SCALING;
	y2r_parameters.alpha = 0xFF;

	// === Pass 1: left eye (starts at column 0, skip right half via gap) ===
	result = Y2RU_SetConversionParams(&y2r_parameters);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetConversionParams, false, result); goto nintendo_api_failed; }

	// Y: read half_w bytes, skip half_w bytes per row
	result = Y2RU_SetSendingY(yuv420p, (uint32_t)half_w * height, half_w, half_w);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingY, false, result); goto nintendo_api_failed; }

	// U: read half_uv_w bytes, skip half_uv_w bytes per row
	result = Y2RU_SetSendingU(yuv420p + y_size, (uint32_t)half_uv_w * (height / 2), half_uv_w, half_uv_w);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingU, false, result); goto nintendo_api_failed; }

	// V: same layout as U
	result = Y2RU_SetSendingV(yuv420p + y_size + uv_size, (uint32_t)half_uv_w * (height / 2), half_uv_w, half_uv_w);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingV, false, result); goto nintendo_api_failed; }

	// transfer_unit = one full tile-row (half_w * 8 rows * 4 bytes/pixel)
	// transfer_gap  = padding to match tex_width stride ((tex_width - half_w) * 32 bytes)
	// Y2R writes directly into dst_left (l_tex->data) with correct texture stride; no CPU copy needed.
	result = Y2RU_SetReceiving(dst_left, (uint32_t)half_w * height * 4, (uint32_t)half_w * 4 * 8, (uint32_t)(tex_width - half_w) * 4 * 8);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetReceiving, false, result); goto nintendo_api_failed; }

	result = Y2RU_StartConversion();
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_StartConversion, false, result); goto nintendo_api_failed; }

	result = Y2RU_GetTransferEndEvent(&conversion_finish_event_handle);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_GetTransferEndEvent, false, result); goto nintendo_api_failed; }

	result = converter_y2r_finish_legacy(conversion_finish_event_handle);
	conversion_finish_event_handle = 0;
	if(result != DEF_SUCCESS)
		return result;

	// === Pass 2: right eye (starts at column half_w, same gap) ===
	result = Y2RU_SetConversionParams(&y2r_parameters);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetConversionParams, false, result); goto nintendo_api_failed; }

	// Y: right eye starts half_w bytes into Y plane
	result = Y2RU_SetSendingY(yuv420p + half_w, (uint32_t)half_w * height, half_w, half_w);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingY, false, result); goto nintendo_api_failed; }

	// U: right eye starts half_uv_w bytes into U plane
	result = Y2RU_SetSendingU(yuv420p + y_size + half_uv_w, (uint32_t)half_uv_w * (height / 2), half_uv_w, half_uv_w);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingU, false, result); goto nintendo_api_failed; }

	// V: right eye starts half_uv_w bytes into V plane
	result = Y2RU_SetSendingV(yuv420p + y_size + uv_size + half_uv_w, (uint32_t)half_uv_w * (height / 2), half_uv_w, half_uv_w);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetSendingV, false, result); goto nintendo_api_failed; }

	result = Y2RU_SetReceiving(dst_right, (uint32_t)half_w * height * 4, (uint32_t)half_w * 4 * 8, (uint32_t)(tex_width - half_w) * 4 * 8);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_SetReceiving, false, result); goto nintendo_api_failed; }

	result = Y2RU_StartConversion();
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_StartConversion, false, result); goto nintendo_api_failed; }

	result = Y2RU_GetTransferEndEvent(&conversion_finish_event_handle);
	if(result != DEF_SUCCESS) { DEF_LOG_RESULT(Y2RU_GetTransferEndEvent, false, result); goto nintendo_api_failed; }

	result = converter_y2r_finish_legacy(conversion_finish_event_handle);
	conversion_finish_event_handle = 0;
	if(result != DEF_SUCCESS)
		return result;

	return DEF_SUCCESS;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	nintendo_api_failed:
	if(conversion_finish_event_handle)
		svcCloseHandle(conversion_finish_event_handle);
	return result;
}

bool Util_converter_y2r_can_convert_frame(uint32_t tex_width, uint32_t width, uint32_t height, bool sbs)
{
	uint32_t eye_width = sbs ? width / 2 : width;
	return width != 0 && width % (sbs ? 16u : 8u) == 0
		&& height != 0 && height <= 1024 && height % 8 == 0
		&& eye_width <= 1024 && tex_width >= eye_width && (!sbs || tex_width < 1024);
}

/* An end event can occasionally be early or missed. The receive DMA status
 * confirms completion before the input frame reference can be returned. */
static uint32_t converter_y2r_wait_for_frame(Handle event)
{
	uint32_t wait_result = svcWaitSynchronization(event, 200000000);
	uint64_t deadline = osGetTime() + 200;
	bool done = false;
	uint32_t result = Y2RU_IsDoneReceiving(&done);

	while(result == DEF_SUCCESS && !done && wait_result == DEF_SUCCESS && osGetTime() < deadline)
	{
		svcSleepThread(100000);
		result = Y2RU_IsDoneReceiving(&done);
	}
	if(result != DEF_SUCCESS)
		return result;
	if(done)
		return DEF_SUCCESS;
	return wait_result != DEF_SUCCESS ? wait_result : DEF_ERR_OTHER;
}

static void converter_y2r_cancel_frame(void)
{
	/* Keep the caller's frame alive until cancellation is acknowledged. Never
	 * return a still-readable frame to FFmpeg after a service error. */
	while(Y2RU_StopConversion() != DEF_SUCCESS)
	{
		bool done = false;
		if(Y2RU_IsDoneReceiving(&done) == DEF_SUCCESS && done)
			break;
		svcSleepThread(1000000);
	}
}

uint32_t Util_converter_y2r_yuv420p_planes_to_rgba8888(const uint8_t* const planes[3], const int strides[3],
	uint8_t* dst_left, uint8_t* dst_right, uint16_t tex_width, uint16_t width, uint16_t height, uint8_t** buffered_output)
{
	uint32_t result = DEF_ERR_OTHER;
	Handle event = 0;
	bool started = false;
	bool sbs = dst_right != NULL;
	bool buffered = !sbs && tex_width >= 1024;
	uint16_t eye_width = sbs ? width / 2 : width;
	uint32_t spans[3] = { 0, 0, 0 };
	Y2RU_ConversionParams parameters = { 0, };

	if(!util_y2r_init)
		return DEF_ERR_NOT_INITIALIZED;
	if(!planes || !strides || !dst_left || (buffered && !buffered_output)
	|| !Util_converter_y2r_can_convert_frame(tex_width, width, height, sbs))
		return DEF_ERR_INVALID_ARG;
	for(unsigned i = 0; i < 3; i++)
	{
		uint32_t columns = i ? width / 2 : width;
		uint32_t rows = i ? height / 2 : height;
		if(!planes[i] || strides[i] < (int)columns || strides[i] >= 0x8000)
			return DEF_ERR_INVALID_ARG;
		spans[i] = (rows - 1) * (uint32_t)strides[i] + columns;
	}
	if(buffered)
	{
		/* Preserve the existing 2D RGB-output fallback for 1024-wide textures.
		 * Only its YUV input changes: no packed YUV staging buffer is needed. */
		free(*buffered_output);
		*buffered_output = (uint8_t*)linearAlloc((uint32_t)width * height * 4);
		if(!*buffered_output)
			return DEF_ERR_OUT_OF_LINEAR_MEMORY;
		dst_left = *buffered_output;
	}

	/* One cache operation for the normal contiguous allocation; separate
	 * operations also support planes with independent padding/ownership. */
	if((uintptr_t)planes[1] == (uintptr_t)planes[0] + (uint32_t)strides[0] * height
	&& (uintptr_t)planes[2] == (uintptr_t)planes[1] + (uint32_t)strides[1] * (height / 2))
	{
		result = svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (uint32_t)planes[0],
			(uint32_t)((uintptr_t)planes[2] - (uintptr_t)planes[0]) + spans[2]);
		if(result != DEF_SUCCESS)
			return result;
	}
	else
	{
		for(unsigned i = 0; i < 3; i++)
		{
			result = svcFlushProcessDataCache(CUR_PROCESS_HANDLE, (uint32_t)planes[i], spans[i]);
			if(result != DEF_SUCCESS)
				return result;
		}
	}

	parameters.input_format = INPUT_YUV420_INDIV_8;
	parameters.output_format = OUTPUT_RGB_32;
	parameters.rotation = ROTATION_NONE;
	parameters.block_alignment = BLOCK_8_BY_8;
	parameters.input_line_width = eye_width;
	parameters.input_lines = height;
	parameters.standard_coefficient = COEFFICIENT_ITU_R_BT_709_SCALING;
	parameters.alpha = 0xFF;
	result = Y2RU_GetTransferEndEvent(&event);
	if(result != DEF_SUCCESS)
		return result;

	for(unsigned eye = 0; eye < (sbs ? 2u : 1u); eye++)
	{
		uint16_t uv_width = eye_width / 2;
		result = Y2RU_SetConversionParams(&parameters);
		if(result != DEF_SUCCESS) goto cleanup;
		result = Y2RU_SetSendingY(planes[0] + eye * eye_width, (uint32_t)eye_width * height,
			(int16_t)eye_width, (int16_t)(strides[0] - eye_width));
		if(result != DEF_SUCCESS) goto cleanup;
		result = Y2RU_SetSendingU(planes[1] + eye * uv_width, (uint32_t)uv_width * (height / 2),
			(int16_t)uv_width, (int16_t)(strides[1] - uv_width));
		if(result != DEF_SUCCESS) goto cleanup;
		result = Y2RU_SetSendingV(planes[2] + eye * uv_width, (uint32_t)uv_width * (height / 2),
			(int16_t)uv_width, (int16_t)(strides[2] - uv_width));
		if(result != DEF_SUCCESS) goto cleanup;
		result = Y2RU_SetReceiving(eye ? dst_right : dst_left, (uint32_t)eye_width * height * 4,
			(int16_t)(eye_width * (buffered ? 16 : 32)), buffered ? 0 : (int16_t)((tex_width - eye_width) * 32));
		if(result != DEF_SUCCESS) goto cleanup;
		result = svcClearEvent(event);
		if(result != DEF_SUCCESS) goto cleanup;
		started = true;
		result = Y2RU_StartConversion();
		if(result != DEF_SUCCESS) goto cleanup;
		result = converter_y2r_wait_for_frame(event);
		if(result != DEF_SUCCESS) goto cleanup;
		started = false;
	}

	cleanup:
	if(started)
		converter_y2r_cancel_frame();
	svcCloseHandle(event);
	return result;
}

void Util_converter_y2r_exit(void)
{
	if(util_y2r_init)
		y2rExit();

	util_y2r_init = false;
}
#endif //DEF_CONVERTER_HW_API_ENABLE

void Util_converter_ffmpeg_cache_clear(void)
{
	#if DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE
	sws_freeContext(cached_sws_context);
	cached_sws_context = NULL;
	cached_sws_in_width = 0;
	cached_sws_in_height = 0;
	cached_sws_out_width = 0;
	cached_sws_out_height = 0;
	cached_sws_in_fmt = RAW_PIXEL_INVALID;
	cached_sws_out_fmt = RAW_PIXEL_INVALID;
	#endif //DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE

	#if DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE
	LightLock_Lock(&cached_swr_lock);
	swr_free(&cached_swr_context);
	cached_swr_in_ch = 0;
	cached_swr_in_sample_rate = 0;
	cached_swr_out_ch = 0;
	cached_swr_out_sample_rate = 0;
	cached_swr_in_fmt = RAW_SAMPLE_INVALID;
	cached_swr_out_fmt = RAW_SAMPLE_INVALID;
	LightLock_Unlock(&cached_swr_lock);
	#endif //DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE
}

#endif //(DEF_CONVERTER_HW_API_ENABLE || DEF_CONVERTER_SW_ASM_API_ENABLE || DEF_CONVERTER_SW_API_ENABLE || DEF_CONVERTER_SW_FFMPEG_AUDIO_API_ENABLE || DEF_CONVERTER_SW_FFMPEG_COLOR_API_ENABLE)
