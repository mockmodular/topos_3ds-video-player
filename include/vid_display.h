#pragma once
#include "vid_eye.h"
#include "vid_settings.h"

typedef struct
{
	Vid_eye left, right; /* Source textures for each physical display. */
	int depth;           /* Subtitle shift on the left, opposite on the right. */
} VideoViews;

typedef struct
{
	double x, y, zoom;
	bool linear;
} VidLayout;

bool Vid_display_is_sbs(uint8_t tracks, uint32_t width, uint32_t height);
VideoViews Vid_display_views(bool stereo_video, bool stereo_active, const VidSettings *prefs);
VidLayout Vid_display_layout(uint32_t width, uint32_t height, bool sbs, const VidSettings *prefs);
