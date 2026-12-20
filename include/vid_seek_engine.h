#if !defined(DEF_VID_SEEK_ENGINE_H)
#define DEF_VID_SEEK_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

/* HID owns previews. A commit updates a single target, the decoder takes a
 * copy before demux. Changes during cleanup are retried after 100 ms. */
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
//User is dragging; the UI converts its touch geometry to milliseconds.
void VidSeekEngine_on_bar_drag(double pos_ms);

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

#endif //!defined(DEF_VID_SEEK_ENGINE_H)
