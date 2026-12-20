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
#include "vid_seek_internal.h"
#include "vid_lifetime.h"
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
 DEF_SUCCESS=0 };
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
#define VidConveyor_command(op,id) (full ? false : (++posts,true))
"""
def implementation(name):
    return re.sub(r"^#include .*", "", (ROOT / ("source/player/vid_" + name + ".c")).read_text(encoding="utf8"), flags=re.M)


types = (ROOT / "include/vid_playback.h").read_text(encoding="utf8")
code = setup + types[types.index("typedef struct"):]+implementation("lifetime")+implementation("playback")+implementation("seek_engine")
code += r"""
int main(void) {
 VidSeekEngine_init();
 uint32_t old = Vid_session_id(), msg=Vid_tag(old,13), opcode=0;
 Vid_begin_session();
 assert(!Vid_receive(msg,Vid_session_id(),&opcode));
 assert(Vid_receive(13,Vid_session_id(),&opcode) && opcode==13);
 VidSeekEngine_mark_playback_started(old);
 assert(!VidSeekEngine_started());
 VidSeekEngine_mark_playback_started(Vid_session_id());
 msg=Vid_tag(Vid_seek_id(),42);
 assert(Vid_receive(msg,Vid_seek_id(),&opcode) && opcode==42);
 Vid_begin_seek();
 assert(!Vid_receive(msg,Vid_seek_id(),&opcode) && VidSeekEngine_started());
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
 assert(Player_apply_pause(true)); Player_finish_wait();assert(Player_phase()==PLAYER_STATE_PAUSE);
 assert(Player_apply_pause(false) && signals==1 && resumes==1);
 assert(Player_apply_pause(true) && pauses==1);
 Playback_home(true); Playback_home(false);
 assert(Player_phase()==PLAYER_STATE_PAUSE && Playback_paused());
 Player_transition(PLAYER_STATE_BUFFERING);assert(Player_apply_pause(false));
 Player_apply_pause(true);Player_finish_wait();
 assert(Player_phase()==PLAYER_STATE_PAUSE && resumes==1);
 Player_transition(PLAYER_STATE_SEEKING);
 Player_transition(PLAYER_STATE_BUFFERING);
 assert(Playback_read().buffering_after_seek);
 VidSeekEngine_on_kbd_lr_preview_fwd();
 assert(VidSeekEngine_get_view().display_pos_ms==10999);
 VidSeekEngine_cancel_kbd_preview();
 Player_finish_wait();assert(!Playback_read().buffering_after_seek);
 Player_transition(PLAYER_STATE_BUFFERING);
 assert(!Playback_read().buffering_after_seek);
 Player_finish_wait();
 VidSeekEngine_on_bar_drag(1600);
 Playback_end();VidSeekEngine_on_bar_commit();
 assert(VidSeekEngine_take(&target) && target==1600 && Playback_paused());
 VidSeekEngine_on_bar_drag(66000);VidSeekEngine_on_bar_commit();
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
