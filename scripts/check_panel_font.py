"""Host checks for single-font region selection and cache invalidation."""
from pathlib import Path
import re
import subprocess
import tempfile
from check_y2r_frame_ref import function

root = Path(__file__).resolve().parents[1]
state = (root / "include/vid_state.h").read_text(encoding="utf8")
choices = re.search(r"enum \{ VID_FONT_KOR,[^}]+\};", state).group()
setup = r"""
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef uint8_t u8;
typedef enum { CFG_REGION_JPN, CFG_REGION_USA, CFG_REGION_EUR, CFG_REGION_AUS,
               CFG_REGION_CHN, CFG_REGION_KOR, CFG_REGION_TWN } CFG_Region;
typedef const char *C2D_Font;
#define R_SUCCEEDED(x) ((x) >= 0)
#define R_FAILED(x) ((x) < 0)
static u8 local;
static int status, mapping, calls, mapped, available=1, active;
static CFG_Region last;
static C2D_Font s_font, overlay, cache;
static int CFGU_SecureInfoGetRegion(u8 *out) { *out=local; return status; }
static int fontEnsureMapped(void) { ++mapped; return mapping; }
static C2D_Font C2D_FontLoadSystem(CFG_Region region)
{
    assert(!active);
    ++calls;
    last = region;
    active = available;
    return available ? "font" : NULL;
}
static void C2D_FontFree(C2D_Font f)
{
    assert(f && active && !cache && !overlay);
    active = 0;
}
static struct { u8 font_choice; } vid_player;
static bool s_font_unavailable;
static unsigned s_applied_font, sub_size, sub_lines;
static int s_tbuf, sub_buf, s_tcache, sub_rows[5];
static void C2D_TextBufClear(int b) { (void)b; }
static void Draw_text_cache_set_font(int c, C2D_Font f) { (void)c; cache=f; }
static void Draw_set_text_font(C2D_Font f) { overlay=f; }
"""
cases = r"""
int main(void)
{
    const CFG_Region expected[] = {CFG_REGION_KOR, CFG_REGION_JPN, CFG_REGION_TWN, CFG_REGION_CHN};
    assert(VID_FONT_COUNT==4 && VID_FONT_CHN==3);
    for(local=0; local<=CFG_REGION_TWN; ++local) {
        for(unsigned i=0;i<VID_FONT_COUNT;i++) {
            bool native = local==expected[i] || (local<=CFG_REGION_AUS && i==VID_FONT_STD);
            s_applied_font=VID_FONT_COUNT;
            vid_player.font_choice=i;
            sub_size=20; sub_lines=2; sub_rows[0]=1;
            calls=mapped=0;
            Vid_panel_sync_font();
            assert(!s_font_unavailable && !sub_size && !sub_lines && !sub_rows[0]);
            assert(cache==s_font && overlay==s_font);
            assert(native ? (!s_font && mapped==1 && !calls)
                          : (s_font && !mapped && calls==1 && last==expected[i]));
            sub_size=20;
            Vid_panel_sync_font();
            assert(sub_size==20 && calls+mapped==1);
        }
    }
    local=CFG_REGION_USA; calls=mapped=0; available=0;
    vid_player.font_choice=VID_FONT_TWN;
    Vid_panel_sync_font();
    Vid_panel_sync_font();
    assert(!s_font && s_font_unavailable && calls==1 && last==CFG_REGION_TWN);
    status=-1;
    assert(!p_load_panel_font(VID_FONT_CHN,&s_font) && calls==1);
    status=0; mapping=-1;
    assert(!p_load_panel_font(VID_FONT_STD,&s_font) && calls==1);
    assert(!p_load_panel_font(99,&s_font) && calls==1);
    assert(parse_font_choice("0")==VID_FONT_KOR && parse_font_choice("1")==VID_FONT_STD);
    assert(parse_font_choice("2")==VID_FONT_TWN && parse_font_choice("3")==VID_FONT_CHN);
    assert(parse_font_choice("")==VID_FONT_CHN && parse_font_choice(NULL)==VID_FONT_CHN);
    assert(parse_font_choice("1x")==VID_FONT_CHN && parse_font_choice("4")==VID_FONT_CHN);
    puts("PASS 28 region/choice pairs, single archive, cache reset, missing font and invalid settings");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "font.c"
    exe = Path(tmp) / "font.exe"
    src.write_text(setup + choices + "\n" + function("source/vid_panel.c", "p_load_panel_font")
                   + function("source/vid_panel.c", "Vid_panel_sync_font")
                   + function("source/vid_settings.c", "parse_font_choice") + cases, encoding="utf8")
    subprocess.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                    src, "-o", exe], check=True)
    subprocess.run([exe], check=True)
