#if !defined(DEF_DRAW_TEXT_CACHE_H)
#define DEF_DRAW_TEXT_CACHE_H
#include <stdbool.h>
#include <stddef.h>
#include "citro2d.h"

/*
 * Text layout cache.
 *
 * C2D_TextFontParse() + C2D_TextOptimize() (glyph lookup, positions, sheet sort) used to run for every
 * string on every redraw. This cache keeps the result per (font, exact string), so a string that has
 * not changed since the previous redraw is not laid out again. Drawing (C2D_DrawText) still happens every
 * time, with the caller's position/colour/scale/z, so the rendered output is identical.
 *
 * Rules (all current callers follow them):
 * - Use only from the rendering thread (the main thread that runs Vid_main / Draw_*).
 * - A C2D_Text returned by Draw_text_cache_get() is valid until the next Draw_text_cache_get(),
 *   Draw_text_cache_clear() or Draw_text_cache_destroy() on the same cache: use it (measure / draw)
 *   right away. C2D_DrawText copies the glyphs into the frame's vertex data immediately, so clearing
 *   the cache after a draw does not affect what was already drawn.
 * - Draw_text_cache_get() returning false means "not cached": the caller must fall back to its own
 *   uncached layout path. It never returns partially laid out text.
 * - Destroy the cache before freeing the C2D_Font it was created with.
 */

typedef struct Draw_text_cache Draw_text_cache;

/**
 * @brief Create a cache for one font.
 * @param font (in) Font used for every string in this cache, NULL for the system font.
 * @param max_glyphs (in) Glyph capacity of the cache's own text buffer.
 * @return Cache, or NULL on failure (callers then just use their uncached path).
*/
Draw_text_cache* Draw_text_cache_create(C2D_Font font, size_t max_glyphs);

/**
 * @brief Destroy a cache. NULL is allowed.
*/
void Draw_text_cache_destroy(Draw_text_cache* cache);

/**
 * @brief Drop every cached string. NULL is allowed.
*/
void Draw_text_cache_clear(Draw_text_cache* cache);

// Drop all layouts before releasing or replacing a borrowed font.
void Draw_text_cache_set_font(Draw_text_cache* cache, C2D_Font font);

/**
 * @brief Get the laid out (parsed and optimized) text for str[0..len).
 * @param cache (in) Cache, NULL is allowed (returns false).
 * @param str (in) UTF-8 text, does not need to be NUL terminated.
 * @param len (in) Length in bytes.
 * @param out_text (out) Laid out text.
 * @return true on success, false when the string can not be cached (caller must use its own path).
*/
bool Draw_text_cache_get(Draw_text_cache* cache, const char* str, size_t len, C2D_Text* out_text);

#endif //!defined(DEF_DRAW_TEXT_CACHE_H)
