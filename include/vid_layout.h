#pragma once
#include "vid_display.h"
#include "system/util/decoder.h"

// Small render-only snapshot. Never borrow mutable decoder metadata in a draw.
typedef struct {
    uint8_t tracks;
    bool sbs;
    double frame_ms[EYE_MAX], sar_w[EYE_MAX], sar_h[EYE_MAX];
    uint32_t width[EYE_MAX], height[EYE_MAX], revision;
} VidPresentation;

void Vid_draw_reset_schedule(void);
void Vid_display_publish(uint8_t tracks, bool sbs, const Media_v_info *video, const double *frame_ms);
VidPresentation Vid_presentation(void);

void Vid_layout_init(void);
void Vid_layout_read(VidLayout out[EYE_MAX]);
void Vid_video_presentation_wh(const Media_v_info *info, uint32_t *out_w, uint32_t *out_h);
