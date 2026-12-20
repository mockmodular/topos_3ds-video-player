"""Host checks for single-font region selection and cache invalidation."""
from pathlib import Path
import re
import subprocess
import tempfile
from check_y2r_frame_ref import function

root = Path(__file__).resolve().parents[1]
private = root / "source/system/font"
service = (private / "font_service.c").read_text(encoding="utf8")
lifecycle = service[service.index("enum { LINE_BYTES"):service.index("static bool layout(")]
for folder in ("include", "source"):
    for path in (root / folder).rglob("*"):
        if private in path.parents or path.suffix not in (".c", ".h", ".cpp"):
            continue
        code = path.read_text(encoding="utf8", errors="replace")
        code = re.sub(r"/\*.*?\*/|//[^\n]*", "", code, flags=re.S)
        assert not re.search(r"\b(C2D_(?:Font|Text|DrawText)|Sarasa_|Draw_text_cache|Font_stream_|Font_reader_|fontEnsureMapped|Font_release_handle)", code), path
setup = r"""
#include "system/font.h"
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
typedef uint8_t u8;
typedef enum { CFG_REGION_JPN, CFG_REGION_USA, CFG_REGION_EUR, CFG_REGION_AUS,
               CFG_REGION_CHN, CFG_REGION_KOR, CFG_REGION_TWN } CFG_Region;
typedef const char *C2D_Font;
#define R_SUCCEEDED(x) ((x) >= 0)
#define R_FAILED(x) ((x) < 0)
static u8 local;
static int status, mapping, calls, mapped, available=1, active;
static CFG_Region last;
static C2D_Font cached;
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
static void Font_release_handle(C2D_Font f)
{
    if (!f) return;
    assert(active && !cached);
    active = 0;
}
typedef int *C2D_TextBuf;
typedef int Draw_text_cache, C2D_Text;
static int opens, closes, releases, clears, recycle, buffers, fake;
static bool missing18;
static C2D_Font Sarasa_ui(unsigned px)
{ ++opens; return px==14 ? "s14" : px==16 ? "sarasa" : px==18 && !missing18 ? "s18" : NULL; }
static void Font_osd_shutdown(void) {}
static void Sarasa_close(void) { assert(!cached); ++closes; }
static bool Sarasa_recycle_ui(void) { return recycle; }
static void Sarasa_release_subtitle(void) { ++releases; }
static C2D_TextBuf C2D_TextBufNew(size_t n) { assert(n); ++buffers; return &fake; }
static void C2D_TextBufClear(int *b) { assert(b); }
static void C2D_TextBufDelete(int *b) { assert(b && buffers); --buffers; }
static Draw_text_cache *Draw_text_cache_create(size_t n) { assert(n); return &fake; }
static void Draw_text_cache_destroy(int *c) { (void)c; }
static void Draw_text_cache_clear(int *c) { (void)c; cached=NULL; ++clears; }

typedef struct { uint16_t indexTable[8]; } Map;
typedef struct { Map *cmap; } Info;
typedef struct {
    Info *info;
    unsigned hand, used, slots;
    uint16_t *owner;
    uint8_t *recent, *pinned;
} Atlas;
"""
cases = r"""
static void test_slots(void)
{
    Map map={{0,1,2,3,4,5}};
    Info info={&map};
    uint16_t owner[]={0,1,2,3,4,5};
    uint8_t recent[]={0,1,1,1,1,1}, pinned[]={0,1,0,1,0,1};
    Atlas a={&info,0,0,6,owner,recent,pinned};
    for(unsigned i=0; i<6; ++i) assert(acquire_slot(&a)==i);
    for(unsigned i=0; i<100000; ++i) {
        unsigned slot=acquire_slot(&a);
        assert(slot==(i%2 ? 4u : 2u));
        assert(map.indexTable[slot]==0xffff);
        map.indexTable[slot]=slot;
        recent[slot]=1;
    }
    memset(pinned,1,sizeof(pinned));
    assert(!acquire_slot(&a));
    for(unsigned i=0; i<6; ++i) assert(map.indexTable[i]==i);
}
static void test_face(void)
{
    /* scale asked for -> size drawn, pixel for pixel between 11 and 21 px */
    static const struct { float scale; const char *font; int px; } want[] = {
        {0.40f,"s14",14}, {0.45f,"s14",14}, {0.50f,"s14",14}, {0.52f,"sarasa",16}, {0.54f,"sarasa",16},
        {0.58f,"s18",18}, {0.60f,"s18",18}, {0.68f,"s18",18}, {0.36f,"s14",0}, {0.95f,"s18",0},
    };
    for(unsigned i=0; i<sizeof(want)/sizeof(want[0]); ++i) {
        float scale=want[i].scale;
        assert(!strcmp(face(&scale),want[i].font));
        assert(fabsf(scale*30.0f-(want[i].px ? (float)want[i].px : want[i].scale*30.0f))<0.001f);
    }
    float scale=0.6f; missing18=true;
    assert(!strcmp(face(&scale),"sarasa") && scale==0.6f); /* borrowed and scaled */
    missing18=false;
}
static void test_face_files(void)
{
    float a=0.45f, b=0.54f, c=0.60f;
    assert(!strcmp(face(&a),"s14") && fabsf(a*30-14)<0.001f);
    assert(!strcmp(face(&b),"sarasa") && fabsf(b*30-16)<0.001f);
    assert(!strcmp(face(&c),"s18") && fabsf(c*30-18)<0.001f);
    missing18=true;
    assert(face(&c)==s_font);
    missing18=false;
}
int main(void)
{
    test_slots();
    (void)sub_scale; (void)sub_widths; (void)sub_last;
    assert(Font_init() && Font_init() && buffers==1);
    const CFG_Region expected[] = {CFG_REGION_KOR, CFG_REGION_JPN, CFG_REGION_TWN, CFG_REGION_CHN};
    assert(VID_FONT_COUNT==4 && VID_FONT_CHN==3);
    for(local=0; local<=CFG_REGION_TWN; ++local) {
        for(unsigned i=0;i<VID_FONT_COUNT;i++) {
            bool native = local==expected[i] || (local<=CFG_REGION_AUS && i==VID_FONT_STD);
            release_source();
            sub_size=14; sub_lines=2; sub_rows[0]=1;
            calls=mapped=0;
            Font_begin_frame(false,i,14);
            assert(!Font_unavailable() && !sub_size && !sub_lines && !sub_rows[0]);
            cached=s_font; /* laid out with it: must be dropped before the font is freed */
            float scale=0.45f;
            assert(face(&scale)==s_font && scale==0.45f);
            assert(native ? (!s_font && mapped==1 && !calls)
                          : (s_font && !mapped && calls==1 && last==expected[i]));
            sub_size=14;
            Font_begin_frame(false,i,14);
            assert(sub_size==14 && calls+mapped==1);
        }
    }
    local=CFG_REGION_USA; calls=mapped=0; available=0;
    Font_begin_frame(false,VID_FONT_TWN,16);
    Font_begin_frame(false,VID_FONT_TWN,16);
    assert(!s_font && Font_unavailable() && calls==1 && last==CFG_REGION_TWN);
    Font_begin_frame(true,VID_FONT_TWN,18);
    assert(s_font && !strcmp(s_font,"sarasa") && !Font_unavailable() && opens==1);
    test_face();
    const int after_face=opens;
    recycle=1; clears=0;
    Font_begin_frame(true,VID_FONT_STD,18);
    assert(opens==after_face && clears==1 && requested_px==18);
    sub_buf=C2D_TextBufNew(1024);
    sub_lines=2;
    Font_begin_frame(true,VID_FONT_STD,13);
    assert(releases==1 && !requested_px && !sub_buf && !sub_lines && buffers==1);
    Font_begin_frame(true,VID_FONT_STD,0);
    assert(releases==1);
    Font_begin_frame(false,VID_FONT_STD,0);
    assert(closes==1 && !s_font && !Font_unavailable());
    Font_begin_frame(false,VID_FONT_STD,13); assert(requested_px==13); /* system font: 12..24 */
    Font_begin_frame(false,VID_FONT_STD,25); assert(!requested_px);
    status=-1;
    assert(!load_system(VID_FONT_CHN,&s_font) && calls==1);
    status=0; mapping=-1;
    assert(!load_system(VID_FONT_STD,&s_font) && calls==1);
    assert(!load_system(99,&s_font) && calls==1);
    assert(parse_font_choice("0")==VID_FONT_KOR && parse_font_choice("1")==VID_FONT_STD);
    assert(parse_font_choice("2")==VID_FONT_TWN && parse_font_choice("3")==VID_FONT_CHN);
    assert(parse_font_choice("")==VID_FONT_CHN && parse_font_choice(NULL)==VID_FONT_CHN);
    assert(parse_font_choice("1x")==VID_FONT_CHN && parse_font_choice("4")==VID_FONT_CHN);
    mapping=0; available=1; recycle=0;
    Font_begin_frame(false,VID_FONT_KOR,17);
    assert(active);
    Font_file_text(true);
    test_face_files();
    Font_file_text(false);
    float scale=0.45f;
    assert(face(&scale)==s_font && scale==0.45f && requested_px==17);
    cached="s14"; recycle=1;
    Font_begin_frame(false,VID_FONT_KOR,17);
    assert(!cached && requested_px==17 && active);
    Font_shutdown(); Font_shutdown(); assert(!buffers && !active && closes==2);
    puts("PASS 100000 slot replacements, lifecycle, menu sizes, 28 region/choice pairs, single archive, cache reset, missing font and invalid settings");
}
"""
with tempfile.TemporaryDirectory() as tmp:
    src = Path(tmp) / "font.c"
    exe = Path(tmp) / "font.exe"
    src.write_text(setup + lifecycle + function("source/system/font/font_bank.c", "acquire_slot")
                   + function("source/storage/vid_settings.c", "parse_font_choice") + cases, encoding="utf8")
    subprocess.run(["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
                    "-I", root / "include", src, "-o", exe, "-lm"], check=True)
    subprocess.run([exe], check=True)
