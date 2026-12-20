#if !defined(DEF_VID_SETTINGS_HPP)
#define DEF_VID_SETTINGS_HPP

#include <stdint.h>
#include "vid_subtitle.h"

#define VID_FIXED_RESTART_PLAYBACK_THRESHOLD		(uint16_t)(24)

/* File browser top level: TF root vs sdmc:/movies（若不存在则尝试旧名 sdmc:/movie）。 */
#define VID_FS_BROWSER_ROOT_MOVIE					(uint8_t)(0)
#define VID_FS_BROWSER_ROOT_TF						(uint8_t)(1)

/** Texture filter mode (vid_settings.txt <20>; <0> remains legacy “not nearest” for old parsers). */
#define VID_TEX_FILTER_BILINEAR						((uint8_t)0)
#define VID_TEX_FILTER_NEAREST						((uint8_t)1)
#define VID_TEX_FILTER_AUTO							((uint8_t)2)

/** Top-screen scale: pixel-perfect 1:1 (2D + size rules) vs aspect fit (default). <21> in vid_settings.txt */
#define VID_SCALE_PIXEL_PERFECT						((uint8_t)0)
#define VID_SCALE_FIT								((uint8_t)1)

/* Signed horizontal pixels per physical eye. Positive brings text forward. */
enum { VID_SUB_DEPTH_MIN = -2, VID_SUB_DEPTH_DEFAULT = 1, VID_SUB_DEPTH_MAX = 2 };

typedef struct
{
	//UI and playback preferences.
	bool auto_dim_5s;
	uint8_t fs_browser_root_mode;	/* VID_FS_BROWSER_ROOT_MOVIE or VID_FS_BROWSER_ROOT_TF */
	bool    osd;			/* true = full bottom-screen info (codec/cpu/fps/thumb…); false = progress+time+seek+chrome buttons only */
	uint8_t texture_filter_mode;	/* VID_TEX_FILTER_BILINEAR / NEAREST / AUTO */
	uint8_t video_scale_mode;		/* VID_SCALE_PIXEL_PERFECT / VID_SCALE_FIT */
	uint8_t seek_duration;
	VidSubPrefs subtitles;
	int8_t subtitle_depth; /* display only, independent of video eye order */
	uint8_t font_choice;
	bool sarasa;            /* Font source, independent of the saved system region. */
	uint8_t skin;				/* VID_SKIN_*, vid_skin.h */
	uint8_t pad_turn;			/* VID_TURN_*, vid_skin.h */
	bool seek_exact;			/* true = start exactly at the chosen time; false (default) = at the keyframe before it. */
	uint16_t volume;			/* NDSP output volume, 0–100; queued PCM remains unscaled. */
	uint8_t audio_track;		/* Preferred audio index, 0–3; applied on the next explicit file open. */

	//Preferences for future opens and eye order.
	bool disable_audio;
	bool disable_video;
	bool use_hw_decoding;
	uint8_t use_hw_color_conversion;	//VID_HW_CONV_CPU/Y2R_X2/NEON_Y2R
	bool use_multi_threaded_decoding;
	bool sbs_swap_eyes;
	bool mono_right_eye; /* 2D uses the logical eye after swap. Default is left. */

} VidSettings;

// Only the input thread edits preferences after boot. Readers get copies.
VidSettings Vid_settings_read(void);
void Vid_settings_apply(VidSettings next);

uint8_t  Vid_get_default_num_of_threads(void);
void     Vid_init_settings(void);
uint32_t Vid_load_settings(void);
uint32_t Vid_save_settings(void);
void     Vid_log_settings(void);

#endif //!defined(DEF_VID_SETTINGS_HPP)
