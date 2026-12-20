"""Run the production display policy without a GPU or 3DS SDK."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TEST = r"""
#include <assert.h>
#include "vid_display.h"

int main(void)
{
    assert(!Vid_display_is_sbs(0, 800, 240));
    assert(!Vid_display_is_sbs(2, 800, 240));
    assert(!Vid_display_is_sbs(1, 800, 0));
    assert(!Vid_display_is_sbs(1, 400, 240));
    assert(Vid_display_is_sbs(1, 640, 240));
    assert(Vid_display_is_sbs(1, 800, 200));

    VidSettings s = {.texture_filter_mode = VID_TEX_FILTER_AUTO, .video_scale_mode = VID_SCALE_FIT};
    for(int swap = 0; swap <= 1; ++swap)
    for(int mono = 0; mono <= 1; ++mono)
    for(int depth = VID_SUB_DEPTH_MIN; depth <= VID_SUB_DEPTH_MAX; ++depth)
    {
        s.sbs_swap_eyes = swap;
        s.mono_right_eye = mono;
        s.subtitle_depth = depth;
        VideoViews v = Vid_display_views(false, true, &s);
        assert(v.left == EYE_LEFT && v.right == EYE_LEFT && !v.depth);
        v = Vid_display_views(true, false, &s);
        assert(v.left == (swap != mono ? EYE_RIGHT : EYE_LEFT));
        assert(v.left == v.right && !v.depth);
        v = Vid_display_views(true, true, &s);
        assert(v.left == (swap ? EYE_RIGHT : EYE_LEFT));
        assert(v.right == (swap ? EYE_LEFT : EYE_RIGHT) && v.depth == depth);
    }

    VidLayout l = Vid_display_layout(400, 240, false, &s);
    assert(!l.x && !l.y && l.zoom == 1 && !l.linear);
    l = Vid_display_layout(800, 200, true, &s);
    assert(!l.x && l.y == 20 && l.zoom == 1 && !l.linear);
    l = Vid_display_layout(640, 480, false, &s);
    assert(l.x == 40 && !l.y && l.zoom == 0.5 && l.linear);
    s.video_scale_mode = VID_SCALE_PIXEL_PERFECT;
    l = Vid_display_layout(320, 180, false, &s);
    assert(l.x == 40 && l.y == 30 && l.zoom == 1 && !l.linear);
    l = Vid_display_layout(319, 180, false, &s);
    assert(l.zoom > 1 && l.linear);
    l = Vid_display_layout(320, 180, true, &s);
    assert(l.zoom > 1 && l.linear);
    s.texture_filter_mode = VID_TEX_FILTER_BILINEAR;
    assert(Vid_display_layout(800, 240, true, &s).linear);
    s.texture_filter_mode = VID_TEX_FILTER_NEAREST;
    assert(!Vid_display_layout(640, 480, false, &s).linear);
    assert(Vid_display_layout(0, 0, false, &s).zoom == 1);
}
"""

with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "display_test.c"
    src.write_text(TEST, encoding="utf8")
    exe = src.with_suffix(".exe")
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-I" + str(ROOT / "include"), src, ROOT / "source/renderer/vid_display.c",
                    "-o", exe], check=True)
    subprocess.run([exe], check=True)
print("PASS stereo detection, eye order, depth, fit, pixel alignment and filtering")
