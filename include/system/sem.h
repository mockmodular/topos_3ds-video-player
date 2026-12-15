#if !defined(DEF_SEM_H)
#define DEF_SEM_H
#include <stdbool.h>
#include <stdint.h>

#define DEF_SEM_ENABLE_ICON
//#define DEF_SEM_ENABLE_NAME
#define DEF_SEM_ICON_PATH				(const char*)"romfs:/gfx/draw/icon/sem_icon.t3x"
#define DEF_SEM_NAME					(const char*)"Settings"

typedef uint8_t Sem_screen_mode;
/** 0=Auto (SBS per video res), 1=2D (400px top), 2=3D. Persisted in settings.txt <11>; schema in <8> disambiguates legacy values. */
#define DEF_SEM_SCREEN_MODE_AUTO		(Sem_screen_mode)(0)
#define DEF_SEM_SCREEN_MODE_400PX		(Sem_screen_mode)(1)
#define DEF_SEM_SCREEN_MODE_3D			(Sem_screen_mode)(2)
#define DEF_SEM_SCREEN_MODE_MAX			(Sem_screen_mode)(DEF_SEM_SCREEN_MODE_3D + 1)

typedef uint8_t Sem_model;
/** Stored console generation for fake mode & logic: 0 = old-gen (O3DS family), 1 = new-gen (N3DS family). */
#define DEF_SEM_MODEL_O3DS					(Sem_model)(0)
#define DEF_SEM_MODEL_N3DS					(Sem_model)(1)
#define DEF_SEM_MODEL_MAX					(Sem_model)(2)
#define DEF_SEM_MODEL_IS_NEW(model)			(bool)((model) == DEF_SEM_MODEL_N3DS)
/** Legacy identifiers — map onto the two generations above (XL / small not distinguished). */
#define DEF_SEM_MODEL_OLD3DS				DEF_SEM_MODEL_O3DS
#define DEF_SEM_MODEL_OLD3DSXL				DEF_SEM_MODEL_O3DS
#define DEF_SEM_MODEL_NEW3DS				DEF_SEM_MODEL_N3DS
#define DEF_SEM_MODEL_NEW3DSXL				DEF_SEM_MODEL_N3DS

/* 在线更新 / 录屏：工程内无对应实现；勿再保留易误导的 URL 或「已开启」宏。 */
#define DEF_SEM_ENABLE_UPDATER				/*(bool)(*/false/*)*/

typedef struct
{
	bool is_debug;					//Whether debug mode is enabled.
	bool is_night;					//Whether night mode is enabled.
	bool is_flash;					//Whether flash mode is enabled.
	bool is_eco;					//Whether eco mode is enabled.
	bool is_wifi_on;				//Whether Wifi is enabled.
	bool is_top_lcd_on;				//Whether top is enabled.
	/* 底屏唯一开关：true=亮 false=息。主循环通过 Sem_update_bottom_lcd 同步硬件背光；Select/空白/自动息屏只改此字段 */
	bool is_bottom_lcd_on;
	double scroll_speed;			//Scroll sensitivity.
	char lang[8];					//Language.
	Sem_screen_mode screen_mode;	//Current screen mode.
} Sem_config;

typedef struct
{
	uint32_t num_of_launch;
	Sem_model console_model; /* Boot core count or the selected fake model. */
} Sem_state;

/* Input/worker callers: synchronized with main-loop auto-dim decisions. */
void Sem_reset_bottom_lcd_idle_timer(void);
void Sem_set_bottom_lcd(bool on);
void Sem_toggle_bottom_lcd(void);
/* Main thread only. Returns true when the five-second timeout closes the bottom LCD. */
bool Sem_update_bottom_lcd(bool auto_dim);

bool Sem_query_init_flag(void);

void Sem_get_config(Sem_config* config);

/* General settings only; use the dedicated setters for the bottom LCD. */
void Sem_set_config(Sem_config* new_config);

void Sem_get_state(Sem_state* state);

/** Fake model: 255=off（按 Util_boot_cpu_core_count：4→N3DS 档否则 O3DS 档），0/1=强制 O/N 档。 */
uint8_t Sem_query_fake_model(void);
void Sem_set_fake_model(uint8_t fake_model);

/** Queue a log dump (same worker as sem Advanced “Dump logs”; ignored if one is already pending). */
void Sem_request_log_dump(void);

void Sem_init(void);

void Sem_exit(void);

#endif //!defined(DEF_SEM_H)
