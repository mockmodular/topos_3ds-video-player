#if !defined(DEF_VID_TEXTURE_HPP)
#define DEF_VID_TEXTURE_HPP

#include <stdbool.h>
#include <stdint.h>

#include "vid_state.h"
#include "system/util/converter_types.h"

uint32_t Vid_get_min_texture_size(uint32_t width_or_height);
void     Vid_large_texture_free(Large_image* large_image_data);
void     Vid_large_texture_set_filter(Large_image* large_image_data, bool filter);
void     Vid_large_texture_crop(Large_image* large_image_data, uint32_t width, uint32_t height);
uint32_t Vid_large_texture_init(Large_image* large_image_data, uint32_t width, uint32_t height, Raw_pixel color_format, bool zero_initialize);
uint32_t Vid_large_texture_set_data(Large_image* large_image_data, uint8_t* raw_image, uint32_t width, uint32_t height, bool use_direct);
void     Vid_large_texture_draw(Large_image* large_image_data, double x_offset, double y_offset, double pic_width, double pic_height);

uint32_t Vid_textures_init(void);
void Vid_textures_exit(void);
bool Vid_textures_lock(uint64_t timeout);
void Vid_textures_unlock(void);
void Vid_textures_reset_locked(void);
bool Vid_textures_allocate(uint8_t tracks, bool sbs, const Media_v_info *video);
bool Vid_textures_stereo(void);
// Borrow only the converter's reserved slot or a slot protected by the renderer lock.
Large_image *Vid_texture_slot(uint8_t slot, uint8_t eye);
#endif
