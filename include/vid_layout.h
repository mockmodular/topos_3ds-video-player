#pragma once
#include "vid_display.h"

void Vid_layout_init(void);
void Vid_layout_read(VidLayout out[EYE_MAX]);
void Vid_video_presentation_wh(Vid_eye eye, uint32_t *out_w, uint32_t *out_h);
