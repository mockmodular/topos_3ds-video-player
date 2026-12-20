"""Multi-threaded stress & invariant tests for VidConveyor and generation-based Seek."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def strip_includes(text, pattern):
    return re.sub(pattern, "", text, flags=re.M)


def build_and_run(diag_flag):
    queue_types = strip_includes(
        (ROOT / "include/system/util/queue_types.h").read_text(encoding="utf8"),
        r'^#include\s+"3ds\.h"',
    )
    queue_hdr = strip_includes(
        (ROOT / "include/system/util/queue.h").read_text(encoding="utf8"),
        r'^#include\s+"system/util/queue_types\.h"',
    )
    queue_src = strip_includes(
        (ROOT / "source/system/util/queue.c").read_text(encoding="utf8"),
        r'^#include\s+"(?:3ds\.h|system/util/(?:queue|log|util)\.h)"',
    )
    lifetime_hdr = strip_includes(
        (ROOT / "include/vid_lifetime.h").read_text(encoding="utf8"),
        r'^#pragma once',
    )
    lifetime_src = strip_includes(
        (ROOT / "source/player/vid_lifetime.c").read_text(encoding="utf8"),
        r'^#include\s+"vid_lifetime\.h"',
    )
    conveyor_hdr = strip_includes(
        (ROOT / "include/vid_conveyor.h").read_text(encoding="utf8"),
        r'^(?:#pragma once|#include\s+"(?:vid_lifetime|vid_state|vid_pipeline)\.h")',
    )
    conveyor_src = strip_includes(
        (ROOT / "source/media/vid_conveyor.c").read_text(encoding="utf8"),
        r'^#include\s+(?:<3ds/os\.h>|"(?:vid_conveyor|vid_pipeline|system/util/(?:err_types|log|queue))\.h")',
    )
    audio_src = strip_includes(
        (ROOT / "source/media/vid_audio.c").read_text(encoding="utf8"),
        r'^#include\s+(?:<3ds/os\.h>|"(?:vid_pipeline|vid_conveyor|video_player|vid_sync|vid_decode|system/util/(?:converter|err_types|log|speaker|sync))\.h")',
    )
    reader_src = strip_includes(
        (ROOT / "source/media/vid_reader.c").read_text(encoding="utf8"),
        r'^#include\s+(?:<3ds/os\.h>|"(?:vid_state|vid_playback|vid_pipeline|vid_conveyor|video_player|system/util/(?:decoder_demux|err_types|log|sync)|vid_decode)\.h")',
    )

    progress = (ROOT / "source/media/vid_progress.c").read_text(encoding="utf8").replace(
        '#include "vid_state.h"', '#include "vid_progress.h"')
    controller = (ROOT / "source/player/vid_pump.c").read_text(encoding="utf8")
    flush = controller[controller.index("static bool flush_pending_audio("):]
    flush = flush[:flush.index("\n}") + 2]

    code = r"""
#include <assert.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "system/util/err_types.h"

#define VID_PIPELINE_DIAG """ + str(diag_flag) + r"""
enum { RESET_ONESHOT = 0 };
typedef pthread_mutex_t LightLock;
typedef struct { pthread_mutex_t m; pthread_cond_t c; bool signaled; } LightEvent;
static void LightLock_Init(LightLock *l) { pthread_mutex_init(l, NULL); }
static void LightLock_Lock(LightLock *l) { pthread_mutex_lock(l); }
static void LightLock_Unlock(LightLock *l) { pthread_mutex_unlock(l); }
static void LightEvent_Init(LightEvent *e, int rt) { (void)rt; pthread_mutex_init(&e->m, NULL); pthread_cond_init(&e->c, NULL); e->signaled = false; }
static void LightEvent_Signal(LightEvent *e) {
    pthread_mutex_lock(&e->m); e->signaled = true; pthread_cond_signal(&e->c); pthread_mutex_unlock(&e->m);
}
static void LightEvent_Clear(LightEvent *e) { pthread_mutex_lock(&e->m); e->signaled = false; pthread_mutex_unlock(&e->m); }
static int LightEvent_WaitTimeout(LightEvent *e, int64_t ns) {
    pthread_mutex_lock(&e->m);
    if (!e->signaled && ns > 0) {
        struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
        int64_t add = ts.tv_nsec + ns;
        ts.tv_sec += add / 1000000000LL; ts.tv_nsec = add % 1000000000LL;
        pthread_cond_timedwait(&e->c, &e->m, &ts);
    }
    int ok = e->signaled ? 0 : 1;
    if (e->signaled) e->signaled = false;
    pthread_mutex_unlock(&e->m);
    return ok;
}
static uint64_t osGetTime(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
static void Util_sleep(uint64_t us) { usleep((useconds_t)us); }
static uint32_t Util_min(uint32_t a, uint32_t b) { return a < b ? a : b; }
#define DEF_LOG_RESULT(fn, ok, res) ((void)0)
#define DEF_LOG_RESULT_SMART(r, call, cond, res) do { (r) = (call); (void)(cond); (void)(res); } while(0)
#define DEF_LOG_STRING(s) ((void)0)
#define threadExit(rc) pthread_exit(NULL)
""" + queue_types + queue_hdr + queue_src + lifetime_hdr + lifetime_src + r"""

/* Minimal pipeline + playback mocks matching real production enums/structs */
enum {
    PLAYER_STATE_IDLE = 0, PLAYER_STATE_PREPARE_PLAYING, PLAYER_STATE_PLAYING,
    PLAYER_STATE_PAUSE, PLAYER_STATE_BUFFERING, PLAYER_STATE_PREPARE_SEEKING, PLAYER_STATE_SEEKING
};
enum {
    NONE_REQUEST = 0,
    DECODE_THREAD_PLAY_REQUEST, DECODE_THREAD_TOGGLE_REQUEST, DECODE_THREAD_PAUSE_REQUEST,
    DECODE_THREAD_RESUME_REQUEST, DECODE_THREAD_SEEK_REQUEST, DECODE_THREAD_ABORT_REQUEST,
    DECODE_THREAD_SHUTDOWN_REQUEST, DECODE_THREAD_INCREASE_KEEP_RAM_REQUEST,
    READ_PACKET_THREAD_READ_PACKET_REQUEST, READ_PACKET_THREAD_SEEK_REQUEST, READ_PACKET_THREAD_ABORT_REQUEST,
    DECODE_VIDEO_THREAD_DECODE_REQUEST, DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST, DECODE_VIDEO_THREAD_ABORT_REQUEST,
    CONVERT_THREAD_CONVERT_REQUEST, CONVERT_THREAD_CLEAR_CACHE_REQUEST, CONVERT_THREAD_ABORT_REQUEST,
    AUDIO_DECODE_THREAD_DECODE_REQUEST, AUDIO_DECODE_THREAD_SEEK_REQUEST, AUDIO_DECODE_THREAD_ABORT_REQUEST,
    AUDIO_DECODE_THREAD_SHUTDOWN_REQUEST, DECODE_VIDEO_THREAD_DRAIN_REQUEST
};
typedef uint32_t Vid_command;
typedef enum {
    NONE_NOTIFICATION = 0,
    DECODE_THREAD_FINISHED_BUFFERING_NOTIFICATION,
    READ_PACKET_THREAD_FINISHED_READING_NOTIFICATION,
    READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION,
    READ_PACKET_THREAD_QUIESCED_NOTIFICATION,
    READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION,
    READ_PACKET_THREAD_FAILED_NOTIFICATION,
    READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION,
    DECODE_VIDEO_THREAD_FINISHED_COPYING_PACKET_NOTIFICATION,
    DECODE_VIDEO_THREAD_FINISHED_ABORTING_NOTIFICATION,
    DECODE_VIDEO_THREAD_OUTPUT_FAILED_NOTIFICATION,
    CONVERT_THREAD_OUT_OF_BUFFER_NOTIFICATION,
    CONVERT_THREAD_FINISHED_BUFFERING_NOTIFICATION,
    CONVERT_THREAD_FINISHED_CLEARING_CACHE,
    CONVERT_THREAD_FINISHED_ABORTING_NOTIFICATION,
    AUDIO_DECODE_THREAD_FINISHED_SEEKING_NOTIFICATION,
    AUDIO_DECODE_THREAD_FINISHED_ABORTING_NOTIFICATION,
    CONVERT_THREAD_SEEK_TARGET_REACHED_NOTIFICATION,
    CONVERT_THREAD_SEEK_TARGET_MISSED_NOTIFICATION
} Vid_notification;

typedef enum { VID_CONTROL, VID_NOTICES, VID_READER, VID_VIDEO, VID_CONVERT, VID_AUDIO, VID_CHANNELS } VidChannel;
#define DEF_VID_DECORDER_SESSION_ID 0
#define DEF_VID_SPEAKER_SESSION_ID 0
#define DEF_THREAD_ACTIVE_SLEEP_TIME 10000
#define QUEUE_OP_TIMEOUT_US 100000
#define VID_PACKET_LOW_WATER_MARK 64u
#define VID_PACKET_HIGH_WATER_MARK 128u
#define MEDIA_SEEK_FLAG_BACKWARD 0
#define RAW_SAMPLE_S16 1

typedef struct { bool is_key_frame; uint8_t packet_index; uint32_t seek_gen; } Vid_video_packet_data;
typedef struct { uint8_t *audio; uint32_t audio_samples; double pos, start_pos; uint8_t packet_index; uint32_t seek_gen; } Vid_audio_decoded_data;
typedef struct { uint8_t ch; uint32_t sample_rate; int sample_format; } MockAudioInfo;
typedef struct {
    uint8_t num_of_video_tracks, num_of_audio_tracks;
    double seek_demux_pos_ms;
    MockAudioInfo audio_info[2];
} Vid_player;
static Vid_player vid_player;
static Queue_data g_channels[VID_CHANNELS];
static bool g_running;
static int g_phase;
static LightEvent g_convert_wake;
static uint32_t g_speaker_gen_errors, g_speaker_clears, g_speaker_enqueues;
static bool g_speaker_full_sim;
static uint32_t g_expected_pcm_gen, g_full_attempts;
static uint32_t g_mock_packets, g_mock_io_abort, g_mock_eof_every;
static uint32_t g_mock_read_count;

static Queue_data *Vid_channel(VidChannel c) { return &g_channels[c]; }
static bool Vid_pipeline_running(void) { return __atomic_load_n(&g_running, __ATOMIC_ACQUIRE); }
static int Player_phase(void) { return __atomic_load_n(&g_phase, __ATOMIC_ACQUIRE); }
static void Vid_wake_converter(void) { LightEvent_Signal(&g_convert_wake); }
static uint32_t Vid_queue_add_control(Queue_data *q, uint32_t ev, Queue_option opt) {
    while (true) {
        uint32_t r = Util_queue_add(q, ev, NULL, QUEUE_OP_TIMEOUT_US, opt);
        if (r != DEF_ERR_OUT_OF_MEMORY) return r;
    }
}

/* Audio converter & speaker mocks: verify generation purity of enqueued PCM */
typedef struct {
    uint8_t *source, *converted;
    uint8_t in_ch, out_ch;
    uint32_t in_sample_rate, out_sample_rate, in_samples, out_samples;
    int in_sample_format, out_sample_format;
} Converter_audio_parameters;
static uint32_t Util_converter_convert_audio(Converter_audio_parameters *p) {
    p->out_samples = p->in_samples;
    size_t bytes = (size_t)p->out_samples * p->out_ch * 2;
    p->converted = malloc(bytes);
    memcpy(p->converted, p->source, bytes);
    return DEF_SUCCESS;
}
static uint32_t Vid_clock_enqueue(const uint8_t *pcm, uint32_t bytes, double end_pos) {
    (void)end_pos;
    if (__atomic_load_n(&g_speaker_full_sim, __ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&g_full_attempts, 1u, __ATOMIC_RELEASE);
        return DEF_ERR_TRY_AGAIN;
    }
    uint32_t stamped_gen = 0;
    assert(bytes >= sizeof(uint32_t));
    memcpy(&stamped_gen, pcm, sizeof(uint32_t));
    /* A write already underway may finish before clear. Only change the
     * expected generation after the previous clear has been acknowledged. */
    if (stamped_gen != __atomic_load_n(&g_expected_pcm_gen, __ATOMIC_ACQUIRE))
        __atomic_add_fetch(&g_speaker_gen_errors, 1u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_speaker_enqueues, 1u, __ATOMIC_RELAXED);
    return DEF_SUCCESS;
}
static void Util_speaker_clear_buffer(uint8_t s) {
    (void)s;
    __atomic_add_fetch(&g_speaker_clears, 1u, __ATOMIC_RELAXED);
}

/* Demuxer mocks for Vid_read_packet_thread */
static uint16_t Util_decoder_get_available_packet_num(uint8_t s) {
    (void)s;
    return (uint16_t)__atomic_load_n(&g_mock_packets, __ATOMIC_ACQUIRE);
}
static bool Util_decoder_io_abort_requested(uint8_t s) {
    (void)s;
    return __atomic_load_n(&g_mock_io_abort, __ATOMIC_ACQUIRE) != 0;
}
static void Util_decoder_clear_io_abort(uint8_t s) {
    (void)s;
    __atomic_store_n(&g_mock_io_abort, 0u, __ATOMIC_RELEASE);
}
static uint32_t Util_decoder_read_packet(uint8_t s) {
    (void)s;
    uint32_t n = __atomic_add_fetch(&g_mock_read_count, 1u, __ATOMIC_RELAXED);
    if (g_mock_eof_every && (n % g_mock_eof_every) == 0)
        return DEF_ERR_END_OF_FILE;
    __atomic_add_fetch(&g_mock_packets, 1u, __ATOMIC_RELEASE);
    usleep(50);
    return DEF_SUCCESS;
}
static uint32_t Util_decoder_seek(double ms, int fl, uint8_t s) {
    (void)ms; (void)fl; (void)s;
    usleep(100);
    return DEF_SUCCESS;
}
static void Util_decoder_clear_cache_packet(uint8_t s) {
    (void)s;
    __atomic_store_n(&g_mock_packets, 0u, __ATOMIC_RELEASE);
}

#define Vid_media_info() (&vid_player)
enum { VID_DRAIN_NONE, VID_DRAIN_REQUESTED, VID_DRAIN_DONE };
""" + progress + conveyor_hdr + conveyor_src + audio_src.replace('#include "vid_media.h"', '') + reader_src.replace('#include "vid_media.h"', '') + r"""

/* Video + Convert worker simulator exercising generation-tagged CLEAR_CACHE & packet drop */
static void *mock_video_convert_worker(void *arg) {
    (void)arg;
    while (Vid_pipeline_running()) {
        uint32_t raw = NONE_REQUEST;
        void *msg = NULL;
        if (Util_queue_get(Vid_channel(VID_VIDEO), &raw, &msg, 10000) == DEF_SUCCESS) {
            uint32_t gen = 0, op = NONE_REQUEST;
            VidConveyor_unpack(raw, &gen, &op);
            if (op == DECODE_VIDEO_THREAD_DECODE_REQUEST) {
                Vid_video_packet_data *p = (Vid_video_packet_data *)msg;
                uint32_t pg = p ? p->seek_gen : gen;
                free(p);
                if (!VidConveyor_is_gen_current(pg)) {
                    VidConveyor_diag_inc_stale_video();
                    VidConveyor_notify_control(pg, DECODE_VIDEO_THREAD_FINISHED_COPYING_PACKET_NOTIFICATION);
                    continue;
                }
                usleep(50);
                VidConveyor_notify_control(pg, DECODE_VIDEO_THREAD_FINISHED_COPYING_PACKET_NOTIFICATION);
            } else if (op == DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST) {
                if (!VidConveyor_is_gen_current(gen))
                    continue;
                usleep(80);
                VidConveyor_notify_control(gen, CONVERT_THREAD_FINISHED_CLEARING_CACHE);
            } else if (op == DECODE_VIDEO_THREAD_ABORT_REQUEST) {
                void *qmsg = NULL;
                while (Util_queue_get(Vid_channel(VID_VIDEO), &raw, &qmsg, 0) == DEF_SUCCESS)
                    free(qmsg);
                VidConveyor_notify_control(0u, DECODE_VIDEO_THREAD_FINISHED_ABORTING_NOTIFICATION);
            } else {
                free(msg);
            }
        }
    }
    return NULL;
}

static void *audio_trampoline(void *arg) { Vid_audio_decode_thread(arg); return NULL; }
static void *reader_trampoline(void *arg) { Vid_read_packet_thread(arg); return NULL; }

static void test_command_policy(void) {
    uint32_t tag = Vid_session_id(), raw;
    assert(VidConveyor_command(DECODE_THREAD_TOGGLE_REQUEST,tag));
    assert(VidConveyor_command(DECODE_THREAD_SEEK_REQUEST,tag));
    assert(VidConveyor_command(DECODE_THREAD_SEEK_REQUEST,tag));
    assert(VidConveyor_command(DECODE_THREAD_PAUSE_REQUEST,tag));
    assert(!VidConveyor_command(READ_PACKET_THREAD_ABORT_REQUEST,tag));
    assert(VidConveyor_receive(VID_CONTROL,&raw,NULL,0)==DEF_SUCCESS && raw==DECODE_THREAD_PAUSE_REQUEST);
    assert(VidConveyor_receive(VID_CONTROL,&raw,NULL,0)==DEF_SUCCESS && raw==Vid_tag(tag,DECODE_THREAD_SEEK_REQUEST));
    assert(VidConveyor_receive(VID_CONTROL,&raw,NULL,0)==DEF_SUCCESS && raw==Vid_tag(tag,DECODE_THREAD_TOGGLE_REQUEST));
    assert(VidConveyor_receive(VID_CONTROL,&raw,NULL,0)!=DEF_SUCCESS);
}

static void test_barrier_permutations(void) {
    const uint8_t perms[6][3] = {
        { VID_SEEK_ACK_AUDIO, VID_SEEK_ACK_READER, VID_SEEK_ACK_VIDEO },
        { VID_SEEK_ACK_AUDIO, VID_SEEK_ACK_VIDEO, VID_SEEK_ACK_READER },
        { VID_SEEK_ACK_READER, VID_SEEK_ACK_AUDIO, VID_SEEK_ACK_VIDEO },
        { VID_SEEK_ACK_READER, VID_SEEK_ACK_VIDEO, VID_SEEK_ACK_AUDIO },
        { VID_SEEK_ACK_VIDEO, VID_SEEK_ACK_AUDIO, VID_SEEK_ACK_READER },
        { VID_SEEK_ACK_VIDEO, VID_SEEK_ACK_READER, VID_SEEK_ACK_AUDIO },
    };
    for (int i = 0; i < 6; i++) {
        VidSeekBarrier b = {0};
        uint32_t old_gen = Vid_seek_id();
        uint32_t gen = VidConveyor_begin_seek_barrier(&b, true, true);
        assert(gen != old_gen && b.pending_mask == (VID_SEEK_ACK_AUDIO | VID_SEEK_ACK_READER | VID_SEEK_ACK_VIDEO));
        /* Stale gen ACK must be rejected */
        assert(!VidConveyor_ack_seek_barrier(&b, old_gen, perms[i][0]));
        assert(!VidConveyor_ack_seek_barrier(&b, gen, perms[i][0]));
        /* Duplicate ACK must be rejected */
        assert(!VidConveyor_ack_seek_barrier(&b, gen, perms[i][0]));
        assert(!VidConveyor_ack_seek_barrier(&b, gen, perms[i][1]));
        assert(VidConveyor_ack_seek_barrier(&b, gen, perms[i][2]));
        /* Extra ACK after completion must be rejected */
        assert(!VidConveyor_ack_seek_barrier(&b, gen, perms[i][2]));
        /* Drain queued barrier commands so queues stay clean */
        uint32_t ev; void *m;
        while (Util_queue_get(Vid_channel(VID_AUDIO), &ev, &m, 0) == DEF_SUCCESS) free(m);
        while (Util_queue_get(Vid_channel(VID_READER), &ev, &m, 0) == DEF_SUCCESS) free(m);
        while (Util_queue_get(Vid_channel(VID_VIDEO), &ev, &m, 0) == DEF_SUCCESS) free(m);
    }

    /* Audio-only and Video-only masks */
    VidSeekBarrier ba = {0}, bv = {0};
    uint32_t ga = VidConveyor_begin_seek_barrier(&ba, true, false);
    assert(ba.pending_mask == (VID_SEEK_ACK_AUDIO | VID_SEEK_ACK_READER));
    assert(!VidConveyor_ack_seek_barrier(&ba, ga, VID_SEEK_ACK_AUDIO));
    assert(VidConveyor_ack_seek_barrier(&ba, ga, VID_SEEK_ACK_READER));

    uint32_t gv = VidConveyor_begin_seek_barrier(&bv, false, true);
    assert(bv.pending_mask == (VID_SEEK_ACK_READER | VID_SEEK_ACK_VIDEO));
    assert(!VidConveyor_ack_seek_barrier(&bv, gv, VID_SEEK_ACK_VIDEO));
    assert(VidConveyor_ack_seek_barrier(&bv, gv, VID_SEEK_ACK_READER));

    uint32_t ev; void *m;
    while (Util_queue_get(Vid_channel(VID_AUDIO), &ev, &m, 0) == DEF_SUCCESS) free(m);
    while (Util_queue_get(Vid_channel(VID_READER), &ev, &m, 0) == DEF_SUCCESS) free(m);
    while (Util_queue_get(Vid_channel(VID_VIDEO), &ev, &m, 0) == DEF_SUCCESS) free(m);
}

typedef struct { Vid_audio_decoded_data *pending_audio; } PlaybackSession;
static PlaybackSession session;
static unsigned seek_completions;
static void Vid_session_seek_complete(void) { ++seek_completions; }
""" + flush + r"""

static Vid_audio_decoded_data *chunk(uint32_t gen, int k) {
    Vid_audio_decoded_data *d = malloc(sizeof(*d));
    assert(d);
    *d = (Vid_audio_decoded_data){ .audio=malloc(16), .audio_samples=4, .pos=k*10.0,
                                  .start_pos=-1.0, .seek_gen=gen };
    assert(d->audio);
    memcpy(d->audio, &gen, sizeof(gen));
    return d;
}

static void test_audio_backpressure(void) {
    uint32_t gen = Vid_seek_id(), ev;
    void *msg = NULL;
    VidConveyor_diag_reset();
    for (int k=0; k<200; ++k) {
        Vid_audio_decoded_data *d = chunk(gen,k);
        assert(VidConveyor_send_audio_chunk(&d)==DEF_SUCCESS && !d);
    }
    g_phase=PLAYER_STATE_SEEKING;
    Vid_audio_decoded_data *last = session.pending_audio = chunk(gen,200);
    for(int i=0; i<3; ++i) {
        assert(flush_pending_audio(&session,false) && session.pending_audio==last);
        assert(!seek_completions && Vid_audio_pending()==200);
    }
    for(int k=0; k<=200; ++k) {
        assert(Util_queue_get(Vid_channel(VID_AUDIO), &ev, &msg, 0)==DEF_SUCCESS);
        assert(ev==Vid_tag(gen,AUDIO_DECODE_THREAD_DECODE_REQUEST));
        Vid_audio_decoded_data *d=msg;
        assert(d && d->pos==k*10.0 && d->start_pos==-1.0);
        if(k==200) assert(d==last);
        VidConveyor_discard_audio(&d);
        Vid_audio_finished();
        if(!k) {
            assert(flush_pending_audio(&session,false) && !session.pending_audio && seek_completions==1);
            assert(Vid_audio_pending()==200);
        }
    }
    assert(!Vid_audio_pending());
#if VID_PIPELINE_DIAG
    VidConveyorDiag diag;
    VidConveyor_diag_get(&diag);
    assert(diag.max_audio_queue_depth==200 && diag.audio_chunks_sent==201 && diag.audio_queue_retries==3);
    VidConveyor_diag_reset();
    VidConveyor_diag_get(&diag);
    assert(!diag.max_audio_queue_depth && !diag.audio_queue_retries);
#endif
    session.pending_audio=chunk(gen,201);
    VidConveyor_discard_audio(&session.pending_audio);
    VidConveyor_discard_audio(&session.pending_audio);
    assert(!session.pending_audio);
}

static void test_seek_front(void) {
    Queue_data *q=Vid_channel(VID_AUDIO);
    uint32_t g1=Vid_seek_id();
    Vid_begin_seek();
    uint32_t g2=Vid_seek_id();
    assert(Vid_queue_add_control(q,Vid_tag(g1,AUDIO_DECODE_THREAD_SEEK_REQUEST),QUEUE_OPTION_SEND_TO_FRONT)==DEF_SUCCESS);
    assert(Vid_queue_add_control(q,Vid_tag(g2,AUDIO_DECODE_THREAD_SEEK_REQUEST),QUEUE_OPTION_SEND_TO_FRONT)==DEF_SUCCESS);
    uint32_t ev, latest;
    assert(Util_queue_get(q,&ev,NULL,0)==DEF_SUCCESS);
    VidConveyor_unpack(ev,&latest,NULL);
    assert(latest==g2);
    bool abort=false;
    VidConveyor_drain_audio(&abort,&latest);
    assert(!abort && latest==g2);
}

static void test_audio_drain_coalescing(void) {
    uint32_t g1 = Vid_seek_id();
    for (int i = 0; i < 80; i++) {
        Vid_audio_decoded_data *d = chunk(g1,i);
        assert(VidConveyor_send_audio_chunk(&d)==DEF_SUCCESS && !d);
    }
    assert(Vid_audio_pending() == 80u);
    Vid_begin_seek(); uint32_t g2 = Vid_seek_id();
    Vid_begin_seek(); uint32_t g3 = Vid_seek_id();
    assert(Vid_queue_add_control(Vid_channel(VID_AUDIO), Vid_tag(g2, AUDIO_DECODE_THREAD_SEEK_REQUEST), QUEUE_OPTION_NONE) == DEF_SUCCESS);
    assert(Vid_queue_add_control(Vid_channel(VID_AUDIO), Vid_tag(g3, AUDIO_DECODE_THREAD_SEEK_REQUEST), QUEUE_OPTION_NONE) == DEF_SUCCESS);

    bool saw_abort = false;
    uint32_t latest = g1;
    VidConveyor_drain_audio(&saw_abort, &latest);
    assert(!saw_abort && latest == g3);
    assert(Vid_audio_pending() == 0u);

    /* Now verify ABORT is preserved even behind SEEK */
    assert(Vid_queue_add_control(Vid_channel(VID_AUDIO), Vid_tag(g3, AUDIO_DECODE_THREAD_SEEK_REQUEST), QUEUE_OPTION_NONE) == DEF_SUCCESS);
    assert(Vid_queue_add_control(Vid_channel(VID_AUDIO), AUDIO_DECODE_THREAD_ABORT_REQUEST, QUEUE_OPTION_NONE) == DEF_SUCCESS);
    saw_abort = false; latest = 0;
    VidConveyor_drain_audio(&saw_abort, &latest);
    assert(saw_abort);
}

static void saturate_paused_audio(void) {
    /* Block one chunk inside the speaker, then fill every queue slot.
     * Advancing the generation must free a slot for the urgent control. */
    uint32_t gen = Vid_seek_id();
    __atomic_store_n(&g_expected_pcm_gen, gen, __ATOMIC_RELEASE);
    __atomic_store_n(&g_speaker_full_sim, true, __ATOMIC_RELEASE);
    uint32_t attempts = __atomic_load_n(&g_full_attempts, __ATOMIC_ACQUIRE);
    Vid_audio_decoded_data *d = chunk(gen, 0);
    assert(VidConveyor_send_audio_chunk(&d)==DEF_SUCCESS);
    uint64_t deadline = osGetTime()+2000;
    while (__atomic_load_n(&g_full_attempts, __ATOMIC_ACQUIRE)==attempts) {
        assert(osGetTime()<deadline);
        usleep(500);
    }
    for (int i=1;i<=200;i++) {
        d=chunk(gen,i);
        assert(VidConveyor_send_audio_chunk(&d)==DEF_SUCCESS);
    }
    session.pending_audio=chunk(gen,201);
    assert(flush_pending_audio(&session,true) && session.pending_audio);
    assert(Vid_audio_pending()==201u);
    VidConveyor_discard_audio(&session.pending_audio);
}

static void test_multithreaded_rapid_seeks(void) {
    VidConveyor_diag_reset();
    vid_player.num_of_video_tracks = 1;
    vid_player.num_of_audio_tracks = 1;
    vid_player.audio_info[0] = (MockAudioInfo){ .ch = 2, .sample_rate = 48000, .sample_format = RAW_SAMPLE_S16 };
    __atomic_store_n(&g_phase, PLAYER_STATE_PLAYING, __ATOMIC_RELEASE);
    __atomic_store_n(&g_running, true, __ATOMIC_RELEASE);
    g_mock_eof_every = 17; /* Inject periodic EOFs during reads to stress stale-EOF filtering */

    pthread_t th_audio, th_reader, th_video;
    assert(pthread_create(&th_audio, NULL, audio_trampoline, NULL) == 0);
    assert(pthread_create(&th_reader, NULL, reader_trampoline, NULL) == 0);
    assert(pthread_create(&th_video, NULL, mock_video_convert_worker, NULL) == 0);

    uint32_t stale_eof_leaked = 0;
    const int TOTAL_SEEKS = 200;
    for (int s = 0; s < TOTAL_SEEKS; s++) {
        /* Alternate A+V, audio-only, video-only, and full-speaker backpressure */
        bool has_v = (s % 5) != 0;
        bool has_a = (s % 7) != 0;
        vid_player.num_of_video_tracks = has_v ? 1 : 0;
        vid_player.num_of_audio_tracks = has_a ? 1 : 0;
        __atomic_store_n(&g_speaker_full_sim, (s % 4) == 0, __ATOMIC_RELEASE);

        uint32_t cur_gen = Vid_seek_id();
        /* Flood workers with live reads, video packets, and audio chunks for cur_gen */
        __atomic_store_n(&g_mock_packets, 0u, __ATOMIC_RELEASE);
        Util_queue_add(Vid_channel(VID_READER), Vid_tag(cur_gen, READ_PACKET_THREAD_READ_PACKET_REQUEST),
                       NULL, 0, QUEUE_OPTION_DO_NOT_ADD_IF_EXIST);
        if (has_v) {
            for (int k = 0; k < 4; k++)
                (void)VidConveyor_send_video_packet(cur_gen, 0, k == 0);
        }
        if (s == 4) {
            assert(has_a);
            saturate_paused_audio();
        } else if (has_a) {
            __atomic_store_n(&g_expected_pcm_gen, cur_gen, __ATOMIC_RELEASE);
            for (int k = 0; k < 4; k++) {
                Vid_audio_decoded_data *d = chunk(cur_gen,k);
                if (VidConveyor_send_audio_chunk(&d) != DEF_SUCCESS)
                    VidConveyor_discard_audio(&d);
            }
        }
        usleep(100);

        /* Trigger parallel generation seek barrier! */
        __atomic_store_n(&g_phase, PLAYER_STATE_PREPARE_SEEKING, __ATOMIC_RELEASE);
        VidSeekBarrier barrier = {0};
        uint32_t seek_gen = VidConveyor_begin_seek_barrier(&barrier, has_a, has_v);
        assert(seek_gen == Vid_seek_id());
        uint64_t deadline = osGetTime() + 5000;
        bool done = false;

        while (!done) {
            assert(osGetTime() < deadline); /* Zero deadlocks allowed */
            uint32_t raw_notice = 0;
            if (Util_queue_get(Vid_channel(VID_NOTICES), &raw_notice, NULL, 10000) == DEF_SUCCESS) {
                uint32_t opcode = 0;
                if (!Vid_receive(raw_notice, Vid_seek_id(), &opcode)) {
                    VidConveyor_diag_inc_stale_notice();
                    continue;
                }
                uint32_t ngen = raw_notice & ~255u;
                if (opcode == READ_PACKET_THREAD_FINISHED_READING_EOF_NOTIFICATION)
                    stale_eof_leaked++;
                else if (opcode == AUDIO_DECODE_THREAD_FINISHED_SEEKING_NOTIFICATION)
                    done = VidConveyor_ack_seek_barrier(&barrier, ngen, VID_SEEK_ACK_AUDIO);
                else if (opcode == READ_PACKET_THREAD_QUIESCED_NOTIFICATION ||
                         opcode == READ_PACKET_THREAD_FINISHED_SEEKING_NOTIFICATION)
                    done = VidConveyor_ack_seek_barrier(&barrier, ngen, VID_SEEK_ACK_READER);
                else if (opcode == CONVERT_THREAD_FINISHED_CLEARING_CACHE)
                    done = VidConveyor_ack_seek_barrier(&barrier, ngen, VID_SEEK_ACK_VIDEO);
            }
        }

        /* At barrier completion: speaker cleared, audio_chunks_in_flight == 0! */
        if (has_a)
            assert(Vid_audio_pending() == 0u);
        __atomic_store_n(&g_phase, PLAYER_STATE_PLAYING, __ATOMIC_RELEASE);
    }

    assert(stale_eof_leaked == 0u);
    assert(__atomic_load_n(&g_speaker_gen_errors, __ATOMIC_RELAXED) == 0u);

    /* Clean abort & shutdown with both speaker and audio queue full. */
    saturate_paused_audio();
    Vid_begin_seek();
    Vid_queue_add_control(Vid_channel(VID_READER), READ_PACKET_THREAD_ABORT_REQUEST, QUEUE_OPTION_NONE);
    Vid_queue_add_control(Vid_channel(VID_VIDEO), DECODE_VIDEO_THREAD_ABORT_REQUEST, QUEUE_OPTION_NONE);
    Vid_queue_add_control(Vid_channel(VID_AUDIO), AUDIO_DECODE_THREAD_ABORT_REQUEST, QUEUE_OPTION_SEND_TO_FRONT);
    int aborts = 0;
    uint64_t abort_deadline = osGetTime() + 5000;
    while (aborts < 3) {
        assert(osGetTime() < abort_deadline);
        uint32_t raw_notice = 0;
        if (Util_queue_get(Vid_channel(VID_NOTICES), &raw_notice, NULL, 10000) == DEF_SUCCESS) {
            if (raw_notice == READ_PACKET_THREAD_FINISHED_ABORTING_NOTIFICATION ||
                raw_notice == DECODE_VIDEO_THREAD_FINISHED_ABORTING_NOTIFICATION ||
                raw_notice == AUDIO_DECODE_THREAD_FINISHED_ABORTING_NOTIFICATION)
                aborts++;
        }
    }
    __atomic_store_n(&g_running, false, __ATOMIC_RELEASE);
    pthread_join(th_audio, NULL);
    pthread_join(th_reader, NULL);
    pthread_join(th_video, NULL);
    assert(Vid_audio_pending() == 0u);

#if VID_PIPELINE_DIAG
    VidConveyorDiag d = {0};
    VidConveyor_diag_get(&d);
    assert(d.seek_waves_started == (uint32_t)TOTAL_SEEKS);
    assert(d.seek_waves_completed == (uint32_t)TOTAL_SEEKS);
    assert(d.video_packets_sent > 0 && d.audio_chunks_sent > 0);
    assert(d.max_audio_queue_depth == 200 && d.audio_queue_retries >= 2);
    assert(d.stale_notices_dropped + d.stale_reads_aborted + d.stale_audio_dropped + d.stale_video_dropped > 0);
    printf("PASS diag=1: %u seeks, stale dropped (notice=%u read=%u video=%u audio=%u), maxQ(v=%u a=%u n=%u), last=%llums\n",
           d.seek_waves_completed, d.stale_notices_dropped, d.stale_reads_aborted,
           d.stale_video_dropped, d.stale_audio_dropped,
           d.max_video_queue_depth, d.max_audio_queue_depth, d.max_notices_queue_depth,
           (unsigned long long)d.last_seek_barrier_ms);
#else
    puts("PASS diag=0: 200 concurrent rapid seeks, zero stale EOF leaks, zero audio_chunks_in_flight leaks");
#endif
}

int main(void) {
    assert(Util_queue_init() == DEF_SUCCESS);
    LightEvent_Init(&g_convert_wake, RESET_ONESHOT);
    for (unsigned i = 0; i < VID_CHANNELS; i++)
        assert(Util_queue_create(&g_channels[i], 200) == DEF_SUCCESS);

    Vid_progress_init();
    Vid_publish_seek_plan((VidSeekPlan){.target_ms=7500, .demux_ms=6000, .retries=2});
    VidSeekPlan plan=Vid_seek_plan();
    assert(plan.target_ms==7500 && plan.demux_ms==6000 && plan.retries==2);
    Vid_drain_request(); Vid_drain_reset(); Vid_drain_finish();
    assert(Vid_drain_state()==VID_DRAIN_NONE);
    Vid_drain_request(); Vid_drain_finish();
    assert(Vid_drain_state()==VID_DRAIN_DONE);
    test_command_policy();
    test_barrier_permutations();
    test_audio_backpressure();
    test_seek_front();
    seek = 0xffffff00u; // Exercise the production lifetime counter at rollover.
    test_seek_front();
    test_audio_drain_coalescing();
    puts("PASS full queue retry, FIFO delivery, cancellation, urgent seek and generation wrap");
    test_multithreaded_rapid_seeks();

    for (unsigned i = 0; i < VID_CHANNELS; i++)
        Util_queue_delete(&g_channels[i]);
    Util_queue_exit();
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix=f"topos-conveyor-{diag_flag}-") as td:
        src = Path(td) / "conveyor_stress.c"
        exe = Path(td) / "conveyor_stress.exe"
        src.write_text(code, encoding="utf8")
        subprocess.run(
            ["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-O2",
             "-I", str(ROOT / "include"), str(src), "-o", str(exe), "-pthread"],
            check=True,
        )
        r = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
        if r.stdout:
            print(r.stdout, end="")
        if r.returncode != 0:
            if r.stderr:
                print(r.stderr, end="")
            raise RuntimeError(f"conveyor_stress failed rc={r.returncode}")


build_and_run(1)
build_and_run(0)
print("ALL CONVEYOR & GENERATION SEEK STRESS TESTS PASSED")
