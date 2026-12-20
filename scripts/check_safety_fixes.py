"""Host tests covering system primitives, converter bounds, HOME pause race, and async subtitle catch-up."""
from pathlib import Path
import re
import subprocess
import tempfile
from check_y2r_frame_ref import ROOT, function


def run_c(name, code, extra_flags=()):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / f"{name}.c"
        exe = Path(tmp) / f"{name}.exe"
        src.write_text(code, encoding="utf8")
        subprocess.run(
            ["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror", "-O2",
             "-I", str(ROOT / "include"), str(src), "-o", str(exe), *extra_flags],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


# 1. speaker.c underflow protection
speaker_src = (ROOT / "source/system/util/speaker.c").read_text(encoding="utf8")
speaker_fn = function("source/system/util/speaker.c", "Util_speaker_get_available_buffer_size")
run_c("speaker_underflow", r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define NUM_OF_CH 24
#define DEF_SPEAKER_MAX_BUFFERS 4
enum { NDSP_WBUF_FREE = 0, NDSP_WBUF_QUEUED = 1, NDSP_WBUF_PLAYING = 2, NDSP_WBUF_DONE = 3 };
typedef struct { int status; uint32_t nsamples; } ndspWaveBuf;
static bool util_speaker_init = true;
static uint32_t util_speaker_music_ch[NUM_OF_CH];
static ndspWaveBuf util_ndsp_buffer[NUM_OF_CH][DEF_SPEAKER_MAX_BUFFERS];
static uint32_t mock_sample_pos;
static uint32_t ndspChnGetSamplePos(uint8_t ch) { (void)ch; return mock_sample_pos; }
""" + speaker_fn + r"""
int main(void) {
    util_speaker_music_ch[0] = 2;
    util_ndsp_buffer[0][0] = (ndspWaveBuf){ NDSP_WBUF_PLAYING, 128 };
    util_ndsp_buffer[0][1] = (ndspWaveBuf){ NDSP_WBUF_QUEUED, 1024 };
    mock_sample_pos = 28;
    assert(Util_speaker_get_available_buffer_size(0) == (100u + 1024u) * 4u);
    /* DSP transitioned past short playing chunk: must not underflow! */
    mock_sample_pos = 500;
    assert(Util_speaker_get_available_buffer_size(0) == 1024u * 4u);
    mock_sample_pos = 128;
    assert(Util_speaker_get_available_buffer_size(0) == 1024u * 4u);
    puts("PASS speaker underflow guard");
}
""")


# 2. sync.c wrong_owner ref_count + deleting guard + fake_pthread.c pthread_once
sync_body = re.sub(r'^#include\s+"3ds\.h"', "", (ROOT / "source/system/util/sync.c").read_text(encoding="utf8"), flags=re.M)
sync_body = re.sub(r'^#include\s+"system/util/(?:log|util)\.h"', "", sync_body, flags=re.M)
fake_once = function("source/system/util/fake_pthread.c", "__wrap_pthread_once")
run_c("sync_and_once", r"""
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "system/util/err_types.h"
#include "system/util/sync_types.h"

typedef pthread_mutex_t LightLock;
typedef pthread_mutex_t RecursiveLock;
typedef pthread_cond_t CondVar;
static void LightLock_Init(LightLock *l) { pthread_mutex_init(l, NULL); }
static void LightLock_Lock(LightLock *l) { pthread_mutex_lock(l); }
static int LightLock_TryLock(LightLock *l) { return pthread_mutex_trylock(l); }
static void LightLock_Unlock(LightLock *l) { pthread_mutex_unlock(l); }
static void RecursiveLock_Init(RecursiveLock *l) {
    pthread_mutexattr_t a; pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(l, &a); pthread_mutexattr_destroy(&a);
}
static void RecursiveLock_Lock(RecursiveLock *l) { pthread_mutex_lock(l); }
static int RecursiveLock_TryLock(RecursiveLock *l) { return pthread_mutex_trylock(l); }
static void RecursiveLock_Unlock(RecursiveLock *l) { pthread_mutex_unlock(l); }
static void CondVar_Init(CondVar *c) { pthread_cond_init(c, NULL); }
static void CondVar_Wait(CondVar *c, LightLock *l) { pthread_cond_wait(c, l); }
static int CondVar_WaitTimeout(CondVar *c, LightLock *l, int64_t ns) { (void)ns; return pthread_cond_wait(c, l); }
static void CondVar_Signal(CondVar *c) { pthread_cond_signal(c); }
static void CondVar_Broadcast(CondVar *c) { pthread_cond_broadcast(c); }
static void *getThreadLocalStorage(void) { return (void *)(uintptr_t)pthread_self(); }
static void Util_sleep(uint64_t us) { usleep((useconds_t)us); }
#define DEF_LOG_FORMAT(...) ((void)0)
""" + sync_body + r"""
typedef struct { int status; } mock_once_t;
#define pthread_once_t mock_once_t
static bool util_fake_pthread_init = true;
static Sync_data util_fake_pthread_mutex;
static Sync_data util_fake_pthread_once_cond;
""" + fake_once + r"""
static mock_once_t outer_once = {0}, inner_once = {0};
static int outer_calls, inner_calls, outer_ready, inner_ready;
static void inner_init(void) {
    usleep(10000);
    inner_calls++;
    inner_ready = 1;
}
static void outer_init(void) {
    usleep(20000);
    assert(__wrap_pthread_once(&inner_once, inner_init) == 0);
    assert(inner_ready == 1);
    outer_calls++;
    outer_ready = 1;
}
static void *once_worker(void *arg) {
    (void)arg;
    assert(__wrap_pthread_once(&outer_once, outer_init) == 0);
    assert(outer_ready == 1 && inner_ready == 1);
    return NULL;
}
int main(void) {
    assert(Util_sync_init() == DEF_SUCCESS);
    Sync_data m = {0}, c = {0};
    assert(Util_sync_create(&m, SYNC_TYPE_NON_RECURSIVE_MUTEX) == DEF_SUCCESS);
    assert(Util_sync_create(&c, SYNC_TYPE_CONDITION) == DEF_SUCCESS);
    /* Wrong owner must not leak ref_count; destroy must return immediately. */
    assert(Util_sync_cond_wait(&c, &m, UINT64_MAX) == DEF_ERR_OTHER);
    Util_sync_destroy(&c);
    Util_sync_destroy(&m);

    assert(Util_sync_create(&util_fake_pthread_mutex, SYNC_TYPE_NON_RECURSIVE_MUTEX) == DEF_SUCCESS);
    assert(Util_sync_create(&util_fake_pthread_once_cond, SYNC_TYPE_CONDITION) == DEF_SUCCESS);
    pthread_t th[4];
    for (int i = 0; i < 4; i++) assert(pthread_create(&th[i], NULL, once_worker, NULL) == 0);
    for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
    assert(outer_calls == 1 && inner_calls == 1);
    Util_sync_destroy(&util_fake_pthread_once_cond);
    Util_sync_destroy(&util_fake_pthread_mutex);
    Util_sync_exit();
    puts("PASS sync wrong_owner ref_count, deleting guard, and concurrent/nested pthread_once");
}
""", extra_flags=("-pthread",))


# 3. VidFrameBackend selector + MVD >1024 multi-tile fallback & SBS non-8 / odd width bounds
worker_fns = "".join(
    function("source/media/vid_frame_backend.c" if fn == "vid_select_frame_backend" else "source/media/vid_frame_upload.c", fn)
    for fn in (
        "vid_sbs_morton_at_half",
        "vid_sbs_morton_opt_at_half",
        "vid_fix_abgr32_alpha",
        "vid_set_single_subtex",
        "vid_upload_sbs_morton",
        "backend_upload_mvd_2d",
        "backend_upload_sbs_morton",
        "backend_upload_av1_sbs",
        "vid_select_frame_backend",
        "Vid_mvd_2d_morton_opt",
    )
)
run_c("worker_bounds", r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "system/util/err_types.h"
enum { EYE_LEFT = 0, EYE_RIGHT = 1, EYE_MAX = 2, VID_HW_CONV_CPU = 0, VID_HW_CONV_Y2R_X2 = 1, VID_HW_CONV_NEON_Y2R = 2 };
typedef int Raw_pixel;
typedef struct AVFrame AVFrame;
typedef struct { uint16_t width, height; float left, top, right, bottom; } Tex3DS_SubTexture;
typedef struct { uint16_t width, height; void *data; } C3D_Tex;
typedef struct { C3D_Tex *tex; Tex3DS_SubTexture *subtex; } C2D_Image;
typedef struct { C2D_Image c2d; Tex3DS_SubTexture *subtex; } Draw_image_data;
typedef struct { uint32_t image_width, image_height; uint16_t num_of_images; Draw_image_data *images; } Large_image;
typedef struct {
    uint8_t packet_index, slot_index;
    uint32_t width, codec_height, vis_width, vis_height;
    Raw_pixel pixel_format;
    AVFrame *direct_frame;
    C3D_Tex *direct_left, *direct_right;
    uint8_t *yuv_video, *video;
    double pos;
} VidFrameJob;
typedef struct {
    const char *name;
    uint32_t (*acquire)(VidFrameJob *);
    uint32_t (*convert)(VidFrameJob *);
    uint32_t (*upload)(VidFrameJob *);
} VidFrameBackend;
static Large_image mock_slots[EYE_MAX];
static bool mock_stereo = true;
static int large_set_calls, crop_calls;
static bool large_set_direct;
static Large_image *Vid_texture_slot(uint8_t slot, uint8_t eye) { (void)slot; return &mock_slots[eye]; }
static bool Vid_textures_stereo(void) { return mock_stereo; }
static uint32_t Vid_large_texture_set_data(Large_image *li, uint8_t *raw, uint32_t w, uint32_t h, bool direct) {
    (void)raw; li->image_width = w; li->image_height = h; large_set_calls++; large_set_direct = direct;
    return DEF_SUCCESS;
}
static void Vid_large_texture_crop(Large_image *li, uint32_t w, uint32_t h) { (void)li; (void)w; (void)h; crop_calls++; }
#define DEF_LOG_RESULT(fn, ok, res) ((void)0)
static const uint16_t s_mvd_ilx[4] = {16, 48, 16, 176};
static void Vid_mvd_2d_morton_opt(const uint8_t* mvd, uint32_t width, uint32_t height, C3D_Tex* tex);
uint32_t backend_upload_mvd_2d(VidFrameJob* job);
uint32_t backend_upload_sbs_morton(VidFrameJob* job);
uint32_t backend_upload_av1_sbs(VidFrameJob* job);
static const VidFrameBackend k_backend_mvd_2d          = { "mvd-2d",          NULL, NULL, backend_upload_mvd_2d };
static const VidFrameBackend k_backend_mvd_sbs         = { "mvd-sbs",         NULL, NULL, backend_upload_sbs_morton };
static const VidFrameBackend k_backend_y2r_direct_2d   = { "y2r-direct-2d",   NULL, NULL, NULL };
static const VidFrameBackend k_backend_y2r_direct_sbs  = { "y2r-direct-sbs",  NULL, NULL, NULL };
static const VidFrameBackend k_backend_y2r_buf_2d      = { "y2r-buf-2d",      NULL, NULL, NULL };
static const VidFrameBackend k_backend_y2r_buf_sbs     = { "y2r-buf-sbs",     NULL, NULL, NULL };
static const VidFrameBackend k_backend_av1_2d          = { "av1-2d",          NULL, NULL, NULL };
static const VidFrameBackend k_backend_av1_sbs         = { "av1-sbs",         NULL, NULL, backend_upload_av1_sbs };
static const VidFrameBackend k_backend_sw_2d           = { "sw-2d",           NULL, NULL, NULL };
static const VidFrameBackend k_backend_sw_sbs          = { "sw-sbs",          NULL, NULL, backend_upload_sbs_morton };
enum { PLAYER_SUB_STATE_HW_DECODING=1, PLAYER_SUB_STATE_HW_CONVERSION=2,
       RAW_PIXEL_YUV420P=1, RAW_PIXEL_YUVJ420P=2, DEF_DRAW_MAX_TEXTURE_SIZE=1024 };
typedef unsigned Vid_player_sub_state;
typedef struct {
    unsigned sub_state, use_hw_color_conversion;
    bool is_sbs_3d;
    struct { int pixel_format; const char *format_name; unsigned codec_width, codec_height; bool is_av1_codec; } video_info[2];
    const VidFrameBackend *backend[2];
} VidMediaInfo;
static unsigned mvd_status, y2r_status, y2r_closed;
#define vid_decode_mvd_blocked_real_o3ds_fake_off() false
#define Util_decoder_mvd_init(session) mvd_status
#define Util_converter_y2r_init() y2r_status
#define Util_converter_y2r_exit() (++y2r_closed)
#define DEF_LOG_RESULT_SMART(r,call,...) ((r)=(call))
""" + worker_fns + function("source/media/vid_frame_backend.c", "Vid_backend_select") + \
    function("source/media/vid_backend_config.c", "Vid_backend_configure") + \
    function("source/media/vid_backend_config.c", "Vid_backend_close") + r"""

static void init_slot(Large_image *slot, uint16_t num, uint16_t tw, uint16_t th, uint8_t **raw_buf) {
    slot->num_of_images = num;
    slot->images = calloc(num, sizeof(Draw_image_data));
    for (uint16_t i = 0; i < num; i++) {
        C3D_Tex *t = calloc(1, sizeof(C3D_Tex));
        Tex3DS_SubTexture *st = calloc(1, sizeof(Tex3DS_SubTexture));
        t->width = tw; t->height = th;
        size_t bytes = (size_t)tw * th * 4;
        uint8_t *buf = malloc(bytes + 64);
        memset(buf, 0, bytes);
        memset(buf + bytes, 0xA5, 64);
        t->data = buf;
        if (i == 0 && raw_buf) *raw_buf = buf;
        slot->images[i].c2d.tex = t;
        slot->images[i].subtex = st;
    }
}
static void check_canary(const uint8_t *buf, uint16_t tw, uint16_t th) {
    size_t bytes = (size_t)tw * th * 4;
    for (size_t i = 0; i < 64; i++) assert(buf[bytes + i] == 0xA5);
}
static void free_slot(Large_image *slot) {
    for (uint16_t i = 0; i < slot->num_of_images; i++) {
        free(slot->images[i].c2d.tex->data);
        free(slot->images[i].c2d.tex);
        free(slot->images[i].subtex);
    }
    free(slot->images);
    memset(slot, 0, sizeof(*slot));
}
int main(void) {
    /* Repeat the actual open/reopen selection with forced service failures. */
    VidMediaInfo media={.is_sbs_3d=true,.use_hw_color_conversion=VID_HW_CONV_Y2R_X2};
    media.video_info[0].pixel_format=RAW_PIXEL_YUV420P;
    media.video_info[0].format_name="H.264 / AVC / MPEG-4 AVC / MPEG-4 part 10";
    media.video_info[0].codec_width=800;
    media.video_info[0].codec_height=240;
    Vid_backend_configure(&media,true,1);
    assert(media.backend[0]==&k_backend_mvd_sbs);
    Vid_backend_close(&media);
    assert(!media.backend[0] && !y2r_closed);
    mvd_status=1;
    Vid_backend_configure(&media,true,1);
    assert(media.backend[0]==&k_backend_y2r_direct_sbs);
    Vid_backend_close(&media);
    assert(!media.backend[0] && y2r_closed==1);
    y2r_status=1;
    Vid_backend_configure(&media,true,1);
    assert(media.backend[0]==&k_backend_sw_sbs);
    Vid_backend_close(&media);
    assert(y2r_closed==1);
    media.is_sbs_3d=false;
    media.video_info[0].codec_width=1280;
    y2r_status=0;
    Vid_backend_configure(&media,false,1);
    assert(media.backend[0]==&k_backend_sw_2d);
    Vid_backend_close(&media);
    media.video_info[0].codec_width=400;
    media.video_info[1]=media.video_info[0];
    media.video_info[1].is_av1_codec=true;
    Vid_backend_configure(&media,false,2);
    assert(media.backend[0]==&k_backend_y2r_direct_2d && media.backend[1]==&k_backend_av1_2d);
    Vid_backend_close(&media);
    assert(!media.backend[0] && !media.backend[1] && y2r_closed==2);
    puts("PASS backend rebind, MVD and Y2R failure, oversized frames and per-track selection");
    /* 0) Backend slot selector covers all 10 paths accurately */
    assert(vid_select_frame_backend(true,  false, 0,                    false, false) == &k_backend_mvd_2d);
    assert(vid_select_frame_backend(true,  false, 0,                    true,  false) == &k_backend_mvd_sbs);
    assert(vid_select_frame_backend(false, true,  VID_HW_CONV_Y2R_X2,   false, false) == &k_backend_y2r_direct_2d);
    assert(vid_select_frame_backend(false, true,  VID_HW_CONV_Y2R_X2,   true,  false) == &k_backend_y2r_direct_sbs);
    assert(vid_select_frame_backend(false, true,  VID_HW_CONV_NEON_Y2R, false, false) == &k_backend_y2r_buf_2d);
    assert(vid_select_frame_backend(false, true,  VID_HW_CONV_NEON_Y2R, true,  false) == &k_backend_y2r_buf_sbs);
    assert(vid_select_frame_backend(false, true,  VID_HW_CONV_Y2R_X2,   false, true)  == &k_backend_av1_2d);
    assert(vid_select_frame_backend(false, true,  VID_HW_CONV_Y2R_X2,   true,  true)  == &k_backend_av1_sbs);
    assert(vid_select_frame_backend(false, false, VID_HW_CONV_CPU,      false, false) == &k_backend_sw_2d);
    assert(vid_select_frame_backend(false, false, VID_HW_CONV_CPU,      true,  false) == &k_backend_sw_sbs);

    /* A) MVD 2D 1280x720 (multi-tile > 1024): must NOT touch images[0] directly; must fix alpha and call Vid_large_texture_set_data */
    uint8_t *buf0 = NULL;
    init_slot(&mock_slots[0], 2, 1024, 1024, &buf0);
    uint8_t *frame = calloc(1280u * 720u, 4);
    for (uint32_t i = 0; i < 1280u * 720u; i++) ((uint32_t *)frame)[i] = 0x12345600u;
    VidFrameJob job = { .packet_index = 0, .slot_index = 0, .width = 1280, .codec_height = 720, .vis_width = 1280, .vis_height = 720, .video = frame };
    assert(vid_select_frame_backend(true, false, 0, false, false)->upload(&job) == DEF_SUCCESS);
    assert(large_set_calls == 1 && !large_set_direct);
    assert(((uint32_t *)frame)[0] == 0x123456FFu && ((uint32_t *)frame)[1280u * 720u - 1] == 0x123456FFu);
    check_canary(buf0, 1024, 1024);
    free(frame);
    free_slot(&mock_slots[0]);

    /* B) MVD 2D 800x240 (1 tile, 8-aligned): uses fast path, no OOB */
    init_slot(&mock_slots[0], 1, 1024, 256, &buf0);
    frame = calloc(800u * 240u, 4);
    large_set_calls = 0;
    job = (VidFrameJob){ .packet_index = 0, .slot_index = 0, .width = 800, .codec_height = 240, .vis_width = 800, .vis_height = 240, .video = frame };
    assert(vid_select_frame_backend(true, false, 0, false, false)->upload(&job) == DEF_SUCCESS);
    assert(large_set_calls == 0);
    check_canary(buf0, 1024, 256);
    free(frame);
    free_slot(&mock_slots[0]);

    /* C) Non-Y2R SBS with non-8-aligned (half_w=324) and odd width (half_w=321) */
    uint8_t *bl = NULL, *br = NULL;
    init_slot(&mock_slots[0], 1, 512, 256, &bl);
    init_slot(&mock_slots[1], 1, 512, 256, &br);
    frame = calloc(648u * 240u, 4);
    job = (VidFrameJob){ .packet_index = 0, .slot_index = 0, .width = 648, .codec_height = 240, .vis_width = 648, .vis_height = 240, .video = frame };
    assert(vid_select_frame_backend(false, false, 0, true, false)->upload(&job) == DEF_SUCCESS);
    check_canary(bl, 512, 256); check_canary(br, 512, 256);
    free(frame);

    /* Odd half_w = 321 (full_width = 642) */
    frame = calloc(642u * 240u, 4);
    assert(vid_upload_sbs_morton(frame, 642, 321, 240, 0) == DEF_SUCCESS);
    check_canary(bl, 512, 256); check_canary(br, 512, 256);
    free(frame);

    /* AV1 SBS pixel-exact split at vis_width/2 (vis_width=642, padded width=648) */
    frame = calloc(648u * 240u, 4);
    job = (VidFrameJob){ .packet_index = 0, .slot_index = 0, .width = 648, .codec_height = 240, .vis_width = 642, .vis_height = 240, .video = frame };
    assert(vid_select_frame_backend(false, true, VID_HW_CONV_Y2R_X2, true, true)->upload(&job) == DEF_SUCCESS);
    assert(mock_slots[0].images[0].subtex->width == 321 && mock_slots[1].images[0].subtex->width == 321);
    check_canary(bl, 512, 256); check_canary(br, 512, 256);
    free(frame);

    /* Oversized SBS rejected safely */
    frame = calloc(1200u * 240u, 4);
    assert(vid_upload_sbs_morton(frame, 1200, 600, 240, 0) == DEF_ERR_INVALID_ARG);
    check_canary(bl, 512, 256); check_canary(br, 512, 256);
    free(frame);
    free_slot(&mock_slots[0]); free_slot(&mock_slots[1]);
    puts("PASS VidFrameBackend selector, MVD >1024 fallback, and SBS alignment/bounds guards");
}
""")


# 4. HOME pause across pending open in vid_playback.c
pb_types = (ROOT / "include/vid_playback.h").read_text(encoding="utf8")
pb_impl = re.sub(r"^#include .*", "", (ROOT / "source/player/vid_playback.c").read_text(encoding="utf8"), flags=re.M)
run_c("home_pause_open", r"""
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
enum { PLAYER_STATE_IDLE, PLAYER_STATE_PREPARE_PLAYING, PLAYER_STATE_PLAYING,
       PLAYER_STATE_PAUSE, PLAYER_STATE_BUFFERING, PLAYER_STATE_PREPARE_SEEKING, PLAYER_STATE_SEEKING };
typedef int Vid_player_main_state;
static int pauses, resumes, wakes;
#define DEF_VID_SPEAKER_SESSION_ID 0
#define Draw_set_refresh_needed(b) ((void)0)
#define Util_speaker_pause(s) (++pauses)
#define Util_speaker_resume(s) (++resumes)
#define Vid_wake_converter() (++wakes)
""" + pb_types[pb_types.index("typedef struct"):] + pb_impl + r"""
int main(void) {
    Playback_reset();
    /* User presses HOME while IDLE right after Player_open() was queued. */
    Playback_home(true);
    assert(Playback_read().home && Player_phase() == PLAYER_STATE_IDLE);
    /* Controller now processes the queued open -> must NOT start playing in HOME. */
    Player_transition(PLAYER_STATE_PREPARE_PLAYING);
    assert(Playback_read().home && !Playback_paused());
    Player_transition(PLAYER_STATE_PLAYING);
    assert(Player_phase() == PLAYER_STATE_PAUSE && Playback_read().home && !Playback_paused());
    assert(pauses == 1 && resumes == 0);
    /* User returns from HOME -> resumes playback. */
    Playback_home(false);
    assert(Player_phase() == PLAYER_STATE_PLAYING && !Playback_read().home && resumes == 1 && wakes == 1);
    puts("PASS HOME pause preserved across pending open and resumed on return");
}
""")


# 5. Async VidSub_apply catch_up cancellation, coalescing, and VidSub_exit join
sub_src = (ROOT / "source/subtitles/vid_subtitle.c").read_text(encoding="utf8")
sub_src = re.sub(r'#include\s+"(?:3ds\.h|system/draw/draw\.h|system/util/thread_types\.h)"', "", sub_src)
sub_src = re.sub(r'#include\s+<3ds\.h>', "", sub_src)
run_c("subtitle_async", r"""
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define __3DS__ 1
#define DEF_THREAD_STACKSIZE 65536
#define DEF_THREAD_PRIORITY_LOW 0
typedef pthread_mutex_t LightLock;
static void LightLock_Init(LightLock *l) { pthread_mutex_init(l, NULL); }
static void LightLock_Lock(LightLock *l) { pthread_mutex_lock(l); }
static void LightLock_Unlock(LightLock *l) { pthread_mutex_unlock(l); }
static uint64_t osGetTime(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}
typedef struct MockThread { pthread_t pt; void (*fn)(void *); void *arg; } *Thread;
static void *trampoline(void *p) { Thread t = p; t->fn(t->arg); return NULL; }
static Thread threadCreate(void (*fn)(void *), void *arg, size_t stack, int prio, int core, bool detached) {
    (void)stack; (void)prio; (void)core; (void)detached;
    Thread t = calloc(1, sizeof(*t));
    t->fn = fn; t->arg = arg;
    assert(pthread_create(&t->pt, NULL, trampoline, t) == 0);
    return t;
}
static int threadJoin(Thread t, uint64_t to) { (void)to; return pthread_join(t->pt, NULL); }
static void threadFree(Thread t) { free(t); }
static void threadExit(int rc) { (void)rc; pthread_exit(NULL); }
static int refresh_count;
static void Draw_set_refresh_needed(bool b) { if (b) __atomic_add_fetch(&refresh_count, 1, __ATOMIC_RELAXED); }

/* Minimal FFmpeg stubs to exercise async catch_up open + interrupt cancellation */
enum AVCodecID { AV_CODEC_ID_SUBRIP = 1, AV_CODEC_ID_ASS = 2, AV_CODEC_ID_SSA = 3 };
enum AVMediaType { AVMEDIA_TYPE_VIDEO = 0, AVMEDIA_TYPE_SUBTITLE = 3 };
enum AVDiscard { AVDISCARD_DEFAULT = 0, AVDISCARD_ALL = 48 };
#define AVSEEK_FLAG_BACKWARD 1
#define AV_TIME_BASE_Q ((AVRational){1, 1000000})
typedef struct { int num, den; } AVRational;
typedef struct { int (*callback)(void *); void *opaque; } AVIOInterruptCB;
typedef struct { enum AVMediaType codec_type; enum AVCodecID codec_id; uint8_t *extradata; } AVCodecParameters;
typedef struct { int index; AVCodecParameters *codecpar; int discard; AVRational time_base; void *metadata; } AVStream;
typedef struct AVFormatContext { unsigned nb_streams; AVStream **streams; AVIOInterruptCB interrupt_callback; int64_t start_time; } AVFormatContext;
typedef struct AVPacket { int stream_index; uint8_t *data; int size; int64_t pts, duration; } AVPacket;
typedef struct { const char *value; } AVDictionaryEntry;
typedef struct { int64_t timestamp; } AVIndexEntry;
static double av_q2d(AVRational r) { return r.den ? (double)r.num / r.den : 0.0; }
static int64_t av_rescale_q(int64_t a, AVRational b, AVRational c) { (void)b; (void)c; return a; }
static const AVDictionaryEntry *av_dict_get(void *m, const char *k, void *p, int f) { (void)m;(void)k;(void)p;(void)f; return NULL; }
static const AVIndexEntry *avformat_index_get_entry_from_timestamp(AVStream *s, int64_t ts, int f) { (void)s;(void)ts;(void)f; return NULL; }
static int avformat_seek_file(AVFormatContext *f, int si, int64_t a, int64_t b, int64_t c, int fl) { (void)f;(void)si;(void)a;(void)b;(void)c;(void)fl; return -1; }
static int av_read_frame(AVFormatContext *f, AVPacket *p) { (void)f;(void)p; return -1; }
static AVPacket *av_packet_alloc(void) { return calloc(1, sizeof(AVPacket)); }
static void av_packet_unref(AVPacket *p) { (void)p; }
static void av_packet_free(AVPacket **p) { free(*p); *p = NULL; }
static AVFormatContext *avformat_alloc_context(void) { return calloc(1, sizeof(AVFormatContext)); }
static int open_started, open_cancelled;
static int avformat_open_input(AVFormatContext **ps, const char *url, void *fmt, void *opt) {
    (void)url; (void)fmt; (void)opt;
    __atomic_add_fetch(&open_started, 1, __ATOMIC_SEQ_CST);
    for (int i = 0; i < 100; i++) {
        if ((*ps)->interrupt_callback.callback && (*ps)->interrupt_callback.callback((*ps)->interrupt_callback.opaque)) {
            __atomic_add_fetch(&open_cancelled, 1, __ATOMIC_SEQ_CST);
            return -1;
        }
        usleep(5000);
    }
    return -1;
}
static void avformat_close_input(AVFormatContext **ps) { free(*ps); *ps = NULL; }
static int64_t DecoderClock_origin(const AVFormatContext *f) { (void)f; return 0; }
static double DecoderClock_ms(const AVFormatContext *f, const AVStream *s, int64_t ts) { (void)f;(void)s; return (double)ts; }
static bool DecoderClock_seek_us(const AVFormatContext *f, uint64_t ms, int64_t *out) { (void)f; *out = (int64_t)ms * 1000; return true; }
/* Stub subtitle_text.c */
#include "subtitle_text.h"
void Sub_language(char out[SUB_LANGUAGE_CAP], const char *raw) { (void)raw; strcpy(out, "und"); }
int Sub_wrap(const char *h) { (void)h; return 0; }
bool Sub_packet_text(char out[SUB_TEXT_CAP], const char *raw, bool ass, int wrap, uint32_t *order) { (void)out;(void)raw;(void)ass;(void)wrap;(void)order; return false; }
bool Sub_load(SubFile *file, const char *path, bool ass) { (void)file;(void)path;(void)ass; return false; }
void Sub_free(SubFile *file) { (void)file; }
size_t Sub_first(const SubFile *file, int64_t ms) { (void)file;(void)ms; return 0; }
""" + re.sub(r'#include\s+"system/util/decoder_clock\.h"', "", sub_src) + r"""
int main(void) {
    VidSubPrefs p = { .enabled = false };
    VidSub_init(p);
    AVFormatContext fmt = {0};
    VidSub_open("/movies/test.mkv", &fmt);

    /* Turn subtitles ON: must return immediately (< 100ms), not block for 500ms! */
    uint64_t t0 = osGetTime();
    p.enabled = true;
    VidSub_apply(p, 5000.0);
    assert(osGetTime() - t0 < 100);

    /* Wait until background worker enters avformat_open_input */
    while (__atomic_load_n(&open_started, __ATOMIC_SEQ_CST) == 0) usleep(1000);

    /* Turning subtitles OFF must cancel the in-flight open immediately */
    p.enabled = false;
    VidSub_apply(p, 5000.0);
    uint64_t wait_start = osGetTime();
    while (__atomic_load_n(&open_cancelled, __ATOMIC_SEQ_CST) == 0) {
        assert(osGetTime() - wait_start < 200);
        usleep(1000);
    }

    /* Turn ON again and immediately call VidSub_exit(): must cancel & join cleanly */
    p.enabled = true;
    VidSub_apply(p, 8000.0);
    usleep(10000);
    VidSub_exit();
    assert(__atomic_load_n(&refresh_count, __ATOMIC_RELAXED) >= 1);
    puts("PASS async subtitle catch_up non-blocking, cancellation, and clean shutdown join");
}
""", extra_flags=("-pthread",))

# 6. queue.c per-queue LightLock + Util_queue_wake / Util_queue_wait_wake + safe delete
queue_body = (ROOT / "source/system/util/queue.c").read_text(encoding="utf8")
queue_body = re.sub(r'^#include\s+"(?:3ds\.h|system/util/(?:queue|log|util)\.h)"', "", queue_body, flags=re.M)
queue_types = (ROOT / "include/system/util/queue_types.h").read_text(encoding="utf8")
queue_types = re.sub(r'^#include\s+"3ds\.h"', "", queue_types, flags=re.M)
queue_hdr = (ROOT / "include/system/util/queue.h").read_text(encoding="utf8")
queue_hdr = re.sub(r'^#include\s+"system/util/queue_types\.h"', "", queue_hdr, flags=re.M)
run_c("queue_per_lock", r"""
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "system/util/err_types.h"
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
static void Util_sleep(uint64_t us) { usleep((useconds_t)us); }
#define DEF_LOG_RESULT(fn, ok, res) ((void)0)
""" + queue_types + queue_hdr + queue_body + r"""
static Queue_data g_q1, g_q2;
static void *waker(void *arg) {
    (void)arg;
    usleep(15000);
    Util_queue_wake(&g_q1);
    return NULL;
}
int main(void) {
    assert(Util_queue_init() == DEF_SUCCESS);
    /* Deleting a zeroed / uncreated queue must be a safe no-op */
    Queue_data empty_q = {0};
    Util_queue_delete(&empty_q);

    assert(Util_queue_create(&g_q1, 4) == DEF_SUCCESS);
    assert(Util_queue_create(&g_q2, 4) == DEF_SUCCESS);
    int a = 1, b = 2;
    assert(Util_queue_add(&g_q1, 10, &a, 0, QUEUE_OPTION_NONE) == DEF_SUCCESS);
    assert(Util_queue_add(&g_q2, 20, &b, 0, QUEUE_OPTION_NONE) == DEF_SUCCESS);
    assert(Util_queue_check_event_exist(&g_q1, 10) && !Util_queue_check_event_exist(&g_q1, 20));
    uint32_t ev = 0; void *msg = NULL;
    assert(Util_queue_get(&g_q1, &ev, &msg, 0) == DEF_SUCCESS && ev == 10 && msg == &a);
    assert(Util_queue_get(&g_q2, &ev, &msg, 0) == DEF_SUCCESS && ev == 20 && msg == &b);

    /* Early wake retained by ONESHOT */
    Util_queue_wake(&g_q1);
    Util_queue_wait_wake(&g_q1, 500000);

    /* Cross-thread wake unblocks Util_queue_wait_wake promptly */
    pthread_t th;
    assert(pthread_create(&th, NULL, waker, NULL) == 0);
    Util_queue_wait_wake(&g_q1, 500000);
    pthread_join(th, NULL);

    Util_queue_delete(&g_q1);
    Util_queue_delete(&g_q2);
    Util_queue_exit();
    puts("PASS queue per-queue LightLock, Util_queue_wake/wait_wake, and safe delete");
}
""", extra_flags=("-pthread",))


# Snapshot remains coherent when a movie is replaced during a draw.
layout_header = (ROOT / "include/vid_layout.h").read_text(encoding="utf8")
presentation = layout_header[layout_header.index("typedef struct {"):layout_header.index("void Vid_draw_reset_schedule")]
layout_code = "".join(function("source/renderer/vid_layout.c", n) for n in
                      ("Vid_video_presentation_wh", "Vid_display_publish", "Vid_presentation"))
run_c("display_snapshot", r"""
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#define EYE_MAX 2
#define LightLock_Lock pthread_mutex_lock
#define LightLock_Unlock pthread_mutex_unlock
typedef struct {
    unsigned width, height, codec_width, codec_height;
    double sar_width, sar_height;
} Media_v_info;
""" + presentation + r"""
static pthread_mutex_t layout_lock=PTHREAD_MUTEX_INITIALIZER;
static VidPresentation display;
""" + layout_code + r"""
static void *replace_movie(void *unused) {
    (void)unused;
    Media_v_info a[2]={{400,240,0,0,2,1},{0,0,320,180,1,1}};
    double times[2]={40,50};
    for(unsigned i=0; i<10000; ++i) {
        Vid_display_publish(1,true,a,times);
        Vid_display_publish(2,false,a,times);
        Vid_display_publish(0,false,NULL,NULL);
    }
    return NULL;
}
int main(void) {
    pthread_t writer;
    assert(!pthread_create(&writer,NULL,replace_movie,NULL));
    unsigned last=0;
    for(unsigned i=0; i<30000; ++i) {
        VidPresentation v=Vid_presentation();
        assert(v.revision>=last);
        last=v.revision;
        assert(v.tracks==v.revision%3);
        assert(v.sbs==(v.tracks==1));
        assert(v.width[0]==(v.tracks?800u:0u));
        assert(v.height[1]==(v.tracks==2?180u:0u));
        assert(v.frame_ms[1]==(v.tracks==2?50:0));
    }
    assert(!pthread_join(writer,NULL));
    Vid_display_publish(3,false,NULL,NULL);
    assert(Vid_presentation().revision==30000);
    puts("PASS 30000 concurrent SBS/dual-track/reset publications, frame timing and aspect ratio");
}
""", extra_flags=("-pthread","-lm"))

print("ALL SAFETY FIX CHECKS PASSED")
