#include "system/font.h"
#include "font_bank.h"
#include "font_osd.h"
#include "text_cache.h"
#include <3ds.h>
#include <citro2d.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { LINE_BYTES = 1024, MAX_LINES = 5 };
static C2D_Font s_font;
static C2D_TextBuf scratch, sub_buf;
static Draw_text_cache *cache;
static unsigned s_applied_font = VID_FONT_COUNT;
static bool s_sarasa, unavailable;
static bool file_text, file_banks;
static unsigned requested_px, sub_size, sub_lines, sub_limit;
static float sub_scale, sub_widths[MAX_LINES];
static C2D_Text sub_rows[MAX_LINES];
static char sub_last[LINE_BYTES];
static bool prepared;

/* Citro2D represents the already mapped regional font with NULL. All four
 * standard regions share one archive. Only non-native handles are owned here. */
static bool load_system(unsigned choice, C2D_Font *out)
{
    static const CFG_Region regions[VID_FONT_COUNT] = {
        [VID_FONT_KOR] = CFG_REGION_KOR, [VID_FONT_STD] = CFG_REGION_JPN,
        [VID_FONT_TWN] = CFG_REGION_TWN, [VID_FONT_CHN] = CFG_REGION_CHN,
    };
    *out = NULL;
    u8 region;
    if (choice >= VID_FONT_COUNT || R_FAILED(CFGU_SecureInfoGetRegion(&region)))
        return false;
    bool standard = region == CFG_REGION_JPN || region == CFG_REGION_USA ||
                    region == CFG_REGION_EUR || region == CFG_REGION_AUS;
    if (region == regions[choice] || (standard && choice == VID_FONT_STD))
        return R_SUCCEEDED(fontEnsureMapped());
    *out = C2D_FontLoadSystem(regions[choice]);
    return *out != NULL;
}


bool Font_init(void)
{
    if (scratch) return true;
    scratch = C2D_TextBufNew(8192);
    if (!scratch) return false;
    cache = Draw_text_cache_create(2048); // Optional acceleration.
    return true;
}

static void reset_subtitles(void)
{
    if (sub_buf) C2D_TextBufClear(sub_buf);
    memset(sub_rows, 0, sizeof(sub_rows));
    sub_size = sub_lines = sub_limit = 0;
    prepared = false;
}

static void release_source(void)
{
    reset_subtitles();
    if (scratch) C2D_TextBufClear(scratch);
    Draw_text_cache_clear(cache);
    if (s_sarasa || file_banks) Sarasa_close();
    if (!s_sarasa) Font_release_handle(s_font);
    file_text = file_banks = false;
    s_font = NULL;
    s_applied_font = VID_FONT_COUNT;
    s_sarasa = unavailable = false;
    requested_px = 0;
}

void Font_shutdown(void)
{
    Font_osd_shutdown();
    release_source();
    Draw_text_cache_destroy(cache);
    cache = NULL;
    if (scratch) C2D_TextBufDelete(scratch);
    if (sub_buf) C2D_TextBufDelete(sub_buf);
    scratch = sub_buf = NULL;
}

void Font_begin_frame(bool sarasa, unsigned region, unsigned subtitle_px)
{
    if (!scratch) return;
    file_text = false;
    prepared = false;
    if (sarasa != s_sarasa || (!sarasa && region != s_applied_font)) {
        release_source();
        s_sarasa = sarasa;
        s_applied_font = region;
        if (sarasa) {
            s_font = Sarasa_ui(16);
            unavailable = !s_font;
        } else unavailable = !load_system(region, &s_font);
    } else if ((sarasa || file_banks) && Sarasa_recycle_ui()) {
        Draw_text_cache_clear(cache);
        C2D_TextBufClear(scratch);
    }
    if (sarasa ? subtitle_px != 14 && subtitle_px != 16 && subtitle_px != 18
               : subtitle_px < 12 || subtitle_px > 24) subtitle_px = 0;
    if (!subtitle_px && (requested_px || sub_buf)) {
        reset_subtitles();
        if (sub_buf) { C2D_TextBufDelete(sub_buf); sub_buf = NULL; }
        if (s_sarasa) {
            Sarasa_release_subtitle();
            unavailable = !s_font;
        }
    }
    requested_px = subtitle_px;
}

bool Font_unavailable(void) { return unavailable; }

void Font_file_text(bool enabled)
{
    file_text = enabled;
}

/* The face for text of this scale. Sarasa is drawn pixel for pixel: the nearest of its three sizes
 * replaces the scale asked for, because resampled glyphs are blurred. Text outside 11..21 px (the
 * large name in the about box) is the exception. The system font is scaled as before. */
static C2D_Font face(float *scale)
{
    if (!file_text && (!s_sarasa || !s_font)) return s_font;
    if (file_text && !s_sarasa) file_banks = true;
    const float want = *scale * 30.0f; /* Citro2D draws every font as if its cells were 30 px high */
    const unsigned px = want <= 15.0f ? 14 : want <= 17.0f ? 16 : 18;
    C2D_Font font = Sarasa_ui(px);
    if (!font) return s_font;
    if (want >= 11.0f && want <= 21.0f) *scale = (float)px / 30.0f;
    return font;
}

static bool layout(C2D_Font font, const char *text, size_t len, C2D_Text *out)
{
    if (!scratch || !text || !len || len > 8192) return false;
    if (Draw_text_cache_get(cache, font, text, len, out)) return true;
    char *copy = malloc(len + 1);
    if (!copy) return false;
    memcpy(copy, text, len);
    copy[len] = 0;
    Sarasa_prepare(font, copy, len);
    C2D_TextBufClear(scratch);
    const char *end = C2D_TextFontParse(out, font, scratch, copy);
    bool ok = end && !*end;
    if (ok) C2D_TextOptimize(out);
    free(copy);
    return ok;
}

/* Width as drawn. This citro2d measures with the system font's scale but draws with the scale of the font;
 * the two differ when the fonts have different cell heights. */
static float p_drawn_width(C2D_Font font, const C2D_Text *t, float scale)
{
    FINF_s *used = font ? C2D_FontGetInfo(font) : NULL;
    FINF_s *sys = used ? C2D_FontGetInfo(NULL) : NULL;
    if (used && sys && used->tglp && sys->tglp && used->tglp->cellHeight && sys->tglp->cellHeight)
        scale *= (float)sys->tglp->cellHeight / (float)used->tglp->cellHeight;
    return t->width * scale;
}


/* Overlay text may be stretched; only a uniform scale can be drawn pixel for pixel. */
static C2D_Font span_face(float *sx, float *sy)
{
    if (fabsf(*sx - *sy) > 0.001f) return s_font;
    C2D_Font font = face(sx);
    *sy = *sx;
    return font;
}

void Font_measure_span(const char *text, size_t bytes, float sx, float sy, float *w, float *h)
{
    C2D_Text row;
    if (!w || !h) return;
    *w = *h = 0;
    C2D_Font font = span_face(&sx, &sy);
    if (!layout(font, text, bytes, &row)) return;
    C2D_TextGetDimensions(&row, sx, sy, w, h);
    *w = p_drawn_width(font, &row, sx);
}

void Font_draw_span(const char *text, size_t bytes, float x, float y, float z,
                    float sx, float sy, uint32_t color)
{
    C2D_Text row;
    C2D_Font font = span_face(&sx, &sy);
    if (!layout(font, text, bytes, &row)) return;
    if (s_sarasa && s_font) { x = floorf(x + 0.5f); y = floorf(y + 0.5f); }
    if (color) C2D_DrawText(&row, C2D_WithColor, x, y, z, sx, sy, color);
    else C2D_DrawText(&row, C2D_AlignLeft, x, y, z, sx, sy);
}

/* One line, vertically centered on cy. Returns its width. */
float Font_label(const char *str, float x, float cy, float z, float scale, u32 color, FontAlign align)
{
    C2D_Text t;
    C2D_Font font = face(&scale);
    if (!str || !layout(font, str, strlen(str), &t)) return 0.0f;
    float w = p_drawn_width(font, &t, scale);
    if (align == FONT_CENTER) x -= w * 0.5f;
    else if (align == FONT_RIGHT) x -= w;
    /* Whole pixels keep the glyph edges sharp. */
    C2D_DrawText(&t, C2D_WithColor, floorf(x + 0.5f), floorf(cy - 15.0f * scale + 0.5f), z, scale, scale, color);
    return w;
}

float Font_width(const char *str, float scale)
{
    C2D_Text t;
    C2D_Font font = face(&scale);
    return str && layout(font, str, strlen(str), &t) ? p_drawn_width(font, &t, scale) : 0.0f;
}

/* Copy str, shortened with "..." when it is wider than max_w. Glyph widths only, nothing is parsed,
 * and the result is the same every frame so that it stays in the layout cache. */
const char *Font_fit(const char *str, float scale, float max_w, char *out, size_t cap)
{
    if (!str || !out || cap < 4) return "";
    C2D_Font font = face(&scale);
    FINF_s *info = C2D_FontGetInfo(font);
    /* Citro2D scales every font to a 30 px cell (same as the subtitle measuring below). */
    float k = scale * 30.0f / ((info && info->tglp && info->tglp->cellHeight)
        ? (float)info->tglp->cellHeight : 30.0f);
    Sarasa_glyph(font, '.');
    charWidthInfo_s *dot = C2D_FontGetCharWidthInfo(font, C2D_FontGlyphIndexFromCodePoint(font, '.'));
    float dots = 3.0f * (dot ? (float)dot->charWidth : 10.0f) * k;
    float width = 0.0f;
    size_t pos = 0, cut = 0;

    while (str[pos]) {
        uint32_t cp;
        ssize_t len = decode_utf8(&cp, (const uint8_t *)&str[pos]);
        if (len <= 0) break;
        Sarasa_glyph(font, cp);
        charWidthInfo_s *w = C2D_FontGetCharWidthInfo(font, C2D_FontGlyphIndexFromCodePoint(font, cp));
        width += (w ? (float)w->charWidth : 30.0f) * k;
        if (width > max_w) {
            if (cut > cap - 4) cut = 0;
            memcpy(out, str, cut);
            strcpy(out + cut, "...");
            return out;
        }
        pos += (size_t)len;
        if (width + dots <= max_w) cut = pos;
    }
    return str;
}

size_t Font_line(const char *str, float scale, float max_w)
{
    if (!str) return 0;
    C2D_Font font = face(&scale);
    FINF_s *info = C2D_FontGetInfo(font);
    float k = scale * 30.0f / ((info && info->tglp && info->tglp->cellHeight)
        ? (float)info->tglp->cellHeight : 30.0f);
    float width = 0.0f;
    size_t pos = 0, space = 0;
    while (str[pos] && str[pos] != '\n') {
        uint32_t cp;
        ssize_t len = decode_utf8(&cp, (const uint8_t *)&str[pos]);
        if (len <= 0) break;
        Sarasa_glyph(font, cp);
        charWidthInfo_s *w = C2D_FontGetCharWidthInfo(font, C2D_FontGlyphIndexFromCodePoint(font, cp));
        width += (w ? (float)w->charWidth : 30.0f) * k;
        if (cp == ' ') space = pos;
        if (width > max_w && pos) return space ? space : pos;
        pos += (size_t)len;
        /* File names often have no spaces. */
        if (cp == '-' || cp == '_' || cp == '.') space = pos;
    }
    return pos;
}


void Font_prefetch(const char *upcoming)
{
    if (requested_px && s_sarasa && s_font)
        Sarasa_prefetch(requested_px, upcoming);
}

bool Font_prepare_subtitle(const char *input, unsigned max_width)
{
    // The same layout and texture must survive both eyes until the next frame.
    if (prepared) return sub_lines > 0;
    if (!input || !*input || !requested_px || !max_width) return false;
    size_t len_bytes = strnlen(input, LINE_BYTES);
    if (len_bytes >= LINE_BYTES) return false;
    prepared = true;
    unsigned pixels = requested_px;
    if (sub_size == pixels && sub_limit == max_width && !strcmp(input, sub_last))
        return sub_lines > 0;
    char text[LINE_BYTES];
    memcpy(text, input, len_bytes + 1);
    sub_limit = max_width;
    if (!sub_buf) sub_buf = C2D_TextBufNew(LINE_BYTES);
    if (!sub_buf) { prepared = false; return false; }
    C2D_TextBufClear(sub_buf);
    strcpy(sub_last, text);
    sub_size = pixels;
    sub_lines = 0;
    C2D_Font font = s_font;
    if (s_sarasa && s_font) {
        // A subtitle must never retain slots from the recyclable UI atlas.
        font = Sarasa_subtitle(pixels, text);
        unavailable = !font;
        Sarasa_prepare(font, text, strlen(text));
    }
    FINF_s *info = C2D_FontGetInfo(font);
    // Citro2D scales every font to a 30 px cell. Measure raw advances with
    // the same cell height to keep wrapping and drawing in agreement.
    sub_scale = (float)pixels / 30.0f;
    float advance_scale = (float)pixels / (info && info->tglp && info->tglp->cellHeight
        ? (float)info->tglp->cellHeight : 30.0f);
    char *line = text;
    while (*line && sub_lines < sizeof(sub_rows)/sizeof(sub_rows[0])) {
        char *p = line, *space = NULL;
        float width = 0, space_width = 0;
        /* Word boundaries when available, glyph boundaries for CJK. */
        while (*p && *p != '\n') {
            uint32_t cp;
            ssize_t len = decode_utf8(&cp, (const uint8_t *)p);
            if (len <= 0) break;
            int index = C2D_FontGlyphIndexFromCodePoint(font, cp);
            charWidthInfo_s *w = C2D_FontGetCharWidthInfo(font, index);
            float next = width + (w ? (float)w->charWidth : 30.0f) * advance_scale;
            if (*p == ' ') { space = p; space_width = width; }
            if (next > (float)max_width && p != line) {
                if (space && space != line) { p = space; width = space_width; }
                break;
            }
            width = next;
            p += len;
        }
        char saved = *p;
        *p = 0;
        C2D_Text *row = &sub_rows[sub_lines];
        if (*line) {
            // A non-NULL result can also mean "buffer full". Never cache an
            // incomplete layout or show a different set of lines to each eye.
            if (C2D_TextFontParse(row, font, sub_buf, line) != p) {
                reset_subtitles();
                return false;
            }
            C2D_TextOptimize(row);
            // Bundled Citro2D reports row->width using the native system font.
            // Center with exactly the same advances used to wrap this face.
            sub_widths[sub_lines] = width;
            ++sub_lines;
        }
        *p = saved;
        if (!saved || (p == line && saved != '\n')) break;
        line = p + (saved == '\n' || saved == ' ');
    }
    return sub_lines > 0;
}

void Font_draw_subtitle(float center_x, float bottom_y, float z)
{
    if (!prepared) return;
    float y = bottom_y - (float)(sub_lines * (sub_size + 2));
    static const int offset[][2] = {{-1,0},{1,0},{0,-1},{0,1},{0,0}};
    for (unsigned i = 0; i < sub_lines; ++i) {
        C2D_Text *row = &sub_rows[i];
        float x = floorf(center_x - sub_widths[i] * 0.5f);
        for (unsigned j = 0; j < 5; ++j)
            C2D_DrawText(row, C2D_WithColor, x + (float)offset[j][0], y + (float)offset[j][1],
                         z, sub_scale, sub_scale, j == 4 ? 0xffffffffu : 0xff000000u);
        y += (float)(sub_size + 2);
    }
}

