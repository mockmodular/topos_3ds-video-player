"""Host checks for the production queue, speaker and buffering decisions."""
import subprocess
import tempfile
from pathlib import Path
from check_y2r_frame_ref import function

code = r'''
#include <assert.h>
#define Vid_media_info() (&vid_player)
#define Vid_converting() vid_player.convert_frame_in_flight
#define Player_phase() (vid_player.state)
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

enum { DEF_SUCCESS=0, DEF_ERR_INVALID_ARG, DEF_ERR_NOT_INITIALIZED, DEF_ERR_OUT_OF_LINEAR_MEMORY,
 DEF_ERR_TRY_AGAIN, DEF_SPEAKER_MAX_BUFFERS=512, NUM_OF_CH=1, NDSP_WBUF_FREE=0, NDSP_WBUF_DONE=3 };
static int locks, frees;
struct _reent;
#define IS_LINEAR_RAM(ptr) false
#define linearFree free
#define LightLock_Lock(p) (++locks)
#define LightLock_Unlock(p) ((void)0)
#define __real_free(p) free(p)
#define __real__free_r(r,p) ((void)(r),++frees,free(p))
static void reclaim(void *p){assert(p);frees++;free(p);}
static bool util_speaker_init=true;
static int util_speaker_music_ch[]={2};
static struct {int status;uint8_t *data_vaddr;unsigned nsamples;} util_ndsp_buffer[1][512];
#define ndspChnWaveBufAdd(ch,b) ((b)->status=1)
#define linearAlloc malloc

enum { DEF_DECODER_MAX_SESSIONS=1, DEF_DECODER_MAX_AUDIO_TRACKS=2, AVMEDIA_TYPE_AUDIO=1,
 AVDISCARD_DEFAULT=0, AVDISCARD_ALL=48 };
typedef struct {int codec_type;} Params;
typedef struct {Params *codecpar;int discard;} AVStream;
typedef struct {unsigned nb_streams;AVStream *streams[260];} AVFormatContext;
static AVFormatContext fmt, *dd_format_context[]={&fmt};
static uint8_t dd_audio_stream_num[1][2]={{1,3}};
#define DecoderDemux_is_opened(s) ((s)==0)

enum { EYE_MAX=2, VIDEO_BUFFERS=4, PLAYER_SUB_STATE_HW_DECODING=1,
 AUDIO_OUT_OF_BUFFER_THRESHOLD_MS=500, PLAYER_STATE_SEEKING=2, DEF_DECODER_MAX_RAW_IMAGE=64,
 DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST=1, DECODE_VIDEO_THREAD_ABORT_REQUEST=2 };
#define VID_RAW_SPACE_TIMEOUT_US 20000ULL
typedef struct {int receive_wait_event;} Queue_data;
static struct {
 unsigned num_of_audio_tracks,active_audio_track,num_of_video_tracks,sub_state,state;
 struct {unsigned ch,sample_rate;} audio_info[2];
 uint8_t next_draw_index[2],next_store_index[2];
 uint32_t texture_generation;
 bool seek_first_frame_pending;
 double video_buffer_pts[4][2];
 bool convert_frame_in_flight,thread_run;
 Queue_data decode_thread_command_queue,decode_video_thread_command_queue;
} vid_player, frames;
#define Vid_pipeline_running() vid_player.thread_run
enum { VID_CONTROL, VID_VIDEO, EYE_RIGHT=1 };
#define Vid_channel(c) ((c)==VID_CONTROL? &vid_player.decode_thread_command_queue : &vid_player.decode_video_thread_command_queue)
#define DEF_UTIL_S_TO_MS_D(x) (1000.0*(x))
#define DEF_AV_SYNC_MS 12.0
#define DEF_VID_MAIN_LOOP_PERIOD_MS (1000.0/60.0)
static double current_ms,end_ms,video_ms[2];
static uint32_t clock_rate,clock_channels;
static struct { double position; } timeline;
#define EYE_LEFT 0
static unsigned reject;
static unsigned mock_pcm(const uint8_t *p, unsigned bytes) {assert(p && bytes);return reject;}

static unsigned speaker_bytes,sw_count,hw,space,urgent,waits;
#define Util_speaker_get_available_buffer_size(s) speaker_bytes
#define Util_decoder_video_get_available_raw_image_num(i,s) sw_count
#define Util_decoder_mvd_get_available_raw_image_num(s) hw
#define Util_check_free_linear_space() space
#define Vid_seek_id() 512u
#define Vid_tag(g,op) ((g)|(op))
#define VidConveyor_is_gen_current(g) ((g)==512u)
#define Util_queue_check_event_exist(q,c) ((void)(q),urgent==(c))
static void Util_queue_wake(Queue_data *q){++q->receive_wait_event;}
static void Util_queue_wait_wake(Queue_data *q,int64_t us){
 assert(us==20000 && q->receive_wait_event);q->receive_wait_event--;waits++;
}
'''
for src, names in [
    ("system/util/util", ["__wrap_free", "__wrap__free_r"]),
    ("system/util/speaker", ["Util_speaker_add_buffer"]),
    ("system/util/decoder_demux", ["DecoderDemux_audio_stream_num", "DecoderDemux_select_audio"]),
    ("media/vid_frames", ["Vid_reset_texture_queue", "Vid_commit_texture_draw", "Vid_texture_depth", "Vid_publish_frame", "Vid_frame_read_slot", "Vid_frame_write_slot", "Vid_front_pts"]),
    ("timing/vid_clock", ["Vid_clock_format","Vid_audio_low", "Vid_clock_reset", "Vid_clock_enqueue", "refresh_locked", "Vid_clock_sample"]),
    ("timing/vid_sync", ["Vid_next_flip"]),
    ("player/vid_pump", ["Vid_pump_has_pending_video", "vid_decode_wait_for_capacity"]),
    ("media/vid_conveyor", ["VidConveyor_video_space", "VidConveyor_memory_released", "VidConveyor_raw_released", "video_interrupted", "VidConveyor_wait_video_space"]),
]:
    if src.endswith("/speaker"):
        code += "#define free reclaim\n"
    if src == "timing/vid_clock":
        code += "#define Util_speaker_add_buffer(s,p,n) mock_pcm(p,n)\n"
    for name in names:
        code += function("source/" + src + ".c", name)

code += r'''
#undef Util_speaker_add_buffer
int main(void){
 __wrap_free(NULL);__wrap__free_r(NULL,NULL);assert(!locks && !frees);
 __wrap_free(malloc(4));assert(locks==1);
 uint8_t pcm[]={1,2,3,4};
 for(int i=0;i<512;i++)assert(!Util_speaker_add_buffer(0,pcm,4));
 assert(!frees && Util_speaker_add_buffer(0,pcm,4)==DEF_ERR_TRY_AGAIN);
 util_ndsp_buffer[0][7].status=util_ndsp_buffer[0][411].status=NDSP_WBUF_DONE;
 assert(!Util_speaker_add_buffer(0,pcm,4) && frees==2);
 assert(!util_ndsp_buffer[0][411].data_vaddr && util_ndsp_buffer[0][7].nsamples==1);
 for(int i=0;i<512;i++)if(util_ndsp_buffer[0][i].data_vaddr)reclaim(util_ndsp_buffer[0][i].data_vaddr);
 assert(frees==513);
 puts("PASS: null frees, 512 speaker slots, full queue and completed buffer reuse");

 AVStream streams[260];Params audio={1},other={0};fmt.nb_streams=260;
 for(int i=0;i<260;i++){
  streams[i]=(AVStream){(i==0 || i==2)?&other:&audio,17};fmt.streams[i]=&streams[i];
 }
 for(int pass=0;pass<3;pass++){
  DecoderDemux_select_audio(0,pass==2?UINT8_MAX:pass);
  for(int i=0;i<260;i++){
   int want=(i==0 || i==2)?17:((pass<2 && i==1+2*pass)?AVDISCARD_DEFAULT:AVDISCARD_ALL);
   assert(streams[i].discard==want);
  }
 }
 puts("PASS: audio track filtering, reselection and mute preserve non-audio streams");

 // A delayed GPU draw must not turn an empty ring into three queued frames,
 // even when a new seek uses the same slot numbers in both eyes.
 for(unsigned i=0;i<4;i++){
  uint8_t next=(i+1)%4, released[2]={next,next}, image[2]={i,i};
  for(int eye=0;eye<2;eye++){
   frames.next_draw_index[eye]=i;
   frames.next_store_index[eye]=next;
   frames.video_buffer_pts[i][eye]=345;
  }
  unsigned old=frames.texture_generation;
  Vid_reset_texture_queue(true);
  frames.seek_first_frame_pending=true;
  assert(!Vid_commit_texture_draw(old,released,image));
  for(int eye=0;eye<2;eye++){
   assert(!Vid_texture_depth(eye) && image[eye]==(i+3)%4 && frames.video_buffer_pts[i][eye]==-1);
   frames.next_store_index[eye]=next;
  }
  assert(!Vid_commit_texture_draw(old,released,image));
  assert(frames.seek_first_frame_pending && Vid_texture_depth(0)==1);
  assert(Vid_commit_texture_draw(frames.texture_generation,released,image));
  assert(!frames.seek_first_frame_pending && !Vid_texture_depth(0) && !Vid_texture_depth(1));
  old=frames.texture_generation;
  Vid_reset_texture_queue(false);
  assert(!Vid_commit_texture_draw(old,released,image) && !Vid_texture_depth(0) && image[0]==3);
 }
 puts("PASS: delayed draw after seek/close, both eyes, wraparound and paused preview");
 vid_player.num_of_video_tracks=1;
 for(int i=0;i<4;i++)for(int j=0;j<4;j++){
  frames.next_draw_index[0]=i;frames.next_store_index[0]=(i+j)%4;
  assert(Vid_texture_depth(0)==j && Vid_pump_has_pending_video()==(j!=0));
 }
 frames.next_draw_index[0]=frames.next_store_index[0]=0;
 sw_count=1;assert(Vid_pump_has_pending_video());vid_player.sub_state=1;
 assert(!Vid_pump_has_pending_video());hw=1;assert(Vid_pump_has_pending_video());
 hw=0;vid_player.convert_frame_in_flight=true;assert(Vid_pump_has_pending_video());
 assert(!Vid_audio_low());vid_player.num_of_audio_tracks=1;
 Vid_clock_format(48000,6);
 speaker_bytes=96000;assert(Vid_audio_low());speaker_bytes++;assert(!Vid_audio_low());
 Vid_clock_format(48000,1);speaker_bytes=48000;assert(Vid_audio_low());speaker_bytes++;assert(!Vid_audio_low());
 puts("PASS: wraparound, raw/in-flight/texture visibility and 500 ms audio threshold");

 Vid_reset_texture_queue(false);
 Vid_publish_frame(0,0,34.5,true);
 assert(Vid_front_pts(0)==34.5 && Vid_front_pts(1)==34.5);
 Vid_reset_texture_queue(true);
 assert(Vid_front_pts(0)==-1 && Vid_front_pts(1)==-1);
 double position;
 uint8_t data=0;
 Vid_clock_reset(250);
 speaker_bytes=0; assert(!Vid_clock_sample(&position) && position==250);
 speaker_bytes=48000; assert(!Vid_clock_enqueue(&data,48000,750));
 assert(Vid_clock_sample(&position) && position==250);
 reject=1;assert(Vid_clock_enqueue(&data,48000,1250));
 assert(Vid_clock_sample(&position) && position==250);
 assert(Vid_next_flip(100,100,40,12)==140);
 assert(Vid_next_flip(100,100,40,-13)>156);
 assert(Vid_next_flip(100,100,40,13)<124);
 assert(Vid_next_flip(140,100,40,13)==140);
 assert(Vid_next_flip(1000,100,40,0)==1040);
 puts("PASS: stereo PTS publication, clock reset and rejected PCM, sync deadband and drift");
 assert(!vid_decode_wait_for_capacity(0,100) && vid_decode_wait_for_capacity(1,100));
 vid_player.state=PLAYER_STATE_SEEKING;
 assert(!vid_decode_wait_for_capacity(1,100) && vid_decode_wait_for_capacity(2,100));
 space=100;assert(!vid_decode_wait_for_capacity(63,100) && vid_decode_wait_for_capacity(64,100));
 vid_player.thread_run=true;VidConveyor_raw_released();
 assert(vid_player.decode_thread_command_queue.receive_wait_event);
 assert(!VidConveyor_wait_video_space(256u,20000) && !waits);
 assert(VidConveyor_wait_video_space(512u,20000) && waits==1);
 urgent=Vid_tag(512u, DECODE_VIDEO_THREAD_CLEAR_CACHE_REQUEST);assert(!VidConveyor_wait_video_space(512u,20000));
 urgent=DECODE_VIDEO_THREAD_ABORT_REQUEST;assert(!VidConveyor_wait_video_space(512u,20000) && waits==1);
 puts("PASS: low-memory seek progress, full queue wake, clear and abort priority");
}
'''
with tempfile.TemporaryDirectory(prefix="topos-flow-") as td:
    f = Path(td) / "flow.c"
    exe = f.with_suffix(".exe")
    f.write_text(code, encoding="utf8")
    subprocess.run(["gcc", "-O2", "-std=c11", "-Wall", "-Wextra", "-Werror", str(f), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
