//Includes.
#include "system/draw/draw.h"
#include "system/draw/text_cache.h"

#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "system/util/converter_types.h"
#include "system/util/err_types.h"
#include "system/util/hid.h"
#include "system/util/log.h"
#include "system/util/str.h"
#include "system/util/sync.h"
#include "system/util/util.h"
#include "system/util/watch.h"

//Defines.
//N/A.

//Typedefs.
//Define shorter state name for hid state.
typedef enum
{
	NP = HID_STATE_NOT_PRESSED,
	PR = HID_STATE_PRESSED,
	PD = HID_STATE_PRESSED_DONE,
	HE = HID_STATE_HELD,
	HD = HID_STATE_HELD_DONE,
	PE = HID_STATE_PENDING,
} Short_hid_state;

DEF_LOG_ENUM_DEBUG
(
	Short_hid_state,
	NP,
	PR,
	PD,
	HE,
	HD,
	PE
)

//Prototypes.
extern void memcpy_asm(uint8_t*, uint8_t*, uint32_t);
extern void memcpy_asm_4b(uint8_t*, uint8_t*);
static uint32_t Draw_convert_to_pos(uint32_t height, uint32_t width, uint32_t img_height, uint32_t img_width, uint8_t pixel_size);
static void Draw_internal(const char* text, float x, float y, float text_size_x, float text_size_y, uint32_t abgr8888, Draw_text_align_x x_align,
Draw_text_align_y y_align, float box_size_x, float box_size_y, Draw_background texture_position, void* background_image, uint32_t texture_abgr8888);
static void Draw_texture_internal(C2D_Image image, uint32_t abgr8888, float x, float y, float x_size, float y_size, float angle, float center_x, float center_y);

//Variables.
static bool util_draw_init = false;
static bool util_draw_sheet_texture_free[DEF_DRAW_MAX_NUM_OF_SPRITE_SHEETS] = { 0, };
static bool util_draw_is_3d = false;
static bool util_draw_is_refresh_needed = false;
static double util_draw_frametime = 0;
static uint32_t util_draw_rendered_frames = 0;
static uint32_t util_draw_rendered_frames_cache = 0;
static uint64_t util_draw_reset_fps_counter_time = 0;
static Sync_data util_draw_need_refresh_mutex = { 0, };
static C3D_RenderTarget* util_draw_screen[3] = { 0, };
static C2D_SpriteSheet util_draw_sheet_texture[DEF_DRAW_MAX_NUM_OF_SPRITE_SHEETS] = { 0, };
static TickCounter util_draw_frame_time_stopwatch = { 0, };
static Draw_image_data util_draw_wifi_icon_image[9] = { 0, };
static Draw_image_data util_draw_battery_level_icon_image[21] = { 0, };
static Draw_image_data util_draw_battery_charge_icon_image[1] = { 0, };
static Draw_image_data util_draw_eco_image[2] = { 0, };
static Draw_image_data util_draw_bot_ui = { 0, };
static Draw_image_data util_draw_empty_image = { 0, };
static C2D_TextBuf util_draw_text_buf = NULL;
static C2D_Font util_draw_font = NULL;
// The text cache is optional. Both paths use the same borrowed font.
static Draw_text_cache* util_draw_text_cache = NULL;
//Glyph capacity of the layout cache (a full screen of UI text fits; when full it is cleared and refilled).
#define DRAW_TEXT_CACHE_GLYPHS	(size_t)(2048)

void Draw_set_text_font(C2D_Font font)
{
	if(util_draw_font == font) return;
	Draw_text_cache_set_font(util_draw_text_cache, font);
	if(util_draw_text_buf) C2D_TextBufClear(util_draw_text_buf);
	util_draw_font = font;
}

static uint32_t draw_abgr_to_c2d_color(uint32_t abgr8888)
{
	uint8_t a = (uint8_t)(abgr8888 >> 24);
	uint8_t b = (uint8_t)(abgr8888 >> 16);
	uint8_t g = (uint8_t)(abgr8888 >> 8);
	uint8_t r = (uint8_t)abgr8888;
	return C2D_Color32(r, g, b, a);
}

/* 将一行 UTF-8（无 \\n）解析到 util_draw_text_buf 并测量；失败则宽高为 0。 */
static void draw_measure_line(const char* line_start, size_t line_len, float sx, float sy, float* out_w, float* out_h)
{
	C2D_Text t = { 0, };

	if(!util_draw_text_buf || !line_start || !out_w || !out_h)
	{
		if(out_w)
			*out_w = 0;
		if(out_h)
			*out_h = 0;
		return;
	}

	*out_w = 0;
	*out_h = 0;

	if(line_len == 0)
		return;

	if(Draw_text_cache_get(util_draw_text_cache, line_start, line_len, &t))
	{
		C2D_TextGetDimensions(&t, sx, sy, out_w, out_h);
		return;
	}

	{
		char* copy = malloc(line_len + 1);
		if(!copy)
			return;
		memcpy(copy, line_start, line_len);
		copy[line_len] = '\0';

		C2D_TextBufClear(util_draw_text_buf);
		if(C2D_TextFontParse(&t, util_draw_font, util_draw_text_buf, copy) == NULL)
		{
			free(copy);
			return;
		}
		free(copy);
	}

	C2D_TextOptimize(&t);
	C2D_TextGetDimensions(&t, sx, sy, out_w, out_h);
}

static void draw_line_c2d(const char* line_start, size_t line_len, float x, float y, float z, float sx, float sy, uint32_t abgr8888)
{
	C2D_Text t = { 0, };
	char* copy;

	if(!util_draw_text_buf || !line_start)
		return;

	if(line_len == 0)
		return;

	if(Draw_text_cache_get(util_draw_text_cache, line_start, line_len, &t))
	{
		if(abgr8888 == DEF_DRAW_NO_COLOR)
			C2D_DrawText(&t, C2D_AlignLeft, x, y, z, sx, sy);
		else
			C2D_DrawText(&t, C2D_AlignLeft | C2D_WithColor, x, y, z, sx, sy, draw_abgr_to_c2d_color(abgr8888));
		return;
	}

	copy = malloc(line_len + 1);
	if(!copy)
		return;
	memcpy(copy, line_start, line_len);
	copy[line_len] = '\0';

	C2D_TextBufClear(util_draw_text_buf);
	if(C2D_TextFontParse(&t, util_draw_font, util_draw_text_buf, copy) == NULL)
	{
		free(copy);
		return;
	}
	free(copy);

	C2D_TextOptimize(&t);

	if(abgr8888 == DEF_DRAW_NO_COLOR)
		C2D_DrawText(&t, C2D_AlignLeft, x, y, z, sx, sy);
	else
		C2D_DrawText(&t, C2D_AlignLeft | C2D_WithColor, x, y, z, sx, sy, draw_abgr_to_c2d_color(abgr8888));
}

//Code.
uint32_t Draw_init(bool _3d)
{
	uint32_t result = DEF_ERR_OTHER;
	C2D_Image texture_cache[32] = { 0, };

	if(util_draw_init)
		goto already_inited;

	gfxInitDefault();
	gfxSetWide(false);
	gfxSet3D(_3d);
	util_draw_is_refresh_needed = false;
	result = Util_sync_create(&util_draw_need_refresh_mutex, SYNC_TYPE_NON_RECURSIVE_MUTEX);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Util_sync_create, false, result);
		goto error_other;
	}

	if(!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 1.5))
	{
		result = DEF_ERR_OTHER;
		DEF_LOG_RESULT(C3D_Init, false, result);
		goto error_other;
	}

	if(!C2D_Init(C2D_DEFAULT_MAX_OBJECTS * 1.5))
	{
		result = DEF_ERR_OTHER;
		DEF_LOG_RESULT(C2D_Init, false, result);
		goto error_other;
	}

	C2D_Prepare();

	util_draw_text_buf = C2D_TextBufNew(8192);
	if(!util_draw_text_buf)
	{
		result = DEF_ERR_OTHER;
		DEF_LOG_RESULT(C2D_TextBufNew, false, result);
		goto error_other;
	}
	//Optional: on failure text is just laid out every time (old behavior).
	util_draw_text_cache = Draw_text_cache_create(util_draw_font, DRAW_TEXT_CACHE_GLYPHS);

	util_draw_screen[DRAW_SCREEN_TOP_LEFT] = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	util_draw_screen[DRAW_SCREEN_BOTTOM] = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
	util_draw_screen[DRAW_SCREEN_TOP_RIGHT] = C2D_CreateScreenTarget(GFX_TOP, GFX_RIGHT);
	if(!util_draw_screen[DRAW_SCREEN_TOP_LEFT] || !util_draw_screen[DRAW_SCREEN_BOTTOM]
	|| !util_draw_screen[DRAW_SCREEN_TOP_RIGHT])
	{
		result = DEF_ERR_OTHER;
		DEF_LOG_RESULT(C2D_CreateScreenTarget, false, result);
		goto error_other;
	}

	C2D_TargetClear(util_draw_screen[DRAW_SCREEN_TOP_LEFT], C2D_Color32f(0, 0, 0, 0));
	C2D_TargetClear(util_draw_screen[DRAW_SCREEN_BOTTOM], C2D_Color32f(0, 0, 0, 0));
	C2D_TargetClear(util_draw_screen[DRAW_SCREEN_TOP_RIGHT], C2D_Color32f(0, 0, 0, 0));

	for (uint32_t i = 0; i < DEF_DRAW_MAX_NUM_OF_SPRITE_SHEETS; i++)
		util_draw_sheet_texture_free[i] = true;

	osTickCounterStart(&util_draw_frame_time_stopwatch);

	result = Draw_load_texture("romfs:/gfx/draw/wifi_signal.t3x", 0, texture_cache, 0, 9);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Draw_load_texture, false, result);
		goto error_other;
	}
	for(uint8_t i = 0; i < DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(util_draw_wifi_icon_image); i++)
		util_draw_wifi_icon_image[i].c2d = texture_cache[i];

	result = Draw_load_texture("romfs:/gfx/draw/battery_level.t3x", 1, texture_cache, 0, 21);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Draw_load_texture, false, result);
		goto error_other;
	}
	for(uint8_t i = 0; i < DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(util_draw_battery_level_icon_image); i++)
		util_draw_battery_level_icon_image[i].c2d = texture_cache[i];

	result = Draw_load_texture("romfs:/gfx/draw/battery_charge.t3x", 2, texture_cache, 0, 1);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Draw_load_texture, false, result);
		goto error_other;
	}
	for(uint8_t i = 0; i < DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(util_draw_battery_charge_icon_image); i++)
		util_draw_battery_charge_icon_image[i].c2d = texture_cache[i];

	result = Draw_load_texture("romfs:/gfx/draw/eco.t3x", 3, texture_cache, 0, 2);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Draw_load_texture, false, result);
		goto error_other;
	}
	for(uint8_t i = 0; i < DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(util_draw_eco_image); i++)
		util_draw_eco_image[i].c2d = texture_cache[i];

	result = Draw_load_texture("romfs:/gfx/draw/square.t3x", 4, texture_cache, 0, 1);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Draw_load_texture, false, result);
		goto error_other;
	}

	util_draw_bot_ui.c2d = texture_cache[0];
	util_draw_empty_image.c2d = texture_cache[0];
	util_draw_reset_fps_counter_time = osGetTime() + 1000;
	util_draw_is_3d = _3d;

	util_draw_init = true;
	return DEF_SUCCESS;

	already_inited:
	return DEF_ERR_ALREADY_INITIALIZED;

	error_other:
	Draw_text_cache_destroy(util_draw_text_cache);
	util_draw_text_cache = NULL;
	if(util_draw_text_buf)
	{
		C2D_TextBufDelete(util_draw_text_buf);
		util_draw_text_buf = NULL;
	}
	C2D_Fini();
	C3D_Fini();
	Util_sync_destroy(&util_draw_need_refresh_mutex);
	return result;
}

uint32_t Draw_reinit(bool _3d)
{
	if(!util_draw_init)
		goto not_inited;

	//Without calling gspWaitForVBlank() twice before calling C3D_Fini(), it may hang in C3D_Fini().
	//Not sure why.
	gspWaitForVBlank();
	gspWaitForVBlank();
	Draw_text_cache_destroy(util_draw_text_cache);
	util_draw_text_cache = NULL;
	if(util_draw_text_buf)
	{
		C2D_TextBufDelete(util_draw_text_buf);
		util_draw_text_buf = NULL;
	}
	C2D_Fini();
	C3D_Fini();

	gfxSetWide(false);
	gfxSet3D(_3d);

	if(!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 1.5))
	{
		DEF_LOG_RESULT(C3D_Init, false, DEF_ERR_OTHER);
		goto error_other;
	}

	if(!C2D_Init(C2D_DEFAULT_MAX_OBJECTS * 1.5))
	{
		DEF_LOG_RESULT(C2D_Init, false, DEF_ERR_OTHER);
		goto error_other;
	}

	C2D_Prepare();
	util_draw_text_buf = C2D_TextBufNew(8192);
	if(!util_draw_text_buf)
	{
		DEF_LOG_RESULT(C2D_TextBufNew, false, DEF_ERR_OTHER);
		goto error_other;
	}
	//Optional: on failure text is just laid out every time (old behavior).
	util_draw_text_cache = Draw_text_cache_create(util_draw_font, DRAW_TEXT_CACHE_GLYPHS);

	util_draw_screen[DRAW_SCREEN_TOP_LEFT] = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	util_draw_screen[DRAW_SCREEN_BOTTOM] = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
	util_draw_screen[DRAW_SCREEN_TOP_RIGHT] = C2D_CreateScreenTarget(GFX_TOP, GFX_RIGHT);
	if(!util_draw_screen[DRAW_SCREEN_TOP_LEFT] || !util_draw_screen[DRAW_SCREEN_BOTTOM]
	|| !util_draw_screen[DRAW_SCREEN_TOP_RIGHT])
	{
		DEF_LOG_RESULT(C2D_CreateScreenTarget, false, DEF_ERR_OTHER);
		goto error_other;
	}

	util_draw_is_3d = _3d;
	return DEF_SUCCESS;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	error_other:
	util_draw_init = false;
	Draw_text_cache_destroy(util_draw_text_cache);
	util_draw_text_cache = NULL;
	if(util_draw_text_buf)
	{
		C2D_TextBufDelete(util_draw_text_buf);
		util_draw_text_buf = NULL;
	}
	C2D_Fini();
	C3D_Fini();
	Util_sync_destroy(&util_draw_need_refresh_mutex);
	return DEF_ERR_OTHER;
}

void Draw_exit(void)
{
	if(!util_draw_init)
		return;

	util_draw_init = false;
	for (uint32_t i = 0; i < 128; i++)
		Draw_free_texture(i);

	Draw_text_cache_destroy(util_draw_text_cache);
	util_draw_text_cache = NULL;
	if(util_draw_text_buf)
	{
		C2D_TextBufDelete(util_draw_text_buf);
		util_draw_text_buf = NULL;
	}

	//Without calling gspWaitForVBlank() twice before calling C3D_Fini(), it may hang in C3D_Fini().
	//Not sure why.
	gspWaitForVBlank();
	gspWaitForVBlank();
	C2D_Fini();
	C3D_Fini();
	gfxExit();
	Util_sync_destroy(&util_draw_need_refresh_mutex);
}

bool Draw_is_3d_mode(void)
{
	if(!util_draw_init)
		return false;
	else
		return util_draw_is_3d;
}

bool Draw_is_refresh_needed(void)
{
	bool is_needed = false;

	if(!util_draw_init)
		return false;

	Util_sync_lock(&util_draw_need_refresh_mutex, UINT64_MAX);
	is_needed = util_draw_is_refresh_needed;
	Util_sync_unlock(&util_draw_need_refresh_mutex);

	return is_needed;
}

void Draw_set_refresh_needed(bool is_refresh_needed)
{
	if(!util_draw_init)
		return;

	Util_sync_lock(&util_draw_need_refresh_mutex, UINT64_MAX);
	util_draw_is_refresh_needed = is_refresh_needed;
	Util_sync_unlock(&util_draw_need_refresh_mutex);
}

double Draw_query_frametime(void)
{
	if(!util_draw_init)
		return 0;
	else
		return util_draw_frametime;
}

double Draw_query_fps(void)
{
	if(!util_draw_init)
		return 0;
	else
		return util_draw_rendered_frames;
}

uint32_t Draw_texture_init(Draw_image_data* image, uint16_t tex_size_x, uint16_t tex_size_y, Raw_pixel color_format)
{
	GPU_TEXCOLOR color = GPU_RGBA8;

	if(!util_draw_init)
		goto not_inited;

	if(!image || tex_size_x == 0 || tex_size_y == 0 || (color_format != RAW_PIXEL_ABGR8888
	&& color_format != RAW_PIXEL_BGR888 && color_format != RAW_PIXEL_RGB565LE))
		goto invalid_arg;

	if(color_format == RAW_PIXEL_ABGR8888)
		color = GPU_RGBA8;
	else if(color_format == RAW_PIXEL_BGR888)
		color = GPU_RGB8;
	else if(color_format == RAW_PIXEL_RGB565LE)
		color = GPU_RGB565;

	image->subtex = (Tex3DS_SubTexture*)linearAlloc(sizeof(Tex3DS_SubTexture));
	image->c2d.tex = (C3D_Tex*)linearAlloc(sizeof(C3D_Tex));
	if(!image->subtex || !image->c2d.tex)
		goto out_of_linear_memory;

	if (!C3D_TexInit(image->c2d.tex, tex_size_x, tex_size_y, color))
	{
		DEF_LOG_RESULT(C3D_TexInit, false, DEF_ERR_OUT_OF_LINEAR_MEMORY);
		goto out_of_linear_memory;
	}

	image->c2d.subtex = image->subtex;
	C3D_TexSetFilter(image->c2d.tex, GPU_LINEAR, GPU_LINEAR);
	image->c2d.tex->border = 0x00FFFFFF;
	C3D_TexSetWrap(image->c2d.tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	return DEF_SUCCESS;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	out_of_linear_memory:
	free(image->subtex);
	free(image->c2d.tex);
	image->subtex = NULL;
	image->c2d.tex = NULL;
	return DEF_ERR_OUT_OF_LINEAR_MEMORY;
}

void Draw_texture_free(Draw_image_data* image)
{
	if(!util_draw_init)
		return;

	if(!image)
		return;

	if(image->c2d.tex)
	{
		free(image->c2d.tex->data);
		image->c2d.tex->data = NULL;
	}

	free(image->c2d.tex);
	free(image->subtex);
	image->c2d.tex = NULL;
	image->c2d.subtex = NULL;
	image->subtex = NULL;
}

uint32_t Draw_set_texture_data_direct(Draw_image_data* image, uint8_t* buf, uint16_t pic_width, uint16_t pic_height)
{
	uint8_t pixel_size = 0;
	int16_t copy_size = 0;
#if DEF_DRAW_DMA_ENABLE
	uint32_t dma_result = 0;
	Handle dma_handle = 0;
	DmaConfig dma_config;
#else
	uint32_t tex_offset = 0;
	uint32_t buffer_offset = 0;
#endif //DEF_DRAW_DMA_ENABLE

	if(!util_draw_init)
		goto not_inited;

	if(!image || !image->subtex || !image->c2d.tex || !buf || pic_width > DEF_DRAW_MAX_TEXTURE_SIZE || pic_width == 0
	|| pic_height > DEF_DRAW_MAX_TEXTURE_SIZE || pic_height == 0 || pic_width > image->c2d.tex->width || pic_height > image->c2d.tex->height
	|| (image->c2d.tex->fmt != GPU_RGBA8 && image->c2d.tex->fmt != GPU_RGB8 && image->c2d.tex->fmt != GPU_RGB565))
		goto invalid_arg;

	if(image->c2d.tex->fmt == GPU_RGBA8)
		pixel_size = 4;
	else if(image->c2d.tex->fmt == GPU_RGB8)
		pixel_size = 3;
	else if(image->c2d.tex->fmt == GPU_RGB565)
		pixel_size = 2;

	image->subtex->width = pic_width;
	image->subtex->height = pic_height;
	image->subtex->left = 0.0;
	image->subtex->top = 1.0;
	image->subtex->right = (pic_width / (float)image->c2d.tex->width);
	image->subtex->bottom = (1 - (pic_height / (float)image->c2d.tex->height));
	image->c2d.subtex = image->subtex;

	copy_size = pic_width * 8 * pixel_size;

#if DEF_DRAW_DMA_ENABLE
	dmaConfigInitDefault(&dma_config);

	//It should be DMACFG_USE_DST_CONFIG and dma_config.dstCfg instead of dma_config.srcCfg
	//as we want to set stride for texture buffer (but DMACFG_USE_DST_CONFIG and dstCfg didn't work).
	//Maybe library names it wrong or I misunderstand something.
	dma_config.flags |= DMACFG_USE_SRC_CONFIG;
	dma_config.srcCfg.allowedAlignments = (8 | 4 | 2 | 1);
	dma_config.srcCfg.burstSize = copy_size;
	dma_config.srcCfg.burstStride = (image->c2d.tex->width * pixel_size * 8);
	dma_config.srcCfg.transferSize = dma_config.srcCfg.burstSize;
	dma_config.srcCfg.transferStride = dma_config.srcCfg.burstStride;

	dma_result = svcStartInterProcessDma(&dma_handle, CUR_PROCESS_HANDLE, (uint32_t)image->c2d.tex->data,
	CUR_PROCESS_HANDLE, (uint32_t)buf, pic_width * pic_height * pixel_size, &dma_config);

	if(dma_result == DEF_SUCCESS)
		svcWaitSynchronization(dma_handle, INT64_MAX);

	svcCloseHandle(dma_handle);
#else
	for(uint32_t i = 0; i < pic_height / 8; i ++)
	{
		memcpy_asm(((uint8_t*)image->c2d.tex->data + tex_offset), buf + buffer_offset, copy_size);
		tex_offset += image->c2d.tex->width * pixel_size * 8;
		buffer_offset += copy_size;
	}
#endif //DEF_DRAW_DMA_ENABLE

	return DEF_SUCCESS;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;
}

uint32_t Draw_set_texture_data(Draw_image_data* image, uint8_t* buf, uint32_t pic_width, uint32_t pic_height, uint32_t width_offset, uint32_t height_offset)
{
	uint8_t pixel_size = 0;
	uint16_t increase_list_x[DEF_DRAW_MAX_TEXTURE_SIZE + 8]; //= { 4, 12, 4, 44, }
	uint16_t increase_list_y[DEF_DRAW_MAX_TEXTURE_SIZE + 8]; //= { 2, 6, 2, 22, 2, 6, 2, tex_size_x * 8 - 42, };
	uint16_t count[2] = { 0, 0, };
	uint32_t x_max = 0;
	uint32_t y_max = 0;
	uint32_t c3d_pos = 0;
	uint32_t c3d_offset = 0;

	if(!util_draw_init)
		goto not_inited;

	if(!image || !image->subtex || !image->c2d.tex || !buf || pic_width == 0 || pic_height == 0
	|| width_offset > pic_width || height_offset > pic_height || image->c2d.tex->width == 0 || image->c2d.tex->height == 0
	|| (image->c2d.tex->fmt != GPU_RGBA8 && image->c2d.tex->fmt != GPU_RGB8 && image->c2d.tex->fmt != GPU_RGB565))
		goto invalid_arg;

	if(image->c2d.tex->fmt == GPU_RGBA8)
		pixel_size = 4;
	else if(image->c2d.tex->fmt == GPU_RGB8)
		pixel_size = 3;
	else if(image->c2d.tex->fmt == GPU_RGB565)
		pixel_size = 2;

	for(uint16_t i = 0; i <= image->c2d.tex->width; i+=4)
	{
		increase_list_x[i] = 4 * pixel_size;
		increase_list_x[i + 1] = 12 * pixel_size;
		increase_list_x[i + 2] = 4 * pixel_size;
		increase_list_x[i + 3] = 44 * pixel_size;
	}
	for(uint16_t i = 0; i <= image->c2d.tex->height; i+=8)
	{
		increase_list_y[i] = 2 * pixel_size;
		increase_list_y[i + 1] = 6 * pixel_size;
		increase_list_y[i + 2] = 2 * pixel_size;
		increase_list_y[i + 3] = 22 * pixel_size;
		increase_list_y[i + 4] = 2 * pixel_size;
		increase_list_y[i + 5] = 6 * pixel_size;
		increase_list_y[i + 6] = 2 * pixel_size;
		increase_list_y[i + 7] = (image->c2d.tex->width * 8 - 42) * pixel_size;
	}

	y_max = pic_height - height_offset;
	x_max = pic_width - width_offset;
	if (image->c2d.tex->height < y_max)
		y_max = image->c2d.tex->height;
	if (image->c2d.tex->width < x_max)
		x_max = image->c2d.tex->width;

	image->subtex->width = (uint16_t)x_max;
	image->subtex->height = (uint16_t)y_max;
	image->subtex->left = 0.0;
	image->subtex->top = 1.0;
	image->subtex->right = (x_max / (float)image->c2d.tex->width);
	image->subtex->bottom = (1 - (y_max / (float)image->c2d.tex->height));
	image->c2d.subtex = image->subtex;

	if(pixel_size == 2)
	{
		for(uint32_t k = 0; k < y_max; k++)
		{
			for(uint32_t i = 0; i < x_max; i += 2)
			{
				memcpy_asm_4b(&(((uint8_t*)image->c2d.tex->data)[c3d_pos + c3d_offset]), &(buf[Draw_convert_to_pos(k + height_offset, i + width_offset, pic_height, pic_width, pixel_size)]));
				c3d_pos += increase_list_x[count[0]];
				count[0]++;
			}
			count[0] = 0;
			c3d_pos = 0;
			c3d_offset += increase_list_y[count[1]];
			count[1]++;
		}
	}
	else if(pixel_size == 3)
	{
		for(uint32_t k = 0; k < y_max; k++)
		{
			for(uint32_t i = 0; i < x_max; i += 2)
			{
				memcpy_asm_4b(&(((uint8_t*)image->c2d.tex->data)[c3d_pos + c3d_offset]), &(buf[Draw_convert_to_pos(k + height_offset, i + width_offset, pic_height, pic_width, pixel_size)]));
				memcpy(&(((uint8_t*)image->c2d.tex->data)[c3d_pos + c3d_offset + 4]), &(buf[Draw_convert_to_pos(k + height_offset, i + width_offset, pic_height, pic_width, pixel_size) + 4]), 2);
				c3d_pos += increase_list_x[count[0]];
				count[0]++;
			}
			count[0] = 0;
			c3d_pos = 0;
			c3d_offset += increase_list_y[count[1]];
			count[1]++;
		}
	}
	else if(pixel_size == 4)
	{
		for(uint32_t k = 0; k < y_max; k++)
		{
			for(uint32_t i = 0; i < x_max; i += 2)
			{
				memcpy_asm_4b(&(((uint8_t*)image->c2d.tex->data)[c3d_pos + c3d_offset]), &(buf[Draw_convert_to_pos(k + height_offset, i + width_offset, pic_height, pic_width, pixel_size)]));
				memcpy_asm_4b(&(((uint8_t*)image->c2d.tex->data)[c3d_pos + c3d_offset + 4]), &(buf[Draw_convert_to_pos(k + height_offset, i + width_offset, pic_height, pic_width, pixel_size) + 4]));
				c3d_pos += increase_list_x[count[0]];
				count[0]++;
			}
			count[0] = 0;
			c3d_pos = 0;
			c3d_offset += increase_list_y[count[1]];
			count[1]++;
		}
	}

	return DEF_SUCCESS;

	not_inited:
	return DEF_ERR_NOT_INITIALIZED;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;
}

void Draw_set_texture_filter(Draw_image_data* image, bool filter)
{
	if(!util_draw_init)
		return;

	if(!image || !image->c2d.tex)
		return;

	if(filter)
		C3D_TexSetFilter(image->c2d.tex, GPU_LINEAR, GPU_LINEAR);
	else
		C3D_TexSetFilter(image->c2d.tex, GPU_NEAREST, GPU_NEAREST);
}

Draw_image_data Draw_get_empty_image(void)
{
	return util_draw_empty_image;
}

void Draw_get_text_size(const char* text, float text_size_x, float text_size_y, double* out_text_size_x, double* out_text_size_y)
{
	float sx, sy;
	float used_x_max = 0;
	float total_y = 0;

	if(!util_draw_init || !text || !out_text_size_x || !out_text_size_y)
		return;

	if(text[0] == '\0')
	{
		*out_text_size_x = 0;
		*out_text_size_y = 0;
		return;
	}

	sx = text_size_x * 1.2f;
	sy = text_size_y * 1.2f;

	for(const char* p = text;;)
	{
		const char* nl = strchr(p, '\n');
		size_t len = nl ? (size_t)(nl - p) : strlen(p);
		float w, h;

		draw_measure_line(p, len, sx, sy, &w, &h);
		{
			float lh = fmaxf(h, 25.0f * sy);
			if(w > used_x_max)
				used_x_max = w;
			total_y += lh;
		}
		if(!nl)
			break;
		p = nl + 1;
	}

	*out_text_size_x = used_x_max;
	*out_text_size_y = total_y;
}

void Draw_c(const char* text, float x, float y, float text_size_x, float text_size_y, uint32_t abgr8888)
{
	Draw_internal(text, x, y, text_size_x, text_size_y, abgr8888, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_TOP, 0, 0, DRAW_BACKGROUND_NONE, NULL, DEF_DRAW_NO_COLOR);
}

void Draw(const Str_data* text, float x, float y, float text_size_x, float text_size_y, uint32_t abgr8888)
{
	if(!Util_str_has_data(text))
		return;

	Draw_internal(text->buffer, x, y, text_size_x, text_size_y, abgr8888, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_TOP, 0, 0, DRAW_BACKGROUND_NONE, NULL, DEF_DRAW_NO_COLOR);
}

void Draw_align_c(const char* text, float x, float y, float text_size_x, float text_size_y, uint32_t abgr8888, Draw_text_align_x x_align,
Draw_text_align_y y_align, float box_size_x, float box_size_y)
{
	Draw_internal(text, x, y, text_size_x, text_size_y, abgr8888, x_align, y_align, box_size_x, box_size_y, DRAW_BACKGROUND_NONE, NULL, DEF_DRAW_NO_COLOR);
}

void Draw_align(const Str_data* text, float x, float y, float text_size_x, float text_size_y, uint32_t abgr8888, Draw_text_align_x x_align,
Draw_text_align_y y_align, float box_size_x, float box_size_y)
{
	if(!Util_str_has_data(text))
		return;

	Draw_internal(text->buffer, x, y, text_size_x, text_size_y, abgr8888, x_align, y_align, box_size_x, box_size_y, DRAW_BACKGROUND_NONE, NULL, DEF_DRAW_NO_COLOR);
}

void Draw_with_background_c(const char* text, float x, float y, float text_size_x, float text_size_y, uint32_t abgr8888, Draw_text_align_x x_align,
Draw_text_align_y y_align, float box_size_x, float box_size_y, Draw_background texture_position, Draw_image_data* background_image, uint32_t texture_abgr8888)
{
	Draw_internal(text, x, y, text_size_x, text_size_y, abgr8888, x_align, y_align, box_size_x, box_size_y, texture_position, background_image, texture_abgr8888);
}

void Draw_with_background(const Str_data* text, float x, float y, float text_size_x, float text_size_y, uint32_t abgr8888, Draw_text_align_x x_align,
Draw_text_align_y y_align, float box_size_x, float box_size_y, Draw_background texture_position, Draw_image_data* background_image, uint32_t texture_abgr8888)
{
	if(!Util_str_has_data(text))
		return;

	Draw_internal(text->buffer, x, y, text_size_x, text_size_y, abgr8888, x_align, y_align, box_size_x, box_size_y, texture_position, background_image, texture_abgr8888);
}

uint32_t Draw_get_free_sheet_num(void)
{
	if(!util_draw_init)
		return UINT32_MAX;

	for(uint32_t i = 0; i < DEF_DRAW_MAX_NUM_OF_SPRITE_SHEETS; i++)
	{
		if(util_draw_sheet_texture_free[i])
			return i;
	}
	return UINT32_MAX;
}

uint32_t Draw_load_texture(const char* file_path, uint32_t sheet_map_num, C2D_Image return_image[], uint32_t start_num, uint32_t num_of_array)
{
	size_t num_of_images = 0;

	if(!file_path || sheet_map_num >= DEF_DRAW_MAX_NUM_OF_SPRITE_SHEETS || !return_image
	|| num_of_array == 0 || !util_draw_sheet_texture_free[sheet_map_num])
		goto invalid_arg;

	util_draw_sheet_texture[sheet_map_num] = C2D_SpriteSheetLoad(file_path);
	if (!util_draw_sheet_texture[sheet_map_num])
	{
		DEF_LOG_RESULT(C2D_SpriteSheetLoad, false, DEF_ERR_OTHER);
		DEF_LOG_FORMAT("Couldn't load texture file : %s", file_path);
		goto error_other;
	}

	num_of_images = C2D_SpriteSheetCount(util_draw_sheet_texture[sheet_map_num]);
	if (num_of_array < num_of_images)
		goto out_of_memory;

	for (uint32_t i = 0; i <= (num_of_array - 1); i++)
		return_image[start_num + i] = C2D_SpriteSheetGetImage(util_draw_sheet_texture[sheet_map_num], i);

	util_draw_sheet_texture_free[sheet_map_num] = false;
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	error_other:
	return DEF_ERR_OTHER;

	out_of_memory:
	return DEF_ERR_OUT_OF_MEMORY;
}

void Draw_free_texture(uint32_t sheet_map_num)
{
	if(!util_draw_init)
		return;

	if(sheet_map_num < DEF_DRAW_MAX_NUM_OF_SPRITE_SHEETS)
	{
		if (util_draw_sheet_texture[sheet_map_num])
		{
			C2D_SpriteSheetFree(util_draw_sheet_texture[sheet_map_num]);
			util_draw_sheet_texture[sheet_map_num] = NULL;
		}
		util_draw_sheet_texture_free[sheet_map_num] = true;
	}
}

void Draw_top_ui(bool is_eco, bool is_charging, uint8_t wifi_signal, uint8_t battery_level, const char* message)
{
	uint8_t max_wifi_signal = 0;
	Draw_image_data background = Draw_get_empty_image();
	Str_data temp = { 0, };

	if(!util_draw_init)
		return;

	max_wifi_signal = (DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(util_draw_wifi_icon_image) - 1);
	if(wifi_signal >= max_wifi_signal)
		wifi_signal = max_wifi_signal;

	if(battery_level > 100)
		battery_level = 100;

	Util_str_init(&temp);

	Draw_texture(&background, DEF_DRAW_BLACK, 0.0, 0.0, 400.0, 15.0);
	Draw_texture(&util_draw_wifi_icon_image[wifi_signal], DEF_DRAW_NO_COLOR, 360.0, 0.0, 15.0, 15.0);
	Draw_texture(&util_draw_battery_level_icon_image[battery_level / 5], DEF_DRAW_NO_COLOR, 315.0, 0.0, 30.0, 15.0);
	Draw_texture(&util_draw_eco_image[is_eco], DEF_DRAW_NO_COLOR, 345.0, 0.0, 15.0, 15.0);
	if (is_charging)
		Draw_texture(&util_draw_battery_charge_icon_image[0], DEF_DRAW_NO_COLOR, 295.0, 0.0, 20.0, 15.0);

	if(message)
		Draw_c(message, 0.0, 0.0, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, DEF_DRAW_GREEN);

	Util_str_format(&temp, "%" PRIi8, battery_level);
	Draw(&temp, 322.5, 1.25, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, DEF_DRAW_BLACK);

	Util_str_free(&temp);
}

void Draw_bot_ui(void)
{
	/* Removed: was main-menu “exit app” control on bottom screen. */
}

Draw_image_data* Draw_get_bot_ui_button(void)
{
	return &util_draw_bot_ui;
}

void Draw_texture(Draw_image_data* image, uint32_t abgr8888, float x, float y, float x_size, float y_size)
{
	Draw_texture_with_rotation(image, abgr8888, x, y, x_size, y_size, 0, 0, 0);
}

void Draw_texture_with_rotation(Draw_image_data* image, uint32_t abgr8888, float x, float y, float x_size, float y_size, float angle, float center_x, float center_y)
{
	if(!util_draw_init)
		return;

	if(!image || !image->c2d.tex)
		return;

	image->x = x;
	image->y = y;
	image->x_size = x_size;
	image->y_size = y_size;
	Draw_texture_internal(image->c2d, abgr8888, x, y, x_size, y_size, angle, center_x, center_y);
}

void Draw_line(float x_0, float y_0, uint32_t abgr8888_0, float x_1, float y_1, uint32_t abgr8888_1, float width)
{
	if(!util_draw_init)
		return;

	C2D_DrawLine(x_0, y_0, abgr8888_0, x_1, y_1, abgr8888_1, width, 0);
}

void Draw_debug_info(bool is_night, uint32_t free_ram, uint32_t free_linear_ram)
{
	uint32_t color = DEF_DRAW_BLACK;
	Draw_image_data background = Draw_get_empty_image();
	Str_data temp = { 0, };
	//Reduce stack usage.
	static Hid_info key = { 0, };

	if(!util_draw_init)
		return;

	Util_hid_query_key_state(&key);
	Util_str_init(&temp);

	if (is_night)
		color = DEF_DRAW_WHITE;

	Util_str_format(&temp, "A:%s (%" PRIu16 ", %" PRIu32 "ms) B:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.a.state),
	key.a.click_count, key.a.held_ms, Short_hid_state_get_name((Short_hid_state)key.b.state), key.b.click_count, key.b.held_ms);
	Draw_with_background(&temp, 0, 40, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "X:%s (%" PRIu16 ", %" PRIu32 "ms) Y:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.x.state),
	key.x.click_count, key.x.held_ms, Short_hid_state_get_name((Short_hid_state)key.y.state), key.y.click_count, key.y.held_ms);
	Draw_with_background(&temp, 0, 50, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "L:%s (%" PRIu16 ", %" PRIu32 "ms) R:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.l.state),
	key.l.click_count, key.l.held_ms, Short_hid_state_get_name((Short_hid_state)key.r.state), key.r.click_count, key.r.held_ms);
	Draw_with_background(&temp, 0, 60, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "ZL:%s (%" PRIu16 ", %" PRIu32 "ms) ZR:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.zl.state),
	key.zl.click_count, key.zl.held_ms, Short_hid_state_get_name((Short_hid_state)key.zr.state), key.zr.click_count, key.zr.held_ms);
	Draw_with_background(&temp, 0, 70, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "C↓:%s (%" PRIu16 ", %" PRIu32 "ms) C→:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.c_down.state),
	key.c_down.click_count, key.c_down.held_ms, Short_hid_state_get_name((Short_hid_state)key.c_right.state), key.c_right.click_count, key.c_right.held_ms);
	Draw_with_background(&temp, 0, 80, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "C↑:%s (%" PRIu16 ", %" PRIu32 "ms) C←:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.c_up.state),
	key.c_up.click_count, key.c_up.held_ms, Short_hid_state_get_name((Short_hid_state)key.c_left.state), key.c_left.click_count, key.c_left.held_ms);
	Draw_with_background(&temp, 0, 90, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "D↓:%s (%" PRIu16 ", %" PRIu32 "ms) D→:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.d_down.state),
	key.d_down.click_count, key.d_down.held_ms, Short_hid_state_get_name((Short_hid_state)key.d_right.state), key.d_right.click_count, key.d_right.held_ms);
	Draw_with_background(&temp, 0, 100, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "D↑:%s (%" PRIu16 ", %" PRIu32 "ms) D←:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.d_up.state),
	key.d_up.click_count, key.d_up.held_ms, Short_hid_state_get_name((Short_hid_state)key.d_left.state), key.d_left.click_count, key.d_left.held_ms);
	Draw_with_background(&temp, 0, 110, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "CS↓:%s (%" PRIu16 ", %" PRIu32 "ms) CS→:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.cs_down.state),
	key.cs_down.click_count, key.cs_down.held_ms, Short_hid_state_get_name((Short_hid_state)key.cs_right.state), key.cs_right.click_count, key.cs_right.held_ms);
	Draw_with_background(&temp, 0, 120, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "CS↑:%s (%" PRIu16 ", %" PRIu32 "ms) CS←:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.cs_up.state),
	key.cs_up.click_count, key.cs_up.held_ms, Short_hid_state_get_name((Short_hid_state)key.cs_left.state), key.cs_left.click_count, key.cs_left.held_ms);
	Draw_with_background(&temp, 0, 130, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "START:%s (%" PRIu16 ", %" PRIu32 "ms) SELECT:%s (%" PRIu16 ", %" PRIu32 "ms)", Short_hid_state_get_name((Short_hid_state)key.start.state),
	key.start.click_count, key.start.held_ms, Short_hid_state_get_name((Short_hid_state)key.select.state), key.select.click_count, key.select.held_ms);
	Draw_with_background(&temp, 0, 140, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "TOUCH:%s (%" PRIu16 ", %" PRIu32 "ms) XY:%" PRIi16 ", %" PRIi16, Short_hid_state_get_name((Short_hid_state)key.touch.state),
	key.touch.click_count, key.touch.held_ms, key.touch_x, key.touch_y);
	Draw_with_background(&temp, 0, 150, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	//%f expects double.
	Util_str_format(&temp, "CPU:%.3fms GPU:%.3fms", (double)C3D_GetProcessingTime(), (double)C3D_GetDrawingTime());
	Draw_with_background(&temp, 0, 160, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "Frametime:%.4fms", util_draw_frametime);
	Draw_with_background(&temp, 0, 170, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "RAM:%.3fMB", (free_ram / 1000.0 / 1000.0));
	Draw_with_background(&temp, 0, 180, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "Linear RAM:%.3fMB", (free_linear_ram / 1000.0 / 1000.0));
	Draw_with_background(&temp, 0, 190, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_format(&temp, "Watch:%" PRIu32 "/%" PRIu32 "(%.1f%%)", Util_watch_get_total_usage(), DEF_WATCH_MAX_VARIABLES, ((double)Util_watch_get_total_usage() / DEF_WATCH_MAX_VARIABLES * 100));
	Draw_with_background(&temp, 0, 200, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, color, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_CENTER, 300, 10, DRAW_BACKGROUND_UNDER_TEXT, &background, DEF_DRAW_WEAK_BLUE);

	Util_str_free(&temp);
}

void Draw_frame_ready(void)
{
	if(!util_draw_init)
		return;

	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
}

void Draw_screen_ready(Draw_screen screen, uint32_t abgr8888)
{
	if(!util_draw_init)
		return;

	if (screen <= DRAW_SCREEN_INVALID || screen >= DRAW_SCREEN_MAX)
		return;

	C2D_TargetClear(util_draw_screen[screen], abgr8888);
	C2D_SceneBegin(util_draw_screen[screen]);
}

void Draw_apply_draw(void)
{
	if(!util_draw_init)
		return;

	/* Keep flags=0: flush the whole linear heap, including uploaded video textures,
	 * before GPU execution. Texture upload paths rely on this shared flush. */
	C3D_FrameEnd(0);
	osTickCounterUpdate(&util_draw_frame_time_stopwatch);
	util_draw_frametime = osTickCounterRead(&util_draw_frame_time_stopwatch);

	util_draw_rendered_frames_cache++;
	if(osGetTime() >= util_draw_reset_fps_counter_time)
	{
		util_draw_rendered_frames = util_draw_rendered_frames_cache;
		util_draw_rendered_frames_cache = 0;
		util_draw_reset_fps_counter_time = osGetTime() + 1000;
	}
}

static uint32_t Draw_convert_to_pos(uint32_t height, uint32_t width, uint32_t img_height, uint32_t img_width, uint8_t pixel_size)
{
	(void)img_height;
	uint32_t pos = img_width * height;
	if(pos == 0)
		pos = img_width;

	pos -= (img_width - width) - img_width;
	return pos * pixel_size;
}

static void Draw_internal(const char* text, float x, float y, float text_size_x, float text_size_y, uint32_t abgr8888, Draw_text_align_x x_align,
Draw_text_align_y y_align, float box_size_x, float box_size_y, Draw_background texture_position, void* background_image, uint32_t texture_abgr8888)
{
	const bool simple_layout = (x_align == DRAW_X_ALIGN_LEFT && y_align == DRAW_Y_ALIGN_TOP && texture_position == DRAW_BACKGROUND_NONE);
	const float original_x = x;
	const float original_y = y;
	float sx, sy;
	float* x_start = NULL;
	uint32_t line_count_max = 1;
	const char* scan;

	if(!util_draw_init)
		return;

	if(!text || x_align <= DRAW_X_ALIGN_INVALID || x_align >= DRAW_X_ALIGN_MAX || y_align <= DRAW_Y_ALIGN_INVALID || y_align >= DRAW_Y_ALIGN_MAX
	|| texture_position <= DRAW_BACKGROUND_INVALID || texture_position >= DRAW_BACKGROUND_MAX)
		return;

	if(text[0] == '\0')
		return;

	for(scan = text; *scan != '\0'; scan++)
	{
		if(*scan == '\n')
			line_count_max++;
	}

	sx = text_size_x * 1.2f;
	sy = text_size_y * 1.2f;

	if(!simple_layout)
	{
		uint32_t li = 0;
		float used_x_max = 0;
		float total_h = 0;
		const char* q = text;
		Draw_image_data* image_data_pointer = NULL;
		float x_min = original_x;

		x_start = (float*)malloc(sizeof(float) * line_count_max);
		if(!x_start)
			return;

		for(;;)
		{
			const char* nl = strchr(q, '\n');
			size_t len = nl ? (size_t)(nl - q) : strlen(q);
			float w, h;
			float lh;

			draw_measure_line(q, len, sx, sy, &w, &h);
			lh = fmaxf(h, 25.0f * sy);
			if(w > used_x_max)
				used_x_max = w;
			total_h += lh;

			if(x_align == DRAW_X_ALIGN_CENTER)
				x_start[li] = ((box_size_x - w) / 2.0f) + original_x;
			else if(x_align == DRAW_X_ALIGN_RIGHT)
				x_start[li] = (box_size_x - w) + original_x;
			else
				x_start[li] = original_x;

			li++;
			if(!nl)
				break;
			q = nl + 1;
		}

		if(y_align == DRAW_Y_ALIGN_CENTER)
			y = ((box_size_y - total_h) / 2.0f) + original_y;
		else if(y_align == DRAW_Y_ALIGN_BOTTOM)
			y = (box_size_y - total_h) + original_y;

		if(x_align == DRAW_X_ALIGN_CENTER || x_align == DRAW_X_ALIGN_RIGHT)
		{
			x = x_start[0];
			x_min = x_start[0];
			for(uint32_t i = 1; i < li; i++)
			{
				if(x_min > x_start[i])
					x_min = x_start[i];
			}
		}
		else
		{
			x = original_x;
			x_min = original_x;
		}

		image_data_pointer = (Draw_image_data*)background_image;
		if(texture_position == DRAW_BACKGROUND_ENTIRE_BOX)
			Draw_texture(image_data_pointer, texture_abgr8888, original_x, original_y, box_size_x, box_size_y);
		else if(texture_position == DRAW_BACKGROUND_UNDER_TEXT)
			Draw_texture(image_data_pointer, texture_abgr8888, x_min, y, used_x_max, total_h);
	}

	{
		uint32_t line_idx = 0;
		const char* q = text;
		float draw_x = original_x;

		if(!simple_layout && (x_align == DRAW_X_ALIGN_CENTER || x_align == DRAW_X_ALIGN_RIGHT))
			draw_x = x_start[0];

		for(;;)
		{
			const char* nl = strchr(q, '\n');
			size_t len = nl ? (size_t)(nl - q) : strlen(q);
			float w_line, h;

			draw_measure_line(q, len, sx, sy, &w_line, &h);
			(void)w_line;
			draw_line_c2d(q, len, draw_x, y, 0.5f, sx, sy, abgr8888);

			y += fmaxf(h, 25.0f * sy);

			if(!nl)
				break;
			q = nl + 1;
			line_idx++;
			if(!simple_layout && (x_align == DRAW_X_ALIGN_CENTER || x_align == DRAW_X_ALIGN_RIGHT))
				draw_x = x_start[line_idx];
			else
				draw_x = original_x;
		}
	}

	free(x_start);
}

static void Draw_texture_internal(C2D_Image image, uint32_t abgr8888, float x, float y, float x_size, float y_size, float angle, float center_x, float center_y)
{
	C2D_ImageTint tint = { 0, };
	C2D_DrawParams c2d_parameter =
	{
		{
			x,
			y,
			x_size,
			y_size
		},
		{
			center_x,
			center_y
		},
		0.0f,
		angle
	};

	if(!util_draw_init)
		return;

	if(!image.tex || !image.subtex || x_size <= 0 || y_size <= 0)
		return;

	if(abgr8888 == DEF_DRAW_NO_COLOR)
		C2D_DrawImage(image, &c2d_parameter, NULL);
	else
	{
		C2D_PlainImageTint(&tint, abgr8888, true);
		C2D_DrawImage(image, &c2d_parameter, &tint);
	}
}
