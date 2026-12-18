/* Settings engine: config/state persistence, main-loop bottom backlight control.
 * Full-screen Sem UI (Sem_main / Sem_hid) removed — use player Settings panel only. */

#include "system/sem.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "3ds.h"

#include "system/topos_setting.h"
#include "system/draw/draw.h"
#include "system/util/err.h"
#include "system/util/file.h"
#include "system/util/hid.h"
#include "system/util/hw_config.h"
#include "system/util/log.h"
#include "system/util/str.h"
#include "system/util/sync.h"
#include "system/util/util.h"
#include "system/util/watch.h"

typedef struct {
	Sem_model fake_model;
} Sem_internal_state;

static uint32_t Sem_persist_fake_model_to_disk(void);

static bool sem_already_init = false;
static Sem_internal_state sem_internal_state = { 0, };
static uint64_t sem_bottom_idle_tick;
static aptHookCookie sem_apt_hook;
static uint32_t sem_backlight_resync;
/* Accessed only by the main loop. */
static bool sem_backlight_known;
static bool sem_backlight_applied;
static bool sem_backlight_attempted;
static bool sem_backlight_attempt_target;
static uint64_t sem_backlight_retry_tick;
static Sem_state sem_state = { 0, };
static Sem_config sem_config = { 0, };
static Sync_data sem_config_state_mutex = { 0, };

static const char* sem_model_name[2] = { "O3DS", "N3DS", };

/* 与 CFG 无关：启动时冻结的可用核数 == 4 → N3DS 档，否则 O3DS 档（须已在 Util_init 之后调用）。 */
static Sem_model sem_console_model_from_cpu_cores(void)
{
	return (Util_boot_cpu_core_count() == 4u) ? DEF_SEM_MODEL_N3DS : DEF_SEM_MODEL_O3DS;
}

/* APT callbacks only signal; all hardware calls stay on the main thread. */
static void Sem_apt_callback(APT_HookType hook, void* arg)
{
	(void)arg;
	if(hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP)
		__atomic_store_n(&sem_backlight_resync, 1, __ATOMIC_RELEASE);
}

void Sem_reset_bottom_lcd_idle_timer(void)
{
	if(!sem_already_init)
		return;
	Util_sync_lock(&sem_config_state_mutex, UINT64_MAX);
	sem_bottom_idle_tick = svcGetSystemTick();
	Util_sync_unlock(&sem_config_state_mutex);
}

void Sem_set_bottom_lcd(bool on)
{
	if(!sem_already_init)
		return;
	Util_sync_lock(&sem_config_state_mutex, UINT64_MAX);
	sem_config.is_bottom_lcd_on = on;
	sem_bottom_idle_tick = svcGetSystemTick();
	Util_sync_unlock(&sem_config_state_mutex);
	Draw_set_refresh_needed(true);
}

void Sem_toggle_bottom_lcd(void)
{
	if(!sem_already_init)
		return;
	Util_sync_lock(&sem_config_state_mutex, UINT64_MAX);
	sem_config.is_bottom_lcd_on = !sem_config.is_bottom_lcd_on;
	sem_bottom_idle_tick = svcGetSystemTick();
	Util_sync_unlock(&sem_config_state_mutex);
	Draw_set_refresh_needed(true);
}

bool Sem_update_bottom_lcd(bool auto_dim)
{
	bool dimmed = false;
	bool target;
	uint64_t now;
	uint32_t result;
	if(!sem_already_init)
		return false;

	Util_sync_lock(&sem_config_state_mutex, UINT64_MAX);
	now = svcGetSystemTick();
	if(__atomic_exchange_n(&sem_backlight_resync, 0, __ATOMIC_ACQ_REL))
	{
		sem_backlight_known = false;
		sem_backlight_attempted = false;
		sem_bottom_idle_tick = now;
		Draw_set_refresh_needed(true);
	}
	if(!auto_dim || !sem_config.is_bottom_lcd_on)
		sem_bottom_idle_tick = now;
	else if(now - sem_bottom_idle_tick >= (uint64_t)SYSCLOCK_ARM11 * 5)
	{
		sem_config.is_bottom_lcd_on = false;
		dimmed = true;
	}
	target = sem_config.is_bottom_lcd_on;
	Util_sync_unlock(&sem_config_state_mutex);

	if(dimmed)
		Draw_set_refresh_needed(true);
	if(sem_backlight_known && sem_backlight_applied == target)
		return dimmed;
	/* Retry failed requests at most once a second; new targets apply immediately. */
	if(sem_backlight_attempted && sem_backlight_attempt_target == target
	&& now - sem_backlight_retry_tick < (uint64_t)SYSCLOCK_ARM11)
		return dimmed;
	sem_backlight_attempted = true;
	sem_backlight_attempt_target = target;
	sem_backlight_retry_tick = now;
	result = Util_hw_config_set_screen_state(false, true, target);
	if(result == DEF_SUCCESS)
	{
		sem_backlight_applied = target;
		sem_backlight_known = true;
	}
	else
	{
		sem_backlight_known = false;
		DEF_LOG_RESULT(Util_hw_config_set_screen_state, false, result);
	}
	return dimmed;
}

bool Sem_query_init_flag(void)
{
	return sem_already_init;
}

void Sem_get_config(Sem_config* config)
{
	if(!sem_already_init || !config)
		return;
	Util_sync_lock(&sem_config_state_mutex, UINT64_MAX);
	memcpy(config, &sem_config, sizeof(Sem_config));
	Util_sync_unlock(&sem_config_state_mutex);
}

void Sem_set_config(Sem_config* new_config)
{
	if(!sem_already_init || !new_config)
		return;

	Util_sync_lock(&sem_config_state_mutex, UINT64_MAX);

	if(new_config->screen_mode >= DEF_SEM_SCREEN_MODE_MAX)
		new_config->screen_mode = DEF_SEM_SCREEN_MODE_AUTO;
	/* Bottom LCD has dedicated setters: a stale settings snapshot must not undo input/auto-dim. */
	new_config->is_bottom_lcd_on = sem_config.is_bottom_lcd_on;
	memcpy(&sem_config, new_config, sizeof(Sem_config));

	Util_sync_unlock(&sem_config_state_mutex);
}

void Sem_get_state(Sem_state* state)
{
	if(!sem_already_init || !state)
		return;
	Util_sync_lock(&sem_config_state_mutex, UINT64_MAX);
	memcpy(state, &sem_state, sizeof(Sem_state));
	Util_sync_unlock(&sem_config_state_mutex);
}

static uint32_t Sem_persist_fake_model_to_disk(void)
{
	uint32_t result = DEF_ERR_OTHER;
	Topos_md_bundle b = { 0, };

	result = Topos_md_read_bundle(&b);
	if(result == DEF_SUCCESS)
	{
		DEF_LOG_RESULT_SMART(result, Topos_md_write_bundle(
			b.sem_text ? b.sem_text : "", b.sem_len,
			b.vid_text ? b.vid_text : "", b.vid_len,
			sem_internal_state.fake_model), (result == DEF_SUCCESS), result);
	}
	Topos_md_bundle_free(&b);
	return result;
}

uint8_t Sem_query_fake_model(void)
{
	if(!sem_already_init)
		return 255;
	return sem_internal_state.fake_model;
}

void Sem_set_fake_model(uint8_t fake_model)
{
	if(!sem_already_init)
		return;

	Util_sync_lock(&sem_config_state_mutex, UINT64_MAX);

	bool model_changed = (sem_internal_state.fake_model != fake_model);
	sem_internal_state.fake_model = fake_model;
	if(fake_model < DEF_SEM_MODEL_MAX)
		sem_state.console_model = fake_model;
	else
		sem_state.console_model = sem_console_model_from_cpu_cores();

	if(!DEF_SEM_MODEL_IS_NEW(sem_state.console_model))
		osSetSpeedupEnable(false);
	else
		osSetSpeedupEnable(true);

	Util_sync_unlock(&sem_config_state_mutex);

	Draw_set_refresh_needed(true);
	// Loading video settings also reapplies the model selected at boot.
	if(model_changed)
		Sem_persist_fake_model_to_disk();
}

void Sem_request_log_dump(void)
{
	/* Dump logs 设置项已移除，不再排队导出
	if(!sem_already_init)
		return;
	if(sem_dump_log_request)
		return;
	sem_dump_log_request = true;
	*/
	(void)0;
}

void Sem_init(void)
{
	DEF_LOG_STRING("Initializing...");
	uint32_t result = DEF_ERR_OTHER;
	Str_data data[14] = { 0, };
	Sem_config config = { 0, };
	Sem_state state = { 0, };

	config.is_debug = false;
	config.is_night = true;
	config.is_eco = true;
	config.is_wifi_on = false;
	config.is_top_lcd_on = true;
	config.is_bottom_lcd_on = true;
	config.scroll_speed = 0.5;
	config.screen_mode = DEF_SEM_SCREEN_MODE_AUTO;
	sem_config = config;

	state.console_model = DEF_SEM_MODEL_O3DS;
	sem_state = state;

	result = Util_sync_create(&sem_config_state_mutex, SYNC_TYPE_NON_RECURSIVE_MUTEX);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Util_sync_create, false, result);
		return;
	}

	state.console_model = sem_console_model_from_cpu_cores();
	DEF_LOG_FORMAT("Model : %s (boot cpu cores=%" PRIu8 ")", sem_model_name[state.console_model],
		Util_boot_cpu_core_count());

	{
		Topos_md_bundle bundle = { 0, };
		(void)Topos_md_read_bundle(&bundle);

		if(bundle.fake_model < DEF_SEM_MODEL_MAX)
		{
			state.console_model = bundle.fake_model;
			sem_internal_state.fake_model = state.console_model;
			DEF_LOG_FORMAT("Using fake model : %s", sem_model_name[state.console_model]);
		}
		else
			sem_internal_state.fake_model = 255;

		if(!DEF_SEM_MODEL_IS_NEW(state.console_model))
			osSetSpeedupEnable(false);

		result = DEF_ERR_OTHER;
		if(bundle.sem_len > 0 && bundle.sem_text)
			result = DEF_SUCCESS;

		if(result == DEF_SUCCESS)
		{
			DEF_LOG_RESULT_SMART(result, Util_parse_file(bundle.sem_text, 14, data), (result == DEF_SUCCESS), result);
			if(result != DEF_SUCCESS)
				DEF_LOG_RESULT_SMART(result, Util_parse_file(bundle.sem_text, 13, data), (result == DEF_SUCCESS), result);
			if(result != DEF_SUCCESS)
				DEF_LOG_RESULT_SMART(result, Util_parse_file(bundle.sem_text, 12, data), (result == DEF_SUCCESS), result);
			if(result != DEF_SUCCESS)
				DEF_LOG_RESULT_SMART(result, Util_parse_file(bundle.sem_text, 11, data), (result == DEF_SUCCESS), result);

			if(!Util_str_has_data(&data[11]))
			{
				Util_str_init(&data[11]);
				Util_str_set(&data[11], "175");
			}
			if(!Util_str_has_data(&data[11]))
				result = DEF_ERR_OUT_OF_MEMORY;

			if(result == DEF_SUCCESS)
			{
			config.scroll_speed = 0.5;
			/* <4> 曾为 Send app info，已移除；读档时忽略 */
			state.num_of_launch = (uint32_t)strtoul(DEF_STR_NEVER_NULL(&data[5]), NULL, 10);
			config.is_night = true;
			config.is_eco = (strtoul(DEF_STR_NEVER_NULL(&data[7]), NULL, 10) != 0);
			if(Util_str_has_data(&data[13]))
				(void)strtoul(DEF_STR_NEVER_NULL(&data[13]), NULL, 10); /* 忽略：Debug 已取消 */
			config.is_debug = false;
			{
				uint32_t screen_schema = 0;
				Sem_screen_mode sm = (Sem_screen_mode)strtoul(DEF_STR_NEVER_NULL(&data[11]), NULL, 10);
				if(Util_str_has_data(&data[8]))
					screen_schema = (uint32_t)strtoul(DEF_STR_NEVER_NULL(&data[8]), NULL, 10);
				if(screen_schema < 1)
				{
					if(sm == (Sem_screen_mode)3)
						sm = DEF_SEM_SCREEN_MODE_3D;
					else if(sm == (Sem_screen_mode)2)
						sm = DEF_SEM_SCREEN_MODE_AUTO;
					else if(sm > (Sem_screen_mode)3)
						sm = DEF_SEM_SCREEN_MODE_AUTO;
				}
				else if(sm >= DEF_SEM_SCREEN_MODE_MAX)
					sm = DEF_SEM_SCREEN_MODE_AUTO;
				config.screen_mode = sm;
			}
			sem_config = config;
			}
		}
		Topos_md_boot_stash_vid(&bundle);
		Topos_md_bundle_free(&bundle);
	}

	for(uint8_t i = 0; i < 14; i++)
		Util_str_free(&data[i]);

	config = sem_config;
	sem_config = config;
	sem_state = state;


	Util_watch_add(WATCH_HANDLE_SETTINGS_MENU, &sem_config.screen_mode, sizeof(sem_config.screen_mode));
	Util_watch_add(WATCH_HANDLE_SETTINGS_MENU, &sem_config.is_eco, sizeof(sem_config.is_eco));

	Util_hid_reset_key_state(HID_KEY_BIT_ALL);
	Draw_set_refresh_needed(true);

	/* 启动默认：底屏逻辑为「亮」（与 Player 里 Select / 空白区切换的同一开关）。静态 sem_config 曾全零时 bool 为假，必须在此钉死默认。 */
	sem_config.is_top_lcd_on = true;
	sem_config.is_bottom_lcd_on = true;

	sem_already_init = true;
	sem_bottom_idle_tick = svcGetSystemTick();
	sem_backlight_known = false;
	sem_backlight_attempted = false;
	__atomic_store_n(&sem_backlight_resync, 0, __ATOMIC_RELEASE);
	aptHook(&sem_apt_hook, Sem_apt_callback, NULL);

	DEF_LOG_STRING("Initialized.");
}

void Sem_exit(void)
{
	DEF_LOG_STRING("Exiting...");
	uint32_t result = DEF_ERR_OTHER;
	Str_data data = { 0, };
	Sem_config config = { 0, };
	Sem_state state = { 0, };

	Sem_get_config(&config);
	Sem_get_state(&state);
	Util_str_init(&data);

	state.num_of_launch++;

	Util_str_format_append(&data, "<0>%s</0>", config.lang);
	Util_str_format_append(&data, "<1>0</1>");
	Util_str_format_append(&data, "<2>0</2>"); /* Retired setting; preserve file schema. */
	Util_str_format_append(&data, "<3>%f</3>", config.scroll_speed);
	Util_str_format_append(&data, "<4>0</4>");
	Util_str_format_append(&data, "<5>%" PRIu32 "</5>", state.num_of_launch);
	Util_str_format_append(&data, "<6>%" PRIu8 "</6>", config.is_night);
	Util_str_format_append(&data, "<7>%" PRIu8 "</7>", config.is_eco);
	Util_str_format_append(&data, "<8>1</8>");
	Util_str_format_append(&data, "<9>0</9><10>0</10>");
	Util_str_format_append(&data, "<11>%" PRIu8 "</11>", config.screen_mode);
	Util_str_format_append(&data, "<12>0</12>");
	Util_str_format_append(&data, "<13>0</13>");

	sem_already_init = false;
	aptUnhook(&sem_apt_hook);

	{
		Topos_md_bundle b = { 0, };
		result = Topos_md_read_bundle(&b);
		if(result == DEF_SUCCESS)
		{
			DEF_LOG_RESULT_SMART(result, Topos_md_write_bundle(
				data.buffer, data.length,
				b.vid_text ? b.vid_text : "", b.vid_len,
				sem_internal_state.fake_model), (result == DEF_SUCCESS), result);
		}
		Topos_md_bundle_free(&b);
	}
	Util_str_free(&data);


	Util_watch_remove(WATCH_HANDLE_SETTINGS_MENU, &sem_config.screen_mode);
	Util_watch_remove(WATCH_HANDLE_SETTINGS_MENU, &sem_config.is_eco);

	Util_sync_destroy(&sem_config_state_mutex);

	DEF_LOG_STRING("Exited.");
}
