#include "vid_display.h"

bool Vid_display_is_sbs(uint8_t tracks, uint32_t width, uint32_t height)
{
	return tracks == 1 && width && height &&
	       ((height == 240 && width >= 640) || (width == 800 && height <= 240));
}

VideoViews Vid_display_views(bool stereo_video, bool stereo_active, const VidSettings *prefs)
{
	if(!stereo_video)
		return (VideoViews){EYE_LEFT, EYE_LEFT, 0};

	const Vid_eye left = prefs->sbs_swap_eyes ? EYE_RIGHT : EYE_LEFT;
	const Vid_eye right = prefs->sbs_swap_eyes ? EYE_LEFT : EYE_RIGHT;
	if(!stereo_active)
	{
		/* Forced 3D keeps both targets even with the physical slider down. */
		const Vid_eye eye = prefs->mono_right_eye ? right : left;
		return (VideoViews){eye, eye, 0};
	}
	return (VideoViews){left, right, prefs->subtitle_depth};
}

VidLayout Vid_display_layout(uint32_t width, uint32_t height, bool sbs, const VidSettings *prefs)
{
	if(!width || !height)
		return (VidLayout){.zoom = 1, .linear = true};
	const bool pixel = !sbs && prefs->video_scale_mode == VID_SCALE_PIXEL_PERFECT && width <= 400 &&
	                   height <= 240 && !(width & 1) && !(height & 1);
	const unsigned full = sbs ? 800 : 400;
	const bool native = (height == 240 && width <= full) || (width == full && height <= 240);
	const bool linear = !pixel && (prefs->texture_filter_mode == VID_TEX_FILTER_BILINEAR ||
	                               (prefs->texture_filter_mode == VID_TEX_FILTER_AUTO && !native));
	const double w = sbs ? width / 2.0 : width;
	const double zx = 400.0 / w, zy = 240.0 / height;
	const double zoom = pixel ? 1.0 : (zx < zy ? zx : zy);
	return (VidLayout){(400.0 - w * zoom) * 0.5, (240.0 - height * zoom) * 0.5, zoom, linear};
}
