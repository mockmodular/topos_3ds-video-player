#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Persisted as field 35. Keep the four region indices stable.
enum { VID_FONT_KOR, VID_FONT_STD, VID_FONT_TWN, VID_FONT_CHN, VID_FONT_COUNT };
typedef enum { FONT_LEFT, FONT_CENTER, FONT_RIGHT } FontAlign;

// All calls belong to the render thread. Begin once after the GPU frame fence.
// Use 14, 16 or 18 px. Zero releases subtitle resources. UTF-8 inputs are borrowed
// only until the call returns. No font, layout or texture handles escape.
bool Font_init(void);
void Font_shutdown(void);
void Font_begin_frame(bool sarasa, unsigned region, unsigned subtitle_px);
bool Font_unavailable(void);

// Bracket file lists and titles so fitting, measuring and drawing use the
// same full Sarasa faces even with a regional system font selected.
void Font_file_text(bool enabled);
float Font_width(const char *text, float scale);
float Font_label(const char *text, float x, float center_y, float z, float scale,
                 uint32_t color, FontAlign align);
const char *Font_fit(const char *text, float scale, float max_width, char *out, size_t cap);
size_t Font_line(const char *text, float scale, float max_width);

// Native Sarasa A-Z, a-z, 0-9 and space. Use 8..16 or 18..32 in even
// steps above 16. Unsupported sizes return 0. Color 0 only measures width.
float Font_latin(const char *text, float x, float center_y, float z, unsigned px,
                 uint32_t color, FontAlign align);

// 11 px diagnostics with separators. Pass the top of the row, not its center.
// File names and user text always use the full text APIs above.
void Font_osd(const char *text, float x, float top, float z, uint32_t color, FontAlign align);

// Overlay spans may be slices of a multiline string.
void Font_measure_span(const char *text, size_t bytes, float sx, float sy, float *w, float *h);
void Font_draw_span(const char *text, size_t bytes, float x, float y, float z,
                    float sx, float sy, uint32_t color);

// Optional read-ahead. Preparing the current cue always works without it.
// Prepare once and draw the same immutable result for each eye.
void Font_prefetch(const char *upcoming);
bool Font_prepare_subtitle(const char *text, unsigned max_width);
void Font_draw_subtitle(float center_x, float bottom_y, float z);
