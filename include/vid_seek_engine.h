#if !defined(DEF_VID_SEEK_ENGINE_H)
#define DEF_VID_SEEK_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

/* HID owns previews. A commit updates a single target, the decoder takes a
 * copy before demux. Changes during cleanup are retried after 100 ms. */
void VidSeekEngine_init(void);
void VidSeekEngine_reset(void);
bool VidSeekEngine_take(double *target);
void VidSeekEngine_retry(void);
void VidSeekEngine_select_bar(bool selected);
bool VidSeekEngine_bar_selected(void);

typedef struct
{
	double	display_pos_ms;
	double	duration_ms;
	bool	is_seeking;
	bool	is_drag_active; /* seek_bar.selected 或键盘左右预览中 */
} VidSeekEngineView;

//──UI → Engine────────────────────────────────────────────────────────────────
//User is dragging; touch_x is the raw touch pixel X coordinate.
void VidSeekEngine_on_bar_drag(int16_t touch_x);

//User released the bar; commit the previewed position as the seek target.
void VidSeekEngine_on_bar_commit(void);


void VidSeekEngine_on_kbd_lr_preview_fwd(void);
void VidSeekEngine_on_kbd_lr_preview_back(void);
/** 松手提交键盘/摇杆预览；返回 true 表示已写入 seek_pos 并入队 seek（用于全屏仅在真实 seek 后退出）。 */
bool VidSeekEngine_on_kbd_lr_release(void);
void VidSeekEngine_cancel_kbd_preview(void);

/* Skins: any position, shown like a drag until it is committed or cancelled.
 * false = no seek possible now, nothing was changed. */
bool VidSeekEngine_preview_to(double pos_ms);
bool VidSeekEngine_preview_commit(void);

//──Engine → UI────────────────────────────────────────────────────────────────
//Returns the current display state; safe to call every frame from the draw path.
VidSeekEngineView VidSeekEngine_get_view(void);

/* 结束 playback_not_started：H.264 硬解由 Vid_main 首帧翻帧后调用；其他视频和音频在初始化完成后调用。 */
void VidSeekEngine_mark_playback_started(void);

/* 入队 DECODE_THREAD_PLAY_REQUEST 之前调用：运行时唯一把 playback_not_started 置回 true。 */
void VidSeekEngine_mark_playback_not_started(void);

#endif //!defined(DEF_VID_SEEK_ENGINE_H)
