#pragma once
#include "system/draw/draw.h"

#include "vid_eye.h"

typedef struct
{
	uint32_t image_width;
	uint32_t image_height;
	uint16_t num_of_images;
	Draw_image_data* images;
} Large_image;

#define TOP_SCREEN_WIDTH							(uint16_t)(400)
#define TOP_SCREEN_HEIGHT							(uint16_t)(240)
