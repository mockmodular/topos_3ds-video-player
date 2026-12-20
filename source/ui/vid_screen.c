#include "vid_player.h"
#include "vid_screen.h"

#include <math.h>
#include <stdbool.h>

#include "vid_panel.h"
#include "system/draw/draw.h"
#include "system/sem.h"

bool Vid_bottom_lcd_lit(void)
{
	Sem_config c = { 0, };

	Sem_get_config(&c);
	return c.is_bottom_lcd_on;
}

bool Vid_player_top_should_fill_black(void)
{
	if(Vid_panel_current() != VID_PANEL_PLAYER)
		return false;
	return !Vid_bottom_lcd_lit();
}

void Vid_exit_full_screen(void)
{
	Sem_set_bottom_lcd(true);
}

void Vid_toggle_bottom_lcd_player(void)
{
	Sem_toggle_bottom_lcd();
	Vid_panel_show_top_time();

	Draw_set_refresh_needed(true);
}

void Vid_control_full_screen(void)
{
	/* Run on every main-loop iteration, even when eco mode skips drawing. */
	Sem_update_bottom_lcd(Vid_settings_read().auto_dim_5s && Vid_panel_current() == VID_PANEL_PLAYER);
}
