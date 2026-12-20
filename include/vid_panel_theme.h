#pragma once

#include <citro2d.h>

/*
 * 两条规则：
 *   1. 亮 = 你现在的位置。选中的行、当前标签、已经播过的刻度是亮的，其余是灰的；没有底色块和分隔线。
 *   2. 红 = 影片现在的位置，只有这一个意思。
 * 有大小的东西（时间、音量、列表位置）都画成同一种刻度。
 */

/* 系统字体字号（C2D scale，行高 30 px）；大号时间用 vid_numerals */
#define VP_FONT_TITLE  0.60f
#define VP_FONT_BODY   0.54f
#define VP_FONT_SMALL  0.45f
#define VP_FONT_HINT   0.40f

#define VP_TEXT_BUF_CHARS   4096

#define VP_COL_BG       C2D_Color32(0x00, 0x00, 0x00, 0xFF) /* 与边框连成一片 */
#define VP_COL_PRESSED  C2D_Color32(0x24, 0x24, 0x24, 0xFF) /* 仅按下的瞬间 */
#define VP_COL_LINE     C2D_Color32(0x40, 0x40, 0x40, 0xFF) /* 未点亮的刻度 */
#define VP_COL_FAINT    C2D_Color32(0x7C, 0x7C, 0x7C, 0xFF) /* 按键提示、扩展名 */
#define VP_COL_DIM      C2D_Color32(0xA0, 0xA0, 0xA0, 0xFF)
#define VP_COL_TEXT     C2D_Color32(0xF5, 0xF4, 0xF0, 0xFF)
#define VP_COL_ACCENT   C2D_Color32(0xFF, 0x57, 0x38, 0xFF)
