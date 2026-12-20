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

void Panel_draw_files(const FilesView *files)
{
    char name[FS_NAME_LEN], fit[FS_NAME_LEN], count[32];
    const bool here = files->playing_here;
    float playing_cy = -1.0f;

    if (files->flash_row >= 0)
        Draw_set_refresh_needed(true);

    p_rect(0, 0, VP_SCREEN_W, VP_SCREEN_H, VP_COL_BG);

    if (files->listing->count == 0)
        p_text("empty folder", VP_MARGIN, VP_LIST_Y + VP_ROW_H * 0.5f, VP_FONT_BODY, VP_COL_DIM, VP_LEFT);

    for (int i = files->scroll; i < files->listing->count && i < files->scroll + VP_VISIBLE_ROWS; i++) {
        const FsEntry *e = &files->listing->entries[i];
        const float y  = (float)(VP_LIST_Y + (i - files->scroll) * VP_ROW_H);
        const float cy = y + VP_ROW_H * 0.5f;
        const bool playing = here && e->type == FS_FILE && !strcmp(e->name, Player_view()->name);
        const char *ext = "";

        const bool on = i == files->selected || i == files->flash_row;

        if (i == files->flash_row)
            p_rect(0, y, VP_SCROLLBAR_X, VP_ROW_H, VP_COL_PRESSED);
        if (i == files->selected)
            p_row_cursor(p_cursor_glide(cy, files->drag >= 2), VP_COL_TEXT);
        if (playing)
            playing_cy = cy;

        p_copy(name, sizeof(name), e->name, e->type == FS_DIR ? strlen(e->name) : p_split_ext(e->name, &ext));
        p_text(Font_fit(name, VP_FONT_BODY, VP_LIST_NAME_RIGHT - VP_MARGIN, fit, sizeof(fit)),
               VP_MARGIN, cy, VP_FONT_BODY, on ? VP_COL_TEXT : VP_COL_DIM, VP_LEFT);
        if (e->type == FS_DIR)
            p_chevron(VP_LIST_EXT_X - 4, cy, 1, on ? VP_COL_TEXT : VP_COL_FAINT);
        else
            p_text(ext, VP_LIST_EXT_X, cy, VP_FONT_HINT, VP_COL_FAINT, VP_RIGHT_ALIGN);
    }
    if (playing_cy >= 0.0f)
        p_row_cursor(playing_cy, VP_COL_ACCENT);
    p_scroll_scale(VP_LIST_Y, VP_LIST_CONTENT_BOT - VP_LIST_Y, files->listing->count, VP_VISIBLE_ROWS,
                   files->scroll, files->drag == 3);

    /* Folder name only; the SD card root has none. */
    const char *folder = strrchr(files->path, '/');
    folder = (folder && folder[1]) ? folder + 1 : "sd card";
    count[0] = '\0';
    if (files->listing->count > 0)
        snprintf(count, sizeof(count), "%d / %d", files->selected + 1, files->listing->count);
    p_draw_header(folder, files->can_go_up, count);
    p_draw_tabs();
}
