#include "vid_subtitle.h"
#include "system/util/decoder_clock.h"
#include <3ds.h>
#include <stdlib.h>
#include <stdio.h>
#ifdef __3DS__
#include "system/draw/draw.h"
#include "system/util/thread_types.h"
#endif

#define HISTORY 256
#define MAX_VISIBLE 8

typedef struct {
    char language[SUB_LANGUAGE_CAP];
    unsigned occurrence;
    int stream, wrap;
} Track;
typedef struct { SubCue cue; int stream; } Recent;

/* The decode owner attaches once per movie. The decoder may reopen the
 * same file on seek; keep the external index and already seen cues. */
static LightLock lock;
static bool sub_inited;
static VidSubPrefs pref;
static char *movie;
static Track *tracks;
static int count, selected;
static SubFile side;
static Recent history[HISTORY];
static unsigned cursor, generation;
static unsigned enabled_atomic, stopping;
static int64_t origin;
static unsigned serial;
unsigned vid_sub_embedded;
#ifdef __3DS__
typedef struct {
    char *path;
    unsigned session;
    int64_t start;
    double ms;
} CatchUpJob;
static CatchUpJob pending_job;
static Thread catchup_thread;
static bool catchup_running;
#endif

static bool supported(enum AVCodecID id)
{
    return id == AV_CODEC_ID_SUBRIP || id == AV_CODEC_ID_ASS || id == AV_CODEC_ID_SSA;
}

bool VidSub_filter(AVFormatContext *fmt)
{
    bool active = VidSub_reading();
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        AVStream *s = fmt->streams[i];
        if (s->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE)
            s->discard = active && supported(s->codecpar->codec_id) ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    }
    return active;
}

static void changed(void)
{
    __atomic_add_fetch(&serial, 1, __ATOMIC_ACQ_REL);
}

static void clear_recent(void)
{
    changed();
    for (unsigned i = 0; i < HISTORY; ++i) free(history[i].cue.text);
    memset(history, 0, sizeof(history));
    cursor = 0;
}

/* Only replace the video's final extension. No directory scan or
 * language/version suffix matching. Stop at the first usable file. */
static void load_side(void)
{
    static const char suffix[][5] = {".srt", ".ass", ".ssa"};
    const char *name = strrchr(movie, '/');
    name = name ? name + 1 : movie;
    const char *ext = strrchr(name, '.');
    if (!*name || ext == name) return;
    size_t prefix = ext ? (size_t)(ext - movie) : strlen(movie);
    char *path = malloc(prefix + sizeof(suffix[0]));
    if (!path) return;
    memcpy(path, movie, prefix);
    for (size_t i = 0; i < sizeof(suffix) / sizeof(suffix[0]); ++i) {
        memcpy(path + prefix, suffix[i], sizeof(suffix[i]));
        if (Sub_load(&side, path, i != 0)) break;
    }
    free(path);
}

static void select_source(void)
{
    changed();
    selected = 0;
    for (int i = 0; i < count; ++i) {
        if (strcmp(pref.language, tracks[i].language)) continue;
        selected = i;
        if (pref.occurrence == tracks[i].occurrence) break;
    }
    bool want_side = movie && pref.enabled && (pref.external || !count);
    if (!want_side) Sub_free(&side);
    else if (!side.count) load_side();
    /* While enabled keep the short read-ahead across source switches too.
     * Otherwise switching back to internal can miss already-buffered packets. */
    bool internal = pref.enabled && count;
    __atomic_store_n(&vid_sub_embedded, (unsigned)internal, __ATOMIC_RELEASE);
}

void VidSub_init(VidSubPrefs prefs)
{
    LightLock_Init(&lock);
    sub_inited = true;
    __atomic_store_n(&stopping, 0, __ATOMIC_RELEASE);
    pref = prefs;
    __atomic_store_n(&enabled_atomic, (unsigned)prefs.enabled, __ATOMIC_RELEASE);
}

static void catch_up(const char *path, unsigned session, int64_t start, double ms);

#ifdef __3DS__
static void catchup_worker(void *arg)
{
    (void)arg;
    for (;;) {
        LightLock_Lock(&lock);
        if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) || !pending_job.path) {
            free(pending_job.path);
            pending_job = (CatchUpJob){0};
            catchup_running = false;
            LightLock_Unlock(&lock);
            break;
        }
        CatchUpJob job = pending_job;
        pending_job = (CatchUpJob){0};
        LightLock_Unlock(&lock);

        catch_up(job.path, job.session, job.start, job.ms);
        free(job.path);
        Draw_set_refresh_needed(true);
    }
    threadExit(0);
}

static void catchup_schedule(char *path, unsigned session, int64_t start, double ms)
{
    Thread finished = NULL;

    LightLock_Lock(&lock);
    if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) || !pref.enabled || session != generation) {
        LightLock_Unlock(&lock);
        free(path);
        return;
    }
    free(pending_job.path);
    pending_job = (CatchUpJob){ path, session, start, ms };
    if (catchup_running) {
        LightLock_Unlock(&lock);
        return;
    }
    finished = catchup_thread;
    catchup_thread = NULL;
    catchup_running = true;
    LightLock_Unlock(&lock);

    if (finished) {
        threadJoin(finished, UINT64_MAX);
        threadFree(finished);
    }

    Thread t = threadCreate(catchup_worker, NULL, DEF_THREAD_STACKSIZE,
                            DEF_THREAD_PRIORITY_LOW, 0, false);
    if (t) {
        LightLock_Lock(&lock);
        catchup_thread = t;
        LightLock_Unlock(&lock);
        return;
    }

    // Fallback when thread creation fails: run synchronously rather than dropping subtitles.
    LightLock_Lock(&lock);
    CatchUpJob fallback = pending_job;
    pending_job = (CatchUpJob){0};
    catchup_running = false;
    LightLock_Unlock(&lock);
    if (fallback.path) {
        catch_up(fallback.path, fallback.session, fallback.start, fallback.ms);
        free(fallback.path);
        Draw_set_refresh_needed(true);
    }
}
#endif

void VidSub_exit(void)
{
    if (!sub_inited) return;
    __atomic_store_n(&stopping, 1, __ATOMIC_RELEASE);
    __atomic_add_fetch(&generation, 1, __ATOMIC_ACQ_REL);
    __atomic_store_n(&enabled_atomic, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&vid_sub_embedded, 0, __ATOMIC_RELEASE);
#ifdef __3DS__
    LightLock_Lock(&lock);
    free(pending_job.path);
    pending_job = (CatchUpJob){0};
    Thread t = catchup_thread;
    catchup_thread = NULL;
    LightLock_Unlock(&lock);
    if (t) {
        threadJoin(t, UINT64_MAX);
        threadFree(t);
    }
#endif
    VidSub_close();
}

void VidSub_apply(VidSubPrefs prefs, double ms)
{
    LightLock_Lock(&lock);
    bool was_enabled = pref.enabled;
    pref = prefs;
    __atomic_store_n(&enabled_atomic, (unsigned)pref.enabled, __ATOMIC_RELEASE);
    if (!pref.enabled) {
        __atomic_store_n(&vid_sub_embedded, 0, __ATOMIC_RELEASE);
#ifdef __3DS__
        free(pending_job.path);
        pending_job = (CatchUpJob){0};
#endif
        Sub_free(&side);
        clear_recent();
        free(tracks);
        tracks = NULL;
        count = selected = 0;
    } else if (was_enabled) select_source();
    unsigned session = generation;
    int64_t start = origin;
    char *path = !was_enabled && pref.enabled && movie ? strdup(movie) : NULL;
    LightLock_Unlock(&lock);
    if (path) {
#ifdef __3DS__
        catchup_schedule(path, session, start, ms);
#else
        catch_up(path, session, start, ms);
        free(path);
#endif
    }
}

static void discover(const AVFormatContext *fmt)
{
    free(tracks);
    tracks = NULL;
    count = selected = 0;
    tracks = calloc(fmt->nb_streams, sizeof(*tracks));
    for (unsigned i = 0; tracks && i < fmt->nb_streams; ++i) {
        AVStream *s = fmt->streams[i];
        if (s->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE || !supported(s->codecpar->codec_id)) continue;
        Track *t = &tracks[count];
        const AVDictionaryEntry *e = av_dict_get(s->metadata, "language", NULL, 0);
        Sub_language(t->language, e ? e->value : NULL);
        t->stream = s->index;
        t->wrap = Sub_wrap((const char *)s->codecpar->extradata);
        for (int j = 0; j < count; ++j)
            if (!strcmp(t->language, tracks[j].language)) ++t->occurrence;
        ++count;
    }
    select_source();
}

void VidSub_open(const char *path, const AVFormatContext *fmt)
{
    LightLock_Lock(&lock);
    __atomic_add_fetch(&generation, 1, __ATOMIC_ACQ_REL);
    origin = DecoderClock_origin(fmt);
    free(movie);
    movie = strdup(path);
    /* With subtitles off only remember the movie for a possible live
     * enable. No directory walk, track parsing, allocations for cues or work
     * on incoming packets. */
    if (pref.enabled) discover(fmt);
    LightLock_Unlock(&lock);
}

void VidSub_close(void)
{
    LightLock_Lock(&lock);
    __atomic_store_n(&vid_sub_embedded, 0, __ATOMIC_RELEASE);
    __atomic_add_fetch(&generation, 1, __ATOMIC_ACQ_REL);
#ifdef __3DS__
    free(pending_job.path);
    pending_job = (CatchUpJob){0};
#endif
    free(movie); movie = NULL;
    free(tracks); tracks = NULL;
    count = selected = 0;
    Sub_free(&side);
    clear_recent();
    LightLock_Unlock(&lock);
}

void VidSub_step(VidSubPrefs *prefs, int delta)
{
    LightLock_Lock(&lock);
    if (count) {
        selected = (selected + count + delta % count) % count;
        Track *t = &tracks[selected];
        strcpy(prefs->language, t->language);
        prefs->occurrence = t->occurrence;
        pref = *prefs;
        changed();
    }
    LightLock_Unlock(&lock);
}

void VidSub_label(char *out, size_t cap)
{
    LightLock_Lock(&lock);
    if (count) snprintf(out, cap, "%d/%d  %s", selected + 1, count, tracks[selected].language);
    else snprintf(out, cap, "%s", pref.language[0] ? pref.language : "-");
    LightLock_Unlock(&lock);
}

/* A short history across languages makes a track change independent of
 * the A/V packet read-ahead. The read thread never waits for a full queue. */
static void store_packet(const AVFormatContext *fmt, const AVPacket *pkt, const unsigned *session)
{
    if (!pkt->data || pkt->size <= 0 || pkt->size > 65536 || pkt->duration <= 0) return;
    const AVStream *s = fmt->streams[pkt->stream_index];
    double start = DecoderClock_ms(fmt, s, pkt->pts);
    double end = start + (double)pkt->duration * av_q2d(s->time_base) * 1000.0;
    if (!isfinite(start) || start < -1e12 || !isfinite(end) || end > 1e12 || end <= start) return;
    SubCue cue = {.start = llround(start), .end = llround(end)};
    char text[SUB_TEXT_CAP];
    int i = 0;
    LightLock_Lock(&lock);
    if (!VidSub_reading() || (session && generation != *session)) goto done;
    while (i < count && tracks[i].stream != pkt->stream_index) ++i;
    if (i == count) goto done;
    /* A laced packet may reference part of a larger buffer. */
    {
        char *raw = malloc((size_t)pkt->size + 1);
        if (!raw) goto done;
        memcpy(raw, pkt->data, (size_t)pkt->size);
        raw[pkt->size] = 0;
        bool ok = Sub_packet_text(text, raw, s->codecpar->codec_id != AV_CODEC_ID_SUBRIP,
                                  tracks[i].wrap, &cue.order);
        free(raw);
        if (!ok) goto done;
    }
    cue.text = strdup(text);
    if (!cue.text) goto done;
    free(history[cursor].cue.text);
    history[cursor] = (Recent){cue, pkt->stream_index};
    cursor = (cursor + 1) % HISTORY;
    changed();
done:
    LightLock_Unlock(&lock);
}

void VidSub_packet(const AVFormatContext *fmt, const AVPacket *pkt)
{
    store_packet(fmt, pkt, NULL);
}

typedef struct { uint64_t deadline; unsigned session; bool has_session; } Probe;

static bool probe_cancelled(const Probe *p)
{
    if (__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) || osGetTime() >= p->deadline)
        return true;
    if (p->has_session) {
        if (!__atomic_load_n(&enabled_atomic, __ATOMIC_ACQUIRE)
            || __atomic_load_n(&generation, __ATOMIC_ACQUIRE) != p->session)
            return true;
    }
    return false;
}

static int interrupt_probe(void *opaque)
{
    return !VidSub_reading() || probe_cancelled((const Probe *)opaque);
}

/* No decoding. Stop at the target, or a little beyond it for a live
 * switch (the main demuxer already read ahead). Never scan a whole film. */
static void scan(AVFormatContext *fmt, double ms, const unsigned *session, Probe *probe)
{
    if (!isfinite(ms) || ms < 0 || ms > 1e12 || !VidSub_reading()) return;
    int64_t target;
    if (!DecoderClock_seek_us(fmt, (uint64_t)ms, &target)) return;
    int64_t from = target - (int64_t)fmin(ms, 8000.0) * 1000;
    /* Use the subtitle index for long cues when Matroska already loaded it. */
    for (unsigned i = 0; i < fmt->nb_streams; ++i) {
        AVStream *s = fmt->streams[i];
        if (!supported(s->codecpar->codec_id) || s->time_base.num <= 0 || s->time_base.den <= 0) continue;
        int64_t ts = av_rescale_q(target, AV_TIME_BASE_Q, s->time_base);
        const AVIndexEntry *e = avformat_index_get_entry_from_timestamp(s, ts, AVSEEK_FLAG_BACKWARD);
        if (e) {
            int64_t us = av_rescale_q(e->timestamp, s->time_base, AV_TIME_BASE_Q);
            if (us < from && us >= target - 30000000) from = us;
        }
    }
    double until = ms + (session ? 4000 : 0);
    if (avformat_seek_file(fmt, -1, INT64_MIN, from, from, AVSEEK_FLAG_BACKWARD) < 0) return;
    AVPacket *pkt = av_packet_alloc();
    if (!pkt) return;
    for (int i = 0; i < 1800 && !interrupt_probe(probe) && av_read_frame(fmt, pkt) >= 0; ++i) {
        AVStream *s = fmt->streams[pkt->stream_index];
        double pos = DecoderClock_ms(fmt, s, pkt->pts);
        if (s->codecpar->codec_type == AVMEDIA_TYPE_SUBTITLE && supported(s->codecpar->codec_id))
            store_packet(fmt, pkt, session);
        bool past = s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && pos > until + 300;
        av_packet_unref(pkt);
        if (past) break;
    }
    av_packet_free(&pkt);
}

void VidSub_preroll(AVFormatContext *fmt, double ms)
{
    if (ms < 1) return;
    Probe probe = {osGetTime() + 600, 0, false};
    AVIOInterruptCB saved = fmt->interrupt_callback;
    fmt->interrupt_callback = (AVIOInterruptCB){interrupt_probe, &probe};
    scan(fmt, ms, NULL, &probe);
    fmt->interrupt_callback = saved;
}

static int interrupt_open(void *opaque)
{
    return probe_cancelled((const Probe *)opaque);
}

/* Only when turning subtitles on mid-movie. A temporary reader
 * leaves the playing and paused A/V queues and seek position untouched. */
static void catch_up(const char *path, unsigned session, int64_t start, double ms)
{
    Probe probe = {osGetTime() + 950, session, true};
    if (probe_cancelled(&probe)) return;
    AVFormatContext *fmt = avformat_alloc_context();
    if (!fmt) return;
    fmt->interrupt_callback = (AVIOInterruptCB){interrupt_open, &probe};
    if (avformat_open_input(&fmt, path, NULL, NULL) >= 0) {
        fmt->start_time = start;
        LightLock_Lock(&lock);
        if (session == generation && pref.enabled && !__atomic_load_n(&stopping, __ATOMIC_ACQUIRE))
            discover(fmt);
        LightLock_Unlock(&lock);
        if (VidSub_reading() && !probe_cancelled(&probe)) {
            fmt->interrupt_callback = (AVIOInterruptCB){interrupt_probe, &probe};
            scan(fmt, ms, &session, &probe);
        }
    } else {
        LightLock_Lock(&lock);
        if (session == generation && pref.enabled && !__atomic_load_n(&stopping, __ATOMIC_ACQUIRE))
            select_source();
        LightLock_Unlock(&lock);
    }
    avformat_close_input(&fmt);
}

static void collect(const SubCue **visible, int *n, const SubCue *cue, int64_t ms)
{
    if (!cue->text || cue->start > ms || cue->end <= ms || *n >= MAX_VISIBLE) return;
    for (int i = 0; i < *n; ++i) {
        const SubCue *v = visible[i];
        if (v->start == cue->start && v->end == cue->end && !strcmp(v->text, cue->text)) return;
    }
    int i = (*n)++;
    while (i && visible[i-1]->order > cue->order) {
        visible[i] = visible[i-1];
        --i;
    }
    visible[i] = cue;
}

bool VidSub_snapshot(int64_t ms, char out[SUB_TEXT_CAP])
{
    const SubCue *visible[MAX_VISIBLE];
    int n = 0;
    LightLock_Lock(&lock);
    if (side.count) {
        for (size_t i = Sub_first(&side, ms); i < side.count && side.items[i].start <= ms && n < MAX_VISIBLE; ++i)
            collect(visible, &n, &side.items[i], ms);
    } else if (VidSub_reading()) {
        for (unsigned i = 0; i < HISTORY; ++i) {
            Recent *r = &history[(cursor+i) % HISTORY];
            if (r->stream == tracks[selected].stream) collect(visible, &n, &r->cue, ms);
        }
    }
    size_t used = 0;
    for (int j = 0; j < n; ++j) {
        size_t len = strlen(visible[j]->text);
        if (used + len + (used != 0) >= SUB_TEXT_CAP) break;
        if (used) out[used++] = '\n';
        memcpy(out + used, visible[j]->text, len);
        used += len;
    }
    out[used] = 0;
    LightLock_Unlock(&lock);
    return used != 0;
}

unsigned VidSub_serial(void)
{
    return __atomic_load_n(&serial, __ATOMIC_ACQUIRE);
}

void VidSub_each(void (*line)(void *arg, int64_t start, int64_t end), void *arg)
{
    LightLock_Lock(&lock);
    if (side.count) {
        for (size_t i = 0; i < side.count; ++i)
            if (side.items[i].text) line(arg, side.items[i].start, side.items[i].end);
    } else if (VidSub_reading()) {
        for (unsigned i = 0; i < HISTORY; ++i)
            if (history[i].cue.text && history[i].stream == tracks[selected].stream)
                line(arg, history[i].cue.start, history[i].cue.end);
    }
    LightLock_Unlock(&lock);
}

typedef struct { int64_t ms, best; int dir; bool found; } Neighbour;

static void nearer(void *arg, int64_t start, int64_t end)
{
    Neighbour *n = arg;
    (void)end;
    if (n->dir > 0 ? start <= n->ms : start >= n->ms) return;
    if (n->found && (n->dir > 0 ? start >= n->best : start <= n->best)) return;
    n->best = start;
    n->found = true;
}

bool VidSub_neighbour(int64_t ms, int dir, int64_t *start)
{
    /* Backwards: to the beginning of this line first, then to the one before it. */
    Neighbour n = {.ms = dir > 0 ? ms + 200 : ms - 1200, .dir = dir};
    VidSub_each(nearer, &n);
    if (n.found) *start = n.best;
    return n.found;
}
