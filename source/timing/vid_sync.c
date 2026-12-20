#include "vid_sync.h"

// Positive delay means video is late. Unknown PTS or an empty audio queue
// must not steer the flip schedule.
static bool video_delay(Vid_eye eye, double *delay)
{
    double pts = Vid_front_pts(eye);
    double audio;
    if(pts < 0 || !Vid_clock_sample(&audio))
        return false;
    *delay = audio + DEF_VID_DISPLAY_LATENCY_MS - pts;
    return true;
}

double Vid_get_first_flip_delay(Vid_eye eye, double frame)
{
    double delay;
    if(!video_delay(eye, &delay))
        return frame;
    return delay >= 0 ? 0 : -delay > frame ? frame : -delay;
}

double Vid_next_flip(double now, double previous, double frame, double delay)
{
    double next = previous + frame;
    if(now >= next + frame * 18)
        next = now + frame;
    if(delay < -DEF_AV_SYNC_MS)
        next += DEF_VID_MAIN_LOOP_PERIOD_MS;
    else if(delay > DEF_AV_SYNC_MS)
    {
        next -= DEF_VID_MAIN_LOOP_PERIOD_MS;
        if(next < now)
            next = now;
    }
    return next;
}

double Vid_schedule_frame(Vid_eye eye, double now, double previous, double frame)
{
    double delay = 0;
    if(frame > 0)
        video_delay(eye, &delay);
    return Vid_next_flip(now, previous, frame, delay);
}
