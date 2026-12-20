#pragma once
#include "system/draw/draw.h"

typedef enum
{
	EYE_LEFT,
	EYE_RIGHT,

	EYE_MAX,
} Vid_eye;

typedef struct
{
	uint32_t image_width;
	uint32_t image_height;
	uint16_t num_of_images;
	Draw_image_data* images;
} Large_image;

#define TOP_SCREEN_WIDTH							(uint16_t)(400)
#define TOP_SCREEN_HEIGHT							(uint16_t)(240)
/** 上屏 `Vid_fit_to_screen` 用定数；底屏亮/息见 `Sem_config.is_bottom_lcd_on`。 */
#define VID_PLAYER_TOP_FIT_W						TOP_SCREEN_WIDTH
#define VID_PLAYER_TOP_FIT_H						TOP_SCREEN_HEIGHT
