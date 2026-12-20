#include "panel_widgets.h"
#include "vid_player.h"
#include "vid_panel_layout.h"
#include "vid_panel_theme.h"
#include "vid_numerals.h"
#include "system/font.h"
#include "system/draw/draw.h"
#include "system/util/util.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* The selected row shows all its options; the others only what is chosen. */
static void p_draw_options(OptionBounds *bounds, const VpSettingRowDesc *d, int value, float cy)
{
    float x = VP_RIGHT;
    for (int k = 0; k < d->num_opts; k++)
        x -= Font_width(d->opt_labels[k], VP_FONT_BODY) + (k ? VP_SET_OPTION_GAP : 0.0f);
    for (int k = 0; k < d->num_opts; k++) {
        bounds->x[k] = x;
        x += p_text(d->opt_labels[k], x, cy, VP_FONT_BODY, k == value ? VP_COL_TEXT : VP_COL_FAINT, VP_LEFT) + VP_SET_OPTION_GAP;
    }
    bounds->x[d->num_opts] = x;
    bounds->count = d->num_opts;
}

void Panel_draw_settings(OptionBounds *bounds)
{
    VpSettingsView sv;
    char text[64], fit[64];
    vid_panel_settings_fill_view(&sv);

    p_rect(0, 0, VP_SCREEN_W, VP_SCREEN_H, VP_COL_BG);

    for (int row = 0; row < sv.row_count; row++) {
        const VpSettingRowDesc *d = vid_panel_settings_row(row);
        const float cy = VP_SET_Y + (float)row * VP_SET_ROW_H + VP_SET_ROW_H * 0.5f;
        const bool  on = row == sv.selected_row;
        const u32   color = on ? VP_COL_TEXT : VP_COL_DIM;
        if (!d) continue;
        if (on) {
            p_row_cursor(p_cursor_glide(cy, false), VP_COL_TEXT);
            bounds->count = 0;
        }
        p_text(d->label, VP_MARGIN, cy, VP_FONT_BODY, color, VP_LEFT);
        (void)vid_panel_settings_value_text(row, text, sizeof(text));

        switch (d->kind) {
            case VP_SETTING_ROW_CHOICE:
                if (on) p_draw_options(bounds, d, sv.values[row], cy);
                else p_text(text, VP_RIGHT, cy, VP_FONT_BODY, color, VP_RIGHT_ALIGN);
                break;
            case VP_SETTING_ROW_STEPPER: {
                const float right = on ? VP_RIGHT - 14.0f : VP_RIGHT;
                const float w = p_text(Font_fit(text, VP_FONT_BODY, 150.0f, fit, sizeof(fit)), right, cy, VP_FONT_BODY, color, VP_RIGHT_ALIGN);
                if (!on) break;
                p_chevron(floorf(right - w - 12.0f), cy, -1, VP_COL_DIM);
                p_chevron(VP_SET_CHEVRON_X, cy, 1, VP_COL_DIM);
                bounds->x[0] = right - w - 22.0f;
                bounds->x[1] = right - w * 0.5f;
                bounds->x[2] = VP_SCREEN_W;
                bounds->count = 2;
                break;
            }
            case VP_SETTING_ROW_SLIDER: {
                const float part = (float)(sv.values[row] - d->slider_min) / (float)(d->slider_max - d->slider_min);
                p_value_scale(VP_SET_SLIDER_X, VP_SET_SLIDER_W, cy, part, color, color);
                p_text(text, VP_RIGHT, cy, VP_FONT_BODY, color, VP_RIGHT_ALIGN);
                break;
            }
            case VP_SETTING_ROW_SUBMENU:
                p_text(text, VP_SET_SUMMARY_RIGHT, cy, VP_FONT_SMALL, VP_COL_FAINT, VP_RIGHT_ALIGN);
                p_chevron(VP_SET_CHEVRON_X, cy, 1, on ? VP_COL_TEXT : VP_COL_FAINT);
                break;
        }
    }

    const VpSettingRowDesc *sel = vid_panel_settings_row(sv.selected_row);
    if (sel)
        p_text(vid_panel_settings_hint(sel->id), VP_MARGIN, VP_SET_HINT_CY, VP_FONT_SMALL, VP_COL_FAINT, VP_LEFT);

    p_draw_header(sv.title, vid_panel_settings_can_go_back(), "about  y");
    p_draw_tabs();
}
