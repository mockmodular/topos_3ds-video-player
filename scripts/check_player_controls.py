"""Compile production seek/control decisions with a simulated clock and bounded queue."""
from pathlib import Path
import re
import subprocess
import tempfile
from check_y2r_frame_ref import ROOT, function

setup = r"""
#include <assert.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <math.h>
#include "vid_seek_engine.h"
typedef int LightLock;
#define LightLock_Init(p) (*(p)=0)
#define LightLock_Lock(p) assert(!(*(p))++)
#define LightLock_Unlock(p) assert(!(--(*(p))))
#define Draw_set_refresh_needed(b) ((void)0)
#define Vid_wake_converter() (++signals)
#define Util_speaker_pause(s) (++pauses)
#define Util_speaker_resume(s) (++resumes)
enum { PLAYER_STATE_IDLE, PLAYER_STATE_PREPARE_PLAYING, PLAYER_STATE_PLAYING,
 PLAYER_STATE_PAUSE, PLAYER_STATE_BUFFERING, PLAYER_STATE_PREPARE_SEEKING, PLAYER_STATE_SEEKING,
 PLAYER_SUB_STATE_RESUME_LATER=8, PLAYER_SUB_STATE_POST_SEEK_BUFFERING=32, DEF_SUCCESS=0 };
typedef int Vid_player_main_state;
typedef struct { double seek_duration; } Prefs;
#define Vid_settings_read() ((Prefs){10})
static struct { int state, sub_state; double media_duration,media_current_pos;
 bool playback_not_started,user_playback_paused; } vid_player;
typedef struct { double position, duration; } VidTimeline;
#define Vid_timeline() ((VidTimeline){vid_player.media_current_pos, vid_player.media_duration})
static int signals, pauses, resumes, posts, full;
static uint64_t now=1000;
#define osGetTime() now
#define Util_queue_add(q,e,p,w,f) (full ? 1 : (++posts,0))
#define VidSeekBar_touch_x_to_pos(x,d) ((d)*(x)/100.0)
"""
code = setup + re.sub(r"^#include .*", "", (ROOT/"source/vid_seek_engine.c").read_text(encoding="utf8"), flags=re.M)
for name in ["Player_transition", "Player_apply_pause", "Player_finish_wait"]:
    code += function("source/vid_control.c", name)
code += r"""
int main(void) {
 VidSeekEngine_init();
 double target;
 assert(!VidSeekEngine_preview_to(1200));
 vid_player.media_duration=60000;vid_player.media_current_pos=10000;
 Player_transition(PLAYER_STATE_PLAYING);
 assert(!VidSeekEngine_preview_to(NAN));
 VidSeekEngine_on_kbd_lr_preview_fwd();VidSeekEngine_on_kbd_lr_preview_fwd();
 assert(!posts && VidSeekEngine_get_view().display_pos_ms==30000);
 assert(VidSeekEngine_on_kbd_lr_release() && posts==1);
 assert(VidSeekEngine_preview_to(34567) && VidSeekEngine_preview_commit());
 assert(posts==1 && VidSeekEngine_take(&target) && target==34567);
 Player_transition(PLAYER_STATE_PREPARE_SEEKING);
 for(int i=0;i<1000;i++) {
    assert(VidSeekEngine_preview_to(i) && VidSeekEngine_preview_commit());
    VidSeekEngine_retry();assert(posts==1);
 }
 Player_transition(PLAYER_STATE_SEEKING);
 now+=99;VidSeekEngine_retry();assert(posts==1);
 now++;full=1;VidSeekEngine_retry();assert(posts==1);
 full=0;VidSeekEngine_retry();VidSeekEngine_retry();
 assert(posts==2 && VidSeekEngine_take(&target) && target==999);
 assert(Player_apply_pause(true)); Player_finish_wait();assert(vid_player.state==PLAYER_STATE_PAUSE);
 assert(Player_apply_pause(false) && signals==1 && resumes==1);
 assert(Player_apply_pause(true) && pauses==1);
 Player_transition(PLAYER_STATE_BUFFERING);assert(Player_apply_pause(false));
 vid_player.user_playback_paused=true;Player_finish_wait();
 assert(vid_player.state==PLAYER_STATE_PAUSE && resumes==1);
 VidSeekEngine_on_bar_drag(110);VidSeekEngine_on_bar_commit();
 assert(VidSeekEngine_take(&target) && target==60000);
 assert(VidSeekEngine_preview_to(-33) && VidSeekEngine_preview_commit());
 VidSeekEngine_reset(); assert(!VidSeekEngine_take(&target));
 puts("PASS seek coalescing, queue retries, preview, clamp, stale wakeups, pause and resume");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp)/"controls.c"
    src.write_text(code, encoding="utf8")
    exe = src.with_suffix(".exe")
    subprocess.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror", "-O2",
                    "-I"+str(ROOT/"include"), src, "-o", exe], check=True)
    subprocess.run([exe], check=True)
