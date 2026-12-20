#include "font_bank.h"
#include "font_reader.h"
#include <3ds.h>
#include <stdio.h>
#include <zlib.h>
#include <stdlib.h>
#include <string.h>
#include <3ds/util/utf.h>

// One A4 sheet and BMP-to-slot map per atlas. All atlases share one immutable
// disk record index, loaded by open_index() and freed by Sarasa_close().
typedef struct {
    C2D_Font font;
    FINF_s *info;
    FontStream *stream;
    // Only subtitle slots are reused during playback. Slot 0 is permanent.
    u16 *owner;
    u8 *recent, *pinned;
    unsigned hand;
    unsigned pixels, count, used, slots;
} Atlas;

enum { UI_SIZES = 3 }; // 14, 16 and 18 px
static Atlas ui[UI_SIZES], sub;
static bool ui_failed[UI_SIZES]; // do not read the card again on every draw
static u16 *record_index;

static Atlas *ui_atlas(C2D_Font font)
{
    for (unsigned i = 0; font && i < UI_SIZES; ++i)
        if (ui[i].font == font) return &ui[i];
    return NULL;
}

void Font_release_handle(C2D_Font font)
{
    if (!font) return;
    C2D_FontFree(font);
#ifdef TOPOS_C2D_FREE_HANDLE
    // Only for the pinned library identified in the Makefile.
    free(font);
#endif
}

static void release(Atlas *a)
{
    Font_release_handle(a->font);
    Font_stream_close(a->stream);
    free(a->owner);
    *a = (Atlas){0};
}

void Sarasa_release_subtitle(void)
{
    Font_reader_stop();
    release(&sub);
}

void Sarasa_close(void)
{
    Sarasa_release_subtitle();
    for (unsigned i = 0; i < UI_SIZES; ++i) {
        release(&ui[i]);
        ui_failed[i] = false;
    }
    free(record_index);
    record_index = NULL;
}

// The 3DS stores 8x8 texture tiles in Morton order, low nibble first.
static unsigned spread(unsigned v)
{
    return (v & 1u) | ((v & 2u) << 1) | ((v & 4u) << 2);
}

// Second chance eviction. Existing glyphs for the entire incoming cue
// are pinned before the first miss, so a replacement cannot damage that cue.
static unsigned acquire_slot(Atlas *a)
{
    if (a->used < a->slots) return a->used++;
    if (!a->owner) return 0;
    for (unsigned scan = 0; scan < 2 * a->slots; ++scan) {
        if (++a->hand == a->slots) a->hand = 1;
        unsigned slot = a->hand;
        if (a->pinned[slot]) continue;
        if (a->recent[slot]) { a->recent[slot] = 0; continue; }
        a->info->cmap->indexTable[a->owner[slot]] = 0xffff;
        return slot;
    }
    return 0;
}

static void put(Atlas *a, unsigned cp)
{
    if (cp >= 65536 || !a->info) return;
    u16 *map = a->info->cmap->indexTable;
    if (map[cp] != 0xffff) return;
    unsigned id = record_index[cp];
    if (id >= a->count) return;

    u8 data[FONT_RECORD_MAX];
    unsigned px = a->pixels;
    if (!(a == &sub && Font_reader_take(px, (u16)id, data)) &&
        !Font_stream_read(a->stream, (u16)id, data)) return;
    TGLP_s *t = a->info->tglp;
    bool first = !a->used;
    unsigned slot = acquire_slot(a);
    if (!slot && !first) return;
    if (a->owner) {
        a->owner[slot] = (u16)cp;
        a->recent[slot] = a->pinned[slot] = 1;
    }
    unsigned x0 = 1 + (slot % t->nRows) * (px + 1);
    unsigned y0 = 1 + (slot / t->nRows) * (px + 1);
    for (unsigned y = 0; y < px; ++y) {
        unsigned ty = y0 + y;
        unsigned row = (ty / 8u) * 8192u + 2u * spread(ty);
        for (unsigned x = 0; x < px; ++x) {
            unsigned tx = x0 + x;
            unsigned pos = row + (tx / 8u) * 64u + spread(tx);
            unsigned alpha = (data[3 + (y*px + x)/2] >> ((x & 1u)*4u)) & 15u;
            u8 *dest = &t->sheetData[pos / 2u];
            unsigned shift = 4u * (pos & 1u);
            *dest = (u8)((*dest & ~(15u << shift)) | (alpha << shift));
        }
    }
    memcpy(&a->info->cwdh->widths[slot], data, 3);
    map[cp] = (u16)slot;
}

// A blank atlas compresses to under 1 KiB. Citro2D takes its own copy
// in linear memory. Discard the temporary buffer before loading any glyphs.
static C2D_Font open_template(unsigned px)
{
    uint8_t packed[1024];
    char path[48];
    snprintf(path, sizeof(path), "romfs:/sarasa/%u.bcfnt.z", px);
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    size_t size = fread(packed, 1, sizeof(packed), file);
    fclose(file);
    if (!size || size == sizeof(packed)) return NULL;
    unsigned cols = 1023u / (px + 1);
    unsigned cmap = (128u + 524288u + 16u + 3u*cols*cols + 3u) & ~3u;
    uLongf expected = cmap + 20u + 131072u, length = expected;
    uint8_t *raw = malloc(expected);
    if (!raw) return NULL;
    C2D_Font font = NULL;
    if (uncompress(raw, &length, packed, size) == Z_OK && length == expected &&
        !memcmp(raw, "CFNT", 4))
        font = C2D_FontLoadFromMem(raw, length);
    free(raw);
    return font;
}

static bool open_atlas(Atlas *a, unsigned px)
{
    TGLP_s *t;
    if (!record_index) return false;
    a->stream = Font_stream_open(px);
    if (!a->stream) return false;
    a->pixels = px;
    a->count = FONT_GLYPHS;
    a->font = open_template(px);
    if (!a->font) goto fail;
    a->info = C2D_FontGetInfo(a->font);
    if (!a->info || !a->info->tglp || a->info->tglp->cellHeight != px ||
        a->info->tglp->sheetWidth != 1024 || a->info->tglp->sheetHeight != 1024) goto fail;
    t = a->info->tglp;
    if (!a->info->cwdh || !a->info->cmap || !t->sheetData || t->cellWidth != px ||
        t->nRows != 1023u/(px+1u) || t->nLines != t->nRows ||
        t->sheetFmt != GPU_A4 || t->sheetSize != 524288 || t->nSheets != 1 ||
        a->info->cmap->mappingMethod != CMAP_TYPE_TABLE ||
        a->info->cmap->codeBegin || a->info->cmap->codeEnd != 65535) goto fail;
    a->slots = a->info->cwdh->endIndex + 1u;
    if (a->slots != (unsigned)t->nRows*t->nLines) goto fail;
    if (a == &sub) {
        a->owner = calloc(a->slots, sizeof(u16) + 2);
        if (!a->owner) goto fail;
        a->recent = (u8 *)(a->owner + a->slots);
        a->pinned = a->recent + a->slots;
    }
    put(a, 0x25a1); // Slot zero is the missing character.
    if (a->used == 1) return true;
fail:
    release(a);
    return false;
}

static bool open_index(void)
{
    if (!record_index) {
        record_index = malloc(131072);
        if (!record_index) return false;
        FILE *map = fopen("romfs:/sarasa/index.bin", "rb");
        size_t got = map ? fread(record_index, 1, 131072, map) : 0;
        if (map) fclose(map);
        if (got != 131072) {
            free(record_index);
            record_index = NULL;
            return false;
        }
    }
    return true;
}

C2D_Font Sarasa_ui(unsigned pixels)
{
    if (pixels != 14 && pixels != 16 && pixels != 18) return NULL;
    const unsigned i = (pixels - 14) / 2;
    if (!ui[i].font && !ui_failed[i]) ui_failed[i] = !open_index() || !open_atlas(&ui[i], pixels);
    return ui[i].font;
}

// Only reset between frames. The owner discards all layouts using old slots.
static void recycle(Atlas *a)
{
    memset(a->info->cmap->indexTable, 0xff, 131072);
    a->info->cmap->indexTable[0x25a1] = 0;
    a->used = 1;
}

bool Sarasa_recycle_ui(void)
{
    bool any = false;
    for (unsigned i = 0; i < UI_SIZES; ++i) {
        if (!ui[i].font || ui[i].used + 1024 < ui[i].slots) continue;
        recycle(&ui[i]);
        any = true;
    }
    return any;
}

C2D_Font Sarasa_subtitle(unsigned pixels, const char *text)
{
    if (sub.pixels != pixels) {
        release(&sub);
        if (!open_atlas(&sub, pixels)) return NULL;
        C2D_FontSetFilter(sub.font, GPU_NEAREST, GPU_NEAREST);
    }
    memset(sub.pinned, 0, sub.slots);
    for (const char *p = text; *p;) {
        u32 cp;
        ssize_t n = decode_utf8(&cp, (const u8 *)p);
        if (n <= 0) break;
        p += n;
        if (cp >= 65536) continue;
        unsigned slot = sub.info->cmap->indexTable[cp];
        if (slot < sub.slots) sub.pinned[slot] = sub.recent[slot] = 1;
    }
    return sub.font;
}

void Sarasa_glyph(C2D_Font font, uint32_t cp)
{
    Atlas *a = ui_atlas(font);
    if (a) put(a, cp);
}

void Sarasa_prepare(C2D_Font font, const char *text, size_t len)
{
    Atlas *a = font && font == sub.font ? &sub : ui_atlas(font);
    if (!a) return;
    while (len) {
        uint32_t cp;
        ssize_t n = decode_utf8(&cp, (const u8 *)text);
        if (n <= 0 || (size_t)n > len) break;
        put(a, cp);
        text += n;
        len -= (size_t)n;
    }
}

// All three banks share the same record IDs. The index is always live
// while Sarasa is active, even before the first subtitle is displayed.
void Sarasa_prefetch(unsigned px, const char *text)
{
    if (!record_index || !text) return;
    u16 ids[FONT_BATCH];
    unsigned count = 0;
    for (const char *p = text; *p && count < FONT_BATCH;) {
        u32 cp;
        ssize_t n = decode_utf8(&cp, (const u8 *)p);
        if (n <= 0) break;
        p += n;
        if (cp >= 65536 || record_index[cp] >= FONT_GLYPHS) continue;
        if (sub.font && sub.pixels == px && sub.info->cmap->indexTable[cp] != 0xffff) continue;
        u16 id = record_index[cp];
        unsigned i = 0;
        while (i < count && ids[i] != id) ++i;
        if (i == count) ids[count++] = id;
    }
    if (count) Font_reader_request(px, ids, count);
}
