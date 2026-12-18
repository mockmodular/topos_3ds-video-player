#include "system/util/decoder_demux.h"
#include "system/util/decoder_clock.h"

#include <inttypes.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/media_types.h"

#include "libavcodec/avcodec.h"
#include "libavformat/avformat.h"
#include "libavutil/error.h"

#include "vid_subtitle.h"
#include "3ds.h"

/* Wall-clock cap for avformat_seek_file / av_read_frame (FFmpeg interrupt_callback). */
#ifndef DEF_DEMUX_SEEK_INTERRUPT_MS
#define DEF_DEMUX_SEEK_INTERRUPT_MS ((uint64_t)8000)
#endif
#ifndef DEF_DEMUX_READ_PACKET_INTERRUPT_MS
#define DEF_DEMUX_READ_PACKET_INTERRUPT_MS ((uint64_t)8000)
#endif

static bool dd_subtitles[DEF_DECODER_MAX_SESSIONS];
static bool dd_opened_file[DEF_DECODER_MAX_SESSIONS] = { 0, };
static volatile bool dd_io_abort[DEF_DECODER_MAX_SESSIONS] = { 0, };
static uint8_t dd_audio_stream_num[DEF_DECODER_MAX_SESSIONS][DEF_DECODER_MAX_AUDIO_TRACKS] = { 0, };
static uint8_t dd_video_stream_num[DEF_DECODER_MAX_SESSIONS][DEF_DECODER_MAX_VIDEO_TRACKS] = { 0, };

static uint16_t dd_available_cache_packet[DEF_DECODER_MAX_SESSIONS] = { 0, };
static uint16_t dd_cache_packet_ready_index[DEF_DECODER_MAX_SESSIONS] = { 0, };
static uint16_t dd_cache_packet_current_index[DEF_DECODER_MAX_SESSIONS] = { 0, };
static LightLock dd_cache_packet_mutex[DEF_DECODER_MAX_SESSIONS] = { 0, };
static AVPacket* dd_cache_packet[DEF_DECODER_MAX_SESSIONS][DEF_DECODER_MAX_CACHE_PACKETS] = { 0, };
static AVFormatContext* dd_format_context[DEF_DECODER_MAX_SESSIONS] = { 0, };

bool DecoderDemux_is_opened(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return false;
	return dd_opened_file[session];
}

void DecoderDemux_set_opened(uint8_t session, bool opened)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return;
	dd_opened_file[session] = opened;
}

uint32_t DecoderDemux_open(const char* path, uint8_t* num_of_audio_tracks, uint8_t* num_of_video_tracks, uint8_t session)
{
	int32_t ffmpeg_result = 0;
	uint8_t audio_index = 0;
	uint8_t video_index = 0;

	if(!path || !num_of_audio_tracks || !num_of_video_tracks || session >= DEF_DECODER_MAX_SESSIONS)
		goto invalid_arg;

	if(dd_opened_file[session])
		goto already_inited;

	*num_of_video_tracks = 0;
	*num_of_audio_tracks = 0;
	dd_cache_packet_ready_index[session] = 0;
	dd_cache_packet_current_index[session] = 0;
	dd_available_cache_packet[session] = 0;
	for(uint8_t i = 0; i < DEF_DECODER_MAX_AUDIO_TRACKS; i++)
		dd_audio_stream_num[session][i] = UINT8_MAX;

	for(uint8_t i = 0; i < DEF_DECODER_MAX_VIDEO_TRACKS; i++)
		dd_video_stream_num[session][i] = UINT8_MAX;

	dd_format_context[session] = avformat_alloc_context();
	if(!dd_format_context[session])
	{
		DEF_LOG_RESULT(avformat_alloc_context, false, DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS);
		goto ffmpeg_api_failed;
	}

	ffmpeg_result = avformat_open_input(&dd_format_context[session], path, NULL, NULL);
	if(ffmpeg_result != 0)
	{
		DEF_LOG_RESULT(avformat_open_input, false, ffmpeg_result);
		goto ffmpeg_api_failed;
	}

	ffmpeg_result = avformat_find_stream_info(dd_format_context[session], NULL);
	if(ffmpeg_result != 0)
	{
		DEF_LOG_RESULT(avformat_find_stream_info, false, ffmpeg_result);
		goto ffmpeg_api_failed;
	}

	LightLock_Init(&dd_cache_packet_mutex[session]);

	{
		/* Video: the player shows ONE video track, the first real video stream.
		 * Cover art (attached picture: MP3/FLAC/M4A album art, MP4/MKV covers) is
		 * never shown: to FFmpeg it is a one-image "video stream", so it is skipped
		 * here and its stream discarded. Audio with only cover art plays as audio. */
		uint32_t video_stream = UINT32_MAX;
		uint32_t num_of_streams = dd_format_context[session]->nb_streams;

		//Stream numbers are stored as uint8_t (UINT8_MAX = none).
		if(num_of_streams > UINT8_MAX)
			num_of_streams = UINT8_MAX;

		for(uint32_t i = 0; i < num_of_streams; i++)
		{
			AVStream* stream = dd_format_context[session]->streams[i];

			if(stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO && audio_index < DEF_DECODER_MAX_AUDIO_TRACKS)
			{
				dd_audio_stream_num[session][audio_index] = (uint8_t)i;
				audio_index++;
			}
			else if(stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO
			&& !(stream->disposition & AV_DISPOSITION_ATTACHED_PIC) && video_stream == UINT32_MAX)
				video_stream = i;
		}

		if(video_stream != UINT32_MAX)
		{
			dd_video_stream_num[session][0] = (uint8_t)video_stream;
			video_index = 1;
		}

		//Do not even read packets of the other video streams (cover art, extra video tracks).
		//(All streams, also any past the uint8_t limit above: those are never selected.)
		for(uint32_t i = 0; i < dd_format_context[session]->nb_streams; i++)
		{
			AVStream* stream = dd_format_context[session]->streams[i];

			if(stream->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && i != video_stream)
				stream->discard = AVDISCARD_ALL;
		}
	}

	if(audio_index == 0 && video_index == 0)
	{
		DEF_LOG_STRING("No audio and video were found.");
		goto other;
	}

	*num_of_audio_tracks = audio_index;
	*num_of_video_tracks = video_index;
	if(session == 0) dd_subtitles[session] = VidSub_filter(dd_format_context[session]);
	dd_opened_file[session] = true;
	dd_io_abort[session] = false;

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	already_inited:
	return DEF_ERR_ALREADY_INITIALIZED;

	ffmpeg_api_failed:
	avformat_free_context(dd_format_context[session]);
	dd_format_context[session] = NULL;
	return DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS;

	other:
	avformat_free_context(dd_format_context[session]);
	dd_format_context[session] = NULL;
	return DEF_ERR_OTHER;
}

AVFormatContext* DecoderDemux_format_context(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return NULL;
	return dd_format_context[session];
}

uint8_t DecoderDemux_audio_stream_num(uint8_t session, uint8_t audio_index)
{
	if(session >= DEF_DECODER_MAX_SESSIONS || audio_index >= DEF_DECODER_MAX_AUDIO_TRACKS)
		return UINT8_MAX;
	return dd_audio_stream_num[session][audio_index];
}

uint8_t DecoderDemux_video_stream_num(uint8_t session, uint8_t video_index)
{
	if(session >= DEF_DECODER_MAX_SESSIONS || video_index >= DEF_DECODER_MAX_VIDEO_TRACKS)
		return UINT8_MAX;
	return dd_video_stream_num[session][video_index];
}

void DecoderDemux_select_audio(uint8_t session, uint8_t track)
{
	if(!DecoderDemux_is_opened(session))
		return;

	AVFormatContext* fmt = dd_format_context[session];
	uint8_t selected = DecoderDemux_audio_stream_num(session, track);
	for(unsigned i = 0; i < fmt->nb_streams; i++)
	{
		AVStream* stream = fmt->streams[i];
		if(stream->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
			stream->discard = (selected != UINT8_MAX && i == selected) ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
	}
	// DecoderDemux_read_packet also drops discarded packets already queued by probing.
}

void DecoderDemux_clear_cache_packet(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return;

	if(!dd_opened_file[session])
		return;

	for(uint16_t i = 0; i < DEF_DECODER_MAX_CACHE_PACKETS; i++)
		av_packet_free(&dd_cache_packet[session][i]);

	dd_available_cache_packet[session] = 0;
	dd_cache_packet_current_index[session] = 0;
	dd_cache_packet_ready_index[session] = 0;
}

uint16_t DecoderDemux_get_available_packet_num(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return 0;

	if(!dd_opened_file[session])
		return 0;
	LightLock_Lock(&dd_cache_packet_mutex[session]);
	uint16_t count = dd_available_cache_packet[session];
	LightLock_Unlock(&dd_cache_packet_mutex[session]);
	return count;
}

typedef struct
{
	uint64_t deadline_ms;
	uint8_t session;
} DecoderDemuxIntrCtx;

static int DecoderDemux_io_interrupt(void *opaque)
{
	DecoderDemuxIntrCtx *ctx = (DecoderDemuxIntrCtx *)opaque;

	if(!ctx || ctx->session >= DEF_DECODER_MAX_SESSIONS)
		return 0;
	if(dd_io_abort[ctx->session])
		return 1;
	return (osGetTime() >= ctx->deadline_ms) ? 1 : 0;
}

void DecoderDemux_request_io_abort(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return;
	dd_io_abort[session] = true;
}

void DecoderDemux_clear_io_abort(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return;
	dd_io_abort[session] = false;
}

bool DecoderDemux_io_abort_requested(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return false;
	return dd_io_abort[session];
}

uint32_t DecoderDemux_read_packet(uint8_t session)
{
	int32_t ffmpeg_result = 0;
	AVFormatContext *fmt = NULL;
	AVIOInterruptCB saved_interrupt = { 0, };
	DecoderDemuxIntrCtx intr_ctx = { 0, };

	if(session >= DEF_DECODER_MAX_SESSIONS)
		goto invalid_arg;

	if(!dd_opened_file[session])
		goto not_inited;

	fmt = dd_format_context[session];
	if(!fmt)
		goto not_inited;

	LightLock_Lock(&dd_cache_packet_mutex[session]);
	if(dd_available_cache_packet[session] + 1 >= DEF_DECODER_MAX_CACHE_PACKETS)
	{
		goto try_again;
	}
	LightLock_Unlock(&dd_cache_packet_mutex[session]);

	dd_cache_packet[session][dd_cache_packet_ready_index[session]] = av_packet_alloc();
	if(!dd_cache_packet[session][dd_cache_packet_ready_index[session]])
	{
		DEF_LOG_RESULT(av_packet_alloc, false, DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS);
		goto ffmpeg_api_failed;
	}

	intr_ctx.deadline_ms = osGetTime() + DEF_DEMUX_READ_PACKET_INTERRUPT_MS;
	intr_ctx.session = session;
	saved_interrupt = fmt->interrupt_callback;
	fmt->interrupt_callback.callback = DecoderDemux_io_interrupt;
	fmt->interrupt_callback.opaque = &intr_ctx;

	if(session == 0 && dd_subtitles[session] != VidSub_reading())
		dd_subtitles[session] = VidSub_filter(fmt);

	while(true)
	{
		AVPacket* pkt = dd_cache_packet[session][dd_cache_packet_ready_index[session]];

		ffmpeg_result = av_read_frame(dd_format_context[session], pkt);

		/* Skip packets of streams the player does not use (cover art, extra video tracks;
		 * avformat_open_input() queues cover art before the stream is set to discard). */
		if(ffmpeg_result == 0 && pkt->stream_index >= 0 && (uint32_t)pkt->stream_index < fmt->nb_streams
		&& (fmt->streams[pkt->stream_index]->discard == AVDISCARD_ALL ||
			(dd_subtitles[session] && fmt->streams[pkt->stream_index]->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE)))
		{
			if(dd_subtitles[session] && fmt->streams[pkt->stream_index]->discard != AVDISCARD_ALL)
				VidSub_packet(fmt, pkt);
			av_packet_unref(pkt);
			continue;
		}
		break;
	}

	fmt->interrupt_callback = saved_interrupt;

	if(ffmpeg_result != 0)
	{
		if(ffmpeg_result == AVERROR_EXIT)
			DEF_LOG_STRING("av_read_frame interrupted (time limit or abort).");
		else
			DEF_LOG_RESULT(av_read_frame, false, ffmpeg_result);
		goto ffmpeg_api_failed;
	}

	if(dd_cache_packet_ready_index[session] + 1 < DEF_DECODER_MAX_CACHE_PACKETS)
		dd_cache_packet_ready_index[session]++;
	else
		dd_cache_packet_ready_index[session] = 0;

	LightLock_Lock(&dd_cache_packet_mutex[session]);
	dd_available_cache_packet[session]++;
	LightLock_Unlock(&dd_cache_packet_mutex[session]);

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	try_again:
	LightLock_Unlock(&dd_cache_packet_mutex[session]);
	return DEF_ERR_TRY_AGAIN;

	ffmpeg_api_failed:
	av_packet_free(&dd_cache_packet[session][dd_cache_packet_ready_index[session]]);
	if(ffmpeg_result == AVERROR_EOF && (!fmt->pb || fmt->pb->error >= 0 || fmt->pb->error == AVERROR_EOF))
		return DEF_ERR_END_OF_FILE;
	if(ffmpeg_result == AVERROR(EAGAIN))
		return DEF_ERR_TRY_AGAIN;
	return DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS;
}

uint32_t DecoderDemux_parse_packet(Media_packet_type* type, uint8_t* packet_index, bool* key_frame, uint8_t session,
	DecoderDemuxRouteAudioFn route_audio,
	DecoderDemuxRouteVideoFn route_video)
{
	uint32_t route_result = 0;

	if(session >= DEF_DECODER_MAX_SESSIONS || !type || !packet_index || !key_frame || !route_audio || !route_video)
		goto invalid_arg;

	if(!dd_opened_file[session])
		goto not_inited;

	*key_frame = false;
	*packet_index = UINT8_MAX;
	*type = MEDIA_PACKET_TYPE_UNKNOWN;

	LightLock_Lock(&dd_cache_packet_mutex[session]);
	if(dd_available_cache_packet[session] == 0)
	{
		goto try_again;
	}
	LightLock_Unlock(&dd_cache_packet_mutex[session]);

	for(uint8_t i = 0; i < DEF_DECODER_MAX_AUDIO_TRACKS; i++)
	{
		if(dd_audio_stream_num[session][i] == UINT8_MAX)
			continue;

		if(dd_cache_packet[session][dd_cache_packet_current_index[session]]->stream_index == dd_audio_stream_num[session][i])
		{
			route_result = route_audio(session, i, dd_cache_packet[session][dd_cache_packet_current_index[session]]);
			if(route_result != DEF_SUCCESS)
				goto route_failed;

			*packet_index = i;
			*type = MEDIA_PACKET_TYPE_AUDIO;
			break;
		}
	}

	if(*type == MEDIA_PACKET_TYPE_UNKNOWN)
	{
		for(uint8_t i = 0; i < DEF_DECODER_MAX_VIDEO_TRACKS; i++)
		{
			if(dd_video_stream_num[session][i] == UINT8_MAX)
				continue;

			if(dd_cache_packet[session][dd_cache_packet_current_index[session]]->stream_index == dd_video_stream_num[session][i])
			{
				route_result = route_video(session, i, dd_cache_packet[session][dd_cache_packet_current_index[session]]);
				if(route_result != DEF_SUCCESS)
					goto route_failed;

				*packet_index = i;
				*type = MEDIA_PACKET_TYPE_VIDEO;
				*key_frame = (dd_cache_packet[session][dd_cache_packet_current_index[session]]->flags & AV_PKT_FLAG_KEY) != 0;
				break;
			}
		}
	}

	av_packet_free(&dd_cache_packet[session][dd_cache_packet_current_index[session]]);
	if(dd_cache_packet_current_index[session] + 1 < DEF_DECODER_MAX_CACHE_PACKETS)
		dd_cache_packet_current_index[session]++;
	else
		dd_cache_packet_current_index[session] = 0;

	LightLock_Lock(&dd_cache_packet_mutex[session]);
	dd_available_cache_packet[session]--;
	LightLock_Unlock(&dd_cache_packet_mutex[session]);
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	try_again:
	LightLock_Unlock(&dd_cache_packet_mutex[session]);
	return DEF_ERR_TRY_AGAIN;

	route_failed:
	return route_result;
}

uint32_t DecoderDemux_find_keyframe(double* pos_ms, double limit_ms, bool is_last, bool accept_after, uint8_t session)
{
	int32_t ffmpeg_result = 0;
	int32_t stream_index = 0;
	bool is_found = false;
	bool is_done = false;
	AVFormatContext* fmt = NULL;
	AVPacket* packet = NULL;
	AVIOInterruptCB saved_interrupt = { 0, };
	DecoderDemuxIntrCtx intr_ctx = { 0, };

	if(!pos_ms || session >= DEF_DECODER_MAX_SESSIONS)
		return DEF_ERR_INVALID_ARG;

	fmt = dd_format_context[session];
	if(!dd_opened_file[session] || !fmt)
		return DEF_ERR_NOT_INITIALIZED;

	stream_index = DecoderDemux_video_stream_num(session, 0);
	if(stream_index < 0 || (uint32_t)stream_index >= fmt->nb_streams)
		return DEF_ERR_INVALID_ARG;

	packet = av_packet_alloc();
	if(!packet)
		return DEF_ERR_OUT_OF_MEMORY;

	intr_ctx.deadline_ms = osGetTime() + DEF_DEMUX_SEEK_INTERRUPT_MS;
	intr_ctx.session = session;
	saved_interrupt = fmt->interrupt_callback;
	fmt->interrupt_callback.callback = DecoderDemux_io_interrupt;
	fmt->interrupt_callback.opaque = &intr_ctx;

	while(!is_done)
	{
		ffmpeg_result = av_read_frame(fmt, packet);
		if(ffmpeg_result != 0)
			break;

		if(packet->stream_index == stream_index)
		{
			bool is_key = ((packet->flags & AV_PKT_FLAG_KEY) != 0);
			//DTS only increases, so once it is after the limit every later keyframe is too.
			int64_t ts = ((is_key && packet->pts != AV_NOPTS_VALUE) || packet->dts == AV_NOPTS_VALUE) ? packet->pts : packet->dts;

			if(ts != AV_NOPTS_VALUE)
			{
				double pos = DecoderClock_ms(fmt, fmt->streams[stream_index], ts);
				if(!isfinite(pos))
					break;

				if(pos > limit_ms)
				{
					if(is_found || !accept_after)
						is_done = true;
					else if(is_key)
					{
						*pos_ms = pos;
						is_found = true;
						is_done = true;
					}
				}
				else if(is_key)
				{
					*pos_ms = pos;
					is_found = true;
					is_done = !is_last;
				}
			}
		}
		av_packet_unref(packet);
	}

	fmt->interrupt_callback = saved_interrupt;
	av_packet_free(&packet);

	return is_found ? DEF_SUCCESS : DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS;
}

uint32_t DecoderDemux_seek(uint64_t seek_pos, Media_seek_flag flag, uint8_t session)
{
	int64_t target = 0;
	int32_t ffmpeg_result = 0;
	int32_t ffmpeg_seek_flag = 0;
	AVFormatContext *fmt = NULL;
	AVIOInterruptCB saved_interrupt = { 0, };
	DecoderDemuxIntrCtx intr_ctx = { 0, };

	if(session >= DEF_DECODER_MAX_SESSIONS)
		goto invalid_arg;

	if(!dd_opened_file[session])
		goto not_inited;

	fmt = dd_format_context[session];
	if(!fmt)
		goto not_inited;

	if(flag & MEDIA_SEEK_FLAG_BACKWARD)
		ffmpeg_seek_flag |= AVSEEK_FLAG_BACKWARD;
	if(flag & MEDIA_SEEK_FLAG_BYTE)
		ffmpeg_seek_flag |= AVSEEK_FLAG_BYTE;
	if(flag & MEDIA_SEEK_FLAG_ANY)
		ffmpeg_seek_flag |= AVSEEK_FLAG_ANY;
	if(flag & MEDIA_SEEK_FLAG_FRAME)
		ffmpeg_seek_flag |= AVSEEK_FLAG_FRAME;

	// Byte and frame offsets have no time origin.
	if(flag & (MEDIA_SEEK_FLAG_BYTE | MEDIA_SEEK_FLAG_FRAME))
	{
		if(seek_pos > INT64_MAX)
			goto invalid_arg;
		target = (int64_t)seek_pos;
	}
	else if(!DecoderClock_seek_us(fmt, seek_pos, &target))
		goto invalid_arg;

	intr_ctx.deadline_ms = osGetTime() + DEF_DEMUX_SEEK_INTERRUPT_MS;
	intr_ctx.session = session;
	saved_interrupt = fmt->interrupt_callback;
	fmt->interrupt_callback.callback = DecoderDemux_io_interrupt;
	fmt->interrupt_callback.opaque = &intr_ctx;

	// avformat_seek_file ignores AVSEEK_FLAG_BACKWARD. Bound the search explicitly.
	ffmpeg_result = avformat_seek_file(fmt, -1, INT64_MIN, target,
		(flag & MEDIA_SEEK_FLAG_BACKWARD) ? target : INT64_MAX, ffmpeg_seek_flag);

	fmt->interrupt_callback = saved_interrupt;

	if(ffmpeg_result < 0)
	{
		if(ffmpeg_result == AVERROR_EXIT)
			DEF_LOG_STRING("avformat_seek_file interrupted (time limit or abort).");
		else
			DEF_LOG_RESULT(avformat_seek_file, false, ffmpeg_result);
		goto ffmpeg_api_failed;
	}

	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	ffmpeg_api_failed:
	return DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS;
}

void DecoderDemux_free_cache_and_close_format(uint8_t session)
{
	if(session >= DEF_DECODER_MAX_SESSIONS)
		return;

	for(uint16_t i = 0; i < DEF_DECODER_MAX_CACHE_PACKETS; i++)
		av_packet_free(&dd_cache_packet[session][i]);

	dd_available_cache_packet[session] = 0;
	dd_cache_packet_current_index[session] = 0;
	dd_cache_packet_ready_index[session] = 0;
	dd_io_abort[session] = false;
	avformat_close_input(&dd_format_context[session]);
}
