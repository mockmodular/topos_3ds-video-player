"""Host regression checks for Citro2D's mapped-font NULL convention."""
from pathlib import Path
import subprocess
import tempfile
from check_y2r_frame_ref import function

setup = r"""
#include <stdint.h>
#include <assert.h>
#include <stdio.h>
typedef uint8_t u8;
typedef enum { CFG_REGION_JPN=0, CFG_REGION_USA=1, CFG_REGION_CHN=4,
               CFG_REGION_KOR=5, CFG_REGION_TWN=6 } CFG_Region;
typedef const char *C2D_Font;
#define R_SUCCEEDED(x) ((x) >= 0)
static u8 local;
static int status, mapping, calls, mapped, available;
static const char chn[]="CHN", twn[]="TWN";
static int CFGU_SecureInfoGetRegion(u8 *out) { *out=local; return status; }
static int fontEnsureMapped(void) { ++mapped; return mapping; }
static C2D_Font C2D_FontLoadSystem(CFG_Region region)
{
    assert(region != local);
    calls = calls * 10 + region;
    return (available & (1<<region)) ? (region == CFG_REGION_CHN ? chn : twn) : NULL;
}
"""
cases = r"""
static void check(u8 region,int mask,int query,int map,C2D_Font expected,int loads,int maps)
{
    local=region; available=mask; status=query; mapping=map; calls=mapped=0;
    assert(p_load_panel_font()==expected);
    assert(calls==loads && mapped==maps);
}
int main(void)
{
    int cn=1<<CFG_REGION_CHN, tw=1<<CFG_REGION_TWN;
    check(CFG_REGION_CHN,cn|tw,0,0,NULL,0,1);
    check(CFG_REGION_CHN,tw,0,-1,twn,6,1);
    check(CFG_REGION_TWN,cn|tw,0,0,chn,4,0);
    check(CFG_REGION_TWN,tw,0,0,NULL,4,1);
    check(CFG_REGION_JPN,cn|tw,0,0,chn,4,0);
    check(CFG_REGION_USA,tw,0,0,twn,46,0);
    check(CFG_REGION_KOR,0,0,0,NULL,46,1);
    check(CFG_REGION_JPN,cn|tw,-1,0,NULL,0,1);
    puts("PASS 8 native font, cross-region and failure cases");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "font.c"
    exe = Path(tmp) / "font.exe"
    src.write_text(setup + function("source/vid_panel.c", "p_load_panel_font") + cases,
                   encoding="utf-8")
    subprocess.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                    src, "-o", exe], check=True)
    subprocess.run([exe], check=True)
