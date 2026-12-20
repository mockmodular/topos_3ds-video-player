// The reader only knows immutable disk records. No player state, glyph slots,
// GPU objects, caller-owned strings or shared FILE positions cross threads.
#include "font_reader.h"
#include <3ds.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    LightLock lock;
    LightEvent ready;
    Thread thread;
    bool stop;
    unsigned serial, pixels, count;
    uint16_t ids[FONT_BATCH];
    bool valid[FONT_BATCH];
    uint8_t bytes[FONT_BATCH][FONT_RECORD_MAX];
} Reader;

static Reader *reader;
static bool disabled;

static void read_ahead(void *arg)
{
    Reader *r = arg;
    FontStream *stream = NULL;
    unsigned opened = 0;
    for (;;) {
        LightEvent_Wait(&r->ready);
        LightLock_Lock(&r->lock);
        unsigned serial = r->serial, px = r->pixels;
        bool stop = r->stop;
        LightLock_Unlock(&r->lock);
        if (stop) break;
        if (opened != px) {
            Font_stream_close(stream);
            stream = Font_stream_open(px);
            opened = stream ? px : 0;
        }
        if (!stream) continue;
        for (unsigned i = 0; ; ++i) {
            LightLock_Lock(&r->lock);
            if (r->stop || serial != r->serial || i >= r->count) {
                LightLock_Unlock(&r->lock);
                break;
            }
            uint16_t id = r->ids[i];
            LightLock_Unlock(&r->lock);

            // Never wait for SD access while holding the mailbox lock.
            uint8_t data[FONT_RECORD_MAX];
            if (!Font_stream_read(stream, id, data)) continue;
            LightLock_Lock(&r->lock);
            if (!r->stop && serial == r->serial) {
                memcpy(r->bytes[i], data, 3u + px*px/2u);
                r->valid[i] = true;
            }
            LightLock_Unlock(&r->lock);
        }
    }
    Font_stream_close(stream);
}

void Font_reader_request(unsigned px, const uint16_t *ids, unsigned count)
{
    if (disabled || !count || count > FONT_BATCH || (px != 14 && px != 16 && px != 18)) return;
    if (!reader) {
        reader = calloc(1, sizeof(*reader));
        if (reader) {
            LightLock_Init(&reader->lock);
            LightEvent_Init(&reader->ready, RESET_ONESHOT);
            reader->thread = threadCreate(read_ahead, reader, 32*1024, 0x34, 0, false);
        }
        if (!reader || !reader->thread) {
            free(reader);
            reader = NULL;
            disabled = true; // Synchronous loading remains available.
            return;
        }
    }
    Reader *r = reader;
    LightLock_Lock(&r->lock);
    if (r->pixels == px && r->count == count && !memcmp(r->ids, ids, count*sizeof(*ids))) {
        LightLock_Unlock(&r->lock);
        return;
    }
    ++r->serial;
    r->pixels = px;
    r->count = count;
    memcpy(r->ids, ids, count*sizeof(*ids));
    memset(r->valid, 0, sizeof(r->valid));
    LightLock_Unlock(&r->lock);
    LightEvent_Signal(&r->ready);
}

bool Font_reader_take(unsigned px, uint16_t id, uint8_t *out)
{
    Reader *r = reader;
    if (!r) return false;
    bool found = false;
    LightLock_Lock(&r->lock);
    if (px == r->pixels) {
        for (unsigned i = 0; i < r->count; ++i) {
            if (r->ids[i] == id && r->valid[i]) {
                memcpy(out, r->bytes[i], 3u + px*px/2u);
                found = true;
                break;
            }
        }
    }
    LightLock_Unlock(&r->lock);
    return found;
}

void Font_reader_stop(void)
{
    Reader *r = reader;
    disabled = false;
    if (!r) return;
    LightLock_Lock(&r->lock);
    r->stop = true;
    LightLock_Unlock(&r->lock);
    LightEvent_Signal(&r->ready);
    threadJoin(r->thread, UINT64_MAX);
    threadFree(r->thread);
    free(r);
    reader = NULL;
}
