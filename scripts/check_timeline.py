"""Run with MSYS2 python -B scripts/check_timeline.py and a host C compiler."""
import argparse
import subprocess
import tempfile
from pathlib import Path

from check_y2r_frame_ref import ROOT, function

SETUP = r"""
#include <assert.h>
#define Player_phase() (vid_player.state)
#include <stdio.h>
#include "system/util/decoder_clock.h"
#define DEF_SUCCESS 0
#define DEF_ERR_OTHER 1
#define DEF_VID_DECORDER_SESSION_ID 0
#define PLAYER_SUB_STATE_HW_DECODING 1
#define VID_CONVERT_STARVED_WAIT_NS 100
#define VID_DRAIN_DONE 2
#define VID_SEEK_POS_TOLERANCE_MS 1
#define VID_SEEK_MAX_RETRIES 3
#define VID_SEEK_MAX_UNKNOWN_FRAMES 24
#define CONVERT_THREAD_SEEK_TARGET_MISSED_NOTIFICATION 1
#define QUEUE_OPTION_NONE 0
#define PLAYER_STATE_SEEKING 6
#define VID_SEEK_MAX_LATE_AUDIO_CHUNKS 1000
static struct {
    double video_frametime[1], seek_demux_target_ms, seek_demux_pos_ms;
    unsigned seek_video_progress, sub_state, seek_retry_count, state;
    unsigned char video_drain_state;
} vid_player;
typedef struct { double target_ms, demux_ms; unsigned retries; } VidSeekPlan;
#define Vid_media_info() (&vid_player)
#define Vid_drain_state() vid_player.video_drain_state
#define Vid_note_seek_progress() (++vid_player.seek_video_progress)
#define Vid_seek_plan() session.plan
typedef struct { VidSeekPlan plan; bool seek_audio_cut_pending; uint16_t seek_late_audio_chunks; } PlaybackSession;
static PlaybackSession session;
static double head;
static unsigned queued_frames, drops, waits, missed, released;
static void VidConveyor_raw_released(void){released++;}
#define Util_decoder_video_peek_image_pos(p,i,s) ((void)(i),isfinite(head)?(*(p)=head,0):1)
#define Util_decoder_mvd_peek_image_pos(p,s) Util_decoder_video_peek_image_pos(p,0,s)
#define Util_decoder_mvd_get_available_raw_image_num(s) queued_frames
#define Util_decoder_video_get_available_raw_image_num(i,s) ((void)(i),queued_frames)
#define Util_decoder_mvd_skip_image(p,s) ((void)(p),drops++)
#define Util_decoder_video_skip_image(p,i,s) ((void)(i),(void)(p),drops++)
#define Vid_wait_converter(t) waits++
#define Vid_queue_add_control(q,e,o) missed++
#define VidConveyor_notify_control(g,e) ((void)(g), (void)(e), missed++)
"""
CASES = r"""
int main(void) {
    AVFormatContext fmt = {0};
    AVInputFormat in = {.name="mpegts"};
    AVStream v = {.time_base={1,90000}}, a = {.time_base={1,48000}};
    AVStream* streams[]={&v,&a};
    AVFrame f = {0};
    int64_t target;
    fmt.streams=streams; fmt.iformat=&in;
    fmt.start_time=1440000; fmt.duration=15000000;
    assert(DecoderClock_duration(&fmt)==15);
    assert(DecoderClock_seek_us(&fmt,4000,&target) && target==5440000);
    assert(fabs(DecoderClock_ms(&fmt,&v,489600)-4000)<0.001);
    assert(fabs(DecoderClock_ms(&fmt,&a,78720)-200)<0.001);
    assert(!DecoderClock_seek_us(&fmt,UINT64_MAX,&target));
    fmt.start_time=-250000;
    assert(DecoderClock_seek_us(&fmt,0,&target) && target==-250000);
    assert(DecoderClock_ms(&fmt,&v,-22500)==0);
    fmt.start_time=fmt.duration=AV_NOPTS_VALUE;
    assert(DecoderClock_duration(&fmt)==0);
    assert(DecoderClock_seek_us(&fmt,4000,&target) && target==4000000);
    f.pts=f.pkt_dts=f.best_effort_timestamp=AV_NOPTS_VALUE;
    assert(!isfinite(DecoderClock_frame_ms(&fmt,0,&f)));
    f.pkt_dts=18000; f.best_effort_timestamp=9000;
    assert(DecoderClock_frame_ms(&fmt,0,&f)==100);
    f.pts=45000; assert(DecoderClock_frame_ms(&fmt,0,&f)==500);
    v.time_base.den=0; assert(!isfinite(DecoderClock_frame_ms(&fmt,0,&f)));
    for(unsigned hw=0;hw<2;hw++) {
        Vid_convert_seek sk={0};
        vid_player.sub_state=hw;
        vid_player.state=PLAYER_STATE_SEEKING;
        session.plan.target_ms=12000;
        vid_player.video_frametime[0]=40;
        vid_player.video_drain_state=0;
        drops=waits=released=0;
        head=9920;
        assert(!vid_convert_seek_filter(&sk,0,1) && waits==1 && drops==0);
        // Another decoded frame arrived between counting frames and observing drain.
        queued_frames=2; vid_player.video_drain_state=VID_DRAIN_DONE;
        assert(!vid_convert_seek_filter(&sk,0,1) && drops==1);
        head=9960; queued_frames=1;
        assert(vid_convert_seek_filter(&sk,0,1) && sk.reached_unreported);
        assert(drops==1 && released==1 && session.plan.target_ms==12000);
        session.seek_audio_cut_pending=true;
        double cut;
        assert(!vid_decode_seek_filter_audio(&session,11940,1152,48000,&cut));
        assert(vid_decode_seek_filter_audio(&session,11990,1152,48000,&cut) && cut==12000);
        // A frame that already covers the target need not wait for another.
        sk=(Vid_convert_seek){0}; head=11990; vid_player.video_drain_state=0;
        assert(vid_convert_seek_filter(&sk,0,1) && waits==1 && !missed);
    }
    puts("PASS: common origin, relative seek, missing clocks, final frame and audio tail");
}
"""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cc", default="gcc")
    args = parser.parse_args()
    worker = "source/media/vid_convert.c"
    content = (ROOT / worker).read_text(encoding="utf8")
    end = content.index("} Vid_convert_seek;") + len("} Vid_convert_seek;")
    code = SETUP + content[content.rindex("typedef struct", 0, end):end] + "\n"
    for name in ("Vid_backend_peek", "Vid_backend_available", "Vid_backend_skip"):
        code += function("source/media/vid_backend_config.c", name)
    code += function(worker, "vid_convert_seek_filter")
    code += function("source/player/vid_pump.c", "vid_decode_seek_filter_audio") + CASES
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp, "timeline.c")
        exe = Path(tmp, "timeline.exe")
        source.write_text(code, encoding="utf8")
        subprocess.run([args.cc, "-std=c99", "-Wall", "-Wextra", "-Werror", "-O2",
                        "-I" + str(ROOT / "library/include"), "-I" + str(ROOT / "include"),
                        str(source), "-lm", "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
