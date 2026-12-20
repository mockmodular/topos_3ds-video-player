#if !defined(DEF_VID_SCREEN_HPP)
#define DEF_VID_SCREEN_HPP

#include <stdbool.h>
#include <stdint.h>

/** 读 Sem：底屏亮=true / 息=false（唯一真相 `Sem_config.is_bottom_lcd_on`）。 */
bool Vid_bottom_lcd_lit(void);
/** Player 且底屏息：上屏铺纯黑（观影）；其余面板恒 false。 */
bool Vid_player_top_should_fill_black(void);

/** 唯一开关写 true：亮底。 */
void Vid_exit_full_screen(void);
/** Player：翻转该开关（Select / 空白区）。 */
void Vid_toggle_bottom_lcd_player(void);
/** 设置里自动息屏开启时：Player 亮底约 5s 无操作 → Sem_set_bottom_lcd(false)。 */
void Vid_control_full_screen(void);

#endif //!defined(DEF_VID_SCREEN_HPP)
