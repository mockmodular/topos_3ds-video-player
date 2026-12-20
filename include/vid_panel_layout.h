#pragma once

/*
 * 3DS 下屏 (320×240) 三面板 UI 几何常量（black 主题；classic 的在 vid_classic.c）。绘制与触摸命中共用，坐标不散落。
 *
 *   0   ┌ 标题行 ─────────────────────────┐
 *  34   │ 内容：7 行文件 / 7 行设置 / 播放  │
 * 206   ├ 底部标签：files  player  settings ┤
 * 240   └──────────────────────────────────┘
 */

#define VP_SCREEN_W 320
#define VP_SCREEN_H 240

#define VP_MARGIN      20                       /* 文字、刻度左右留白 */
#define VP_RIGHT       (VP_SCREEN_W - VP_MARGIN)
#define VP_HEADER_H    34
#define VP_HEADER_CY   18
#define VP_HEADER_BACK_W 160                    /* 标题行左侧：返回上一级 */

/* ── 底部标签（三个面板位置固定） ── */
#define VP_TAB_Y       206
#define VP_TAB_CY      224
#define VP_TAB_SPLIT_1 106
#define VP_TAB_SPLIT_2 214

/* ── 文件列表的滚动刻度：触摸列宽，只画短刻度 ── */
#define VP_SCROLLBAR_X   308
#define VP_SCROLLBAR_W   (VP_SCREEN_W - VP_SCROLLBAR_X)
#define VP_SCROLL_TICK_X 311
#define VP_SCROLL_TICK_W 4
#define VP_SCROLL_TICK_STEP 4
#define VP_SCROLL_THRESH 4

/* 行左侧的指针：白 = 光标，红 = 正在播放 */
#define VP_CURSOR_X      9
#define VP_CURSOR_W      2
#define VP_CURSOR_H      14

/* ── Files 面板 ── */
#define VP_LIST_Y       VP_HEADER_H
#define VP_ROW_H        24
#define VP_VISIBLE_ROWS 7
#define VP_LIST_CONTENT_BOT (VP_LIST_Y + VP_VISIBLE_ROWS * VP_ROW_H)
#define VP_LIST_EXT_X   300                     /* 扩展名 / 箭头右缘 */
#define VP_LIST_NAME_RIGHT 260

/* 文件列表触控闪反馈（毫秒） */
#define VP_FLASH_MS_PRESS 100u
#define VP_FLASH_MS_TAP   200u

/* ── Player 面板 ── */
#define VP_PLAYER_TITLE_CY     26
#define VP_PLAYER_META_CY      47
#define VP_PLAYER_TIME_X       22               /* 与上下文字的左边看齐 */
#define VP_PLAYER_TIME_Y       80               /* 大号数字顶边，高 VID_NUMERAL_CAP */
#define VP_PLAYER_PLAY_X       273              /* 播放、暂停图形（与数字同一笔画），右边看齐 VP_RIGHT */
#define VP_PLAYER_PAUSE_X      279
#define VP_PLAYER_SUB_CY       191              /* 刻度下方一行 */
#define VP_PLAYER_PLAY_HIT_X   244
#define VP_PLAYER_PLAY_HIT_Y   68
#define VP_PLAYER_PLAY_HIT_H   68

/* ui mod 开启：标题上移，中间让给诊断信息，播放键移到进度条下方正中 */
#define VP_PLAYER_MOD_TITLE_CY 16
#define VP_PLAYER_MOD_PLAY_X   154
#define VP_PLAYER_MOD_PLAY_HIT_X 120
#define VP_PLAYER_MOD_PLAY_HIT_W 80

#define VP_PLAYER_STATUS_Y     30               /* ui mod 信息区首行 */

/* ── 时间刻度 ── */
#define VP_PROGRESS_Y       171                 /* 刻度底边，刻度向上长 */
#define VP_TICK_MINOR       6
#define VP_TICK_MAJOR       12
#define VP_NEEDLE_TOP       20                  /* 指针：底边以上 / 以下 */
#define VP_NEEDLE_BOTTOM    5
#define VP_PROGRESS_X_MIN   VP_MARGIN
#define VP_PROGRESS_X_MAX   VP_RIGHT
#define VP_PROGRESS_TOTAL_W (VP_PROGRESS_X_MAX - VP_PROGRESS_X_MIN)
/* 触摸区比画出来的线大；左右多出的部分按两端处理 */
#define VP_PROGRESS_HIT_TOP   146
#define VP_PROGRESS_HIT_H     34
#define VP_PROGRESS_HIT_SLOP  12

static inline int vp_progress_hit(int px, int py)
{
    return (px >= VP_PROGRESS_X_MIN - VP_PROGRESS_HIT_SLOP
         && px <= VP_PROGRESS_X_MAX + VP_PROGRESS_HIT_SLOP
         && py >= VP_PROGRESS_HIT_TOP
         && py < VP_PROGRESS_HIT_TOP + VP_PROGRESS_HIT_H);
}

/* Convert a touch X pixel to a screen X on the bar (clamped) */
static inline int vp_progress_seek_x(int px)
{
    if (px < VP_PROGRESS_X_MIN) return VP_PROGRESS_X_MIN;
    if (px > VP_PROGRESS_X_MAX) return VP_PROGRESS_X_MAX;
    return px;
}

/* ── 整页提示（打开失败 / 软件信息）：两行字，底部一个 ok ── */
#define VP_NOTE_CY        100
#define VP_NOTE_SUB_CY    124

/* ── Settings 面板：7 行（每页都不超过，所以不滚动）+ 一行说明 ── */
#define VP_SET_Y             VP_HEADER_H
#define VP_SET_ROW_H         21
#define VP_SET_HINT_CY       196
#define VP_SET_CHEVRON_X     297                 /* 打开一页的箭头 */
#define VP_SET_SUMMARY_RIGHT 288
#define VP_SET_OPTION_GAP    14.0f

#define VP_SET_SLIDER_X      152
#define VP_SET_SLIDER_W      104                 /* VP_SCALE_STEP 的整数倍 */
#define VP_SCALE_STEP        4
#define VP_SET_SLIDER_SLOP   10
