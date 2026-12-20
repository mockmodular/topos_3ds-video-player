/*
 * vid_panel_menu.c
 *
 * 播放器底屏 UI 绘制层 —— Player 面板：
 *   - 状态栏 / 编解码信息 / CPU+内存诊断
 *
 * 所有对 vid_player 的访问通过模块初始化时注入的 VidPanelCtx 完成，
 * 不直接 include vid_state.h，使本文件可整体替换。
 */

#include "vid_panel_menu.h"
#include "vid_panel.h"
#include "vid_state.h"
#include "vid_seek_engine.h"
#include "vid_screen.h"
#include "vid_texture.h"
#include "vid_sync.h"
#include "vid_worker.h"

#include <inttypes.h>
#include <math.h>
#include <malloc.h>
#include <libavutil/cpu.h>


#include "system/draw/draw.h"
#include "system/sem.h"
#include "system/util/cpu_usage.h"
#include "system/util/converter.h"
#include "system/util/decoder.h"
#include "system/util/err_types.h"
#include "system/util/speaker.h"
#include "system/util/str.h"
#include "system/util/sync.h"
#include "system/util/util.h"
#include "video_player.h"

/* CPU 占用条：按 Util_init 冻结的核心数（2→只画 C0 C1；否则画 C0–C3），非每帧。 */
static bool s_cpu_bar_layout_ready;
static int  s_cpu_bar_core_slots; /* 2 或 4 */

#define ROW_Y(n) (style->y + (float)((n) * 11))
#define COL_X(n) (style->x + (float)(n) * style->step)

void Vid_panel_player_invalidate_cpu_bar_layout(void)
{
	s_cpu_bar_layout_ready = false;
}

/* ─────────────────────────────────────────────────────────────────────────────
 * 状态栏 + 编解码信息 + CPU/内存诊断区（PLAYER 面板底屏上部）
 * ───────────────────────────────────────────────────────────────────────────*/
void Vid_panel_player_draw_status(const VidStatusStyle *style,
                                   double   video_x_offset_bottom,
                                   double   video_y_offset_bottom,
                                   double   image_width_left,
                                   double   image_height_left,
                                   uint8_t  image_index_left)
{
	Str_data format_str = { 0, };
	Draw_image_data background = Draw_get_empty_image();

	Util_str_init(&format_str);

	// ——— VIDEO / AUDIO：各占一行，与顶栏一致左对齐 ————————————————————————
	Util_str_format(&format_str, "v:%-6s",
		vid_player.video_info[EYE_LEFT].short_format_name);
	Draw(&format_str, style->x, ROW_Y(0), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->text);

	Util_str_format(&format_str, "a:%-6s",
		vid_player.audio_info[vid_player.active_audio_track].short_format_name);
	Draw(&format_str, style->x, ROW_Y(1), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->text);

	// ——— 分辨率、帧率、SBS、3D 同一行；列左缘间距 step ————————
	// AV1: show visible width/height (decoder context), not 128-padded codec_*.
	{
		const float res_scale = DEF_DRAW_TEXT_SCALE;
		Media_v_info* vi      = &vid_player.video_info[EYE_LEFT];
		uint32_t rw = vi->codec_width;
		uint32_t rh = vi->codec_height;

		if(vi->is_av1_codec && vi->width > 0 && vi->height > 0)
		{
			rw = vi->width;
			rh = vi->height;
		}
		/* 无视频/未打开文件时为 0x0；有流后为例如 400x240 */
		Util_str_format(&format_str, "%" PRIu32 "x%" PRIu32, rw, rh);
		Draw(&format_str, COL_X(0), ROW_Y(2), res_scale, res_scale, style->text);

		{
			unsigned fps_i = 0;
			if(vi->framerate > 0.0)
				fps_i = (unsigned)(vi->framerate + 0.5);
			Util_str_format(&format_str, "fps%uhz", fps_i);
			Draw(&format_str, COL_X(1), ROW_Y(2), res_scale, res_scale, style->text);
		}

		Util_str_format(&format_str, "sbs:%d", (int)vid_player.is_sbs_3d);
		Draw(&format_str, COL_X(2), ROW_Y(2), res_scale, res_scale, style->text);

		Util_str_format(&format_str, "3d:%d", (int)Draw_is_3d_mode());
		Draw(&format_str, COL_X(3), ROW_Y(2), res_scale, res_scale, style->text);
	}

	// ——— DECODE：Dec / Tex / SAR / ASM 同一行，列左缘间距 step ——————————
	{
		static int cached_cpu_flags = -1;
		if(cached_cpu_flags < 0)
			cached_cpu_flags = av_get_cpu_flags();
		const char* asm_tag =
			(cached_cpu_flags & AV_CPU_FLAG_ARMV6)   ? "a6"  :
			(cached_cpu_flags & AV_CPU_FLAG_ARMV5TE) ? "a5"  : "--";
		/* HW/MVD：硬解 H.264。SW/Y2R：软解 + Y2R（2D/SBS/HEVC 等）；不再对 SBS 单独写「Y2R」以免误判为无软解 */
		const char* dec_tag =
			(vid_player.sub_state & PLAYER_SUB_STATE_HW_DECODING) ? "hw/mvd" :
			(vid_player.sub_state & PLAYER_SUB_STATE_HW_CONVERSION) ?
				(vid_player.use_hw_color_conversion == VID_HW_CONV_NEON_Y2R ? "neony2r" : "sw/y2r") : "sw/cpu";
		const char* tex_tag =
			Vid_effective_use_linear_texture_filter(EYE_LEFT) ? "linear" : "near";

		Util_str_format(&format_str, "dec:%s", dec_tag);
		Draw(&format_str, COL_X(0), ROW_Y(3), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->detail);

		Util_str_format(&format_str, "tex:%s", tex_tag);
		Draw(&format_str, COL_X(1), ROW_Y(3), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->detail);

		Util_str_format(&format_str, "sar:%d/%d",
			(int)vid_player.video_info[EYE_LEFT].sar_width,
			(int)vid_player.video_info[EYE_LEFT].sar_height);
		Draw(&format_str, COL_X(2), ROW_Y(3), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->detail);

		Util_str_format(&format_str, "asm:%s", asm_tag);
		Draw(&format_str, COL_X(3), ROW_Y(3), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->detail);
	}

	// ——— Lin / Heap（一行两列）；下一行 CPU MHz + 条形图 ——————————————————————
	{
		static uint64_t diag_ts = 0;
		static unsigned long diag_lin_kb = 0, diag_heap_free_kb = 0, diag_heap_tot_kb = 0;
		static double diag_c[4] = {0.0, 0.0, 0.0, 0.0};
		static u32 diag_cpu_mhz = 0;
		int k_draw_max;

		if(!s_cpu_bar_layout_ready)
		{
			s_cpu_bar_core_slots = (Util_boot_cpu_core_count() == 2) ? 2 : 4;
			s_cpu_bar_layout_ready = true;
		}
		k_draw_max = s_cpu_bar_core_slots;

		uint64_t now = osGetTime();
		if(now - diag_ts >= 1000)
		{
			int k;
			diag_ts = now;
			diag_lin_kb = linearSpaceFree() / 1024;
			struct mallinfo mi = mallinfo();
			diag_heap_free_kb = mi.fordblks / 1024;
			diag_heap_tot_kb  = (mi.uordblks + mi.fordblks) / 1024;
			for(k = 0; k < k_draw_max; k++)
			{
				{
					double v = (double)Util_cpu_usage_get_cpu_usage((uint8_t)k);
					diag_c[k] = isnan(v) ? 0.0 : v;
				}
			}
			for(k = k_draw_max; k < 4; k++)
				diag_c[k] = 0.0;
			u32 tref_idx = OS_SharedConfig->timeref_cnt & 1;
			diag_cpu_mhz = (OS_SharedConfig->timeref[tref_idx].sysclock_hz > 0)
				? (u32)(OS_SharedConfig->timeref[tref_idx].sysclock_hz / 1000000) : 0;
		}

		Util_str_format(&format_str, "lin:%luk", diag_lin_kb);
		Draw(&format_str, COL_X(0), ROW_Y(4), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->memory);

		Util_str_format(&format_str, "heap:%lu/%luk",
			diag_heap_free_kb, diag_heap_tot_kb);
		Draw(&format_str, COL_X(1), ROW_Y(4), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->memory);

		Util_str_format(&format_str, "cpu %lumhz", (unsigned long)diag_cpu_mhz);
		Draw(&format_str, style->x, ROW_Y(5), DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->memory);

		{
			int k;
			int row = 0;
			for(k = 0; k < k_draw_max; k++)
			{
				float  bar_y  = ROW_Y(6) + 2.0f + (float)(row * 12);
				float  bar_top = bar_y + 5.5f - style->bar_h * 0.5f;
				double pct    = diag_c[k] > 100.0 ? 100.0 : diag_c[k];
				int    fill_w = (int)((double)style->bar_w * pct / 100.0);

				Util_str_format(&format_str, "c%d", k);
				Draw(&format_str, style->x, bar_y, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->memory);
				Draw_texture(&background, style->bar_back, style->bar_x, bar_top, style->bar_w, style->bar_h);
				if(fill_w > 0)
					Draw_texture(&background, style->bar, style->bar_x, bar_top, fill_w, style->bar_h);
				Util_str_format(&format_str, "%.0f%%", pct);
				Draw(&format_str, style->percent_x, bar_y, DEF_DRAW_TEXT_SCALE, DEF_DRAW_TEXT_SCALE, style->memory);
				row++;
			}
		}
	}

	// video preview thumbnail
	if(vid_player.state != PLAYER_STATE_IDLE)
	{
		if(Util_sync_lock(&vid_player.texture_init_free_lock, 0) == DEF_SUCCESS)
		{
			Vid_large_texture_draw(&vid_player.large_image[image_index_left][EYE_LEFT],
				video_x_offset_bottom + 4.0, video_y_offset_bottom,
				image_width_left, image_height_left);
			Util_sync_unlock(&vid_player.texture_init_free_lock);
		}
	}

	Util_str_free(&format_str);
}
