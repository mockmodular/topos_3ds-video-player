#include "system/font.h"
#include "font_osd.h"
#include <citro2d.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

typedef struct {
    uint8_t x, y, width, advance;
    int8_t left;
} OsdGlyph;

typedef struct {
    unsigned px, line, width, height, offset, packed;
} LatinSize;

#include "osd_data.h"

typedef struct {
    OsdGlyph glyphs[128];
    C3D_Tex texture;
} LatinAtlas;

typedef char LatinGlyphLayout[sizeof(OsdGlyph) == 5 ? 1 : -1];
enum { LATIN_COUNT = sizeof(latin_sizes) / sizeof(latin_sizes[0]) };
static LatinAtlas *cache[LATIN_COUNT];
static bool failed[LATIN_COUNT];

/* Each zlib block contains a character table followed by one tiled A4 image.
 * Only keep the table and GPU texture after upload. */
static LatinAtlas *load_atlas(const LatinSize *s)
{
    FILE *f = fopen("romfs:/sarasa/latin.bin", "rb");
    if (!f) return NULL;
    LatinAtlas *atlas = NULL;
    const size_t bytes = sizeof(atlas->glyphs) + s->width * s->height / 2;
    uint8_t *raw = malloc(bytes + s->packed);
    uLongf length = bytes;
    if (!raw || fseek(f, s->offset, SEEK_SET) != 0 ||
        fread(raw + bytes, 1, s->packed, f) != s->packed ||
        uncompress(raw, &length, raw + bytes, s->packed) != Z_OK || length != bytes)
        goto done;

    atlas = malloc(sizeof(*atlas));
    if (!atlas) goto done;
    memcpy(atlas->glyphs, raw, sizeof(atlas->glyphs));
    if (!C3D_TexInit(&atlas->texture, s->width, s->height, GPU_A4)) {
        free(atlas);
        atlas = NULL;
        goto done;
    }
    C3D_TexUpload(&atlas->texture, raw + sizeof(atlas->glyphs));
    C3D_TexSetFilter(&atlas->texture, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&atlas->texture, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
done:
    free(raw);
    fclose(f);
    return atlas;
}

void Font_osd_shutdown(void)
{
    for (unsigned i = 0; i < LATIN_COUNT; ++i) {
        if (cache[i]) {
            C3D_TexDelete(&cache[i]->texture);
            free(cache[i]);
            cache[i] = NULL;
        }
        failed[i] = false;
    }
}

static unsigned text_width(const LatinAtlas *atlas, const unsigned char *text)
{
    unsigned width = 0;
    for (const unsigned char *p = text; *p; ++p) {
        if (*p >= 128 || !atlas->glyphs[*p].advance) return 0;
        width += atlas->glyphs[*p].advance;
    }
    return width;
}

float Font_latin(const char *text, float x, float cy, float z, unsigned px, uint32_t color, FontAlign align)
{
    if (!text || !*text) return 0;
    unsigned i = 0;
    while (i < LATIN_COUNT && latin_sizes[i].px != px) ++i;
    if (i == LATIN_COUNT) return 0;

    const LatinSize *s = &latin_sizes[i];
    if (!cache[i] && !failed[i]) {
        cache[i] = load_atlas(s);
        failed[i] = !cache[i];
    }
    LatinAtlas *atlas = cache[i];
    const unsigned char *start = (const unsigned char *)text;
    unsigned width = atlas ? text_width(atlas, start) : 0;
    /* Fall back for the entire string, preserving the previous OSD line spacing. */
    if (!width) {
        const float scale = px == 11 ? 0.36f : px / 30.0f;
        return color ? Font_label(text, x, cy, z, scale, color, align) : Font_width(text, scale);
    }
    if (!color) return width;
    if (align == FONT_RIGHT) x -= width;
    else if (align == FONT_CENTER) x -= width * 0.5f;
    x = floorf(x + 0.5f);
    const float top = floorf(cy - s->line * 0.5f + 0.5f);
    const float u = 1.0f / s->width, v = 1.0f / s->height;
    C2D_ImageTint tint;
    C2D_PlainImageTint(&tint, color, 1.0f);
    for (const unsigned char *p = start; *p; ++p) {
        const OsdGlyph *g = &atlas->glyphs[*p];
        if (g->width) {
            const Tex3DS_SubTexture sub = {
                g->width, s->line,
                g->x * u, 1.0f - g->y * v,
                (g->x + g->width) * u, 1.0f - (g->y + s->line) * v,
            };
            C2D_DrawImageAt((C2D_Image){ &atlas->texture, &sub }, x + g->left, top, z, &tint, 1.0f, 1.0f);
        }
        x += g->advance;
    }
    return width;
}

void Font_osd(const char *text, float x, float top, float z, uint32_t color, FontAlign align)
{
    Font_latin(text, x, top + 5.5f, z, 11, color, align);
}
