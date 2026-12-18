#pragma once

#include <stdbool.h>
#include <math.h>
#include <stdint.h>
#include <string.h>
#include "libavformat/avformat.h"

/* Packet and frame timestamps stay in FFmpeg's native units. Use one origin
 * for all tracks, including preroll: zeroing each stream loses the A/V offset. */
static inline int64_t DecoderClock_origin(const AVFormatContext* fmt)
{
	return fmt->start_time == AV_NOPTS_VALUE ? 0 : fmt->start_time;
}

static inline double DecoderClock_ms(const AVFormatContext* fmt, const AVStream* stream, int64_t ts)
{
	if(ts == AV_NOPTS_VALUE || stream->time_base.num <= 0 || stream->time_base.den <= 0)
		return NAN;
	double ms = (double)ts * av_q2d(stream->time_base) * 1000.0;
	int64_t origin = DecoderClock_origin(fmt);
	return origin ? ms - (double)origin / 1000.0 : ms;
}

static inline double DecoderClock_frame_ms(const AVFormatContext* fmt, uint8_t index, const AVFrame* frame)
{
	int64_t ts = frame->pts;
	if(ts == AV_NOPTS_VALUE)
		ts = frame->best_effort_timestamp;
	if(ts == AV_NOPTS_VALUE)
		ts = frame->pkt_dts;
	return DecoderClock_ms(fmt, fmt->streams[index], ts);
}

static inline double DecoderClock_duration(const AVFormatContext* fmt)
{
	int64_t duration = fmt->duration;
	int64_t origin = DecoderClock_origin(fmt);
	if(duration <= 0)
		return 0;
	/* Matroska Segment Duration includes the leading gap for files
	 * muxed with an output offset. TS/PS duration is already a span. */
	if(origin > 0 && duration > origin && fmt->iformat &&
		!strncmp(fmt->iformat->name, "matroska", 8) && fmt->duration_estimation_method == AVFMT_DURATION_FROM_STREAM)
		duration -= origin;
	return (double)duration / AV_TIME_BASE;
}

static inline bool DecoderClock_seek_us(const AVFormatContext* fmt, uint64_t ms, int64_t* out)
{
	int64_t origin = DecoderClock_origin(fmt);
	if(ms > INT64_MAX / 1000 || (origin > 0 && ms > (uint64_t)(INT64_MAX - origin) / 1000))
		return false;
	*out = origin + (int64_t)ms * 1000;
	return true;
}
