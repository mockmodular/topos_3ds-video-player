"""Run with MSYS2 python -B scripts/check_mvd_output.py from the project root.
Production decoder and both transfer modes, simulated MVD, real FFmpeg pictures.
Use --quick for just the fault injection tests.
"""
import subprocess
import sys
import tempfile
from pathlib import Path
from check_y2r_frame_ref import function

dec = "source/system/util/decoder_mvd.c"
getter = function(dec, "DecoderMvd_get_image")
pre=r'''
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#include <pthread.h>
#include <sched.h>
enum {W=800,H=240,B=W*H*4,T=1024*256*4,AV_NUM_DATA_POINTERS=8,DEF_DECODER_MAX_SESSIONS=1,
 DEF_SUCCESS=0,DEF_ERR_INVALID_ARG,DEF_ERR_NOT_INITIALIZED,DEF_ERR_TRY_AGAIN,DEF_ERR_OUT_OF_MEMORY,DEF_ERR_MVD_OUTPUT_FAILED,
 MVD_STATUS_BUSY=0x17002,MVD_STATUS_OK=0x17000};
typedef struct {uint8_t *data[8]; int64_t pts,duration; int width,height;} AVFrame;
typedef struct {int width; uint8_t *data;} C3D_Tex;
static AVFrame *util_mvd_video_decoder_raw_image[1][64];
static uint16_t util_mvd_video_decoder_available_raw_image[1],util_mvd_video_decoder_raw_image_ready_index[1],
 util_mvd_video_decoder_raw_image_current_index[1],util_mvd_video_decoder_max_raw_image[1]={64};
static bool util_mvd_video_decoder_init=true;
#define DecoderDemux_is_opened(s) true
#define DecoderVideoSoft_is_track_initialized(s,i) true
#define DecoderClock_ms(a,b,p) ((double)(p))
#define DEF_LOG_RESULT(...) ((void)0)
#define memcpy_asm memcpy
#define slots util_mvd_video_decoder_raw_image[0]
#define head util_mvd_video_decoder_raw_image_ready_index[0]
#define tail util_mvd_video_decoder_raw_image_current_index[0]
#define count util_mvd_video_decoder_available_raw_image[0]
static int live,allocs,deny;
static _Atomic int frames;
static pthread_mutex_t tracking=PTHREAD_MUTEX_INITIALIZER;
static void *held[70];
static uint8_t *linearAlloc(size_t n) {
 if(deny || n==300000)return NULL;
 pthread_mutex_lock(&tracking); assert(live<70);
 uint8_t *p=malloc(n);assert(p);
 held[live++]=p;allocs++;pthread_mutex_unlock(&tracking);return p;
}
static void release(void *p) {
 if(!p)return;
 pthread_mutex_lock(&tracking);
 int i=0;while(i<live && held[i]!=p)i++;
 assert(i<live);held[i]=held[--live];free(p);pthread_mutex_unlock(&tracking);
}
static void av_frame_free(AVFrame **p){
 if(!*p)return;
 assert(!(*p)->data[0]);free(*p);*p=NULL;frames--;
}
#define free release
static void enqueue(const uint8_t *data,int64_t pts,size_t n) {
 assert(!slots[tail] && count<64);
 AVFrame *p=calloc(1,sizeof *p);assert(p);frames++;
 p->data[0]=linearAlloc(n);assert(p->data[0]);memcpy(p->data[0],data,n);p->pts=pts;
 p->width=n==B?W:16;p->height=n==B?H:16;
 slots[tail]=p;tail=(tail+1)%64;count++;
}
'''

c=pre+r'''
enum {DEF_ERR_OTHER=20,DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS,DEF_ERR_OUT_OF_LINEAR_MEMORY,
      DEF_ERR_DECODER_TRY_AGAIN_NO_OUTPUT,DEF_ERR_DECODER_TRY_AGAIN,DEF_ERR_NEED_MORE_INPUT,
      MVD_STATUS_FRAMEREADY=0x17003, MVD_STATUS_PARAMSET=0x17001, MVD_STATUS_INCOMPLETEPROCESSING=0x17004,
      MVD_STATUS_NALUPROCFLAG=0x17007};
#define MVD_CHECKNALUPROC_SUCCESS(x) ((x)==MVD_STATUS_OK || (x)==MVD_STATUS_PARAMSET || (x)==MVD_STATUS_FRAMEREADY || (x)==MVD_STATUS_INCOMPLETEPROCESSING || (x)==MVD_STATUS_NALUPROCFLAG)
#define AV_NOPTS_VALUE INT64_MIN
static uint8_t mvd_pending_pts;
enum { NORMAL, PARTIAL, TIMEOUT, ERROR, EARLY, SHORT_WRITE, PROCESS_BUSY, CORNERS_ONLY, CONFIG_ERROR, OK_DELAY, HEADER, REJECT, INCOMPLETE, PRIMING };
static int mode,calls,closed,sequence,submitted;
static _Atomic bool stop;
static uint64_t clock_ms;
static uint64_t osGetTime(void){return clock_ms++;}
static void svcSleepThread(int ns){assert(ns>0);}
static AVFrame *mvd_unfinished_output;
static bool util_mvd_video_decoder_first,util_mvd_video_decoder_should_skip_process_nal_unit;
static bool util_mvd_video_decoder_changeable_buffer_size;
static uint8_t *util_mvd_video_decoder_packet;
static uint32_t util_mvd_video_decoder_packet_size;
static int util_mvd_video_decoder_next_cached_pts_index,util_mvd_video_decoder_current_cached_pts_index;
static int64_t util_mvd_video_decoder_cached_pts[32];
static struct {uint8_t *physaddr_outdata0; int output_type;} util_decoder_mvd_config;
static struct {int width,height;uint8_t extradata[300];} ctx={W,H,{0}};
static struct {int size,duration;uint8_t data[6];} pkt={6,41,{0,0,0,2,0x65,2}};
#define DecoderVideoSoft_codec_context(s,i) (&ctx)
#define DecoderVideoSoft_packet(s,i) (&pkt)
#define DecoderVideoSoft_is_packet_ready(s,i) true
#define DecoderVideoSoft_release_ready_packet(s,i) ((void)0)
#define osConvertVirtToPhys(a) (a)
#define mvdstdGenerateDefaultConfig(...) ((void)0)
#define MVD_OUTPUT_ABGR32 1
#define DEF_LOG_FORMAT(...) ((void)0)
#define mvdstdExit() (closed++)
#define MVDSTD_SetConfig(p) (mode==CONFIG_ERROR ? 42 : MVD_STATUS_OK)
#define decoder_mvd_next_display_ts(...) sequence
static AVFrame *av_frame_alloc(void){frames++;return calloc(1,sizeof(AVFrame));}
static int mvdstdProcessVideoFrame(uint8_t *p,unsigned size,int n,void* out){
 (void)n;(void)out;submitted++;
 assert(p && size<=util_mvd_video_decoder_packet_size && size>=4);
 if(mode==PRIMING && submitted<=2){
  assert(size==(submitted==1?30u:9u) && p[2]==1);
  return MVD_STATUS_PARAMSET;
 }
 if(mode==CORNERS_ONLY){
  uint32_t* d=(uint32_t*)util_decoder_mvd_config.physaddr_outdata0;
  d[0]=d[W-1]=d[(H-1)*W]=d[W*H-1]=0;
 }
 if(mode==OK_DELAY)return MVD_STATUS_OK;
 if(mode==REJECT)return 42;
 if(mode==INCOMPLETE)return MVD_STATUS_INCOMPLETEPROCESSING;
 if(mode==HEADER)return MVD_STATUS_PARAMSET;
 if(mode==PROCESS_BUSY)return MVD_STATUS_BUSY;
 if(mode==EARLY)memset(util_decoder_mvd_config.physaddr_outdata0,0,ctx.width*ctx.height*4);
 return MVD_STATUS_FRAMEREADY;
}
static int mvdstdRenderVideoFrame(void *cfg,bool wait){
 (void)cfg;assert(!wait);assert(++calls<1100);
 uint8_t *dst=util_decoder_mvd_config.physaddr_outdata0;
 if(mode==ERROR)return 42;
 if(mode==CORNERS_ONLY)return MVD_STATUS_OK;
 if(mode==SHORT_WRITE){dst[0]=0;return MVD_STATUS_OK;}
 if(mode==TIMEOUT)return MVD_STATUS_BUSY;
 if(calls==1){
  if(mode==PARTIAL)dst[0]=0;
  return MVD_STATUS_BUSY;
 }
 memset(dst,0,ctx.width*ctx.height*4);
 memcpy(dst+8,&sequence,sizeof(sequence));
 return MVD_STATUS_OK;
}
#define TOPOS_MVD_COPY 1
'''
c+=getter+"\n#undef TOPOS_MVD_COPY\n#define TOPOS_MVD_COPY 0\n"
c+=getter.replace("DecoderMvd_get_image","take_image")
for name in ("mvd_output_samples","mvd_input_accepted","mvd_render_completed","DecoderMvd_decode",
             "DecoderMvd_skip_image","DecoderMvd_clear_raw_image","DecoderMvd_exit"):
    c+=function(dec,name)
for name in ("Vid_mvd_2d_morton_opt","Vid_mvd_sbs_morton_opt"):
    c+=function("source/vid_worker.c",name)
c+=r'''
static uint8_t input[B],a[T],b[T];
static void convert(uint8_t *p,uint8_t *dst,int mode){
 C3D_Tex left={512,dst},right={512,dst+T/2},mono={1024,dst};
 memset(dst,0xab,T);
 if(mode)Vid_mvd_sbs_morton_opt(p,W,H,&left,&right);
 else Vid_mvd_2d_morton_opt(p,W,H,&mono);
}
// One real producer, one real consumer. Stop before each simulated seek/close
// and leave some stale frames queued for the cleanup path to reclaim.
static void *produce(void *arg){
 (void)arg;
 for(sequence=0;!stop;){
  calls=0;
  uint32_t rc=DecoderMvd_decode(0);
  if(rc==DEF_ERR_TRY_AGAIN){sched_yield();continue;}
  assert(rc==DEF_SUCCESS);sequence++;
 }
 return NULL;
}
static void thread_test(void){
 ctx.width=ctx.height=16; mode=NORMAL;
 for(int round=0;round<100;round++){
  util_mvd_video_decoder_init=true;
  util_mvd_video_decoder_next_cached_pts_index=util_mvd_video_decoder_current_cached_pts_index=0;
  util_mvd_video_decoder_packet_size=0;
  stop=false;
  pthread_t thread;assert(!pthread_create(&thread,NULL,produce,NULL));
  for(int i=0;i<256;){
   uint8_t *data=NULL;double pts=-1;
   uint32_t rc=take_image(&data,&pts,16,16,0);
   if(rc==DEF_ERR_TRY_AGAIN){sched_yield();continue;}
   assert(rc==0 && data && pts==i);
   if(i%8==0)sched_yield();
   int value;memcpy(&value,data+8,sizeof(value));assert(value==i);
   release(data);i++;
  }
  stop=true;assert(!pthread_join(thread,NULL));
  if(round%2)DecoderMvd_clear_raw_image(0);
  DecoderMvd_exit(0);
  assert(!live && !frames && !count);
 }
 puts("PASS: 25600 concurrent transfers, 100 stop/join/clear or close cycles");
}
static void input_test(void){
 uint8_t *out=NULL;double t=0;
 util_mvd_video_decoder_init=util_mvd_video_decoder_first=true;
 util_mvd_video_decoder_should_skip_process_nal_unit=false;
 util_mvd_video_decoder_current_cached_pts_index=util_mvd_video_decoder_next_cached_pts_index=0;
 util_mvd_video_decoder_packet_size=256000;
 util_mvd_video_decoder_packet=linearAlloc(256000);
 ctx.extradata[7]=27;ctx.extradata[37]=6;
 mode=PRIMING;submitted=calls=0;pkt.size=300000;
 assert(DecoderMvd_decode(0)==DEF_ERR_OUT_OF_LINEAR_MEMORY && !live && !frames && !submitted);
 assert(util_mvd_video_decoder_first && !util_mvd_video_decoder_packet_size);
 pkt.size=6;sequence=123;
 assert(!DecoderMvd_decode(0) && submitted==4 && !util_mvd_video_decoder_first);
 assert(util_mvd_video_decoder_packet_size>=30 && !mvd_pending_pts);
 assert(!take_image(&out,&t,W,H,0) && t==123);release(out);out=NULL;
 mode=HEADER;pkt.data[4]=0x67;calls=0;
 assert(DecoderMvd_decode(0)==DEF_ERR_NEED_MORE_INPUT && !mvd_pending_pts && !calls);
 pkt.data[4]=0x65;mode=REJECT;
 assert(DecoderMvd_decode(0)==42 && !mvd_pending_pts && !count);
 mode=INCOMPLETE;
 assert(DecoderMvd_decode(0)==MVD_STATUS_INCOMPLETEPROCESSING && !mvd_pending_pts && !count);
 mode=OK_DELAY;sequence=201;
 assert(DecoderMvd_decode(0)==DEF_ERR_NEED_MORE_INPUT && mvd_pending_pts==1 && !calls);
 mode=NORMAL;sequence=202;
 assert(!DecoderMvd_decode(0) && mvd_pending_pts==1);
 assert(!take_image(&out,&t,W,H,0) && t==201);release(out);out=NULL;
 DecoderMvd_exit(0);assert(!frames && !live && !mvd_pending_pts);
 puts("PASS: failed resize then tiny first packet, SPS/PPS, priming, rejected/partial input, delayed output PTS");
}
static void stress(void){
 uint8_t *out=NULL; double t=0;
 assert(take_image(&out,&t,W,H,0)==DEF_ERR_TRY_AGAIN);
 memset(input,0x11,B);
 for(mode=NORMAL;mode<=CONFIG_ERROR;mode++){
  calls=closed=0;util_mvd_video_decoder_init=true;
  util_mvd_video_decoder_should_skip_process_nal_unit=false;
  util_mvd_video_decoder_packet_size=0;
  uint32_t rc=DecoderMvd_decode(0);
  if(mode==ERROR || mode==TIMEOUT || mode>=SHORT_WRITE){
   assert(rc==DEF_ERR_MVD_OUTPUT_FAILED && !count && mvd_unfinished_output);
   assert(DecoderMvd_decode(0)==rc);
   DecoderMvd_clear_raw_image(0);
   assert(mvd_unfinished_output && live==2);
  } else {
   assert(rc==0 && count==1 && calls==(mode==EARLY?0:2));
   assert(take_image(&out,&t,W,H,0)==0 && out[B-1]==0);
   release(out);out=NULL;
  }
  DecoderMvd_exit(0);assert(closed==1 && !frames && !live && !mvd_unfinished_output);
 }
 puts("PASS: BUSY, partial write, incomplete output, timeout, error, process output, config failure, shutdown");
 util_mvd_video_decoder_init=true;
 enqueue(input,99,B);
 assert(take_image(&out,&t,W-1,H,0)==DEF_ERR_MVD_OUTPUT_FAILED && count==1);
 out=input;
 assert(take_image(&out,&t,W,H,0)==DEF_ERR_INVALID_ARG && count==1);
 out=NULL;deny=1;
 assert(DecoderMvd_get_image(&out,&t,W,H,0)==DEF_ERR_OUT_OF_MEMORY && count==1);
 assert(take_image(&out,&t,W,H,0)==0 && t==99 && count==0);deny=0;release(out);out=NULL;
 for(int k=0;k<1000;k++){
  memset(input,k,1024);
  for(int i=0;i<64;i++)enqueue(input,i,1024);
  for(int i=0;i<k%64;i++){DecoderMvd_skip_image(&t,0);assert(t==i);}
  assert(take_image(&out,&t,16,16,0)==0 && t==k%64);
  for(int i=0;i<=k%64;i++)enqueue(input,500+i,1024);
  assert(count==64);DecoderMvd_clear_raw_image(0);
  assert(live==1 && count==0 && frames==0 && !memcmp(out,input,1024));
  release(out);out=NULL;
 }
 assert(!live);
 puts("PASS: 1000 full-ring/skip/take/refill/clear cycles, empty and allocation failure");
}
int main(int argc,char **argv){
 assert(argc==2);int expected=atoi(argv[1]);if(!expected){stress();input_test();thread_test();return 0;}
 size_t n;int i=0;
 while((n=fread(input,1,B,stdin))!=0){
  assert(n==B);
  uint8_t *x=NULL,*y=NULL;double tx=-1,ty=-1;
  int64_t pts=17+(int64_t)i*41;
  enqueue(input,pts,B);int before=allocs;
  assert(DecoderMvd_get_image(&x,&tx,W,H,0)==0 && allocs==before+1);
  enqueue(input,pts,B);before=allocs;
  uint8_t *base=slots[head]->data[0];
  assert(take_image(&y,&ty,W,H,0)==0 && allocs==before && y==base);
  assert(tx==pts && ty==tx && !memcmp(x,y,B));
  for(int mode=0;mode<2;mode++){
   convert(x,a,mode);convert(y,b,mode);assert(!memcmp(a,b,T));
  }
  release(x);release(y);assert(!live && !frames && !count);i++;
 }
 assert(!ferror(stdin) && i==expected);
 printf("PASS: %d frames, byte-identical raw, 2D, SBS left/right, synthetic PTS, no outstanding tracked allocations\n",i);
}
'''

with tempfile.TemporaryDirectory(prefix="topos-mvd-") as td:
    f=Path(td)/"ab.c"
    exe=Path(td)/"ab.exe"
    f.write_text(c,encoding="utf8")
    subprocess.run(["gcc","-pthread","-O3","-std=c11","-Wall","-Wextra","-Werror",str(f),"-o",str(exe)],check=True)
    subprocess.run([str(exe),"0"],check=True,timeout=45)
    if "--quick" not in sys.argv:
        for movie,frames in [("AvatarFireAsh_trailter_h264.mkv",3614),("wmmfr3d_h264.mkv",3018)]:
            print(movie,flush=True)
            with subprocess.Popen(["ffmpeg","-nostdin","-v","error","-i",movie,"-map","0:v:0",
                                   "-fps_mode","passthrough","-pix_fmt","abgr","-f","rawvideo","pipe:1"],
                                  stdout=subprocess.PIPE) as stream:
                try:
                    subprocess.run([str(exe),str(frames)],stdin=stream.stdout,check=True)
                finally:
                    stream.stdout.close()
                assert stream.wait()==0
