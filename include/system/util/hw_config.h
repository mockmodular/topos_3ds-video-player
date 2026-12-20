#if !defined(DEF_HW_CONFIG_H)
#define DEF_HW_CONFIG_H
#include <stdbool.h>
#include <stdint.h>
#include "system/util/hw_config_types.h"

/**
 * @brief Set screen state (ON or OFF).
 * @param top_screen (in) When true, top screen's state will be set.
 * @param bottom_screen (in) When true, bottom screen's state will be set.
 * @param state (in) When true, screen will be turned on.
 * @return On success DEF_SUCCESS, on failure DEF_ERR_* or Nintendo API's error.
 * @warning Thread dangerous (untested).
*/
uint32_t Util_hw_config_set_screen_state(bool top_screen, bool bottom_screen, bool state);

#endif //!defined(DEF_HW_CONFIG_H)
