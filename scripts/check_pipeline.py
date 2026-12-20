"""Inject queue and thread failures into the real pipeline lifecycle."""
import subprocess
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parents[1]
source = (root / 'source/media/vid_pipeline.c').read_text(encoding='utf8')
header = (root / 'include/vid_pipeline.h').read_text(encoding='utf8')
code = r'''
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
typedef int ThreadFunc, LightEvent, Queue_data, Queue_option;
typedef int *Thread;
enum { DEF_SUCCESS, DEF_ERR_OUT_OF_MEMORY, DEF_ERR_OTHER, RESET_ONESHOT,
       DEF_THREAD_STACKSIZE, DEF_THREAD_PRIORITY_REALTIME, DEF_THREAD_PRIORITY_NORMAL,
       DEF_THREAD_PRIORITY_HIGH, DECODE_THREAD_SHUTDOWN_REQUEST, QUEUE_OPTION_SEND_TO_FRONT,
       Vid_decode_thread, Vid_decode_video_thread, Vid_convert_thread,
       Vid_read_packet_thread, Vid_audio_decode_thread };
#define DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(x) (sizeof(x)/sizeof(*(x)))
#define LightEvent_Signal(e) ((void)*(e))
#define LightEvent_Init(e,t) (*(e)=0)
#define LightEvent_WaitTimeout(e,t) ((void)(t))
#define DEF_LOG_FORMAT(...) ((void)0)
#define DEF_LOG_RESULT(...) ((void)0)
#define QUEUE_OP_TIMEOUT_US 1
static int fail, attempt, active, queues, threads[16], sends;
static int Util_queue_create(int *q,int size){
    assert(!*q && size > 0);
    if(attempt++ == fail) return DEF_ERR_OTHER;
    *q=1; queues++; return 0;
}
static void Util_queue_delete(int *q){assert(*q && !active); *q=0; queues--;}
static Thread threadCreate(int run,void *p,size_t size,int priority,int core,bool detached){
    assert(!p && size && priority && core>=0 && !detached && !threads[run]);
    if(attempt++ == fail) return NULL;
    threads[run]=1; active++; return threads+run;
}
static void threadJoin(Thread h,uint64_t timeout){assert(*h==1 && timeout==UINT64_MAX); *h=2;}
static void threadFree(Thread h){assert(*h==2); *h=0; active--;}
void Vid_pipeline_stop(void);
static int Util_queue_add(int *q,int event,void *p,int timeout,int flags){
    assert(*q && event==DECODE_THREAD_SHUTDOWN_REQUEST && !p && timeout && flags);
    if(!sends++) return DEF_ERR_OUT_OF_MEMORY;
    Vid_pipeline_stop(); return 0;
}
''' + header[header.index('typedef enum'):] + source[source.index('uint32_t Vid_queue_add_control'):] + r'''
int main(void){
    int n=VID_CHANNELS+DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(workers);
    for(fail=0; fail<n; ++fail){
        attempt=0;
        assert(!Vid_pipeline_start() && !active && !queues && !Vid_pipeline_running());
    }
    for(int i=0;i<100;i++){
        attempt=sends=0; fail=-1;
        assert(Vid_pipeline_start() && Vid_pipeline_running());
        Vid_pipeline_shutdown();
        assert(!active && !queues && !Vid_pipeline_running() && sends==2);
    }
    puts("PASS pipeline rollback at every creation point, shutdown retries and 100 restarts");
}
'''
with tempfile.TemporaryDirectory() as td:
    f = Path(td) / "pipeline.c"
    f.write_text(code, encoding="utf8")
    exe = f.with_suffix(".exe")
    subprocess.run(["gcc", "-Wall", "-Wextra", "-Werror", str(f), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True, timeout=10)
