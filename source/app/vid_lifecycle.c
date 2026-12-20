#include "vid_playback.h"
#include "vid_renderer.h"
#include "vid_layout.h"
#include "vid_pipeline.h"
//Includes.
#include "video_player.h"
extern void memcpy_asm(uint8_t*, uint8_t*, uint32_t);
#include "vid_control.h"
#include "vid_panel.h"
#include "vid_texture.h"
#include "vid_settings.h"
#include "vid_sync.h"
#include "vid_screen.h"
#include "vid_hid.h"
#include "vid_cmd.h"
#include "vid_worker.h"
#include "vid_media.h"
#include "vid_decode.h"
#include "vid_draw.h"
#include "vid_seek_internal.h"

#include <inttypes.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include <malloc.h>
#include <libavutil/cpu.h>

#include "system/draw/draw.h"
#include "system/sem.h"
#include "system/util/converter.h"
#include "system/util/err.h"
#include "system/util/file.h"
#include "system/util/hid.h"
#include "system/util/hw_config.h"
#include "system/util/log.h"
#include "system/util/speaker.h"
#include "system/util/watch.h"
#include "system/util/sync.h"

//Prototypes.
uint8_t Vid_get_default_num_of_threads(void)
{
	/* 按 Util_init 时冻结的核心数，与 Sem/Fake 机型无关。 */
	if (Util_boot_cpu_core_count() == 4)
		return NUM_OF_THREADS_N3DS;
	return NUM_OF_THREADS_O3DS;
}

static void Vid_init_hidden_settings(void)
{
	bool frame_cores[4] = { false, false, false, false, };
	bool slice_cores[4] = { false, false, false, false, };
	Sem_state state = { 0, };

	Sem_get_state(&state);

	vid_player.thread_mode = MEDIA_THREAD_TYPE_AUTO;

	if(DEF_SEM_MODEL_IS_NEW(state.console_model))
	{
		//N3DS: decode workers on C0, C1, C2; omit C3 (system). fake_pthread order 0→2→1, start 0 → …021021…
		frame_cores[0] = Util_is_core_available(0);
		frame_cores[1] = Util_is_core_available(1);
		frame_cores[2] = Util_is_core_available(2);
		frame_cores[3] = false;
		slice_cores[0] = Util_is_core_available(0);
		slice_cores[1] = Util_is_core_available(1);
		slice_cores[2] = Util_is_core_available(2);
		slice_cores[3] = false;
		Util_decoder_video_set_enabled_cores(frame_cores, slice_cores, 0);
	}
	else
	{
		//O3DS: use C0 and C1 for decode workers; rotate C1 → C0 → C1 → ...
		frame_cores[0] = Util_is_core_available(0);
		frame_cores[1] = Util_is_core_available(1);
		slice_cores[0] = Util_is_core_available(0);
		slice_cores[1] = Util_is_core_available(1);
		Util_decoder_video_set_enabled_cores(frame_cores, slice_cores, 1);
	}
}

static void Vid_init_variable(void);
static void Vid_init_player_data(void);
static void Vid_init_thread(void* arg);
static void Vid_exit_thread(void* arg);

//Variables.
Vid_player vid_player;
static struct {
    bool inited, main_run;
    Thread init_thread, exit_thread;
} lifecycle;
//Code.
bool Vid_query_init_flag(void)
{
	return lifecycle.inited;
}

bool Vid_query_running_flag(void)
{
	return lifecycle.main_run;
}

void Vid_resume(void)
{
	/* 与 Sem `is_bottom_lcd_on` 一致：每次进入可播放/可交互运行态时默认点亮底屏（逻辑亮 + 主循环同步背光） */
	Vid_exit_full_screen();

	lifecycle.main_run = true;
	//Reset key state on scene change.
	Util_hid_reset_key_state(HID_KEY_BIT_ALL);
	Draw_set_refresh_needed(true);

	for(uint32_t i = 0; i < EYE_MAX; i++)
		vid_player.next_frame_update_time[i] = (osGetTime() + vid_player.video_frametime[i]);
}

void Vid_init(bool draw)
{
	DEF_LOG_STRING("Initializing...");
	Sem_state state = { 0, };

	//Reset everything first.
	memset(&lifecycle,0,sizeof(lifecycle));
	memset(&vid_player, 0x00, sizeof(Vid_player));
	Player_control_init();
	VidSeekEngine_init();

	Sem_get_state(&state);

	if(DEF_SEM_MODEL_IS_NEW(state.console_model) && Util_is_core_available(2))
		lifecycle.init_thread = threadCreate(Vid_init_thread, NULL, DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_NORMAL, 2, false);
	else
	{
		APT_SetAppCpuTimeLimit(80);
		lifecycle.init_thread = threadCreate(Vid_init_thread, NULL, DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_NORMAL, 1, false);
	}

	if(!lifecycle.init_thread)
		Vid_init_thread(NULL);
	while(lifecycle.init_thread && threadJoin(lifecycle.init_thread, 0) != 0)
	{
		if(draw)
			Vid_draw_init_exit_message();
		else
			Util_sleep(20000);
	}

	if(lifecycle.init_thread)
		threadFree(lifecycle.init_thread);

	if(!lifecycle.inited)
	{
		Vid_exit_thread(NULL);
		Vid_panel_exit();
		return;
	}
	Vid_resume();

	DEF_LOG_STRING("Initialized.");
}

void Vid_exit(bool draw)
{
	DEF_LOG_STRING("Exiting...");

	lifecycle.exit_thread = threadCreate(Vid_exit_thread, NULL, DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_NORMAL, 1, false);

	if(!lifecycle.exit_thread)
		Vid_exit_thread(NULL);
	while(lifecycle.exit_thread && threadJoin(lifecycle.exit_thread, 0) != 0)
	{
		if(draw)
			Vid_draw_init_exit_message();
		else
			Util_sleep(20000);
	}

	if(lifecycle.exit_thread)
		threadFree(lifecycle.exit_thread);

	Draw_set_refresh_needed(true);

	Vid_panel_exit();

	//Reset everything.
	memset(&vid_player, 0x00, sizeof(Vid_player));
	VidSeekEngine_mark_playback_not_started();

	DEF_LOG_STRING("Exited.");
}

static void Vid_init_variable(void)
{
	Vid_init_settings();
	vid_player.num_of_threads = Vid_get_default_num_of_threads();
	Vid_init_player_data();
	Vid_session_reset();
	Vid_media_reset();
	Vid_panel_init();
}

static void Vid_init_player_data(void)
{
	Player_transition(PLAYER_STATE_IDLE);
	vid_player.sub_state = PLAYER_SUB_STATE_NONE;
	VidSeekEngine_mark_playback_not_started();
}

static void Vid_init_thread(void* arg)
{
	(void)arg;
	DEF_LOG_STRING("Thread started.");
	uint32_t result = DEF_ERR_OTHER;
	Sem_state state = { 0, };

	Sem_get_state(&state);

	Vid_layout_init();
	Vid_frames_init();
	Vid_clock_init();
	DEF_LOG_RESULT_SMART(result, Vid_textures_init(), (result == DEF_SUCCESS), result);
	if(result != DEF_SUCCESS)
		return;
	DEF_LOG_RESULT_SMART(result, Vid_cmd_init(), (result == DEF_SUCCESS), result);
	if(result != DEF_SUCCESS)
		return;

	Vid_init_variable();
	Vid_exit_full_screen();

	DEF_LOG_RESULT_SMART(result, Vid_load_settings(), (result == DEF_SUCCESS), result);
	VidSub_init(Vid_settings_read().subtitles);
	Player_capture();
	Renderer_refresh_layout();
	Vid_panel_files_sync_after_settings_load();
	Vid_init_hidden_settings();

	/* 每次启动：底屏固定为「亮」（两态之一）；设置读档后仍保证 Sem 与下屏电源一致 */
	Vid_exit_full_screen();
	Sem_reset_bottom_lcd_idle_timer();

	lifecycle.inited = Vid_pipeline_start();
	DEF_LOG_STRING("Thread exit.");
}

static void Vid_exit_thread(void* arg)
{
	(void)arg;
	DEF_LOG_STRING("Thread started.");
	lifecycle.inited = false;

	Vid_exit_full_screen();
	if(lifecycle.main_run)
		Vid_pipeline_shutdown();
	lifecycle.main_run = false;

	Player_control_exit();
	Vid_textures_exit();

	Vid_cmd_destroy();

	DEF_LOG_STRING("Thread exit.");
}
