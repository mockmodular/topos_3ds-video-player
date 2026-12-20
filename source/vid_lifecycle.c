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
#include "vid_lifecycle.h"
#include "vid_decode.h"
#include "vid_draw.h"
#include "vid_seek_engine.h"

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
	vid_player.ram_to_keep_base = RAM_TO_KEEP_BASE;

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
static void Vid_init_ui_data(void);
//Removed static from thread to make symbol accessble from other files (for debug).
void Vid_init_thread(void* arg);
void Vid_exit_thread(void* arg);

//Variables.
Vid_player vid_player = { .playback_not_started = true };
//Code.
bool Vid_query_init_flag(void)
{
	return vid_player.inited;
}

bool Vid_query_running_flag(void)
{
	return vid_player.main_run;
}

void Vid_resume(void)
{
	/* 与 Sem `is_bottom_lcd_on` 一致：每次进入可播放/可交互运行态时默认点亮底屏（逻辑亮 + 主循环同步背光） */
	Vid_exit_full_screen();

	vid_player.main_run = true;
	//Reset key state on scene change.
	Util_hid_reset_key_state(HID_KEY_BIT_ALL);
	Draw_set_refresh_needed(true);

	for(uint32_t i = 0; i < EYE_MAX; i++)
		vid_player.next_frame_update_time[i] = (osGetTime() + vid_player.video_frametime[i]);
}

void Vid_init(bool draw)
{
	DEF_LOG_STRING("Initializing...");
	uint32_t result = DEF_ERR_OTHER;
	Sem_state state = { 0, };

	//Reset everything first.
	memset(&vid_player, 0x00, sizeof(Vid_player));
	Player_control_init();
	VidSeekEngine_init();

	Sem_get_state(&state);
	DEF_LOG_RESULT_SMART(result, Util_str_init(&vid_player.status), (result == DEF_SUCCESS), result);

	Util_watch_add(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.status.sequential_id, sizeof(vid_player.status.sequential_id));

	if(DEF_SEM_MODEL_IS_NEW(state.console_model) && Util_is_core_available(2))
		vid_player.init_thread = threadCreate(Vid_init_thread, NULL, DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_NORMAL, 2, false);
	else
	{
		APT_SetAppCpuTimeLimit(80);
		vid_player.init_thread = threadCreate(Vid_init_thread, NULL, DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_NORMAL, 1, false);
	}

	if(!vid_player.init_thread)
		Vid_init_thread(NULL);
	while(vid_player.init_thread && threadJoin(vid_player.init_thread, 0) != 0)
	{
		if(draw)
			Vid_draw_init_exit_message();
		else
			Util_sleep(20000);
	}

	if(vid_player.init_thread)
		threadFree(vid_player.init_thread);

	Util_str_clear(&vid_player.status);
	if(!vid_player.inited)
	{
		Vid_exit_thread(NULL);
		Vid_panel_exit();
		Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.status.sequential_id);
		Util_str_free(&vid_player.status);
		return;
	}
	Vid_resume();

	DEF_LOG_STRING("Initialized.");
}

void Vid_exit(bool draw)
{
	DEF_LOG_STRING("Exiting...");

	vid_player.exit_thread = threadCreate(Vid_exit_thread, NULL, DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_NORMAL, 1, false);

	if(!vid_player.exit_thread)
		Vid_exit_thread(NULL);
	while(vid_player.exit_thread && threadJoin(vid_player.exit_thread, 0) != 0)
	{
		if(draw)
			Vid_draw_init_exit_message();
		else
			Util_sleep(20000);
	}

	if(vid_player.exit_thread)
		threadFree(vid_player.exit_thread);

	Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.status.sequential_id);
	Util_str_free(&vid_player.status);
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
	Vid_init_media_data();
	Vid_init_video_data();
	Vid_init_audio_data();
	Vid_init_ui_data();
}

static void Vid_init_player_data(void)
{
	vid_player.state = PLAYER_STATE_IDLE;
	vid_player.sub_state = PLAYER_SUB_STATE_NONE;
	memset(vid_player.file.name, 0x0, sizeof(vid_player.file.name));
	memset(vid_player.file.directory, 0x0, sizeof(vid_player.file.directory));
	vid_player.file.index = 0;
	VidSeekEngine_mark_playback_not_started();
}

void Vid_init_media_data(void)
{
	VidSeekEngine_reset();
	vid_player.is_eof = false;
	Vid_timeline_open(0);
	vid_player.seek_demux_target_ms = 0;
	vid_player.seek_demux_pos_ms = 0;
	vid_player.seek_retry_count = 0;
	vid_player.seek_video_progress = 0;
	Vid_set_preview_pending(false);
}

void Vid_init_video_data(void)
{
	u64 current_ts = osGetTime();

	vid_player.num_of_video_tracks = 0;
	vid_player.is_sbs_3d = false;
	Vid_reset_texture_queue(false);

	for(uint32_t i = 0; i < EYE_MAX; i++)
	{
		vid_player.next_frame_update_time[i] = current_ts;
		vid_player.video_frametime[i] = 0;
		vid_player.video_x_offset[i] = 0;
		vid_player.video_y_offset[i] = 15;
		vid_player.video_zoom[i] = 1;
		vid_player.video_info[i].width = 0;
		vid_player.video_info[i].height = 0;
		vid_player.video_info[i].codec_width = 0;
		vid_player.video_info[i].codec_height = 0;
		vid_player.video_info[i].framerate = 0;
		memset(vid_player.video_info[i].format_name, 0x0, sizeof(vid_player.video_info[i].format_name));
		memset(vid_player.video_info[i].short_format_name, 0x0, sizeof(vid_player.video_info[i].short_format_name));
		strcpy(vid_player.video_info[i].format_name, "n/a");
		strcpy(vid_player.video_info[i].short_format_name, "n/a");
		vid_player.video_info[i].duration = 0;
		vid_player.video_info[i].thread_type = MEDIA_THREAD_TYPE_NONE;
		vid_player.video_info[i].sar_width = 1;
		vid_player.video_info[i].sar_height = 1;
		vid_player.video_info[i].pixel_format = RAW_PIXEL_INVALID;
	}

	Util_sync_lock(&vid_player.texture_init_free_lock, UINT64_MAX);
	for(uint8_t i = 0; i < VIDEO_BUFFERS; i++)
	{
		for(uint32_t k = 0; k < EYE_MAX; k++)
			Vid_large_texture_free(&vid_player.large_image[i][k]);
	}
	Util_sync_unlock(&vid_player.texture_init_free_lock);

	vid_player.sbs_textures_ready = false;
	__atomic_store_n(&vid_player.convert_frame_in_flight, false, __ATOMIC_RELEASE);
}

void Vid_init_audio_data(void)
{
	vid_player.num_of_audio_tracks = 0;
	vid_player.active_audio_track = 0;

	for(uint8_t i = 0; i < DEF_DECODER_MAX_AUDIO_TRACKS; i++)
	{
		vid_player.audio_info[i].bitrate = 0;
		vid_player.audio_info[i].sample_rate = 0;
		vid_player.audio_info[i].ch = 0;
		vid_player.audio_info[i].duration = 0;
		memset(vid_player.audio_info[i].format_name, 0x0, sizeof(vid_player.audio_info[i].format_name));
		memset(vid_player.audio_info[i].short_format_name, 0x0, sizeof(vid_player.audio_info[i].short_format_name));
		memset(vid_player.audio_info[i].track_lang, 0x0, sizeof(vid_player.audio_info[i].track_lang));
		strcpy(vid_player.audio_info[i].format_name, "n/a");
		strcpy(vid_player.audio_info[i].short_format_name, "n/a");
		strcpy(vid_player.audio_info[i].track_lang, "n/a");
		vid_player.audio_info[i].sample_format = RAW_SAMPLE_INVALID;
	}
}

static void Vid_init_ui_data(void)
{
	Vid_panel_init();
}

void Vid_init_thread(void* arg)
{
	(void)arg;
	DEF_LOG_STRING("Thread started.");
	uint32_t result = DEF_ERR_OTHER;
	Sem_state state = { 0, };

	Sem_get_state(&state);

	Vid_frames_init();
	Vid_clock_init();
	Vid_init_variable();
	Vid_exit_full_screen();

	DEF_LOG_RESULT_SMART(result, Util_sync_create(&vid_player.texture_init_free_lock, SYNC_TYPE_NON_RECURSIVE_MUTEX), (result == DEF_SUCCESS), result);
	DEF_LOG_RESULT_SMART(result, Vid_cmd_init(), (result == DEF_SUCCESS), result);

	Util_watch_add(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.state, sizeof(vid_player.state));
	Util_watch_add(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.user_playback_paused, sizeof(vid_player.user_playback_paused));


	for(uint32_t i = 0; i < EYE_MAX; i++)
	{
		Util_watch_add(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.video_x_offset[i], sizeof(vid_player.video_x_offset[i]));
		Util_watch_add(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.video_y_offset[i], sizeof(vid_player.video_y_offset[i]));
		Util_watch_add(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.video_zoom[i], sizeof(vid_player.video_zoom[i]));
	}

	DEF_LOG_RESULT_SMART(result, Vid_load_settings(), (result == DEF_SUCCESS), result);
	VidSub_init(Vid_settings_read().subtitles);
	Player_capture();
	Player_refresh_layout();
	Vid_panel_files_sync_after_settings_load();
	Vid_init_hidden_settings();

	/* 每次启动：底屏固定为「亮」（两态之一）；设置读档后仍保证 Sem 与下屏电源一致 */
	Vid_exit_full_screen();
	Sem_reset_bottom_lcd_idle_timer();

	vid_player.inited = Vid_pipeline_start();
	DEF_LOG_STRING("Thread exit.");
}

void Vid_exit_thread(void* arg)
{
	(void)arg;
	DEF_LOG_STRING("Thread started.");
	vid_player.inited = false;

	Vid_exit_full_screen();
	if(vid_player.main_run)
		Vid_pipeline_shutdown();
	vid_player.main_run = false;
	Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.state);
	Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.user_playback_paused);


	for(uint32_t i = 0; i < EYE_MAX; i++)
	{
		Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.video_x_offset[i]);
		Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.video_y_offset[i]);
		Util_watch_remove(WATCH_HANDLE_VIDEO_PLAYER, &vid_player.video_zoom[i]);
	}

	Player_control_exit();
	Util_sync_destroy(&vid_player.texture_init_free_lock);

	Vid_cmd_destroy();

	vid_player.inited = false;

	DEF_LOG_STRING("Thread exit.");
}
