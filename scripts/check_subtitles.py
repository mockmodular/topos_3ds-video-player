"""MSYS2 host integration test. Pass the directory with the two Avatar fixtures
and their sidecars, then a host FFmpeg 7 directory (avformat-61.dll etc.)."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
fixtures, ffmpeg = map(Path, sys.argv[1:3])
with tempfile.TemporaryDirectory() as tmp:
    temp = Path(tmp)
    (temp / "3ds.h").write_text("""
#include <stdlib.h>
#include <stdint.h>
typedef int LightLock;
static void LightLock_Init(int *l){*l=0;}
static void LightLock_Lock(int *l){if((*l)++) abort();}
static void LightLock_Unlock(int *l){if(--*l)abort();}
static uint64_t osGetTime(void){return 0;}
""", encoding="utf8")
    exe = temp / "check.exe"
    subprocess.run(["gcc", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-I"+tmp, "-I"+str(root/"library/include"), "-I"+str(root/"include"),
                    root/"scripts/check_subtitles.c", root/"source/subtitles/subtitle_text.c",
                    root/"source/subtitles/gbk_table.c", root/"source/subtitles/vid_subtitle.c", ffmpeg/"avformat-61.dll",
                    ffmpeg/"avcodec-61.dll", ffmpeg/"avutil-59.dll", "-o", exe], check=True)
    env = dict(os.environ)
    env["PATH"] = str(ffmpeg) + os.pathsep + env["PATH"]
    # Isolated fixtures, including dotted basenames and mismatched suffixes.
    for case, extensions in {
        "all": ("srt", "ass", "ssa"),
        "pair": ("ass", "ssa"),
        "last": ("ssa",),
        "tagged": ("en.srt", "zh.ass", "v2.ssa"),
    }.items():
        for ext in extensions:
            if ext.endswith("srt"):
                contents = "1\n00:00:00,000 --> 00:00:02,000\n" + ext + "\n"
            else:
                contents = ("[Events]\nDialogue: 0,0:00:00.00,0:00:02.00,Default,,0,0,0,,"
                            + ext + "\n")
            (temp / f"{case}.film.{ext}").write_text(contents, encoding="utf8")
    subprocess.run([exe, fixtures/"Avatar-H264.mkv", fixtures/"Avatar-MPEG2.mkv", temp],
                   env=env, check=True)
