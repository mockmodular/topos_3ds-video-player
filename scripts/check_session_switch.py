"""Run real mailbox and watch code across stops and switches missed by the UI."""
from pathlib import Path
import subprocess
import tempfile
from check_y2r_frame_ref import ROOT, function

code = r"""
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "vid_player.h"
#include "vid_lifetime.h"
#define MAX_FILE_NAME_LENGTH 256
#define MAX_PATH_LENGTH 8192
typedef struct { char name[256], directory[8192]; } Vid_file;
static Vid_file *pending;
static PlayerEvent notification;
static PlayerView published;
static unsigned revision;
static bool stop_requested, full;
static int lock, captures;
#define LightLock_Lock(p) assert(!lock++)
#define LightLock_Unlock(p) assert(!--lock)
static bool VidConveyor_command(unsigned op, uint32_t id) { (void)op; (void)id; return !full; }
#define DECODE_THREAD_PLAY_REQUEST 2
#define DEF_SUCCESS 0
#define DECODE_THREAD_ABORT_REQUEST 1

#define capture_metadata(v) (++captures)
#define Player_view() (&published)
#define Vid_skin_on() true
#define Util_min_d(a,b) fmin(a,b)
#define VidSeekEngine_preview_to(t) false
#define VidSeekEngine_preview_commit() false
#define osGetTime() 0
#define p_load_one_slot() ((void)0)
static double s_resume_ms, s_resume_until;
static bool s_open, s_dirty;
static unsigned saved[256], opens;
static unsigned char key;
static struct { unsigned at_ms, done; double duration_ms; } s_film;
static void Vid_watch_flush(void) { if(s_dirty) saved[key]=s_film.at_ms; s_dirty=false; }
static void p_close(void) { if(s_open) Vid_watch_flush(); s_open=false; }
#define p_key(d,n) ((unsigned char)(n)[0])
static void p_open(unsigned char id, double duration, double pos) {
    (void)pos; assert(!s_open); s_open=true; ++opens;
    key=id; s_film.at_ms=0; s_film.duration_ms=duration;
}
"""
for name in ("Player_open", "Player_take_request", "Player_stop", "Player_set_file",
             "Player_notify", "Player_poll_event"):
    code += function("source/player/vid_control.c", name)
code += function("source/storage/vid_watch.c", "Vid_watch_tick")
code += r"""
static void play(const char *name, unsigned pos) {
    assert(Player_open(name,"sdmc:/movies"));
    Vid_file *file=Player_take_request();
    assert(file && !strcmp(file->directory,"/movies/"));
    Player_set_file(file); free(file);
    Player_notify(PLAYER_OPENED);
    assert(Player_poll_event()==PLAYER_OPENED && !Player_poll_event());
    published.state=PLAYER_STATE_PLAYING;
    published.media_current_pos=pos; published.media_duration=60000;
    Vid_watch_tick();
}
int main(void) {
    assert(!Player_near_end(2550,5000) && Player_near_end(4980,5000));
    assert(!Player_near_end(0,0));
    assert(!Player_open(NULL,"/") && !Player_open("","/"));
    full=true; assert(!Player_open("A","/") && !pending); full=false;
    assert(Player_open("A","/")); assert(Player_open("B","/"));
    Vid_file *file=Player_take_request(); assert(!strcmp(file->name,"B")); free(file);
    Player_stop(); Player_notify(PLAYER_OPENED); assert(!Player_poll_event());
    Player_notify(PLAYER_ERROR); assert(!Player_poll_event());
    assert(Player_open("C","/")); Player_stop(); assert(!Player_take_request());
    play("A",12000);
    uint32_t old=published.session_id;
    play("B",35000);
    assert(saved['A']==12000 && opens==2 && published.session_id!=old);
    Vid_watch_tick(); assert(opens==2);
    play("B",1200); assert(opens==3 && saved['B']==35000);
    published.state=PLAYER_STATE_IDLE; Vid_watch_tick();
    assert(!s_open && saved['B']==1200 && !lock);
}
"""
with tempfile.TemporaryDirectory() as d:
    src = Path(d) / "switch.c"
    src.write_text(code, encoding="utf8")
    exe = src.with_suffix(".exe")
    subprocess.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-O2",
                    "-I" + str(ROOT / "include"), src, ROOT / "source/player/vid_lifetime.c",
                    "-lm", "-o", exe], check=True)
    subprocess.run([exe], check=True)
print("PASS stop during open, pending replacement, queue rejection, watch records across missed IDLE and same-file reopen")
