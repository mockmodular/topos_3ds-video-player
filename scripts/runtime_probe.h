// Diagnostic copy only. Input is simulated at Menu_hid_callback.
#include "vid_skin.h"
#include "vid_conveyor.h"
static int touch_x;
#include "vid_player.h"
#include "vid_seek_engine.h"
#include "vid_lifetime.h"
#include "vid_playback.h"
#include "vid_panel.h"
#include <stdio.h>

static void probe(void)
{
    static uint64_t start, last;
    static bool created;
    static unsigned step;
    static VidSettings original;
    uint64_t now = osGetTime();
    if (!start)
    {
        start = now;
        original = Vid_settings_read();
    }
    unsigned t = now - start;
    const PlayerView *v = Player_view();
    if (now - last >= 140)
    {
        last = now;
        FILE *fp = fopen("sdmc:/probe.tsv", !created ? "w" : "a");
        if (fp)
        {
            created = true;
            fprintf(fp, "%u\t%u\t%lu\t%lu\t%d\t%d\t%d\t%.0f\t%.0f\t%d\t%d\t%d\t%d\t%lu\t%s\t%s\t%s\n", t,
                    step, (unsigned long)Vid_session_id(), (unsigned long)Vid_seek_id(), v->state,
                    v->user_playback_paused, Playback_read().home, v->media_current_pos,
                    v->media_duration, VidSeekEngine_get_view().is_drag_active, v->is_sbs_3d,
                    Vid_panel_current(), v->playback_not_started, (unsigned long)linearSpaceFree(),
                    v->name, v->video_codec, v->audio_codec);
            fclose(fp);
        }
    }
    VidSettings s = Vid_settings_read();
    switch (step)
    {
        case 0:
            if (t < 500)
                return;
            s.skin = VID_SKIN_BLACK;
            s.auto_dim_5s = false;
            s.disable_audio = s.disable_video = false;
            s.seek_exact = true;
            s.audio_track = 0;
            Vid_settings_apply(s);
            Player_open("probe-av.mkv", "/");
            break;
        case 1:
            if (t < 3800)
                return;
            VidSeekEngine_preview_to(1600);
            break;
        case 2:
            if (t < 6750)
                return;
            VidSeekEngine_preview_commit();
            break;
        case 3:
            if (t < 8850)
                return;
            Player_toggle();
            break;
        case 4:
            if (t < 9950)
                return;
            Player_home_pause();
            break;
        case 5:
            if (t < 10800)
                return;
            Player_home_resume();
            break;
        case 6:
            if (t < 11700)
                return;
            Player_open("probe-a.m4a", "/");
            break;
        case 7:
            if (t < 13300)
                return;
            Player_toggle();
            break;
        case 8:
            if (t < 13900)
                return;
            VidSeekEngine_preview_to(3150);
            VidSeekEngine_preview_commit();
            break;
        case 9:
            if (t < 15200)
                return;
            Player_home_pause();
            break;
        case 10:
            if (t < 15700)
                return;
            Player_home_resume();
            break;
        case 11:
            if (t < 16500)
                return;
            Player_toggle();
            break;
        case 12:
            if (t < 19200)
                return;
            Player_open("probe-v.mkv", "/");
            break;
        case 13:
            if (t < 20500)
                return;
            VidSeekEngine_preview_to(3350);
            VidSeekEngine_preview_commit();
            break;
        case 14:
            if (t < 23800)
                return;
            s.audio_track = 1;
            Vid_settings_apply(s);
            Player_open("probe-sbs.mkv", "/");
            break;
        case 15:
            if (t < 25600)
                return;
            s.audio_track = 0;
            Vid_settings_apply(s);
            VidSeekEngine_preview_to(2000);
            VidSeekEngine_preview_commit();
            break;
        case 16:
            if (t < 28900)
                return;
            Player_open("probe-h264.mp4", "/");
            break;
        case 17:
            if (t < 30900)
                return;
            VidSeekEngine_preview_to(2700);
            VidSeekEngine_preview_commit();
            break;
        case 18:
            if (t < 31050)
                return;
            VidSeekEngine_preview_to(4200);
            VidSeekEngine_preview_commit();
            break;
        case 19:
            if (t < 31150)
                return;
            VidSeekEngine_preview_to(850);
            VidSeekEngine_preview_commit();
            break;
        case 20:
            if (t < 34100)
                return;
            Player_open("probe-bad.mkv", "/");
            break;
        case 21:
            if (t < 35400)
                return;
            Player_open("probe-cut.mkv", "/");
            break;
        case 22:
            if (t < 39900)
                return;
            Player_open("probe-tiny.mkv", "/");
            break;
        case 23:
            if (t < 42400)
                return;
            Player_open("probe-tail.mkv", "/");
            break;
        case 24:
            if (t < 43600)
                return;
            VidSeekEngine_preview_to(3900);
            VidSeekEngine_preview_commit();
            break;
        case 25:
            if (t < 46900)
                return;
            Player_open("probe-av.mkv", "/");
            Player_stop();
            break;
        case 26:
            if (t < 48100)
                return;
            Player_open("probe-v.mkv", "/");
            Player_open("probe-bad.mkv", "/");
            Player_open("probe-h264.mp4", "/");
            break;
        case 27:
            if (t < 50200)
                return;
            VidSeekEngine_preview_to(3500);
            VidSeekEngine_preview_commit();
            break;
        case 28:
            if (t < 50250)
                return;
            Player_stop();
            break;
        case 29:
            if (t < 51500)
                return;
            Player_open("probe-av.mkv", "/");
            break;
        case 30:
            if (t < 53000)
                return;
            Player_home_pause();
            break;
        case 31:
            if (t < 54000)
                return;
            Player_home_resume();
            break;
        case 32:
            if (t < 55400)
                return;
            Player_toggle();
            break;
        case 33:
            if (t < 56000)
                return;
            Player_home_pause();
            break;
        case 34:
            if (t < 56500)
                return;
            Player_home_resume();
            break;
        case 35:
            if (t < 57300)
                return;
            Player_toggle();
            break;
        case 36:
            if (t < 61300)
                return;
            Player_toggle();
            break;
        case 37:
            if (t < 63500)
                return;
            s.disable_audio = true;
            Vid_settings_apply(s);
            Player_open("probe-av.mkv", "/");
            break;
        case 38:
            if (t < 65100)
                return;
            VidSeekEngine_preview_to(2100);
            VidSeekEngine_preview_commit();
            break;
        case 39:
            if (t < 67700)
                return;
            s.disable_audio = false;
            s.disable_video = true;
            Vid_settings_apply(s);
            Player_open("probe-av.mkv", "/");
            break;
        case 40:
            if (t < 69300)
                return;
            VidSeekEngine_preview_to(1500);
            VidSeekEngine_preview_commit();
            break;
        case 41:
            if (t < 71300)
                return;
            s.disable_audio = true;
            Vid_settings_apply(s);
            Player_open("probe-av.mkv", "/");
            break;
        case 42:
            if (t < 72800)
                return;
            s.disable_audio = s.disable_video = false;
            Vid_settings_apply(s);
            Player_open("probe-v.mkv", "/");
            break;
        case 43:
            if (t < 74000)
                return;
            Player_stop();
            break;
        case 44:
            if (t < 75400)
                return;
            Player_open("probe-h264.mp4", "/");
            break;
        case 45:
            if (t < 77000)
                return;
            VidSeekEngine_preview_to(3200);
            VidSeekEngine_preview_commit();
            break;
        case 46:
            if (t < 77100)
                return;
            Player_stop();
            break;
        case 47:
            if (t < 78300)
                return;
            Player_open("probe-av.mkv", "/");
            break;
        case 48:
            if (t < 79800)
                return;
            __atomic_store_n(&touch_x, 220, __ATOMIC_RELEASE);
            break;
        case 49:
            if (t < 80100)
                return;
            __atomic_store_n(&touch_x, 110, __ATOMIC_RELEASE);
            break;
        case 50:
            if (t < 80500)
                return;
            __atomic_store_n(&touch_x, 0, __ATOMIC_RELEASE);
            break;
        case 51:
            if (t < 82000)
                return;
            Player_toggle();
            break;
        case 52:
            if (t < 82900)
                return;
            Player_open("probe-v.mkv", "/");
            break;
        case 53:
            if (t < 84200)
                return;
            VidSeekEngine_preview_to(2300);
            VidSeekEngine_preview_commit();
            break;
        case 54:
            if (t < 84240)
                return;
#if VID_PIPELINE_DIAG
            {
                VidConveyorDiag d;
                VidConveyor_diag_get(&d);
                FILE *stats = fopen("sdmc:/probe-diag.tsv", "w");
                if (stats)
                {
                    fprintf(stats, "%lu\t%lu\t%lu\t%lu\t%lu\n", (unsigned long)d.max_audio_queue_depth,
                            (unsigned long)d.audio_queue_retries, (unsigned long)d.audio_chunks_sent,
                            (unsigned long)d.seek_waves_started, (unsigned long)d.seek_waves_completed);
                    fclose(stats);
                }
            }
#endif
            Vid_settings_apply(original);
            Menu_set_must_exit_flag(true);
            break;
        default:
            return;
    }
    step++;
}

static void probe_touch(Hid_info *sample)
{
    static bool held;
    int px = __atomic_load_n(&touch_x, __ATOMIC_ACQUIRE);
    if (px || held)
    {
        sample->touch.was_active = held;
        sample->touch.is_active = px != 0;
        sample->touch_x = px ? px : 110;
        sample->touch_y = 161;
        held = px != 0;
    }
}
