#include "vid_renderer.h"
#include "vid_panel_menu.h"
#include "vid_player.h"
#include "system/font.h"
#include "system/util/util.h"

#include <inttypes.h>
#include <stdio.h>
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
#include "system/font.h"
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
void Vid_panel_player_draw_status(const VidStatusStyle *style)
{
	const PlayerView *view = Player_view();
	char text[96];
	Draw_image_data background = Draw_get_empty_image();

	// ——— VIDEO / AUDIO：各占一行，与顶栏一致左对齐 ————————————————————————
	snprintf(text, sizeof(text), "v:%s",
		view->video_codec);
	Font_osd(text, style->x, ROW_Y(0), 0.5f, style->text, FONT_LEFT);

	snprintf(text, sizeof(text), "a:%s",
		view->audio_codec);
	Font_osd(text, style->x, ROW_Y(1), 0.5f, style->text, FONT_LEFT);

	// ——— 分辨率、帧率、SBS、3D 同一行；列左缘间距 step ————————
	// AV1: show visible width/height (decoder context), not 128-padded codec_*.
	{
		uint32_t rw = view->width, rh = view->height;
		/* 无视频/未打开文件时为 0x0；有流后为例如 400x240 */
		snprintf(text, sizeof(text), "%" PRIu32 "x%" PRIu32, rw, rh);
		Font_osd(text, COL_X(0), ROW_Y(2), 0.5f, style->text, FONT_LEFT);

		{
			unsigned fps_i = 0;
			if(view->framerate > 0.0)
				fps_i = (unsigned)(view->framerate + 0.5);
			snprintf(text, sizeof(text), "fps%uhz", fps_i);
			Font_osd(text, COL_X(1), ROW_Y(2), 0.5f, style->text, FONT_LEFT);
		}

		snprintf(text, sizeof(text), "sbs:%d", (int)view->is_sbs_3d);
		Font_osd(text, COL_X(2), ROW_Y(2), 0.5f, style->text, FONT_LEFT);

		snprintf(text, sizeof(text), "3d:%d", (int)Draw_is_3d_mode());
		Font_osd(text, COL_X(3), ROW_Y(2), 0.5f, style->text, FONT_LEFT);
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
			view->hardware_decode ? "hw/mvd" : view->hardware_conversion ? "sw/y2r" : "sw/cpu";
		const char* tex_tag =
			Renderer_linear_filter() ? "linear" : "near";

		snprintf(text, sizeof(text), "dec:%s", dec_tag);
		Font_osd(text, COL_X(0), ROW_Y(3), 0.5f, style->detail, FONT_LEFT);

		snprintf(text, sizeof(text), "tex:%s", tex_tag);
		Font_osd(text, COL_X(1), ROW_Y(3), 0.5f, style->detail, FONT_LEFT);

		snprintf(text, sizeof(text), "sar:%d/%d",
			(int)view->sar_width,
			(int)view->sar_height);
		Font_osd(text, COL_X(2), ROW_Y(3), 0.5f, style->detail, FONT_LEFT);

		snprintf(text, sizeof(text), "asm:%s", asm_tag);
		Font_osd(text, COL_X(3), ROW_Y(3), 0.5f, style->detail, FONT_LEFT);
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

		snprintf(text, sizeof(text), "lin:%luk", diag_lin_kb);
		Font_osd(text, COL_X(0), ROW_Y(4), 0.5f, style->memory, FONT_LEFT);

		snprintf(text, sizeof(text), "heap:%lu/%luk",
			diag_heap_free_kb, diag_heap_tot_kb);
		Font_osd(text, COL_X(1), ROW_Y(4), 0.5f, style->memory, FONT_LEFT);

		snprintf(text, sizeof(text), "cpu %lumhz", (unsigned long)diag_cpu_mhz);
		Font_osd(text, style->x, ROW_Y(5), 0.5f, style->memory, FONT_LEFT);

		{
			int k;
			int row = 0;
			for(k = 0; k < k_draw_max; k++)
			{
				float  bar_y  = ROW_Y(6) + 2.0f + (float)(row * 12);
				float  bar_top = bar_y + 5.5f - style->bar_h * 0.5f;
				double pct    = diag_c[k] > 100.0 ? 100.0 : diag_c[k];
				int    fill_w = (int)((double)style->bar_w * pct / 100.0);

				snprintf(text, sizeof(text), "c%d", k);
				Font_osd(text, style->x, bar_y, 0.5f, style->memory, FONT_LEFT);
				Draw_texture(&background, style->bar_back, style->bar_x, bar_top, style->bar_w, style->bar_h);
				if(fill_w > 0)
					Draw_texture(&background, style->bar, style->bar_x, bar_top, fill_w, style->bar_h);
				snprintf(text, sizeof(text), "%.0f%%", pct);
				Font_osd(text, style->percent_x, bar_y, 0.5f, style->memory, FONT_LEFT);
				row++;
			}
		}
	}

	Renderer_draw_thumbnail();
}
