#include "system/util/decoder_mvd.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "3ds.h"

#include "system/util/decoder_demux.h"
#include "system/util/decoder_clock.h"
#include "system/util/decoder_video_soft.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/util.h"

#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"

extern void memcpy_asm(uint8_t*, uint8_t*, uint32_t);


//MVD_OUTPUT_ABGR32 (0x00041002): supported by N3DS firmware (MVD inits OK, audio works), but A byte = 0 (H264 has no alpha).
//Fix: after MVD decode, set A=0xFF per pixel. No BGR565 intermediate step needed.
#define MVD_OUTPUT_ABGR32 ((MVDSTD_OutputFormat)0x00041002)

// A failed render may still be writing. Retain its buffer until mvdstdExit().
static AVFrame* mvd_unfinished_output = NULL;
static bool util_mvd_video_decoder_init = false;
static bool util_mvd_video_decoder_changeable_buffer_size = false;
static bool util_mvd_video_decoder_first = false;
static bool util_mvd_video_decoder_should_skip_process_nal_unit = false;
static uint8_t util_mvd_video_decoder_current_cached_pts_index = 0;
static uint8_t util_mvd_video_decoder_next_cached_pts_index = 0;
static uint8_t mvd_pending_pts = 0;
static uint8_t* util_mvd_video_decoder_packet = NULL;
// Single producer and consumer. Publish slot contents and reclamation via the count.
static uint16_t util_mvd_video_decoder_available_raw_image[DEF_DECODER_MAX_SESSIONS] = { 0, };
static uint16_t util_mvd_video_decoder_raw_image_ready_index[DEF_DECODER_MAX_SESSIONS] = { 0, };
static uint16_t util_mvd_video_decoder_raw_image_current_index[DEF_DECODER_MAX_SESSIONS] = { 0, };
static uint16_t util_mvd_video_decoder_max_raw_image[DEF_DECODER_MAX_SESSIONS] = { 0, };
static uint32_t util_mvd_video_decoder_packet_size = 0;
static int64_t util_mvd_video_decoder_cached_pts[32] = { 0, };
/* Frame timestamps. MVD returns frames in display order but without a timestamp, so
 * each output frame takes the DTS of the next packet in decoding order (DTS increases
 * steadily, like display times do). With B-frames the DTS is earlier than the display
 * time by a constant reorder delay, which is added back here (0 without B-frames). */
static bool util_mvd_video_decoder_ts_started = false;
static int64_t util_mvd_video_decoder_first_pts = AV_NOPTS_VALUE;
static int64_t util_mvd_video_decoder_reorder_delay = 0;
static uint32_t util_mvd_video_decoder_no_dts_packets = 0;
static AVFrame* util_mvd_video_decoder_raw_image[DEF_DECODER_MAX_SESSIONS][DEF_DECODER_MAX_RAW_IMAGE] = { 0, };

static MVDSTD_Config util_decoder_mvd_config = { .input_type = MVD_INPUT_H264, .output_type = MVD_OUTPUT_ABGR32, 0, };

/* DecoderMvd_decode() builds the MVD bitstream from avcC extradata: it copies
 * exactly one SPS and one PPS using 8-bit lengths, and splits packets on
 * 4-byte NAL lengths. Anything else (no extradata, Annex-B from MPEG-TS/.h264,
 * several parameter sets) previously crashed on a NULL dereference or read
 * past the extradata. Reject it here so the caller falls back to software. */
static bool decoder_mvd_has_supported_avcc(const AVCodecContext* context)
{
	const uint8_t* extradata = NULL;
	uint32_t extradata_size = 0;
	uint32_t sps_size = 0;
	uint32_t pps_header = 0;

	if(!context || !context->extradata || context->extradata_size < 8)
		return false;

	extradata = context->extradata;
	extradata_size = (uint32_t)context->extradata_size;
	if(extradata[0] != 1 || (extradata[4] & 0x03) != 3 || (extradata[5] & 0x1F) != 1 || extradata[6] != 0)
		return false;

	sps_size = extradata[7];
	pps_header = 8 + sps_size;
	if(sps_size == 0 || pps_header + 3 > extradata_size
	|| extradata[pps_header] != 1 || extradata[pps_header + 1] != 0 || extradata[pps_header + 2] == 0)
		return false;

	return (pps_header + 3 + extradata[pps_header + 2]) <= extradata_size;
}

/* Display timestamp (stream time base) for the next frame in output order, from the
 * packet just sent to MVD. Call exactly once per packet, in decoding order. */
static int64_t decoder_mvd_next_display_ts(const AVPacket* packet, const AVStream* stream)
{
	double frame_duration = 0;

	if(stream->avg_frame_rate.num > 0 && stream->avg_frame_rate.den > 0 && stream->time_base.num > 0)
		frame_duration = 1.0 / (av_q2d(stream->avg_frame_rate) * av_q2d(stream->time_base));
	else
		frame_duration = packet->duration;

	if(!util_mvd_video_decoder_ts_started)
	{
		//The first packet after opening or seeking is a keyframe: the first frame to be displayed.
		util_mvd_video_decoder_ts_started = true;
		util_mvd_video_decoder_first_pts = packet->pts;
		util_mvd_video_decoder_no_dts_packets = 0;
		if(packet->pts != AV_NOPTS_VALUE && packet->dts != AV_NOPTS_VALUE)
			util_mvd_video_decoder_reorder_delay = av_sat_sub64(packet->pts, packet->dts);
		else//MKV: the demuxer can't give a DTS for the first packets, only the number of reordered frames.
			util_mvd_video_decoder_reorder_delay = llround(stream->codecpar->video_delay * frame_duration);

		if(util_mvd_video_decoder_reorder_delay < 0 || packet->pts == AV_NOPTS_VALUE)
			util_mvd_video_decoder_reorder_delay = 0;
	}

	if(packet->dts != AV_NOPTS_VALUE)
		return av_sat_add64(packet->dts, util_mvd_video_decoder_reorder_delay);

	//No DTS yet: count frames from the keyframe.
	if(util_mvd_video_decoder_first_pts != AV_NOPTS_VALUE)
		return av_sat_add64(util_mvd_video_decoder_first_pts,
			llround(util_mvd_video_decoder_no_dts_packets++ * frame_duration));
	if(packet->pts != AV_NOPTS_VALUE)
		return packet->pts;

	return AV_NOPTS_VALUE;
}

uint32_t DecoderMvd_init(uint8_t session)
{
	bool service_registered = false;
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t size = 0;
	uint32_t result = DEF_ERR_OTHER;
	MVDSTD_CalculateWorkBufSizeConfig config = { 0, };

	if(session >= DEF_DECODER_MAX_SESSIONS)
		goto invalid_arg;

	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0))
		goto not_inited;

	if(util_mvd_video_decoder_init)
		goto already_inited;

	/* Fake model does not imply MVD availability. Even buffer-size calculation
	 * requests mvd:STD and can wait forever when the service is absent. */
	result = srvIsServiceRegistered(&service_registered, "mvd:STD");
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(srvIsServiceRegistered, false, result);
		return result;
	}
	if(!service_registered)
	{
		DEF_LOG_STRING("MVD service unavailable; falling back to software decoding.");
		return DEF_ERR_DISABLED;
	}

	if(!decoder_mvd_has_supported_avcc(DecoderVideoSoft_codec_context(session, 0)))
	{
		DEF_LOG_STRING("Unsupported H.264 extradata for MVD; falling back to software decoding.");
		return DEF_ERR_DISABLED;
	}

	width = DecoderVideoSoft_codec_context(session, 0)->width;
	height = DecoderVideoSoft_codec_context(session, 0)->height;

	for(uint8_t i = 0; i < 32; i++)
		util_mvd_video_decoder_cached_pts[i] = 0;

	util_mvd_video_decoder_current_cached_pts_index = 0;
	util_mvd_video_decoder_next_cached_pts_index = 0;
	mvd_pending_pts = 0;
	util_mvd_video_decoder_ts_started = false;

	util_mvd_video_decoder_raw_image_current_index[session] = 0;
	util_mvd_video_decoder_raw_image_ready_index[session] = 0;
	__atomic_store_n(&util_mvd_video_decoder_available_raw_image[session], 0, __ATOMIC_RELEASE);
	util_mvd_video_decoder_should_skip_process_nal_unit = false;

	util_mvd_video_decoder_packet_size = (1000 * 256);
	util_mvd_video_decoder_packet = (uint8_t*)linearAlloc(util_mvd_video_decoder_packet_size);
	if(!util_mvd_video_decoder_packet)
		goto out_of_linear_memory;

	config.level.enable = true;
	config.level.flag = (MVD_CALC_WITH_LEVEL_FLAG_ENABLE_CALC | MVD_CALC_WITH_LEVEL_FLAG_ENABLE_EXTRA_OP | MVD_CALC_WITH_LEVEL_FLAG_UNK);
	config.level.level = 0xFF;
	config.width = width;
	config.height = height;

	switch(DecoderVideoSoft_codec_context(session, 0)->level)
	{
		case 10: config.level.level = MVD_H264_LEVEL_1_0; break; //Level 1.0.
		case 9: config.level.level = MVD_H264_LEVEL_1_0B; break; //Level 1.0b.
		case 11: config.level.level = MVD_H264_LEVEL_1_1; break; //Level 1.1.
		case 12: config.level.level = MVD_H264_LEVEL_1_2; break; //Level 1.2.
		case 13: config.level.level = MVD_H264_LEVEL_1_3; break; //Level 1.3.
		case 20: config.level.level = MVD_H264_LEVEL_2_0; break; //Level 2.0.
		case 21: config.level.level = MVD_H264_LEVEL_2_1; break; //Level 2.1.
		case 22: config.level.level = MVD_H264_LEVEL_2_2; break; //Level 2.2.
		case 30: config.level.level = MVD_H264_LEVEL_3_0; break; //Level 3.0.
		case 31: config.level.level = MVD_H264_LEVEL_3_1; break; //Level 3.1.
		case 32: config.level.level = MVD_H264_LEVEL_3_2; break; //Level 3.2.
		case 40: config.level.level = MVD_H264_LEVEL_4_0; break; //Level 4.0.
		case 41: config.level.level = MVD_H264_LEVEL_4_1; break; //Level 4.1.
		case 42: config.level.level = MVD_H264_LEVEL_4_2; break; //Level 4.2.
		case 50: config.level.level = MVD_H264_LEVEL_5_0; break; //Level 5.0.
		case 51: config.level.level = MVD_H264_LEVEL_5_1; break; //Level 5.1.
		case 52: config.level.level = MVD_H264_LEVEL_5_2; break; //Level 5.2.

		case 60: DEF_LOG_STRING("Level 6.0 is NOT supported!!!!!"); break;
		case 61: DEF_LOG_STRING("Level 6.1 is NOT supported!!!!!"); break;
		case 62: DEF_LOG_STRING("Level 6.2 is NOT supported!!!!!"); break;

		default:
		{
			DEF_LOG_STRING("Unknown level!!!!!");
			DEF_LOG_INT(DecoderVideoSoft_codec_context(session, 0)->level);
			break;
		}
	}

	if(config.level.level == 0xFF)
		goto unsupported_levels;

	DEF_LOG_FORMAT("%" PRIu8 "(%" PRIi32 ") %" PRIu32 "x%" PRIu32, config.level.level, DecoderVideoSoft_codec_context(session, 0)->level, config.width, config.height);
	result = mvdstdCalculateBufferSize(&config, &size);

	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(mvdstdCalculateBufferSize, false, result);
		goto nintendo_api_failed;
	}

	DEF_LOG_FORMAT("%fMB (%" PRIu32 "B)", (size / 1000.0 / 1000.0), size);
	result = mvdstdInit(MVDMODE_VIDEOPROCESSING, MVD_INPUT_H264, MVD_OUTPUT_ABGR32, size, NULL);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(mvdstdInit, false, result);
		goto nintendo_api_failed_1;
	}


	util_mvd_video_decoder_max_raw_image[session] = DEF_DECODER_MAX_RAW_IMAGE;
	util_mvd_video_decoder_first = true;
	util_mvd_video_decoder_changeable_buffer_size = true;
	util_mvd_video_decoder_init = true;
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	already_inited:
	return DEF_ERR_ALREADY_INITIALIZED;

	out_of_linear_memory:
	return DEF_ERR_OUT_OF_LINEAR_MEMORY;

	unsupported_levels:
	free(util_mvd_video_decoder_packet);
	util_mvd_video_decoder_packet = NULL;
	return DEF_ERR_OTHER;

	nintendo_api_failed:
	free(util_mvd_video_decoder_packet);
	util_mvd_video_decoder_packet = NULL;
	return result;

	nintendo_api_failed_1:
	free(util_mvd_video_decoder_packet);
	util_mvd_video_decoder_packet = NULL;
	mvdstdExit();
	return result;
}

void DecoderMvd_set_raw_image_buffer_size(uint32_t max_num_of_buffer, uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS || max_num_of_buffer < 3 || max_num_of_buffer > DEF_DECODER_MAX_RAW_IMAGE)
		return;

	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0) || !util_mvd_video_decoder_init
	|| !util_mvd_video_decoder_changeable_buffer_size)
		return;

	util_mvd_video_decoder_max_raw_image[session] = max_num_of_buffer;
}

uint32_t DecoderMvd_get_raw_image_buffer_size(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return 0;

	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0) || !util_mvd_video_decoder_init)
		return 0;

	return util_mvd_video_decoder_max_raw_image[session];
}

// ProcessVideoFrame sometimes writes an output directly. Preserve that path
// without overwriting the picture with a second render. Probe the middle as
// well as the edges; samples detect missing writes, never override BUSY.
static unsigned mvd_output_samples(uint8_t* data, uint32_t width, uint32_t height, bool initialize)
{
	volatile uint32_t* pixels = (volatile uint32_t*)data;
	const uint32_t points[] = { 0, width - 1, (height / 2) * width + width / 2,
		width * (height - 1), width * height - 1 };
	unsigned written = 0;
	for(unsigned i = 0; i < sizeof(points) / sizeof(points[0]); i++)
	{
		if(initialize)
			pixels[points[i]] = 0x11111111u;
		else if(pixels[points[i]] != 0x11111111u)
			written++;
	}
	return written;
}

// An incomplete input has an unprocessed suffix. Do not report it as a
// consumed picture or retry the entire packet (the prefix was already read).
static bool mvd_input_accepted(uint32_t status)
{
	return MVD_CHECKNALUPROC_SUCCESS(status) && status != MVD_STATUS_INCOMPLETEPROCESSING;
}

static bool mvd_render_completed(void)
{
	uint64_t start = osGetTime();
	unsigned polls = 0;
	for(;;)
	{
		uint32_t status = mvdstdRenderVideoFrame(NULL, false);
		if(status != MVD_STATUS_BUSY)
			return status == MVD_STATUS_OK;
		if(osGetTime() - start >= 1000)
			return false;
		if(++polls >= 4)
			svcSleepThread(100000); // 0.1 ms backoff, only after repeated BUSY.
	}
}

uint32_t DecoderMvd_decode(uint8_t session)
{
	AVFrame* frame = NULL;
	bool got_a_frame = false;
	bool has_slice = false;
	bool destination_set = false;
	uint32_t required_input = 0;
	bool got_a_frame_after_processing_nal_unit = false;
	uint32_t offset = 0;
	uint32_t source_offset = 0;
	uint32_t size = 0;
	uint16_t buffer_num = 0;
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t result = DEF_ERR_OTHER;

	if(session >= DEF_DECODER_MAX_SESSIONS)
		goto invalid_arg;

	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0) || !util_mvd_video_decoder_init)
		goto not_inited;

	if(mvd_unfinished_output)
		return DEF_ERR_MVD_OUTPUT_FAILED;

	if(!DecoderVideoSoft_is_packet_ready(session, 0))
	{
		//Nothing to decode (not TRY_AGAIN, which callers treat as "raw queue full, retry").
		goto no_packet;
	}

	util_mvd_video_decoder_changeable_buffer_size = false;
	/* Slots wrap at max_raw_image; compare with it, not the compile-time cap. */
	if(__atomic_load_n(&util_mvd_video_decoder_available_raw_image[session], __ATOMIC_ACQUIRE) >= util_mvd_video_decoder_max_raw_image[session])
	{
		//DEF_LOG_STRING("Queues are full!!!!!");
		goto try_again;
	}

	buffer_num = util_mvd_video_decoder_raw_image_current_index[session];
	width = DecoderVideoSoft_codec_context(session, 0)->width;
	height = DecoderVideoSoft_codec_context(session, 0)->height;
	if(width % 16 != 0)
		width += 16 - width % 16;
	if(height % 16 != 0)
		height += 16 - height % 16;

	if(!width || !height || (uint64_t)width * height > UINT32_MAX / 4
	|| DecoderVideoSoft_packet(session, 0)->size < 5)
		goto ffmpeg_api_failed;

	util_mvd_video_decoder_raw_image[session][buffer_num] = av_frame_alloc();
	if(!util_mvd_video_decoder_raw_image[session][buffer_num])
	{
		DEF_LOG_RESULT(av_frame_alloc, false, DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS);
		goto ffmpeg_api_failed;
	}

	frame = util_mvd_video_decoder_raw_image[session][buffer_num];
	frame->width = (int)width;
	frame->height = (int)height;
	frame->data[0] = (uint8_t*)linearAlloc(width * height * 4);
	if(!util_mvd_video_decoder_raw_image[session][buffer_num]->data[0])
		goto out_of_linear_memory;

	// The first call also stages SPS/PPS. Each validated avcC length fits
	// one byte. A failed resize can leave no buffer for a much smaller retry.
	required_input = (uint32_t)DecoderVideoSoft_packet(session, 0)->size;
	if(util_mvd_video_decoder_first && required_input < 3u + UINT8_MAX)
		required_input = 3u + UINT8_MAX;
	if(required_input > util_mvd_video_decoder_packet_size)
	{
		free(util_mvd_video_decoder_packet);
		util_mvd_video_decoder_packet = (uint8_t*)linearAlloc(required_input);
		util_mvd_video_decoder_packet_size = util_mvd_video_decoder_packet ? required_input : 0;
		if(!util_mvd_video_decoder_packet)
			goto out_of_linear_memory;
	}

	if(util_mvd_video_decoder_first)
	{
		const uint8_t* extra = DecoderVideoSoft_codec_context(session, 0)->extradata;
		const uint32_t lengths[2] = { extra[7], extra[10 + extra[7]] };
		const uint8_t* sets[2] = { extra + 8, extra + 11 + extra[7] };

		mvdstdGenerateDefaultConfig(&util_decoder_mvd_config, width, height, width, height, NULL, NULL, NULL);
		util_decoder_mvd_config.output_type = MVD_OUTPUT_ABGR32;
		for(unsigned i = 0; i < 2; i++)
		{
			memcpy(util_mvd_video_decoder_packet, "\x00\x00\x01", 3);
			memcpy(util_mvd_video_decoder_packet + 3, sets[i], lengths[i]);
			result = mvdstdProcessVideoFrame(util_mvd_video_decoder_packet, 3 + lengths[i], 0, NULL);
			if(result == MVD_STATUS_BUSY)
				goto output_failed;
			if(!mvd_input_accepted(result))
				goto input_failed;
		}
	}
	util_decoder_mvd_config.physaddr_outdata0 = osConvertVirtToPhys(util_mvd_video_decoder_raw_image[session][buffer_num]->data[0]);

	offset = 0;
	source_offset = 0;

	while((source_offset + 4) < (uint32_t)DecoderVideoSoft_packet(session, 0)->size)
	{
		//Get nal size.
		memcpy(&size, DecoderVideoSoft_packet(session, 0)->data + source_offset, sizeof(size));
		size = __builtin_bswap32(size);
		source_offset += 4;
		if(size > (uint32_t)DecoderVideoSoft_packet(session, 0)->size - source_offset || size == 0)
		{
			if(size == 0)
				DEF_LOG_FORMAT("unexpected nal size : %" PRIu32, size);
			else
			{
				DEF_LOG_FORMAT("unexpected nal size : %" PRIu32 " (%" PRIu32 " > %" PRIu32 ")", size,
				(source_offset + size), (uint32_t)DecoderVideoSoft_packet(session, 0)->size);
			}

			goto ffmpeg_api_failed;
		}

		// A packet with only headers/SEI does not occupy a display timestamp.
		uint8_t nal = DecoderVideoSoft_packet(session, 0)->data[source_offset] & 0x1f;
		if((nal >= 1 && nal <= 5) || nal == 19 || nal == 20 || nal == 21)
			has_slice = true;

		//Set nal prefix 0x0 0x0 0x1.
		memset(util_mvd_video_decoder_packet + offset, 0x0, 0x2);
		offset += 2;
		memset(util_mvd_video_decoder_packet + offset, 0x1, 0x1);
		offset += 1;

		//Copy raw nal data.
		memcpy(util_mvd_video_decoder_packet + offset, (DecoderVideoSoft_packet(session, 0)->data + source_offset), size);
		offset += size;
		source_offset += size;
	}

	if(source_offset != (uint32_t)DecoderVideoSoft_packet(session, 0)->size)
		goto ffmpeg_api_failed;

	mvd_output_samples(frame->data[0], width, height, true);
	destination_set = true;
	result = MVDSTD_SetConfig(&util_decoder_mvd_config);
	if(result != MVD_STATUS_OK && result != DEF_SUCCESS)
		goto output_failed;

	if(!util_mvd_video_decoder_should_skip_process_nal_unit)
	{
		// Preserve the existing two submissions for first-frame priming,
		// but consume at most one timestamp for the input packet.
		unsigned submissions = util_mvd_video_decoder_first && has_slice ? 2 : 1;
		for(unsigned i = 0; i < submissions; i++)
		{
			result = mvdstdProcessVideoFrame(util_mvd_video_decoder_packet, offset, 0, NULL);
			if(result == MVD_STATUS_BUSY)
				goto output_failed;
			if(!mvd_input_accepted(result))
				goto input_failed;
		}

		if(has_slice)
		{
			util_mvd_video_decoder_first = false;
			// A sustained input/output imbalance must not wrap into stale PTS.
			if(mvd_pending_pts == 32)
			{
				util_mvd_video_decoder_current_cached_pts_index = (util_mvd_video_decoder_current_cached_pts_index + 1) % 32;
				mvd_pending_pts--;
			}
			util_mvd_video_decoder_cached_pts[util_mvd_video_decoder_next_cached_pts_index] =
				decoder_mvd_next_display_ts(DecoderVideoSoft_packet(session, 0),
					DecoderDemux_format_context(session)->streams[DecoderDemux_video_stream_num(session, 0)]);
			util_mvd_video_decoder_next_cached_pts_index = (util_mvd_video_decoder_next_cached_pts_index + 1) % 32;
			mvd_pending_pts++;
		}

		unsigned written = mvd_output_samples(frame->data[0], width, height, false);
		if(!written && (result == MVD_STATUS_OK || !has_slice))
			goto need_more_packet;
		if(written == 5)
		{
			got_a_frame = true;
			util_mvd_video_decoder_should_skip_process_nal_unit = true;
			got_a_frame_after_processing_nal_unit = true;
		}
	}

	if(!got_a_frame)
	{
		if(!mvd_render_completed())
			goto output_failed;
		unsigned written = mvd_output_samples(frame->data[0], width, height, false);
		if(written != 0 && written != 5)
			goto output_failed;
		got_a_frame = (written == 5);
	}

	if(!got_a_frame && util_mvd_video_decoder_should_skip_process_nal_unit)
	{
		// DEF_LOG_STRING("util_mvd_video_decoder_should_skip_process_nal_unit is set, and got no frames");
		util_mvd_video_decoder_should_skip_process_nal_unit = false;
		goto try_again_no_output;
	}
	else if(!got_a_frame)
	{
		// DEF_LOG_STRING("Got no frames");
		goto need_more_packet;
	}

	// An extra render can return a picture without a matching packet.
	// The converter already extrapolates missing timestamps from the frame rate.
	frame->pts = AV_NOPTS_VALUE;
	frame->duration = DecoderVideoSoft_packet(session, 0)->duration;
	if(mvd_pending_pts)
	{
		frame->pts = util_mvd_video_decoder_cached_pts[util_mvd_video_decoder_current_cached_pts_index];
		util_mvd_video_decoder_current_cached_pts_index = (util_mvd_video_decoder_current_cached_pts_index + 1) % 32;
		mvd_pending_pts--;
	}

	if(buffer_num + 1 < util_mvd_video_decoder_max_raw_image[session])
		util_mvd_video_decoder_raw_image_current_index[session]++;
	else
		util_mvd_video_decoder_raw_image_current_index[session] = 0;

	__atomic_add_fetch(&util_mvd_video_decoder_available_raw_image[session], 1, __ATOMIC_RELEASE);

	if(util_mvd_video_decoder_should_skip_process_nal_unit && !got_a_frame_after_processing_nal_unit)
	{
		// DEF_LOG_STRING("util_mvd_video_decoder_should_skip_process_nal_unit is set, and got a frame");
		goto try_again_with_output;
	}

	DecoderVideoSoft_release_ready_packet(session, 0);
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	no_packet:
	return DEF_ERR_NEED_MORE_INPUT;

	try_again:
	return DEF_ERR_TRY_AGAIN;

	output_failed:
	// Never publish or recycle an unconfirmed hardware destination on a seek/abort.
	mvd_unfinished_output = util_mvd_video_decoder_raw_image[session][buffer_num];
	util_mvd_video_decoder_raw_image[session][buffer_num] = NULL;
	DecoderVideoSoft_release_ready_packet(session, 0);
	return DEF_ERR_MVD_OUTPUT_FAILED;

	try_again_no_output:
	free(util_mvd_video_decoder_raw_image[session][buffer_num]->data[0]);
	util_mvd_video_decoder_raw_image[session][buffer_num]->data[0] = NULL;
	av_frame_free(&util_mvd_video_decoder_raw_image[session][buffer_num]);
	return DEF_ERR_DECODER_TRY_AGAIN_NO_OUTPUT;

	try_again_with_output:
	return DEF_ERR_DECODER_TRY_AGAIN;

	need_more_packet:
	DecoderVideoSoft_release_ready_packet(session, 0);
	free(util_mvd_video_decoder_raw_image[session][buffer_num]->data[0]);
	util_mvd_video_decoder_raw_image[session][buffer_num]->data[0] = NULL;
	av_frame_free(&util_mvd_video_decoder_raw_image[session][buffer_num]);
	return DEF_ERR_NEED_MORE_INPUT;

	out_of_linear_memory:
	DecoderVideoSoft_release_ready_packet(session, 0);
	free(util_mvd_video_decoder_raw_image[session][buffer_num]->data[0]);
	util_mvd_video_decoder_raw_image[session][buffer_num]->data[0] = NULL;
	av_frame_free(&util_mvd_video_decoder_raw_image[session][buffer_num]);
	return DEF_ERR_OUT_OF_LINEAR_MEMORY;

	input_failed:
	DEF_LOG_RESULT(mvdstdProcessVideoFrame, false, result);
	// A failed call that started writing cannot safely return its buffer.
	if(destination_set && mvd_output_samples(frame->data[0], width, height, false))
		goto output_failed;
	if(result == DEF_SUCCESS)
		result = DEF_ERR_OTHER;
	goto release_packet;

	ffmpeg_api_failed:
	result = DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS;
	release_packet:
	DecoderVideoSoft_release_ready_packet(session, 0);
	if(util_mvd_video_decoder_raw_image[session][buffer_num])
	{
		free(util_mvd_video_decoder_raw_image[session][buffer_num]->data[0]);
		util_mvd_video_decoder_raw_image[session][buffer_num]->data[0] = NULL;
		av_frame_free(&util_mvd_video_decoder_raw_image[session][buffer_num]);
	}
	return result;
}


void DecoderMvd_clear_raw_image(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return;

	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0) || !util_mvd_video_decoder_init)
		return;

	for(uint16_t i = 0; i < util_mvd_video_decoder_max_raw_image[session]; i++)
	{
		if(util_mvd_video_decoder_raw_image[session][i])
		{
			free(util_mvd_video_decoder_raw_image[session][i]->data[0]);
			for(uint8_t k = 0; k < AV_NUM_DATA_POINTERS; k++)
				util_mvd_video_decoder_raw_image[session][i]->data[k] = NULL;
		}
		av_frame_free(&util_mvd_video_decoder_raw_image[session][i]);
	}

	__atomic_store_n(&util_mvd_video_decoder_available_raw_image[session], 0, __ATOMIC_RELEASE);
	util_mvd_video_decoder_raw_image_ready_index[session] = 0;
	util_mvd_video_decoder_raw_image_current_index[session] = 0;
}

uint16_t DecoderMvd_get_available_raw_image_num(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return 0;

	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0) || !util_mvd_video_decoder_init)
		return 0;
	else
		return __atomic_load_n(&util_mvd_video_decoder_available_raw_image[session], __ATOMIC_ACQUIRE);
}

uint32_t DecoderMvd_get_image(uint8_t** raw_data, double* current_pos, uint32_t width, uint32_t height, uint8_t session)
{
	uint16_t buffer_num = 0;

	AVFrame** slot = NULL;
	AVFrame* frame = NULL;

	if(!raw_data || *raw_data || !current_pos || width == 0 || height == 0 || session >= DEF_DECODER_MAX_SESSIONS)
		goto invalid_arg;

	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0) || !util_mvd_video_decoder_init)
		goto not_inited;

	if(__atomic_load_n(&util_mvd_video_decoder_available_raw_image[session], __ATOMIC_ACQUIRE) == 0)
	{
		//DEF_LOG_STRING("No packets are available!!!!!");
		goto try_again;
	}

	buffer_num = util_mvd_video_decoder_raw_image_ready_index[session];
	slot = &util_mvd_video_decoder_raw_image[session][buffer_num];
	frame = *slot;
	if(!frame || !frame->data[0] || (uint32_t)frame->width != width || (uint32_t)frame->height != height)
		return DEF_ERR_MVD_OUTPUT_FAILED;

	// Each output is its own linearAlloc, not owned by an AVBufferRef.
	// Detach before publishing free capacity. The consumer frees it after Morton.
#if TOPOS_MVD_COPY
	*raw_data = (uint8_t*)linearAlloc(width * height * 4);
	if(!*raw_data)
		return DEF_ERR_OUT_OF_MEMORY;
	memcpy_asm(*raw_data, frame->data[0], width * height * 4);
	free(frame->data[0]);
#else
	*raw_data = frame->data[0];
#endif
	frame->data[0] = NULL;
	*current_pos = DecoderClock_ms(DecoderDemux_format_context(session),
		DecoderDemux_format_context(session)->streams[DecoderDemux_video_stream_num(session, 0)], frame->pts);
	av_frame_free(slot);

	if(util_mvd_video_decoder_raw_image_ready_index[session] + 1 < util_mvd_video_decoder_max_raw_image[session])
		util_mvd_video_decoder_raw_image_ready_index[session]++;
	else
		util_mvd_video_decoder_raw_image_ready_index[session] = 0;

	__atomic_sub_fetch(&util_mvd_video_decoder_available_raw_image[session], 1, __ATOMIC_RELEASE);
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	try_again:
	return DEF_ERR_TRY_AGAIN;

}

uint32_t DecoderMvd_peek_image_pos(double* current_pos, uint8_t session)
{
	const AVFrame* frame = NULL;

	if(!current_pos || session >= DEF_DECODER_MAX_SESSIONS)
		return DEF_ERR_INVALID_ARG;
	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0) || !util_mvd_video_decoder_init)
		return DEF_ERR_NOT_INITIALIZED;
	if(__atomic_load_n(&util_mvd_video_decoder_available_raw_image[session], __ATOMIC_ACQUIRE) == 0)
		return DEF_ERR_TRY_AGAIN;

	frame = util_mvd_video_decoder_raw_image[session][util_mvd_video_decoder_raw_image_ready_index[session]];
	if(!frame || frame->pts == AV_NOPTS_VALUE)
		return DEF_ERR_OTHER;

	*current_pos = DecoderClock_ms(DecoderDemux_format_context(session),
		DecoderDemux_format_context(session)->streams[DecoderDemux_video_stream_num(session, 0)], frame->pts);
	return isfinite(*current_pos) ? DEF_SUCCESS : DEF_ERR_OTHER;
}

void DecoderMvd_skip_image(double* current_pos, uint8_t session)
{
	uint16_t buffer_num = 0;

	if(!current_pos || session >= DEF_DECODER_MAX_SESSIONS)
		return;

	if(!DecoderDemux_is_opened(session) || !DecoderVideoSoft_is_track_initialized(session, 0) || !util_mvd_video_decoder_init)
		return;

	if(__atomic_load_n(&util_mvd_video_decoder_available_raw_image[session], __ATOMIC_ACQUIRE) == 0)
		return;

	*current_pos = 0;
	buffer_num = util_mvd_video_decoder_raw_image_ready_index[session];
	*current_pos = DecoderClock_ms(DecoderDemux_format_context(session),
		DecoderDemux_format_context(session)->streams[DecoderDemux_video_stream_num(session, 0)],
		util_mvd_video_decoder_raw_image[session][buffer_num]->pts);

	if(util_mvd_video_decoder_raw_image[session][buffer_num])
	{
		free(util_mvd_video_decoder_raw_image[session][buffer_num]->data[0]);
		for(uint8_t i = 0; i < AV_NUM_DATA_POINTERS; i++)
			util_mvd_video_decoder_raw_image[session][buffer_num]->data[i] = NULL;
	}
	av_frame_free(&util_mvd_video_decoder_raw_image[session][buffer_num]);

	if(util_mvd_video_decoder_raw_image_ready_index[session] + 1 < util_mvd_video_decoder_max_raw_image[session])
		util_mvd_video_decoder_raw_image_ready_index[session]++;
	else
		util_mvd_video_decoder_raw_image_ready_index[session] = 0;

	__atomic_sub_fetch(&util_mvd_video_decoder_available_raw_image[session], 1, __ATOMIC_RELEASE);
}

void DecoderMvd_exit(uint8_t session)
{
	if(!util_mvd_video_decoder_init)
		return;

	util_mvd_video_decoder_init = false;
	// libctru owns the work buffer and waits for stop acknowledgement.
	// A render timeout alone does not authorize freeing hardware memory.
	mvdstdExit();
	mvd_pending_pts = 0;
	if(mvd_unfinished_output)
	{
		free(mvd_unfinished_output->data[0]);
		mvd_unfinished_output->data[0] = NULL;
		av_frame_free(&mvd_unfinished_output);
	}
	free(util_mvd_video_decoder_packet);
	util_mvd_video_decoder_packet = NULL;
	util_mvd_video_decoder_packet_size = 0;
	__atomic_store_n(&util_mvd_video_decoder_available_raw_image[session], 0, __ATOMIC_RELEASE);
	util_mvd_video_decoder_raw_image_ready_index[session] = 0;
	util_mvd_video_decoder_raw_image_current_index[session] = 0;
	for(uint16_t i = 0; i < util_mvd_video_decoder_max_raw_image[session]; i++)
	{
		if(util_mvd_video_decoder_raw_image[session][i])
		{
			free(util_mvd_video_decoder_raw_image[session][i]->data[0]);
			for(uint8_t k = 0; k < AV_NUM_DATA_POINTERS; k++)
				util_mvd_video_decoder_raw_image[session][i]->data[k] = NULL;
		}
		av_frame_free(&util_mvd_video_decoder_raw_image[session][i]);
	}
}
