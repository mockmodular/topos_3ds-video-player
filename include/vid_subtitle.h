#pragma once
#include "subtitle_text.h"

struct AVFormatContext;
struct AVPacket;

typedef struct {
    bool enabled, external;
    uint8_t pixels;
    char language[SUB_LANGUAGE_CAP];
    unsigned occurrence; /* zero-based among identical normalized labels */
} VidSubPrefs;

void VidSub_init(VidSubPrefs prefs);
void VidSub_open(const char *path, const struct AVFormatContext *fmt);
void VidSub_close(void);
void VidSub_apply(VidSubPrefs prefs, double ms);
void VidSub_preroll(struct AVFormatContext *fmt, double ms);
void VidSub_step(VidSubPrefs *prefs, int delta);
void VidSub_label(char *out, size_t cap);
bool VidSub_filter(struct AVFormatContext *fmt);
void VidSub_packet(const struct AVFormatContext *fmt, const struct AVPacket *pkt);
bool VidSub_snapshot(int64_t ms, char out[SUB_TEXT_CAP]);

/* Published by the UI/open path. Only the demux owner changes AVStream.discard. */
extern unsigned vid_sub_embedded;
static inline bool VidSub_reading(void)
{
    return __atomic_load_n(&vid_sub_embedded, __ATOMIC_ACQUIRE) != 0;
}
