//Includes.
#include "vid_skin.h"
#include "vid_settings.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "system/font.h"
#include "system/draw/draw.h"
#include "video_player.h"
#define SETTINGS_ELEMENTS_V0						(uint8_t)(7)
#define SETTINGS_ELEMENTS_V1						(uint8_t)(9)
#define SETTINGS_ELEMENTS_V2						(uint8_t)(12)
#define SETTINGS_ELEMENTS_V3						(uint8_t)(13)
#define SETTINGS_ELEMENTS_V6						(uint8_t)(18)
#define SETTINGS_ELEMENTS_V7						(uint8_t)(16)
#define SETTINGS_ELEMENTS_V8						(uint8_t)(17)
#define SETTINGS_ELEMENTS_V9						(uint8_t)(20)
#define SETTINGS_ELEMENTS_V10						(uint8_t)(21)
#define SETTINGS_ELEMENTS_V11						(uint8_t)(22)
#define SETTINGS_ELEMENTS_V12						(uint8_t)(23)
#define SETTINGS_ELEMENTS_V13						(uint8_t)(24)
#define SETTINGS_ELEMENTS_V14						(uint8_t)(27)
#define SETTINGS_ELEMENTS_V15						(uint8_t)(28)
#define SETTINGS_ELEMENTS_V16						(uint8_t)(29)
#define SETTINGS_ELEMENTS_V17						(uint8_t)(30)
#define SETTINGS_ELEMENTS_V18						(uint8_t)(35)
#define SETTINGS_ELEMENTS_V19						(uint8_t)(36)
#define SETTINGS_ELEMENTS_V20						(uint8_t)(38)
#define SETTINGS_ELEMENTS_V21						(uint8_t)(39)
#define SETTINGS_ELEMENTS_V22						(uint8_t)(40)
#define SETTINGS_ELEMENTS_V23						(uint8_t)(41)
#define SETTINGS_ELEMENTS_V24						(uint8_t)(42)
#define SETTINGS_ELEMENTS_NEWEST					(uint8_t)(SETTINGS_ELEMENTS_V24)
#include "system/menu.h"
#include "system/topos_setting.h"
#include "system/sem.h"
#include "system/util/file.h"
#include "system/util/hw_config.h"
#include "system/util/err.h"
#include "system/util/log.h"
#include "system/util/speaker.h"
#include "system/util/str.h"
#include "system/util/util.h"

static VidSettings settings;
static LightLock settings_lock;

VidSettings Vid_settings_read(void)
{
	LightLock_Lock(&settings_lock);
	VidSettings copy = settings;
	LightLock_Unlock(&settings_lock);
	return copy;
}

void Vid_settings_apply(VidSettings next)
{
	if(next.volume > 100)
		next.volume = 100;
	LightLock_Lock(&settings_lock);
	bool changed = settings.volume != next.volume;
	settings = next;
	LightLock_Unlock(&settings_lock);
	if(changed)
		Util_speaker_set_volume(DEF_VID_SPEAKER_SESSION_ID, (uint8_t)next.volume);
	Draw_set_refresh_needed(true);
}

void Vid_init_settings(void)
{
	LightLock_Init(&settings_lock);
	settings = (VidSettings){0};
	settings.auto_dim_5s = false;
	settings.fs_browser_root_mode = VID_FS_BROWSER_ROOT_TF;
	settings.osd = true;
	settings.texture_filter_mode = VID_TEX_FILTER_AUTO;
	settings.video_scale_mode = VID_SCALE_FIT;
	settings.seek_duration = 10;
	settings.subtitles = (VidSubPrefs){.pixels = 16, .sarasa_pixels = 16};
	settings.subtitle_depth = VID_SUB_DEPTH_DEFAULT;
	settings.font_choice = VID_FONT_CHN;
	settings.sarasa = true;
	settings.skin = VID_SKIN_CLASSIC;
	settings.pad_turn = VID_TURN_1MIN;
	settings.seek_exact = false;
	/* Output volume; missing <7> in old settings also falls back to unity gain. */
	settings.volume = 100;
	settings.audio_track = 0;

	settings.disable_audio = false;
	settings.disable_video = false;
	settings.use_hw_decoding = true;
	settings.use_hw_color_conversion = VID_HW_CONV_Y2R_X2;
	settings.use_multi_threaded_decoding = true;
}

/* Field 36 of each theme. Cloth and fibre keep the numbers they had before there were four. */
static const uint8_t saved_skin[VID_SKIN_COUNT] = {
	[VID_SKIN_CLASSIC] = 0, [VID_SKIN_CLOTH] = 1, [VID_SKIN_FIBRE] = 2, [VID_SKIN_BLACK] = 3,
};

static uint8_t parse_font_choice(const char *s)
{
	if (s && s[0] >= '0' && s[0] < '0' + VID_FONT_COUNT && !s[1])
		return (uint8_t)(s[0] - '0');
	return VID_FONT_CHN;
}

uint32_t Vid_load_settings(void)
{
	uint8_t settings_valid_until = 0;
	uint8_t* cache = NULL;
	uint32_t result = DEF_ERR_OTHER;
	Str_data out_data[SETTINGS_ELEMENTS_NEWEST] = { 0, };

	{
		char* boot_vid = NULL;
		uint32_t boot_len = 0;
		Topos_md_bundle b = { 0, };
		bool from_boot = Topos_md_boot_take_vid(&boot_vid, &boot_len);

		if(from_boot)
		{
			cache = (uint8_t*)boot_vid;
			result = (boot_len > 0) ? DEF_SUCCESS : DEF_ERR_OTHER;
		}
		else
		{
			(void)Topos_md_read_bundle(&b);
			if(b.vid_len > 0 && b.vid_text)
			{
				cache = (uint8_t*)b.vid_text;
				result = DEF_SUCCESS;
			}
			else
				result = DEF_ERR_OTHER;
		}

		if(result == DEF_SUCCESS)
		{
		const uint8_t settings_element_list[] =
		{
			SETTINGS_ELEMENTS_V24,
			SETTINGS_ELEMENTS_V23,
			SETTINGS_ELEMENTS_V22,
			SETTINGS_ELEMENTS_V21,
			SETTINGS_ELEMENTS_V20,
			SETTINGS_ELEMENTS_V19,
			SETTINGS_ELEMENTS_V18,
			SETTINGS_ELEMENTS_V17,
			SETTINGS_ELEMENTS_V16,
			SETTINGS_ELEMENTS_V15,
			SETTINGS_ELEMENTS_V14,
			SETTINGS_ELEMENTS_V13,
			SETTINGS_ELEMENTS_V12,
			SETTINGS_ELEMENTS_V11,
			SETTINGS_ELEMENTS_V10,
			SETTINGS_ELEMENTS_V9,
			SETTINGS_ELEMENTS_V8,
			SETTINGS_ELEMENTS_V7,
			SETTINGS_ELEMENTS_V6,
			SETTINGS_ELEMENTS_V3,
			SETTINGS_ELEMENTS_V2,
			SETTINGS_ELEMENTS_V1,
			SETTINGS_ELEMENTS_V0,
		};

		//Try to load settings.
		for(uint8_t i = 0; i < DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(settings_element_list); i++)
		{
			DEF_LOG_RESULT_SMART(result, Util_parse_file((char*)cache, settings_element_list[i], out_data), (result == DEF_SUCCESS), result);
			if(result == DEF_SUCCESS)
			{
				settings_valid_until = settings_element_list[i];
				DEF_LOG_INT(settings_valid_until);
				break;
			}
		}
		}
		if(from_boot)
			free(boot_vid);
		else
			Topos_md_bundle_free(&b);
	}

	if(result != DEF_SUCCESS)
		DEF_LOG_STRING("Couldn't read settings file, applying default settings!!!!!");

	settings.texture_filter_mode = VID_TEX_FILTER_AUTO;
	if(settings_valid_until > 0)
	{
		uint8_t z0 = (uint8_t)strtoul(DEF_STR_NEVER_NULL(&out_data[0]), NULL, 10);
		settings.texture_filter_mode = (z0 != 0) ? VID_TEX_FILTER_BILINEAR : VID_TEX_FILTER_NEAREST;
	}
	if(settings_valid_until >= SETTINGS_ELEMENTS_V10)
	{
		uint8_t tm = (uint8_t)strtoul(DEF_STR_NEVER_NULL(&out_data[20]), NULL, 10);
		if(tm <= VID_TEX_FILTER_AUTO)
			settings.texture_filter_mode = tm;
	}
	settings.video_scale_mode = VID_SCALE_FIT;
	if(settings_valid_until >= SETTINGS_ELEMENTS_V11)
	{
		uint8_t sm = (uint8_t)strtoul(DEF_STR_NEVER_NULL(&out_data[21]), NULL, 10);
		if(sm <= VID_SCALE_FIT)
			settings.video_scale_mode = sm;
	}
	settings.fs_browser_root_mode = VID_FS_BROWSER_ROOT_TF;
	if(settings_valid_until >= SETTINGS_ELEMENTS_V12)
	{
		uint8_t br = (uint8_t)strtoul(DEF_STR_NEVER_NULL(&out_data[22]), NULL, 10);
		if(br <= 1)
			settings.fs_browser_root_mode = br;
	}
	settings.osd = true;
	if(settings_valid_until >= SETTINGS_ELEMENTS_V13)
		settings.osd = (strtoul(DEF_STR_NEVER_NULL(&out_data[23]), NULL, 10) != 0);
	if(settings_valid_until >= SETTINGS_ELEMENTS_V14)
	{
		Sem_config sem_cfg = { 0, };
		uint8_t sm  = (uint8_t)strtoul(DEF_STR_NEVER_NULL(&out_data[24]), NULL, 10);
		uint8_t eco = (uint8_t)strtoul(DEF_STR_NEVER_NULL(&out_data[25]), NULL, 10);
		uint8_t fmu = (uint8_t)strtoul(DEF_STR_NEVER_NULL(&out_data[26]), NULL, 10);

		Sem_get_config(&sem_cfg);
		if(sm < DEF_SEM_SCREEN_MODE_MAX)
			sem_cfg.screen_mode = sm;
		sem_cfg.is_eco = (eco != 0);
		Sem_set_config(&sem_cfg);
		if(fmu <= 1)
			Sem_set_fake_model(fmu == 0 ? DEF_SEM_MODEL_N3DS : DEF_SEM_MODEL_O3DS);
		else
			Sem_set_fake_model(255);
	}
	settings.mono_right_eye = settings_valid_until >= SETTINGS_ELEMENTS_V24
		&& !strcmp(DEF_STR_NEVER_NULL(&out_data[41]), "1");
	settings.sbs_swap_eyes = false;
	if(settings_valid_until >= SETTINGS_ELEMENTS_V15)
		settings.sbs_swap_eyes = (strtoul(DEF_STR_NEVER_NULL(&out_data[27]), NULL, 10) != 0);
	settings.audio_track = 0;
	if(settings_valid_until >= SETTINGS_ELEMENTS_V16)
	{
		unsigned long track = strtoul(DEF_STR_NEVER_NULL(&out_data[28]), NULL, 10);
		if(track <= 3)
			settings.audio_track = (uint8_t)track;
	}
	settings.seek_exact = false;
	if(settings_valid_until >= SETTINGS_ELEMENTS_V17)
		settings.seek_exact = (strtoul(DEF_STR_NEVER_NULL(&out_data[29]), NULL, 10) == 1);
	settings.subtitles = (VidSubPrefs){.pixels = 16, .sarasa_pixels = 16};
	settings.subtitle_depth = VID_SUB_DEPTH_DEFAULT;
	if(settings_valid_until >= SETTINGS_ELEMENTS_V23)
	{
		const char *value = DEF_STR_NEVER_NULL(&out_data[40]);
		char *end = NULL;
		long depth = strtol(value, &end, 10);
		if(end != value && !*end && depth >= VID_SUB_DEPTH_MIN && depth <= VID_SUB_DEPTH_MAX)
			settings.subtitle_depth = (int8_t)depth;
	}
	// Sarasa unless the system font was chosen. Older files have no such choice.
	settings.sarasa = settings_valid_until < SETTINGS_ELEMENTS_V21
		|| strcmp(DEF_STR_NEVER_NULL(&out_data[38]), "0");
	settings.font_choice = settings_valid_until >= SETTINGS_ELEMENTS_V19
		? parse_font_choice(DEF_STR_NEVER_NULL(&out_data[35])) : VID_FONT_CHN;
	settings.skin = VID_SKIN_CLASSIC;
	settings.pad_turn = VID_TURN_1MIN;
	if(settings_valid_until >= SETTINGS_ELEMENTS_V20)
	{
		const unsigned long skin = strtoul(DEF_STR_NEVER_NULL(&out_data[36]), NULL, 10);
		const unsigned long turn = strtoul(DEF_STR_NEVER_NULL(&out_data[37]), NULL, 10);
		for(uint8_t i = 0; i < VID_SKIN_COUNT; i++)
			if(saved_skin[i] == skin) settings.skin = i;
		if(turn < VID_TURN_COUNT) settings.pad_turn = (uint8_t)turn;
	}
	if(settings_valid_until >= SETTINGS_ELEMENTS_V18)
	{
		VidSubPrefs *prefs = &settings.subtitles;
		prefs->enabled = strtoul(DEF_STR_NEVER_NULL(&out_data[30]), NULL, 10) == 1;
		prefs->external = strtoul(DEF_STR_NEVER_NULL(&out_data[31]), NULL, 10) == 1;
		unsigned long size = strtoul(DEF_STR_NEVER_NULL(&out_data[32]), NULL, 10);
		if(size >= 12 && size <= 24)
		{
			prefs->pixels = (uint8_t)size;
			// Files without field 39 have one size for both fonts. Round it to a Sarasa size, ties up.
			prefs->sarasa_pixels = size <= 14 ? 14 : size <= 16 ? 16 : 18;
		}
		if(settings_valid_until >= SETTINGS_ELEMENTS_V22)
		{
			size = strtoul(DEF_STR_NEVER_NULL(&out_data[39]), NULL, 10);
			if(size == 14 || size == 16 || size == 18) prefs->sarasa_pixels = (uint8_t)size;
		}
		const char *lang = DEF_STR_NEVER_NULL(&out_data[33]);
		if(*lang) Sub_language(prefs->language, lang);
		unsigned long occurrence = strtoul(DEF_STR_NEVER_NULL(&out_data[34]), NULL, 10);
		if(occurrence < 65536) prefs->occurrence = (unsigned)occurrence;
	}
	settings.use_hw_decoding = ((settings_valid_until > 3) ? (strtoul(DEF_STR_NEVER_NULL(&out_data[3]), NULL, 10) != 0) : true);
	settings.use_hw_color_conversion = ((settings_valid_until > 4) ? (uint8_t)strtoul(DEF_STR_NEVER_NULL(&out_data[4]), NULL, 10) : VID_HW_CONV_Y2R_X2);
	settings.use_multi_threaded_decoding = ((settings_valid_until > 5) ? (strtoul(DEF_STR_NEVER_NULL(&out_data[5]), NULL, 10) != 0) : true);
	/* Clamp before narrowing: legacy software amplification and oversized values become unity gain. */
	settings.volume = ((settings_valid_until > 7) ? (uint16_t)Util_min(strtoul(DEF_STR_NEVER_NULL(&out_data[7]), NULL, 10), 100UL) : 100);
	settings.seek_duration = ((settings_valid_until > 8) ? (uint8_t)Util_max(strtoul(DEF_STR_NEVER_NULL(&out_data[8]), NULL, 10), 0) : 10);
	// From V7 on, fields 12/13 are the stream switches. Older files used 13/14.
	unsigned audio = settings_valid_until >= SETTINGS_ELEMENTS_V7 ? 12 : 13;
	settings.disable_audio = settings_valid_until > audio && strtoul(DEF_STR_NEVER_NULL(&out_data[audio]), NULL, 10) != 0;
	settings.disable_video = settings_valid_until > audio + 1 && strtoul(DEF_STR_NEVER_NULL(&out_data[audio + 1]), NULL, 10) != 0;
	settings.auto_dim_5s = settings_valid_until >= SETTINGS_ELEMENTS_V8 && strtoul(DEF_STR_NEVER_NULL(&out_data[16]), NULL, 10) != 0;

	if(settings.use_hw_color_conversion == VID_HW_CONV_NEON_Y2R)
		settings.use_hw_color_conversion = VID_HW_CONV_Y2R_X2;

	for(uint8_t i = 0; i < DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(out_data); i++)
		Util_str_free(&out_data[i]);

	/* use_hw_decoding：仅表示「允许尝试 MVD」；真实 O3DS / fake O3DS 均保留用户选择。
	 * 能否走硬解由 vid_decode 按片源与硬件能力决定，不可用则自动软解。 */

	if(settings.seek_duration > 99 || settings.seek_duration < 1)
		settings.seek_duration = 10;


	Util_speaker_set_volume(DEF_VID_SPEAKER_SESSION_ID, (uint8_t)settings.volume);
	Vid_log_settings();

	return DEF_SUCCESS;//Settings (or default one) has been loaded.
}

uint32_t Vid_save_settings(void)
{
	uint32_t result = DEF_ERR_OTHER;
	Str_data data = { 0, };
	Sem_config sem_cfg = { 0, };
	uint8_t fake_ui_save = 2;
	uint8_t fq;

	Vid_log_settings();

	Sem_get_config(&sem_cfg);
	fq = Sem_query_fake_model();
	if(fq < DEF_SEM_MODEL_MAX)
		fake_ui_save = (fq == DEF_SEM_MODEL_N3DS) ? (uint8_t)0 : (uint8_t)1;

	Util_str_init(&data);
	Util_str_format_append(&data, "<0>%" PRIu8 "</0>",
		(uint8_t)(settings.texture_filter_mode != VID_TEX_FILTER_NEAREST));
	Util_str_format_append(&data, "<1>%" PRIu8 "</1>", (uint8_t)0);
	Util_str_format_append(&data, "<2>%" PRIu8 "</2>", (uint8_t)0);
	Util_str_format_append(&data, "<3>%" PRIu8 "</3>", (uint8_t)settings.use_hw_decoding);
	Util_str_format_append(&data, "<4>%" PRIu8 "</4>", settings.use_hw_color_conversion);
	Util_str_format_append(&data, "<5>%" PRIu8 "</5>", settings.use_multi_threaded_decoding);
	Util_str_format_append(&data, "<6>%" PRIu8 "</6>", (uint8_t)0);
	Util_str_format_append(&data, "<7>%" PRIu16 "</7>", settings.volume);
	Util_str_format_append(&data, "<8>%" PRIu8 "</8>", settings.seek_duration);
	Util_str_format_append(&data, "<9>1</9>");
	Util_str_format_append(&data, "<10>0</10>");
	Util_str_format_append(&data, "<11>%" PRIu32 "</11>", (uint32_t)0);
	Util_str_format_append(&data, "<12>%" PRIu8 "</12>", settings.disable_audio);
	Util_str_format_append(&data, "<13>%" PRIu8 "</13>", settings.disable_video);
	Util_str_format_append(&data, "<14>%" PRIu16 "</14>", VID_FIXED_RESTART_PLAYBACK_THRESHOLD);
	Util_str_format_append(&data, "<15>%" PRIu8 "</15>", Vid_get_default_num_of_threads());
	Util_str_format_append(&data, "<16>%" PRIu8 "</16>", settings.auto_dim_5s);
	/* <17> legacy: MVD upload mode; fixed Unroll4 (=1) for old parsers. */
	Util_str_format_append(&data, "<17>%" PRIu8 "</17>", (uint8_t)1);
	Util_str_format_append(&data, "<18>0</18>");
	Util_str_format_append(&data, "<19>0</19>");
	Util_str_format_append(&data, "<20>%" PRIu8 "</20>", settings.texture_filter_mode);
	Util_str_format_append(&data, "<21>%" PRIu8 "</21>", settings.video_scale_mode);
	Util_str_format_append(&data, "<22>%" PRIu8 "</22>", settings.fs_browser_root_mode);
	Util_str_format_append(&data, "<23>%" PRIu8 "</23>", (uint8_t)settings.osd);
	Util_str_format_append(&data, "<24>%" PRIu8 "</24>", (uint8_t)sem_cfg.screen_mode);
	Util_str_format_append(&data, "<25>%" PRIu8 "</25>", (uint8_t)(sem_cfg.is_eco ? 1 : 0));
	Util_str_format_append(&data, "<26>%" PRIu8 "</26>", fake_ui_save);
	Util_str_format_append(&data, "<27>%" PRIu8 "</27>", (uint8_t)settings.sbs_swap_eyes);
	Util_str_format_append(&data, "<28>%" PRIu8 "</28>", settings.audio_track);
	Util_str_format_append(&data, "<29>%" PRIu8 "</29>", (uint8_t)settings.seek_exact);
	const VidSubPrefs *prefs = &settings.subtitles;
	Util_str_format_append(&data, "<30>%d</30><31>%d</31><32>%d</32><33>%s</33><34>%u</34>",
		(int)prefs->enabled, (int)prefs->external, (int)prefs->pixels, prefs->language, prefs->occurrence);
	Util_str_format_append(&data, "<35>%u</35>", (unsigned)__atomic_load_n(&settings.font_choice, __ATOMIC_ACQUIRE));
	Util_str_format_append(&data, "<36>%u</36><37>%u</37>", (unsigned)saved_skin[settings.skin < VID_SKIN_COUNT ? settings.skin : VID_SKIN_CLASSIC], (unsigned)settings.pad_turn);
	Util_str_format_append(&data, "<38>%u</38><39>%u</39>", (unsigned)__atomic_load_n(&settings.sarasa, __ATOMIC_ACQUIRE), (unsigned)prefs->sarasa_pixels);
	Util_str_format_append(&data, "<40>%d</40>", (int)settings.subtitle_depth);
	Util_str_format_append(&data, "<41>%d</41>", (int)settings.mono_right_eye);

	{
		Topos_md_bundle b = { 0, };
		result = Topos_md_read_bundle(&b);
		if(result == DEF_SUCCESS)
		{
			DEF_LOG_RESULT_SMART(result, Topos_md_write_bundle(
				b.sem_text ? b.sem_text : "", b.sem_len,
				data.buffer, data.length,
				b.fake_model), (result == DEF_SUCCESS), result);
		}
		Topos_md_bundle_free(&b);
	}

	Util_str_free(&data);
	return result;
}

void Vid_log_settings(void)
{
	DEF_LOG_UINT(settings.texture_filter_mode);
	DEF_LOG_UINT(settings.video_scale_mode);
	DEF_LOG_BOOL(settings.use_hw_decoding);
	DEF_LOG_UINT(settings.use_hw_color_conversion);
	DEF_LOG_BOOL(settings.use_multi_threaded_decoding);
	DEF_LOG_UINT(settings.volume);
	DEF_LOG_UINT(settings.audio_track);
	DEF_LOG_UINT(settings.seek_duration);
	DEF_LOG_BOOL(settings.seek_exact);
	DEF_LOG_UINT(settings.fs_browser_root_mode);
	DEF_LOG_BOOL(settings.osd);
	DEF_LOG_BOOL(settings.sbs_swap_eyes);
	DEF_LOG_BOOL(settings.mono_right_eye);
	DEF_LOG_INT(settings.subtitle_depth);
	DEF_LOG_BOOL(settings.disable_audio);
	DEF_LOG_BOOL(settings.disable_video);
	DEF_LOG_UINT(Vid_get_default_num_of_threads());
	DEF_LOG_BOOL(settings.auto_dim_5s);
}
