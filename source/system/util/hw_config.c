//Includes.
#include "system/util/hw_config.h"

#include <stdbool.h>
#include <stdint.h>

#include "3ds.h"

#include "system/util/err_types.h"
#include "system/util/log.h"

//Defines.
//N/A.

//Typedefs.
//N/A.

//Prototypes.
//N/A.

//Variables.
//N/A.

//Code.

uint32_t Util_hw_config_set_screen_state(bool top_screen, bool bottom_screen, bool state)
{
	uint32_t result = DEF_ERR_OTHER;
	uint32_t screen = GSPLCD_SCREEN_BOTH;

	if (top_screen && bottom_screen)
		screen = GSPLCD_SCREEN_BOTH;
	else if (top_screen)
		screen = GSPLCD_SCREEN_TOP;
	else if (bottom_screen)
		screen = GSPLCD_SCREEN_BOTTOM;
	else
		goto invalid_arg;

	result = gspLcdInit();
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(gspLcdInit, false, result);
		goto nintendo_api_failed_0;
	}

	if(state)
	{
		result = GSPLCD_PowerOnBacklight(screen);
		if(result != DEF_SUCCESS)
		{
			DEF_LOG_RESULT(GSPLCD_PowerOnBacklight, false, result);
			goto nintendo_api_failed;
		}
	}
	else
	{
		result = GSPLCD_PowerOffBacklight(screen);
		if(result != DEF_SUCCESS)
		{
			DEF_LOG_RESULT(GSPLCD_PowerOffBacklight, false, result);
			goto nintendo_api_failed;
		}
	}

	gspLcdExit();
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	nintendo_api_failed:
	gspLcdExit();
	//Fallthrough.

	nintendo_api_failed_0:
	return result;
}
