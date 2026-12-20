#include "frame_backend.h"
#include "vid_texture.h"
#include "video_player.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/converter.h"
#include <stdlib.h>
#include <string.h>

struct VidFrameBackend
{
	const char* name;
	uint32_t (*acquire)(VidFrameJob* job);
	uint32_t (*convert)(VidFrameJob* job);
	uint32_t (*upload)(VidFrameJob* job);
};

/* ── Acquire hooks ── */

static uint32_t backend_acquire_mvd(VidFrameJob* job)
{
	return Util_decoder_mvd_get_image(&job->video, &job->pos, job->width, job->codec_height, DEF_VID_DECORDER_SESSION_ID);
}

static uint32_t backend_acquire_sw(VidFrameJob* job)
{
	return Util_decoder_video_get_image(&job->yuv_video, &job->pos, job->width, job->codec_height,
		job->packet_index, DEF_VID_DECORDER_SESSION_ID);
}

static uint32_t backend_acquire_y2r_direct(VidFrameJob* job, bool sbs)
{
	uint32_t result = DEF_ERR_DISABLED;
	if(job->direct_frame && (!sbs || Vid_textures_stereo()))
	{
		Large_image* l_slot = Vid_texture_slot(job->slot_index, sbs ? EYE_LEFT : job->packet_index);
		Large_image* r_slot = sbs ? Vid_texture_slot(job->slot_index, EYE_RIGHT) : NULL;
		C3D_Tex* dl = (l_slot && l_slot->images && l_slot->num_of_images == 1) ? l_slot->images[0].c2d.tex : NULL;
		C3D_Tex* dr = (r_slot && r_slot->images && r_slot->num_of_images == 1) ? r_slot->images[0].c2d.tex : NULL;
		if(dl && dl->data && dl->height >= job->codec_height
		&& (!sbs || (dr && dr->data && dr->height >= job->codec_height && dr->width == dl->width))
		&& Util_converter_y2r_can_convert_frame(dl->width, job->width, job->codec_height, sbs))
		{
			job->direct_left = dl;
			job->direct_right = dr;
			result = Util_decoder_video_get_image_ref(job->direct_frame, &job->pos, job->width,
				job->codec_height, job->packet_index, DEF_VID_DECORDER_SESSION_ID);
		}
	}
	if(result == DEF_ERR_DISABLED)
		result = backend_acquire_sw(job);
	return result;
}

static uint32_t backend_acquire_y2r_direct_2d(VidFrameJob* job)
{
	return backend_acquire_y2r_direct(job, false);
}

static uint32_t backend_acquire_y2r_direct_sbs(VidFrameJob* job)
{
	return backend_acquire_y2r_direct(job, true);
}

/* ── Color-convert hooks ── */

static uint32_t backend_convert_direct_planes(VidFrameJob* job)
{
	const uint8_t* planes[3] = { job->direct_frame->data[0], job->direct_frame->data[1], job->direct_frame->data[2] };
	uint32_t result = Util_converter_y2r_yuv420p_planes_to_rgba8888(planes, job->direct_frame->linesize,
		(uint8_t*)job->direct_left->data, job->direct_right ? (uint8_t*)job->direct_right->data : NULL,
		(uint16_t)job->direct_left->width, job->width, job->codec_height, &job->video);
	/* Converter returns only after completion or acknowledged stop. */
	av_frame_unref(job->direct_frame);
	return result;
}

static uint32_t backend_convert_y2r_direct_2d(VidFrameJob* job)
{
	if(job->direct_frame && job->direct_frame->buf[0])
		return backend_convert_direct_planes(job);
	Draw_image_data* di2d = &Vid_texture_slot(job->slot_index, job->packet_index)->images[0];
	uint32_t result = Util_converter_y2r_yuv420p_to_rgba8888_direct(job->yuv_video,
		(uint8_t*)di2d->c2d.tex->data, (uint16_t)di2d->c2d.tex->width, job->width, job->codec_height);
	/* tex_width==1024 hits Y2RU transfer_unit+gap==0x8000 (illegal); fall back to buffered Y2R. */
	if(result == DEF_ERR_INVALID_ARG)
		result = Util_converter_y2r_yuv420p_to_rgba8888(job->yuv_video, &job->video, job->width, job->codec_height, true);
	return result;
}

static uint32_t backend_convert_y2r_direct_sbs(VidFrameJob* job)
{
	if(!Vid_textures_stereo())
		return backend_convert_y2r_direct_2d(job);
	if(job->direct_frame && job->direct_frame->buf[0])
		return backend_convert_direct_planes(job);
	C3D_Tex* sbs_l_tex = Vid_texture_slot(job->slot_index, EYE_LEFT)->images[0].c2d.tex;
	C3D_Tex* sbs_r_tex = Vid_texture_slot(job->slot_index, EYE_RIGHT)->images[0].c2d.tex;
	return Util_converter_y2r_yuv420p_sbs_to_rgba8888(job->yuv_video,
		(uint8_t*)sbs_l_tex->data, (uint8_t*)sbs_r_tex->data,
		(uint16_t)sbs_l_tex->width, job->width, job->codec_height);
}

static uint32_t backend_convert_y2r_buffered(VidFrameJob* job)
{
	return Util_converter_y2r_yuv420p_to_rgba8888(job->yuv_video, &job->video, job->width, job->codec_height, true);
}

static uint32_t backend_convert_sw(VidFrameJob* job)
{
	Converter_color_parameters params = { 0, };
	params.source = job->yuv_video;
	params.converted = NULL;
	params.in_width = job->width;
	params.in_height = job->codec_height;
	params.in_color_format = job->pixel_format;
	params.out_width = job->width;
	params.out_height = job->codec_height;
	params.out_color_format = RAW_PIXEL_ABGR8888;
	uint32_t result = Util_converter_convert_color(&params);
	job->video = params.converted;
	return result;
}

/* ── Backend slot table & selector ── */

static const VidFrameBackend k_backend_mvd_2d          = { "mvd-2d",          backend_acquire_mvd,            NULL,                           backend_upload_mvd_2d };
static const VidFrameBackend k_backend_mvd_sbs         = { "mvd-sbs",         backend_acquire_mvd,            NULL,                           backend_upload_sbs_morton };
static const VidFrameBackend k_backend_y2r_direct_2d   = { "y2r-direct-2d",   backend_acquire_y2r_direct_2d,  backend_convert_y2r_direct_2d,  backend_upload_y2r_2d };
static const VidFrameBackend k_backend_y2r_direct_sbs  = { "y2r-direct-sbs",  backend_acquire_y2r_direct_sbs, backend_convert_y2r_direct_sbs, backend_upload_y2r_direct_sbs };
static const VidFrameBackend k_backend_y2r_buf_2d      = { "y2r-buf-2d",      backend_acquire_sw,             backend_convert_y2r_buffered,   backend_upload_y2r_2d };
static const VidFrameBackend k_backend_y2r_buf_sbs     = { "y2r-buf-sbs",     backend_acquire_sw,             backend_convert_y2r_buffered,   backend_upload_y2r_buffered_sbs };
static const VidFrameBackend k_backend_av1_2d          = { "av1-2d",          backend_acquire_sw,             backend_convert_sw,             backend_upload_sw_2d };
static const VidFrameBackend k_backend_av1_sbs         = { "av1-sbs",         backend_acquire_sw,             backend_convert_sw,             backend_upload_av1_sbs };
static const VidFrameBackend k_backend_sw_2d           = { "sw-2d",           backend_acquire_sw,             backend_convert_sw,             backend_upload_sw_2d };
static const VidFrameBackend k_backend_sw_sbs          = { "sw-sbs",          backend_acquire_sw,             backend_convert_sw,             backend_upload_sbs_morton };

static const VidFrameBackend* vid_select_frame_backend(bool hw_decode, bool hw_conv, uint8_t hw_conv_mode,
                                                       bool is_sbs, bool is_av1)
{
	if(hw_decode)
		return is_sbs ? &k_backend_mvd_sbs : &k_backend_mvd_2d;
	if(is_av1)
		return is_sbs ? &k_backend_av1_sbs : &k_backend_av1_2d;
	if(hw_conv)
	{
		if(hw_conv_mode == VID_HW_CONV_Y2R_X2)
			return is_sbs ? &k_backend_y2r_direct_sbs : &k_backend_y2r_direct_2d;
		return is_sbs ? &k_backend_y2r_buf_sbs : &k_backend_y2r_buf_2d;
	}
	return is_sbs ? &k_backend_sw_sbs : &k_backend_sw_2d;
}

const VidFrameBackend *Vid_backend_select(const VidMediaInfo *media, uint8_t track)
{
	return vid_select_frame_backend((media->sub_state & PLAYER_SUB_STATE_HW_DECODING) != 0,
	                                (media->sub_state & PLAYER_SUB_STATE_HW_CONVERSION) != 0,
	                                media->use_hw_color_conversion, media->is_sbs_3d,
	                                media->video_info[track].is_av1_codec);
}

uint32_t Vid_backend_acquire(VidFrameJob *job, AVFrame *frame, uint8_t track, uint8_t slot)
{
	const VidMediaInfo *media = Vid_media_info();
	const Media_v_info *info = &media->video_info[track];
	*job = (VidFrameJob){
		.backend = media->backend[track], .packet_index = track, .slot_index = slot,
		.width = info->codec_width, .codec_height = info->codec_height,
		.vis_width = info->width, .vis_height = info->height,
		.pixel_format = info->pixel_format, .direct_frame = frame,
	};
	return job->backend->acquire(job);
}

uint32_t Vid_backend_convert(VidFrameJob *job)
{
	return job->backend->convert ? job->backend->convert(job) : DEF_SUCCESS;
}

uint32_t Vid_backend_upload(VidFrameJob *job)
{
	return job->backend->upload(job);
}

void Vid_backend_release(VidFrameJob *job)
{
	// A failed acquisition may still have attached an FFmpeg reference.
	// Direct conversion has already released its planes after DMA completion.
	if(job->direct_frame && job->direct_frame->buf[0])
		av_frame_unref(job->direct_frame);
	free(job->yuv_video);
	free(job->video);
}
