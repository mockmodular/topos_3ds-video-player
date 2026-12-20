#include "font_stream.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

enum {
    PER_BLOCK = 16,
    BLOCKS = (FONT_GLYPHS + PER_BLOCK - 1) / PER_BLOCK,
    MAX_RAW = PER_BLOCK * FONT_RECORD_MAX,
};

struct FontStream {
    FILE *file;
    z_stream decoder;
    unsigned px, stride, cached;
    uint32_t offsets[BLOCKS + 1];
    uint8_t packed[MAX_RAW + 64], raw[MAX_RAW];
};

void Font_stream_close(FontStream *s)
{
    if (!s) return;
    if (s->decoder.state) inflateEnd(&s->decoder);
    if (s->file) fclose(s->file);
    free(s);
}

FontStream *Font_stream_open(unsigned px)
{
    if (px != 14 && px != 16 && px != 18) return NULL;
    FontStream *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    char path[48];
    snprintf(path, sizeof(path), "romfs:/sarasa/%u.bin", px);
    s->file = fopen(path, "rb");
    uint16_t h[6];
    if (!s->file || fread(h, 1, sizeof(h), s->file) != sizeof(h) ||
        memcmp(h, "TSG2", 4) || h[2] != px || h[3] != FONT_GLYPHS ||
        h[4] != PER_BLOCK || h[5] != BLOCKS ||
        fread(s->offsets, 1, sizeof(s->offsets), s->file) != sizeof(s->offsets) ||
        s->offsets[0] != sizeof(h) + sizeof(s->offsets) ||
        fseek(s->file, 0, SEEK_END) || ftell(s->file) != (long)s->offsets[BLOCKS])
        goto fail;
    for (unsigned i = 0; i < BLOCKS; ++i) {
        uint32_t size = s->offsets[i+1] - s->offsets[i];
        if (!size || size > sizeof(s->packed)) goto fail;
    }
    if (inflateInit(&s->decoder) != Z_OK) goto fail;
    s->px = px;
    s->stride = 3u + px*px/2u;
    s->cached = BLOCKS;
    return s;
fail:
    Font_stream_close(s);
    return NULL;
}

static bool unpack(FontStream *s, unsigned block)
{
    unsigned start = s->offsets[block], size = s->offsets[block+1] - start;
    unsigned count = FONT_GLYPHS - block*PER_BLOCK;
    if (count > PER_BLOCK) count = PER_BLOCK;
    unsigned expected = count * s->stride;
    s->cached = BLOCKS; // A failed read must not expose stale or partial data.
    if (fseek(s->file, (long)start, SEEK_SET) ||
        fread(s->packed, 1, size, s->file) != size ||
        inflateReset(&s->decoder) != Z_OK) return false;
    z_stream *z = &s->decoder;
    z->next_in = s->packed;
    z->avail_in = size;
    z->next_out = s->raw;
    z->avail_out = expected;
    if (inflate(z, Z_FINISH) != Z_STREAM_END || z->avail_in || z->avail_out) return false;
    s->cached = block;
    return true;
}

bool Font_stream_read(FontStream *s, uint16_t id, uint8_t *out)
{
    if (!s || id >= FONT_GLYPHS || !out) return false;
    unsigned block = id / PER_BLOCK;
    if (s->cached != block && !unpack(s, block)) return false;
    const uint8_t *record = s->raw + (id % PER_BLOCK)*s->stride;
    if (record[1] > s->px) return false;
    memcpy(out, record, s->stride);
    return true;
}
