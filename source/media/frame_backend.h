#pragma once
#include "vid_media.h"
#include "libavutil/frame.h"

// Internal to media. One conversion job borrows the worker's reusable
// AVFrame. Ownership of any allocated pixel buffers ends at release.
typedef struct
{
	const VidFrameBackend *backend;
	uint8_t packet_index;
	uint8_t slot_index;
	uint32_t width;        // codec_width (row stride in pixels)
	uint32_t codec_height; // decoder/converter padded height
	uint32_t vis_width;    // visible picture width
	uint32_t vis_height;   // visible picture height
	Raw_pixel pixel_format;
	AVFrame* direct_frame;
	C3D_Tex* direct_left;
	C3D_Tex* direct_right;
	uint8_t* yuv_video;
	uint8_t* video;
	double pos;
} VidFrameJob;

// Configure while all workers are quiescent, including on decoder fallback.
void Vid_backend_configure(VidMediaInfo *media, bool allow_mvd, uint8_t tracks);
void Vid_backend_close(VidMediaInfo *media);
const VidFrameBackend *Vid_backend_select(const VidMediaInfo *media, uint8_t track);
uint32_t Vid_backend_acquire(VidFrameJob *job, AVFrame *frame, uint8_t track, uint8_t slot);
uint32_t Vid_backend_convert(VidFrameJob *job);
uint32_t Vid_backend_upload(VidFrameJob *job);
void Vid_backend_release(VidFrameJob *job);
void Vid_backend_clear(void);
uint16_t Vid_backend_available(uint8_t track);
uint32_t Vid_backend_peek(uint8_t track, double *pos);
void Vid_backend_skip(uint8_t track);

// Upload hooks shared by the immutable backend table.
uint32_t backend_upload_mvd_2d(VidFrameJob *job);
uint32_t backend_upload_y2r_2d(VidFrameJob *job);
uint32_t backend_upload_y2r_buffered_sbs(VidFrameJob *job);
uint32_t backend_upload_y2r_direct_sbs(VidFrameJob *job);
uint32_t backend_upload_sw_2d(VidFrameJob *job);
uint32_t backend_upload_sbs_morton(VidFrameJob *job);
uint32_t backend_upload_av1_sbs(VidFrameJob *job);
