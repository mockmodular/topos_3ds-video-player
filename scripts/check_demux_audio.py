"""MSYS2 integration test using the same fixtures and DLLs as check_subtitles.py."""
import os
import subprocess
import sys
import tempfile
from pathlib import Path
from check_y2r_frame_ref import ROOT, function

fixtures, ff = map(Path, sys.argv[1:3])
p="source/system/util/decoder_demux.c"
src=(ROOT/p).read_text(encoding="utf8")
base=r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include "libavformat/avformat.h"
#include "system/util/err_types.h"
#include "system/util/decoder_types.h"
typedef int LightLock;
#define LightLock_Lock(p) assert(!(*(p))++)
#define LightLock_Unlock(p) assert(!(--(*(p))))
#define LightLock_Init(p) (*(p)=0)
#define osGetTime() 0
#define DEF_LOG_RESULT(...) ((void)0)
#define DEF_LOG_STRING(...) ((void)0)
#define VidSub_filter(fmt) true
#define VidSub_reading() true
static int subs;
#define VidSub_packet(...) subs++
typedef struct {int session;uint64_t deadline_ms;} DecoderDemuxIntrCtx;
static int DecoderDemux_io_interrupt(void* p){(void)p;return 0;}
'''
base+=src[src.index('/* Wall-clock'):src.index('bool DecoderDemux_is_opened')]
for n in ["DecoderDemux_is_opened","DecoderDemux_open","DecoderDemux_audio_stream_num","DecoderDemux_select_audio","DecoderDemux_read_packet"]:
 base+=function(p,n)
base+=r'''
int main(int argc,char**argv){
 assert(argc==2);
 int reference[2][4]={{0}};
 for(int t=-1;t<3;t++){
  uint8_t a,v;
  assert(!DecoderDemux_open(argv[1],&a,&v,0) && v==1 && a==2);
  AVFormatContext* fmt=dd_format_context[0];
  if(t>=0)DecoderDemux_select_audio(0,t==2?UINT8_MAX:t);
  for(int j=0;j<2;j++){
   int counts[3]={0};subs=0;
   if(j)assert(av_seek_frame(fmt,0,30.0/av_q2d(fmt->streams[0]->time_base),AVSEEK_FLAG_BACKWARD)>=0);
   for(;;){
    int k=dd_cache_packet_ready_index[0];
    unsigned rc=DecoderDemux_read_packet(0);
    if(rc==DEF_ERR_END_OF_FILE)break;
    assert(!rc && dd_available_cache_packet[0]==1);
    AVPacket **pkt=&dd_cache_packet[0][k];
    assert((*pkt)->stream_index>=0 && (*pkt)->stream_index<3);
    counts[(*pkt)->stream_index]++;av_packet_free(pkt);
    dd_available_cache_packet[0]--;
   }
   printf("track=%d seek=%d video=%d audio1=%d audio2=%d subtitles=%d\n",t,j,counts[0],counts[1],counts[2],subs);
   assert(counts[0]>0 && subs>0);
   if(t==-1){
    for(int k=0;k<3;k++){
     assert(counts[k]>0);
     reference[j][k]=counts[k];
    }
    reference[j][3]=subs;
   }else{
    assert(counts[0]==reference[j][0] && subs==reference[j][3]);
    assert(counts[1]==(t==0?reference[j][1]:0));
    assert(counts[2]==(t==1?reference[j][2]:0));
   }
   assert((counts[2]>0)==(t==1 || t==-1));
  }
  avformat_close_input(&dd_format_context[0]);dd_opened_file[0]=false;
 }
}
'''
with tempfile.TemporaryDirectory() as tmp:
    f = Path(tmp) / "live.c"
    f.write_text(base, encoding="utf8")
    exe = f.with_suffix(".exe")
    subprocess.run(["gcc", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-I"+str(ROOT/"include"), "-I"+str(ROOT/"library/include"), f,
                    ff/"avformat-61.dll", ff/"avcodec-61.dll", ff/"avutil-59.dll",
                    "-o", exe], check=True)
    env = dict(os.environ, PATH=str(ff)+os.pathsep+os.environ["PATH"])
    for name in ["Avatar-H264.mkv", "Avatar-MPEG2.mkv"]:
        print(name, flush=True)
        subprocess.run([exe, fixtures/name], env=env, check=True, timeout=45)
