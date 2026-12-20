#if !defined(DEF_VID_HID_MACROS_H)
#define DEF_VID_HID_MACROS_H

#include <stdlib.h>

#include "system/util/hid_types.h"
#include "vid_seekbar.h"

/** 左右同时：两侧均物理按住，或同一帧两侧均为刚按下 — seek/亮底/息屏计时均不响应。 */
#define VID_HID_LR_BOTH_BLOCK_SEEK(k) \
	((bool)((DEF_HID_PHY_HE((k).d_left) && DEF_HID_PHY_HE((k).d_right)) \
	|| (DEF_HID_PHY_PR((k).d_left) && DEF_HID_PHY_PR((k).d_right))))

#define VID_HID_ENTER_FULL_CFM(k)						(bool)(DEF_HID_PR_EM((k).select, 1) || DEF_HID_HD((k).select))
#define VID_HID_TOGGLE_PLAYBACK_CFM(k)					(bool)(DEF_HID_PR_EM((k).a, 1) || DEF_HID_HD((k).a))
#define VID_HID_ABORT_PLAYBACK_CFM(k)					(bool)(DEF_HID_PR_EM((k).b, 1) || DEF_HID_HD((k).b))
#define VID_HID_PANEL_GO_FILES_CFM(k)					(bool)(DEF_HID_PR_EM((k).x, 1) || DEF_HID_HD((k).x))
#define VID_HID_PANEL_GO_SETTING_CFM(k)					(bool)(DEF_HID_PR_EM((k).start, 1) || DEF_HID_HD((k).start))
#define VID_HID_PANEL_QUICK_MENU_CFM(k)					(bool)(DEF_HID_PR_EM((k).y, 1) || DEF_HID_HD((k).y))
#define VID_HID_SEEK_BAR_SEL(k)							(bool)(DEF_HID_PHY_PR((k).touch) && VidSeekBar_hit_test((k).touch_x, (k).touch_y))
#define VID_HID_SEEK_BAR_PRE_CFM(k, locks)						(bool)(VID_HID_SEEK_BAR_SEL((k)) || (DEF_HID_PHY_HE((k).touch) && (locks).seek_bar_selected))
#define VID_HID_SEEK_BAR_CFM(k, locks)							(bool)(DEF_HID_PHY_RE((k).touch) && (locks).seek_bar_selected)
#define VID_HID_FULL_EXIT_CFM(k)						(bool)(DEF_HID_PR_EM((k).select, 1) || DEF_HID_HD((k).select) || DEF_HID_PR_EM((k).touch, 1) || DEF_HID_HD((k).touch))
#define VID_HID_FULL_TOGGLE_PLAYBACK_CFM(k)				(bool)(DEF_HID_PR_EM((k).a, 1) || DEF_HID_HD((k).a))

#endif
