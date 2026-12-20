//Includes.
#include "video_player.h"
#include "vid_state.h"
#include "vid_texture.h"
#include "vid_screen.h"
#include "vid_sync.h"
#include "vid_worker.h"
#include "vid_draw.h"
#include "vid_seekbar.h"
#include "vid_seek_engine.h"

#include <inttypes.h>
#include <math.h>
#include <malloc.h>
#include <libavutil/cpu.h>

#include "system/draw/draw.h"
#include "system/font.h"
#include "system/sem.h"
#include "system/util/converter.h"
#include "system/util/err.h"
#include "system/util/hw_config.h"
#include "system/util/log.h"
#include "system/util/watch.h"
#include "vid_panel.h"
#include "vid_skin.h"
#include "vid_watch.h"


//Code.
void Vid_main(void)
{
	uint32_t back_color = DEF_DRAW_WHITE;
	uint64_t current_ts = osGetTime();
	uint8_t image_index[EYE_MAX] = { 0, };
	uint8_t released_draw_index[EYE_MAX] = { 0, };
	double image_width[EYE_MAX] = { 0, };
	double image_height[EYE_MAX] = { 0, };
	double video_x_offset[SCREEN_POS_MAX] = { 0, };
	double video_y_offset[SCREEN_POS_MAX] = { 0, };
	Draw_image_data background = Draw_get_empty_image();
	Watch_handle_bit watch_handle_bit = (DEF_WATCH_HANDLE_BIT_GLOBAL | DEF_WATCH_HANDLE_BIT_VIDEO_PLAYER);
	Sem_config config = { 0, };
	Vid_eye screen_pos_to_eye[SCREEN_POS_MAX] = { EYE_LEFT, EYE_RIGHT, EYE_LEFT, };

	Vid_control_full_screen();
	Sem_get_config(&config);

	if (config.is_night)
		back_color = DEF_DRAW_BLACK;

	// Validate this snapshot again after waiting for the previous GPU draw.
	uint32_t generation = __atomic_load_n(&vid_player.texture_generation, __ATOMIC_ACQUIRE);
	//Assign previous frame index first.
	for(uint32_t i = 0; i < EYE_MAX; i++)
	{
		uint8_t draw = __atomic_load_n(&vid_player.next_draw_index[i], __ATOMIC_RELAXED);
		released_draw_index[i] = draw;
		image_index[i] = draw ? (uint8_t)(draw - 1) : (VIDEO_BUFFERS - 1);
	}

	if(vid_player.state == PLAYER_STATE_PLAYING && vid_player.num_of_video_tracks > 0)
	{
		bool is_at_least_1_buffer_full = false;
		bool is_at_least_1_buffer_empty = false;
		uint8_t buffer_health[EYE_MAX] = { 0, };

		//Check for buffer health.
		for(uint8_t i = 0; i < vid_player.num_of_video_tracks; i++)
		{
			buffer_health[i] = Vid_texture_depth(i);

			if(!is_at_least_1_buffer_full)
				is_at_least_1_buffer_full = (buffer_health[i] >= (VIDEO_BUFFERS - 1));
			if(!is_at_least_1_buffer_empty)
				is_at_least_1_buffer_empty = (buffer_health[i] == 0);
		}

		for(uint8_t i = 0; i < vid_player.num_of_video_tracks; i++)
		{
			if(vid_player.next_frame_update_time[i] <= current_ts)
			{
				if(buffer_health[i] > 0)//We have buffer on current track.
				{
					if(!is_at_least_1_buffer_empty//We have all buffers, we can continue.
					|| is_at_least_1_buffer_full)//At least 1 buffer is full, we must continue or we'll stall.
					{
						double next_ts = 0;
						double video_delay = 0;

						if(vid_player.num_of_audio_tracks > 0)
						{
							Util_sync_lock(&vid_player.delay_update_lock, UINT64_MAX);
							//No queued audio (e.g. the audio track is shorter): the clock stands still, don't follow it.
							if(Vid_refresh_audio_current_pos())
							{
								Vid_update_video_delay(i);
								video_delay = vid_player.video_delay_ms[i][DELAY_SAMPLES - 1];
							}
							Util_sync_unlock(&vid_player.delay_update_lock);
						}
						else
							video_delay = 0;

						/* next_frame_update_time ≤ current_ts：本圈按计划翻帧。再调「下次翻帧计划」：
						 * video_delay = audio−画面时间线（ms）。画面前置音频 >12ms → 计划延后 1 主循环；
						 * 画面落后音频 >12ms → 计划提前 1 主循环。
						 * video_delay 比较的是「本次要翻上屏的帧」的 PTS 与「该帧真正上屏时（下一次刷新）」
						 * 的音频时钟，见 Vid_update_video_delay；同步时为 0。 */

						// Update buffer index.
						image_index[i] = released_draw_index[i];

						if((released_draw_index[i] + 1) < VIDEO_BUFFERS)
							released_draw_index[i]++;
						else
							released_draw_index[i] = 0;

						/* Mirror draw index for right eye: SBS 3D, or mono 2D single track. */
						if((vid_player.is_sbs_3d || vid_player.num_of_video_tracks == 1) && i == EYE_LEFT)
						{
							image_index[EYE_RIGHT] = image_index[EYE_LEFT];
							released_draw_index[EYE_RIGHT] = released_draw_index[EYE_LEFT];
						}

						Draw_set_refresh_needed(true);
						vid_player.vps_cache[i]++;
						vid_player.last_video_frame_updated_ts[i] = current_ts;

						/* 首帧已提交到本圈显示管线 →「真正开播」，合法 seek 见 VidSeekEngine。 */
						if(vid_player.playback_not_started
						&& Vid_has_video(vid_player.num_of_video_tracks, vid_player.video_frametime))
							VidSeekEngine_mark_playback_started();

						{
						double ft = vid_player.video_frametime[i];
						double scheduled_next = 0;

						if(vid_player.num_of_audio_tracks > 0 && ft > 0.0)
						{
							next_ts = (vid_player.next_frame_update_time[i] + ft);

							if(current_ts >= (next_ts + (ft * 18)))
								scheduled_next = (double)current_ts + ft;
							else
								scheduled_next = next_ts;
						}
						else
						{
							next_ts = (vid_player.next_frame_update_time[i] + vid_player.video_frametime[i]);

							if(current_ts >= (next_ts + (vid_player.video_frametime[i] * 18)))
								scheduled_next = (double)current_ts + vid_player.video_frametime[i];
							else
								scheduled_next = next_ts;
						}

						if(vid_player.num_of_audio_tracks > 0 && ft > 0.0)
						{
							if(video_delay < -DEF_AV_SYNC_MS)
								scheduled_next += DEF_VID_MAIN_LOOP_PERIOD_MS;
							else if(video_delay > DEF_AV_SYNC_MS)
							{
								scheduled_next -= DEF_VID_MAIN_LOOP_PERIOD_MS;
								if(scheduled_next < (double)current_ts)
									scheduled_next = (double)current_ts;
							}
						}

						vid_player.next_frame_update_time[i] = scheduled_next;
						}

						if((vid_player.is_sbs_3d || vid_player.num_of_video_tracks == 1) && i == EYE_LEFT)
							vid_player.next_frame_update_time[EYE_RIGHT] = vid_player.next_frame_update_time[EYE_LEFT];
					}
					else
					{
						//We don't have all buffers, and we can still wait.
						for(uint32_t k = 0; k < EYE_MAX; k++)
							vid_player.next_frame_update_time[k] = (current_ts + vid_player.video_frametime[k]);
					}
				}
				else
				{
					// No decoded frame ready for this eye; skip draw update this tick.
				}
			}
		}
	}
	else
	{
		for(uint32_t i = 0; i < EYE_MAX; i++)
		{
			if(i < vid_player.num_of_video_tracks && vid_player.state != PLAYER_STATE_IDLE && vid_player.state != PLAYER_STATE_PREPARE_PLAYING)
				vid_player.next_frame_update_time[i] = (current_ts + Vid_get_first_flip_delay(i));
			else
				vid_player.next_frame_update_time[i] = (current_ts + vid_player.video_frametime[i]);
		}

		/* Seek while paused: show the frame at the new position once and stay paused. It was going to
		 * be the first frame after resuming; now the one after it is. */
		if(vid_player.state == PLAYER_STATE_PAUSE && __atomic_load_n(&vid_player.seek_first_frame_pending, __ATOMIC_ACQUIRE)
		&& vid_player.num_of_video_tracks == 1 && Vid_texture_depth(EYE_LEFT) > 0)
		{
			for(uint32_t i = 0; i < EYE_MAX; i++)//One track: both eyes use the same slot.
			{
				image_index[i] = __atomic_load_n(&vid_player.next_draw_index[EYE_LEFT], __ATOMIC_RELAXED);
				released_draw_index[i] = ((image_index[i] + 1) < VIDEO_BUFFERS) ? (image_index[i] + 1) : 0;
			}
			//The delay computed above was for the frame shown just now.
			vid_player.next_frame_update_time[EYE_LEFT] = (current_ts + vid_player.video_frametime[EYE_LEFT]);
			Draw_set_refresh_needed(true);
		}

		if(vid_player.num_of_video_tracks == 1)
			vid_player.next_frame_update_time[EYE_RIGHT] = vid_player.next_frame_update_time[EYE_LEFT];
	}

	//Update vps (video playback framerate).
	if(current_ts >= vid_player.next_vfps_update)
	{
		if(current_ts >= (vid_player.next_vfps_update + 1000))
			vid_player.next_vfps_update = (current_ts + 1000);
		else
			vid_player.next_vfps_update += 1000;

		for(uint32_t i = 0; i < EYE_MAX; i++)
		{
			vid_player.vps[i] = vid_player.vps_cache[i];
			vid_player.vps_cache[i] = 0;
		}
	}

	//Calculate image size and drawing position.
	for(uint32_t i = 0; i < EYE_MAX; i++)
	{
		double sar_width_ratio = 0;
		double sar_height_ratio = 0;

		if(i >= vid_player.num_of_video_tracks)
			break;

		sar_width_ratio = vid_player.video_info[i].sar_width;
		sar_height_ratio = vid_player.video_info[i].sar_height;
		if(sar_width_ratio <= 0.0)
			sar_width_ratio = 1.0;
		if(sar_height_ratio <= 0.0)
			sar_height_ratio = 1.0;
		image_width[i] = vid_player.large_image[image_index[i]][i].image_width * sar_width_ratio * vid_player.video_zoom[i];
		image_height[i] = vid_player.large_image[image_index[i]][i].image_height * sar_height_ratio * vid_player.video_zoom[i];
	}

	//In SBS 3D mode, right eye uses same display dimensions as left eye.
	if(vid_player.is_sbs_3d)
	{
		image_width[EYE_RIGHT] = image_width[EYE_LEFT];
		image_height[EYE_RIGHT] = image_height[EYE_LEFT];
	}
	else if(vid_player.num_of_video_tracks == 1)
	{
		//Mono 2D: only one texture (EYE_LEFT); duplicate dimensions for right-eye pass.
		image_width[EYE_RIGHT] = image_width[EYE_LEFT];
		image_height[EYE_RIGHT] = image_height[EYE_LEFT];
	}

	for(uint32_t i = 0; i < SCREEN_POS_MAX; i++)
	{
		video_x_offset[i] = vid_player.video_x_offset[screen_pos_to_eye[i]];
		video_y_offset[i] = vid_player.video_y_offset[screen_pos_to_eye[i]];
	}


	//+--------------------------------------------------------------------------------+
	//| An Alternative ASCII GNU (https://www.gnu.org/graphics/alternative-ascii.html) |
	//| Copyright (C) 2003 Vijay Kumar                                                 |
	//|                                                                                |
	//| License: GNU GPL v2.0-or-later                                                 |
	//| SPDX-License-Identifier: GPL-2.0-or-later                                      |
	//+--------------------------------------------------------------------------------+
	//Apply bottom screen offset.
	// (0, 0) ---------------------------------------->(-40, 0)--------------------------------------->(-40, -240)
	// +-------------------------------------------+   +-------------------------------------------+   +-------------------------------------------+
	// |  +-------------------------------------+  |   |  +-------------------------------------+  |   |  +-------------------------------------+  |
	// |  |     _-`````-,           ,- '- .     |  |   |  |     _-`````-,           ,- '- .     |  |   |  |     _-`````-,           ,- '- .     |  |
	// |  |   .'   .- - |          | - -.  `.   |  |   |  |   .'   .- - |          | - -.  `.   |  |   |  |   .'   .- - |          | - -.  `.   |  |
	// |  |  /.'  /                     `.   \  |  |   |  |  /.'  /                     `.   \  |  |   |  |  /.'  /                     `.   \  |  |
	// |  | :/   :      _...   ..._      ``   : |  |   |  | :/   :      _...   ..._      ``   : |  |   |  | :/   :      _...   ..._      ``   : |  |
	// |  | ::   :     /._ .`:'_.._\.    ||   : |  |   |  | ::   :     /._ .`:'_.._\.    ||   : |  |   |  | ::   :     /._ .`:'_.._\.    ||   : |  |
	// |  | ::    `._ ./  ,`  :    \ . _.''   . |  |   |  | ::    `._ ./  ,`  :    \ . _.''   . |  |   |  | ::    `._ ./  ,`  :    \ . _.''   . |  |
	// |  +-------------------------------------+  |   |  +-------------------------------------+  |   |  +-------------------------------------+  |
	// |                                           |   |     <-- 40px                              |   |                                           |
	// |     +-------------------------------+     |   |     +-------------------------------+     |   |  ^  +-------------------------------+     |
	// |     |     _-`````-,           ,- '- |     |   |     |  _-`````-,           ,- '- .  |     |   |  |  |.      /   |  -.  \-. \\_      |     |
	// |     |   .'   .- - |          | - -. |     |   |     |.'   .- - |          | - -.  `.|     |   |  |  |\:._ _/  .'   .@)  \@) ` `\ ,.'|     |
	// |     |  /.'  /                     `.|     |   |     |.'  /                     `.   |     |   | 240 |   _/,--'       .- .\,-.`--`.  |     |
	// |     | :/   :      _...   ..._      `|     |   |     |   :      _...   ..._      ``  |     |   |  px |     ,'/''     (( \ `  )       |     |
	// |     | ::   :     /._ .`:'_.._\.    ||     |   |     |   :     /._ .`:'_.._\.    ||  |     |   |     |      /'/'  \    `-'  (        |     |
	// |     | ::    `._ ./  ,`  :    \ . _.'|     |   |     |    `._ ./  ,`  :    \ . _.''  |     |   |     |       '/''  `._,-----'        |     |
	// |     +-------------------------------+     |   |     +-------------------------------+     |   |     +-------------------------------+     |
	// +-------------------------------------------+   +-------------------------------------------+   +-------------------------------------------+
	video_x_offset[SCREEN_POS_BOTTOM] -= 40;
	video_y_offset[SCREEN_POS_BOTTOM] -= 240;

	Vid_update_decoding_statistics_every_100ms();

	if(Util_err_query_show_flag())
		watch_handle_bit |= DEF_WATCH_HANDLE_BIT_ERR;


	if(Util_watch_is_changed(watch_handle_bit) || Draw_is_refresh_needed() || !config.is_eco)
	{
		Draw_set_refresh_needed(false);
		Draw_frame_ready();
		const bool sarasa = __atomic_load_n(&vid_player.sarasa, __ATOMIC_ACQUIRE);
		const VidSubPrefs *subtitles = &vid_player.subtitles;
		Font_begin_frame(sarasa, __atomic_load_n(&vid_player.font_choice, __ATOMIC_ACQUIRE),
			!subtitles->enabled || !vid_player.num_of_video_tracks ? 0 : sarasa ? subtitles->sarasa_pixels : subtitles->pixels);
		const bool skin_on = Vid_skin_on();
		if(skin_on)
			Vid_skin_frame(vid_player.large_image[image_index[EYE_LEFT]][EYE_LEFT].num_of_images > 0);

		/* FrameBegin waits for the previous GPU draw before its old slots
		 * become writable. Publish both eyes before waking conversion. */
		if(Vid_commit_texture_draw(generation, released_draw_index, image_index))
			LightEvent_Signal(&vid_player.convert_wakeup_event);

		if(config.is_top_lcd_on)
		{
			Str_data top_center_msg = { 0, };
			Str_data bottom_left_msg = { 0, };
			Str_data bottom_center_msg = { 0, };

			Util_str_init(&top_center_msg);
			Util_str_init(&bottom_left_msg);
			Util_str_init(&bottom_center_msg);

			bool draw_subtitle = (!skin_on || Vid_skin_film_visible()) && vid_player.subtitles.enabled && vid_player.num_of_video_tracks &&
				(vid_player.state == PLAYER_STATE_PLAYING || vid_player.state == PLAYER_STATE_PAUSE ||
				 vid_player.state == PLAYER_STATE_BUFFERING) && isfinite(vid_player.media_current_pos) &&
				Vid_panel_prepare_subtitle((int64_t)vid_player.media_current_pos);

			const bool is_idle = vid_player.state == PLAYER_STATE_IDLE;
			/* The skins show the time on the bottom screen; classic leaves the film alone. */
			const bool draw_time = Vid_panel_prepare_top_time() && !(skin_on && config.is_bottom_lcd_on) && vid_player.skin != VID_SKIN_CLASSIC;
			const uint32_t top_color = (is_idle || skin_on || Vid_player_top_should_fill_black()) ? DEF_DRAW_BLACK : back_color;
			Draw_screen_ready(DRAW_SCREEN_TOP_LEFT, top_color);

			if(vid_player.state != PLAYER_STATE_IDLE)
			{
				//Draw videos.
				if(Util_sync_lock(&vid_player.texture_init_free_lock, 0) == DEF_SUCCESS)
				{
					{ Vid_eye left_src = vid_player.sbs_swap_eyes ? EYE_RIGHT : EYE_LEFT;
					Vid_large_texture_draw(&vid_player.large_image[image_index[EYE_LEFT]][left_src], video_x_offset[SCREEN_POS_TOP_LEFT], video_y_offset[SCREEN_POS_TOP_LEFT], image_width[EYE_LEFT], image_height[EYE_LEFT]);
					if(skin_on) Vid_watch_sample(vid_player.num_of_video_tracks ? &vid_player.large_image[image_index[EYE_LEFT]][left_src] : NULL); }
					Util_sync_unlock(&vid_player.texture_init_free_lock);
				}

			}

			if(draw_subtitle) Vid_panel_draw_subtitle();
			if(skin_on) Vid_skin_draw_top(false);
			if(is_idle && !skin_on) Vid_panel_draw_top_idle(false);
			else if(draw_time) Vid_panel_draw_top_time(false);
			if(Util_str_has_data(&top_center_msg))
			{
				Draw_with_background(&top_center_msg, 0, 20, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, DEF_DRAW_WHITE, DRAW_X_ALIGN_CENTER, DRAW_Y_ALIGN_CENTER,
				400, 30, DRAW_BACKGROUND_UNDER_TEXT, &background, 0xA0000000);
			}

			if(Util_str_has_data(&bottom_left_msg))
			{
				Draw_with_background(&bottom_left_msg, 0, 200, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, DEF_DRAW_WHITE, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_BOTTOM,
				400, 40, DRAW_BACKGROUND_UNDER_TEXT, &background, 0xA0000000);
			}

			if(Util_str_has_data(&bottom_center_msg))
			{
				Draw_with_background(&bottom_center_msg, 0, 200, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, DEF_DRAW_WHITE, DRAW_X_ALIGN_CENTER, DRAW_Y_ALIGN_BOTTOM,
				400, 40, DRAW_BACKGROUND_UNDER_TEXT, &background, 0xA0000000);
			}

			if(Draw_is_3d_mode())
			{
				Draw_screen_ready(DRAW_SCREEN_TOP_RIGHT, top_color);


				if(vid_player.state != PLAYER_STATE_IDLE)
				{
					//Draw right eye: SBS uses split textures; mono 2D duplicates left eye (same tex + position).
					if(Util_sync_lock(&vid_player.texture_init_free_lock, 0) == DEF_SUCCESS)
					{
						if(vid_player.is_sbs_3d)
						{
							Vid_eye right_src = vid_player.sbs_swap_eyes ? EYE_LEFT : EYE_RIGHT;
							Vid_large_texture_draw(&vid_player.large_image[image_index[EYE_RIGHT]][right_src], video_x_offset[SCREEN_POS_TOP_RIGHT], video_y_offset[SCREEN_POS_TOP_RIGHT], image_width[EYE_RIGHT], image_height[EYE_RIGHT]);
						}
						else if(vid_player.num_of_video_tracks == 1)
							Vid_large_texture_draw(&vid_player.large_image[image_index[EYE_LEFT]][EYE_LEFT], video_x_offset[SCREEN_POS_TOP_LEFT], video_y_offset[SCREEN_POS_TOP_LEFT], image_width[EYE_LEFT], image_height[EYE_LEFT]);
						else
						{
							Vid_eye right_src = vid_player.sbs_swap_eyes ? EYE_LEFT : EYE_RIGHT;
							Vid_large_texture_draw(&vid_player.large_image[image_index[EYE_RIGHT]][right_src], video_x_offset[SCREEN_POS_TOP_RIGHT], video_y_offset[SCREEN_POS_TOP_RIGHT], image_width[EYE_RIGHT], image_height[EYE_RIGHT]);
						}
						Util_sync_unlock(&vid_player.texture_init_free_lock);
					}

				}

				if(draw_subtitle) Vid_panel_draw_subtitle();
				if(skin_on) Vid_skin_draw_top(true);
				if(is_idle && !skin_on) Vid_panel_draw_top_idle(true);
				else if(draw_time) Vid_panel_draw_top_time(true);
				if(Util_str_has_data(&top_center_msg))
				{
					Draw_with_background(&top_center_msg, 0, 20, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, DEF_DRAW_WHITE, DRAW_X_ALIGN_CENTER, DRAW_Y_ALIGN_CENTER,
					400, 30, DRAW_BACKGROUND_UNDER_TEXT, &background, 0xA0000000);
				}

				if(Util_str_has_data(&bottom_left_msg))
				{
					Draw_with_background(&bottom_left_msg, 0, 200, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, DEF_DRAW_WHITE, DRAW_X_ALIGN_LEFT, DRAW_Y_ALIGN_BOTTOM,
					400, 40, DRAW_BACKGROUND_UNDER_TEXT, &background, 0xA0000000);
				}

				if(Util_str_has_data(&bottom_center_msg))
				{
					Draw_with_background(&bottom_center_msg, 0, 200, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, DEF_DRAW_WHITE, DRAW_X_ALIGN_CENTER, DRAW_Y_ALIGN_BOTTOM,
					400, 40, DRAW_BACKGROUND_UNDER_TEXT, &background, 0xA0000000);
				}

			}

			Util_str_free(&top_center_msg);
			Util_str_free(&bottom_left_msg);
			Util_str_free(&bottom_center_msg);
		}

		Vid_panel_draw_bottom_screen(
			config.is_bottom_lcd_on,
			Util_err_query_show_flag());

		Draw_apply_draw();
	}
	else
		gspWaitForVBlank();

	if(vid_player.is_setting_volume)
		vid_player.is_setting_volume = false;
	else if(vid_player.is_setting_seek_duration)
		vid_player.is_setting_seek_duration = false;
}

void Vid_draw_init_exit_message(void)
{
	/* Init/exit wait: both LCDs solid black, no text or overlays. */
	Draw_set_refresh_needed(false);
	Draw_frame_ready();

	Draw_screen_ready(DRAW_SCREEN_TOP_LEFT, DEF_DRAW_BLACK);
	if (Draw_is_3d_mode())
		Draw_screen_ready(DRAW_SCREEN_TOP_RIGHT, DEF_DRAW_BLACK);
	Draw_screen_ready(DRAW_SCREEN_BOTTOM, DEF_DRAW_BLACK);

	Draw_apply_draw();
}
