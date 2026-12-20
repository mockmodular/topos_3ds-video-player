#include "frame_backend.h"
#include "vid_texture.h"
#include "video_player.h"
#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/converter.h"
#include <stdlib.h>
#include <string.h>

extern void memcpy_asm(uint8_t*, uint8_t*, uint32_t);

// RGBA8 Morton x-delta table (pixel_size=4, period 4 per 8 px).
static const uint16_t s_mvd_ilx[4] = {16, 48, 16, 176};

// MVD SBS: one-pass alpha fix (A=0→0xFF) + row-split + Morton tiling for both eyes.
// half_w = visible pixels per eye; full_width = source stride in pixels (codec-padded row width).
static void vid_sbs_morton_at_half(const uint8_t* mvd, uint32_t full_width, uint32_t half_w, uint32_t height,
                                C3D_Tex* l_tex, C3D_Tex* r_tex)
{
	uint16_t tex_w  = (uint16_t)l_tex->width;
	uint16_t ily[8] = {8, 24, 8, 88, 8, 24, 8, 0};
	ily[7] = (uint16_t)((uint32_t)tex_w * 32u - 168u);

	uint8_t* l_dst      = (uint8_t*)l_tex->data;
	uint8_t* r_dst      = (uint8_t*)r_tex->data;
	uint32_t c3d_offset = 0;
	uint8_t  cnt_y      = 0;

	for(uint32_t y = 0; y < height; y++)
	{
		const uint32_t* l_src = (const uint32_t*)(mvd + y * full_width * 4);
		const uint32_t* r_src = l_src + half_w;
		uint32_t c3d_pos = 0;
		uint8_t  cnt_x   = 0;

		uint32_t even_w = half_w & ~1u;
		for(uint32_t x = 0; x < even_w; x += 2)
		{
			uint32_t off = c3d_pos + c3d_offset;
			// ABGR32: byte[0]=A(alpha), byte[1]=B, byte[2]=G, byte[3]=R.
			// In little-endian uint32: byte[0] is LSB → mask 0x000000FF sets alpha=0xFF.
			*(uint32_t*)(l_dst + off)     = l_src[x]     | 0x000000FFu;
			*(uint32_t*)(l_dst + off + 4) = l_src[x + 1] | 0x000000FFu;
			*(uint32_t*)(r_dst + off)     = r_src[x]     | 0x000000FFu;
			*(uint32_t*)(r_dst + off + 4) = r_src[x + 1] | 0x000000FFu;
			c3d_pos += s_mvd_ilx[cnt_x & 3];
			cnt_x++;
		}
		if(half_w & 1u)
		{
			uint32_t off = c3d_pos + c3d_offset;
			*(uint32_t*)(l_dst + off) = l_src[even_w] | 0x000000FFu;
			*(uint32_t*)(r_dst + off) = r_src[even_w] | 0x000000FFu;
		}
		c3d_offset += ily[cnt_y & 7];
		cnt_y++;
	}
}

// ---- Unroll4: 4x unrolled Morton + source prefetch ----
// 8 pixels per iteration; offsets within a 256-byte group are fixed constants.
// Morton row-0 intra-group byte offsets: {0,4, 16,20, 64,68, 80,84}.
// c3d_offset encodes the y-in-tile contribution; group_base = c3d_offset + group_idx*256.

static void vid_sbs_morton_opt_at_half(const uint8_t* mvd, uint32_t full_width, uint32_t half_w, uint32_t height,
                                    C3D_Tex* l_tex, C3D_Tex* r_tex)
{
	uint16_t tex_w  = (uint16_t)l_tex->width;
	uint16_t ily[8] = {8, 24, 8, 88, 8, 24, 8, 0};
	ily[7] = (uint16_t)((uint32_t)tex_w * 32u - 168u);

	uint8_t* l_dst      = (uint8_t*)l_tex->data;
	uint8_t* r_dst      = (uint8_t*)r_tex->data;
	uint32_t c3d_offset = 0;
	uint8_t  cnt_y      = 0;

	for(uint32_t y = 0; y < height; y++)
	{
		const uint32_t* l_src = (const uint32_t*)(mvd + y * full_width * 4);
		const uint32_t* r_src = l_src + half_w;
		uint32_t gb = c3d_offset;

		for(uint32_t x = 0; x < half_w; x += 8, gb += 256)
		{
			__builtin_prefetch(&l_src[x + 16], 0, 0);
			__builtin_prefetch(&r_src[x + 16], 0, 0);
			uint32_t ls0 = l_src[x]   | 0xFFu;
			uint32_t ls1 = l_src[x+1] | 0xFFu;
			uint32_t ls2 = l_src[x+2] | 0xFFu;
			uint32_t ls3 = l_src[x+3] | 0xFFu;
			uint32_t ls4 = l_src[x+4] | 0xFFu;
			uint32_t ls5 = l_src[x+5] | 0xFFu;
			uint32_t ls6 = l_src[x+6] | 0xFFu;
			uint32_t ls7 = l_src[x+7] | 0xFFu;
			*(uint32_t*)(l_dst + gb +  0) = ls0;
			*(uint32_t*)(l_dst + gb +  4) = ls1;
			*(uint32_t*)(l_dst + gb + 16) = ls2;
			*(uint32_t*)(l_dst + gb + 20) = ls3;
			*(uint32_t*)(l_dst + gb + 64) = ls4;
			*(uint32_t*)(l_dst + gb + 68) = ls5;
			*(uint32_t*)(l_dst + gb + 80) = ls6;
			*(uint32_t*)(l_dst + gb + 84) = ls7;
			uint32_t rs0 = r_src[x]   | 0xFFu;
			uint32_t rs1 = r_src[x+1] | 0xFFu;
			uint32_t rs2 = r_src[x+2] | 0xFFu;
			uint32_t rs3 = r_src[x+3] | 0xFFu;
			uint32_t rs4 = r_src[x+4] | 0xFFu;
			uint32_t rs5 = r_src[x+5] | 0xFFu;
			uint32_t rs6 = r_src[x+6] | 0xFFu;
			uint32_t rs7 = r_src[x+7] | 0xFFu;
			*(uint32_t*)(r_dst + gb +  0) = rs0;
			*(uint32_t*)(r_dst + gb +  4) = rs1;
			*(uint32_t*)(r_dst + gb + 16) = rs2;
			*(uint32_t*)(r_dst + gb + 20) = rs3;
			*(uint32_t*)(r_dst + gb + 64) = rs4;
			*(uint32_t*)(r_dst + gb + 68) = rs5;
			*(uint32_t*)(r_dst + gb + 80) = rs6;
			*(uint32_t*)(r_dst + gb + 84) = rs7;
		}
		c3d_offset += ily[cnt_y & 7];
		cnt_y++;
	}
}

static void Vid_mvd_2d_morton_opt(const uint8_t* mvd, uint32_t width, uint32_t height, C3D_Tex* tex);

static void vid_fix_abgr32_alpha(uint8_t* rgba, uint32_t width, uint32_t height)
{
	uint32_t* px = (uint32_t*)rgba;
	uint32_t count = width * height;
	for(uint32_t i = 0; i < count; i++)
		px[i] |= 0x000000FFu;
}

static void vid_set_single_subtex(Large_image* slot, uint32_t w, uint32_t h)
{
	Draw_image_data* img = &slot->images[0];
	C3D_Tex* tex = img->c2d.tex;
	img->subtex->width  = (uint16_t)w;
	img->subtex->height = (uint16_t)h;
	img->subtex->left   = 0.0f;
	img->subtex->top    = 1.0f;
	img->subtex->right  = (float)w / (float)tex->width;
	img->subtex->bottom = 1.0f - (float)h / (float)tex->height;
	img->c2d.subtex     = img->subtex;
	slot->image_width   = w;
	slot->image_height  = h;
}

static uint32_t vid_upload_sbs_morton(const uint8_t* video, uint32_t full_width, uint32_t eye_w, uint32_t height,
                                      uint8_t image_index)
{
	Large_image* left_slot  = Vid_texture_slot(image_index, EYE_LEFT);
	Large_image* right_slot = Vid_texture_slot(image_index, EYE_RIGHT);
	if(!video || !eye_w || !height || left_slot->num_of_images != 1 || right_slot->num_of_images != 1)
		return DEF_ERR_INVALID_ARG;

	C3D_Tex* sbs_l = left_slot->images[0].c2d.tex;
	C3D_Tex* sbs_r = right_slot->images[0].c2d.tex;
	if(!sbs_l || !sbs_r || !sbs_l->data || !sbs_r->data
	|| eye_w > sbs_l->width || height > sbs_l->height
	|| eye_w > sbs_r->width || height > sbs_r->height)
		return DEF_ERR_INVALID_ARG;

	if((eye_w % 8u) == 0u)
		vid_sbs_morton_opt_at_half(video, full_width, eye_w, height, sbs_l, sbs_r);
	else
		vid_sbs_morton_at_half(video, full_width, eye_w, height, sbs_l, sbs_r);

	vid_set_single_subtex(left_slot, eye_w, height);
	vid_set_single_subtex(right_slot, eye_w, height);
	Vid_large_texture_crop(left_slot, eye_w, height);
	Vid_large_texture_crop(right_slot, eye_w, height);
	return DEF_SUCCESS;
}

/* ── Upload hooks ── */

uint32_t backend_upload_mvd_2d(VidFrameJob* job)
{
	Large_image* slot = Vid_texture_slot(job->slot_index, job->packet_index);
	uint32_t result = DEF_SUCCESS;
	C3D_Tex* tex = (slot->num_of_images == 1 && slot->images) ? slot->images[0].c2d.tex : NULL;
	if(tex && tex->data && job->width <= tex->width && job->vis_height <= tex->height && (job->width % 8u) == 0u)
	{
		Vid_mvd_2d_morton_opt(job->video, job->width, job->vis_height, tex);
		vid_set_single_subtex(slot, job->width, job->vis_height);
	}
	else
	{
		vid_fix_abgr32_alpha(job->video, job->width, job->vis_height);
		result = Vid_large_texture_set_data(slot, job->video, job->width, job->vis_height, false);
		if(result != DEF_SUCCESS)
			DEF_LOG_RESULT(Vid_large_texture_set_data, false, result);
	}
	Vid_large_texture_crop(slot, job->vis_width, job->vis_height);
	return result;
}

uint32_t backend_upload_y2r_2d(VidFrameJob* job)
{
	Large_image* slot = Vid_texture_slot(job->slot_index, job->packet_index);
	uint32_t result = DEF_SUCCESS;
	if(!job->video)
		vid_set_single_subtex(slot, job->width, job->vis_height);
	else
	{
		result = Vid_large_texture_set_data(slot, job->video, job->width, job->vis_height, true);
		if(result != DEF_SUCCESS)
			DEF_LOG_RESULT(Vid_large_texture_set_data, false, result);
	}
	Vid_large_texture_crop(slot, job->vis_width, job->vis_height);
	return result;
}

uint32_t backend_upload_y2r_buffered_sbs(VidFrameJob* job)
{
	if(!Vid_textures_stereo())
		return DEF_SUCCESS;
	uint32_t half_w = job->width / 2u;
	Large_image* left_slot  = Vid_texture_slot(job->slot_index, EYE_LEFT);
	Large_image* right_slot = Vid_texture_slot(job->slot_index, EYE_RIGHT);
	if(!job->video || left_slot->num_of_images != 1 || right_slot->num_of_images != 1)
		return DEF_ERR_INVALID_ARG;
	C3D_Tex* l_tex = left_slot->images[0].c2d.tex;
	C3D_Tex* r_tex = right_slot->images[0].c2d.tex;
	if(half_w > l_tex->width || job->vis_height > l_tex->height
	|| half_w > r_tex->width || job->vis_height > r_tex->height)
		return DEF_ERR_INVALID_ARG;
	uint32_t half_tile_row  = (half_w / 8u) * 256u;
	uint32_t full_tile_row  = (job->width / 8u) * 256u;
	uint32_t l_tex_tile_row = ((uint32_t)l_tex->width / 8u) * 256u;
	uint32_t r_tex_tile_row = ((uint32_t)r_tex->width / 8u) * 256u;
	uint32_t tile_rows      = job->vis_height / 8u;
	for(uint32_t tr = 0; tr < tile_rows; tr++)
	{
		memcpy_asm((uint8_t*)l_tex->data + tr * l_tex_tile_row, job->video + tr * full_tile_row,                 half_tile_row);
		memcpy_asm((uint8_t*)r_tex->data + tr * r_tex_tile_row, job->video + tr * full_tile_row + half_tile_row, half_tile_row);
	}
	vid_set_single_subtex(left_slot, half_w, job->vis_height);
	vid_set_single_subtex(right_slot, half_w, job->vis_height);
	return DEF_SUCCESS;
}

uint32_t backend_upload_y2r_direct_sbs(VidFrameJob* job)
{
	if(!Vid_textures_stereo())
		return backend_upload_y2r_2d(job);
	if(job->video)
		return backend_upload_y2r_buffered_sbs(job);
	uint32_t half_w = job->width / 2u;
	vid_set_single_subtex(Vid_texture_slot(job->slot_index, EYE_LEFT), half_w, job->vis_height);
	vid_set_single_subtex(Vid_texture_slot(job->slot_index, EYE_RIGHT), half_w, job->vis_height);
	return DEF_SUCCESS;
}

uint32_t backend_upload_sw_2d(VidFrameJob* job)
{
	Large_image* slot = Vid_texture_slot(job->slot_index, job->packet_index);
	uint32_t result = Vid_large_texture_set_data(slot, job->video, job->width, job->vis_height, false);
	if(result != DEF_SUCCESS)
		DEF_LOG_RESULT(Vid_large_texture_set_data, false, result);
	Vid_large_texture_crop(slot, job->vis_width, job->vis_height);
	return result;
}

uint32_t backend_upload_sbs_morton(VidFrameJob* job)
{
	if(!Vid_textures_stereo())
		return DEF_SUCCESS;
	return vid_upload_sbs_morton(job->video, job->width, job->width / 2u, job->vis_height, job->slot_index);
}

uint32_t backend_upload_av1_sbs(VidFrameJob* job)
{
	if(!Vid_textures_stereo())
		return DEF_SUCCESS;
	/* AV1 SBS dedicated path: pixel-exact split at visible_width/2. */
	return vid_upload_sbs_morton(job->video, job->width, job->vis_width / 2u, job->vis_height, job->slot_index);
}

static void Vid_mvd_2d_morton_opt(const uint8_t* mvd, uint32_t width, uint32_t height, C3D_Tex* tex)
{
	uint16_t tex_w = (uint16_t)tex->width;
	uint16_t ily[8] = {8, 24, 8, 88, 8, 24, 8, 0};
	ily[7] = (uint16_t)((uint32_t)tex_w * 32u - 168u);

	uint8_t* dst        = (uint8_t*)tex->data;
	uint32_t c3d_offset = 0;
	uint8_t  cnt_y      = 0;

	for(uint32_t y = 0; y < height; y++)
	{
		const uint32_t* src = (const uint32_t*)(mvd + y * width * 4);
		uint32_t gb = c3d_offset;

		for(uint32_t x = 0; x < width; x += 8, gb += 256)
		{
			__builtin_prefetch(&src[x + 16], 0, 0);
			uint32_t s0 = src[x]   | 0xFFu;
			uint32_t s1 = src[x+1] | 0xFFu;
			uint32_t s2 = src[x+2] | 0xFFu;
			uint32_t s3 = src[x+3] | 0xFFu;
			uint32_t s4 = src[x+4] | 0xFFu;
			uint32_t s5 = src[x+5] | 0xFFu;
			uint32_t s6 = src[x+6] | 0xFFu;
			uint32_t s7 = src[x+7] | 0xFFu;
			*(uint32_t*)(dst + gb +  0) = s0;
			*(uint32_t*)(dst + gb +  4) = s1;
			*(uint32_t*)(dst + gb + 16) = s2;
			*(uint32_t*)(dst + gb + 20) = s3;
			*(uint32_t*)(dst + gb + 64) = s4;
			*(uint32_t*)(dst + gb + 68) = s5;
			*(uint32_t*)(dst + gb + 80) = s6;
			*(uint32_t*)(dst + gb + 84) = s7;
		}
		c3d_offset += ily[cnt_y & 7];
		cnt_y++;
	}
}
