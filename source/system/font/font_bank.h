#pragma once
#include <citro2d.h>
#include <stddef.h>

// Private render-thread API. All backing allocations belong to the bank.
void Font_release_handle(C2D_Font font);
// Menu atlas of 14, 16 or 18 px, opened on first use. NULL = cannot be opened.
C2D_Font Sarasa_ui(unsigned pixels);
C2D_Font Sarasa_subtitle(unsigned pixels, const char *text);
void Sarasa_release_subtitle(void);
void Sarasa_close(void);
bool Sarasa_recycle_ui(void);
void Sarasa_prepare(C2D_Font font, const char *text, size_t len);
void Sarasa_glyph(C2D_Font font, uint32_t cp);
void Sarasa_prefetch(unsigned px, const char *text);
