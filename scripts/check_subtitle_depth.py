"""Exercise real subtitle layout and per-eye drawing with a mock Citro2D backend."""
import re
import subprocess
import tempfile
from pathlib import Path
from check_y2r_frame_ref import ROOT, function

draw = (ROOT / "source/renderer/vid_draw.c").read_text(encoding="utf8")
font = "source/system/font/font_service.c"
# Execute the same two physical-eye calls and depth gate as Vid_main.
left, right = re.findall(r"if\(draw_subtitle\) (Vid_panel_draw_subtitle\([^;]+;)", draw)
gate = re.search(r"const bool stereo_output = .*?const bool stereo_active = [^;]+;", draw, re.S).group()
gate += re.search(r"const bool stereo_video = .*?const VideoViews views = [^;]+;", draw, re.S).group()
assert re.findall(r"const Vid_eye src = views\.(\w+);", draw) == ["left", "right"]
assert draw.index(left) < draw.index("Draw_screen_ready(DRAW_SCREEN_TOP_RIGHT") < draw.index(right)

code = r"""
#include "system/font.h"
#include "vid_settings.h"
#include <assert.h>
#include <stdio.h>
#include <math.h>
#include <string.h>
#include <sys/types.h>
enum { LINE_BYTES=1024, MAX_LINES=5, C2D_WithColor=1 };
typedef enum { EYE_LEFT, EYE_RIGHT } Vid_eye;
typedef int C2D_Text, C2D_Font;
typedef struct { int cellHeight; } Cell;
typedef struct { Cell *tglp; } FINF_s;
typedef struct { int charWidth; } charWidthInfo_s;
static struct { bool is_sbs_3d; int num_of_video_tracks; VidSettings settings; } vid_player;
#define Player_view() (&vid_player)
static bool stereo;
#define Draw_is_3d_mode() stereo
#define VP_Z_ROW_TEXT 0.5f
static int sub_buf, s_font=1, parse_count, fail_at, draws;
static bool s_sarasa, prepared, unavailable;
static unsigned requested_px=16, sub_lines, sub_limit, sub_size;
static float sub_scale, sub_widths[MAX_LINES];
static C2D_Text sub_rows[MAX_LINES];
static char sub_last[LINE_BYTES];
static float xs[50],ys[50];
#define C2D_TextBufClear(b) ((void)(b))
#define C2D_TextBufNew(n) (n)
#define C2D_TextOptimize(t) ((void)(t))
#define C2D_FontGlyphIndexFromCodePoint(f,c) (c)
#define Sarasa_subtitle(p,t) 1
#define Sarasa_prepare(f,t,n) ((void)0)
static FINF_s *C2D_FontGetInfo(int f){(void)f;return NULL;}
static charWidthInfo_s *C2D_FontGetCharWidthInfo(int f,int c){
    static charWidthInfo_s w={15}; (void)f;(void)c;return &w;
}
static ssize_t decode_utf8(uint32_t *c,const uint8_t *p){*c=*p;return 1;}
static const char *C2D_TextFontParse(int *row,int f,int b,const char *s){
    *row=f;assert(b);return ++parse_count==fail_at?s:s+strlen(s);
}
static void C2D_DrawText(int *row,int mode,float x,float y,float z,float sx,float sy,uint32_t color){
    assert(*row && mode && z==0.5f && sx==sy && color && draws<50);
    xs[draws]=x;ys[draws++]=y;
}
"""
policy = (ROOT / "include/vid_display.h").read_text(encoding="utf8")
code += policy[policy.index("typedef struct"):policy.index("} VideoViews;")+len("} VideoViews;")]
code += function("source/renderer/vid_display.c","Vid_display_views")
for name in ("reset_subtitles","Font_prepare_subtitle","Font_draw_subtitle"):
    code += function(font,name)
code += function("source/ui/vid_panel.c","Vid_panel_draw_subtitle")
code += "static void render(bool slider_on){\n    const struct { bool sbs; unsigned tracks; } display={vid_player.is_sbs_3d, vid_player.num_of_video_tracks};\n" + gate + "\n" + r"""
    bool mono=!vid_player.is_sbs_3d && vid_player.num_of_video_tracks==1;
    const Vid_eye mapping[2][2]={{EYE_LEFT,EYE_RIGHT},{EYE_RIGHT,EYE_LEFT}};
    const Vid_eye *eyes=mapping[vid_player.settings.sbs_swap_eyes];
    const Vid_eye single=eyes[vid_player.settings.mono_right_eye ? 1 : 0];
    const bool active=stereo && slider_on;
    assert(views.left==(mono?EYE_LEFT:active?eyes[0]:single));
    assert(views.right==(mono?EYE_LEFT:active?eyes[1]:single));
    draws=0;
""" + left + "\n if(stereo_output) " + right + r"""
    assert(draws==(stereo?20:10));
    const int shift=(!mono && active)?vid_player.settings.subtitle_depth:0;
    assert(xs[4]==180+shift && xs[9]==188+shift);
    if(stereo) for(int j=0;j<10;j++){
        assert(xs[j]-xs[j+10]==2*shift && ys[j]==ys[j+10]);
    }
}
int main(void) {
    fail_at=2;
    assert(!Font_prepare_subtitle("first\nrow",380) && !prepared && !sub_lines);
    for(int output=0;output<=1;output++) for(int type=0;type<3;type++)
    for(int slider=0;slider<=1;slider++) for(int eye=0;eye<=1;eye++)
    for(int swap=0;swap<=1;swap++) for(int d=-2;d<=2;d++){
        stereo=output;
        vid_player.is_sbs_3d=type==1;
        vid_player.num_of_video_tracks=type==2?2:1;
        vid_player.settings.sbs_swap_eyes=swap;
        vid_player.settings.mono_right_eye=eye;
        vid_player.settings.subtitle_depth=d;
        prepared=false;
        assert(Font_prepare_subtitle("first\nrow",380) && sub_lines==2);
        render(slider);
    }
    assert(parse_count==4);
    puts("PASS 240 mono/SBS/dual track, output, slider, 2D eye, swap and depth combinations, outlines, partial parse recovery and layout reuse");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src, exe = Path(tmp)/"depth.c", Path(tmp)/"depth.exe"
    src.write_text(code, encoding="utf8")
    subprocess.run(["gcc","-std=gnu99","-Wall","-Wextra","-Werror","-I",ROOT/"include",src,"-lm","-o",exe],check=True)
    subprocess.run([exe],check=True)
