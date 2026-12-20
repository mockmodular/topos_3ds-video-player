"""Create a separate scripted 3DSX build or check its trace. No production hooks.

Use Python 3 and ffmpeg on PATH. See ARCHITECTURE.md for the isolated SD setup.
"""
import argparse
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def fixtures(sd):
    def make(name, *args):
        subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", *args, str(sd / name)], check=True)

    v = ["-f", "lavfi", "-i", "testsrc2=size=320x180:rate=24:duration=5"]
    a = ["-f", "lavfi", "-i", "sine=frequency=500:sample_rate=44100:duration=5"]
    m = ["-c:v", "mpeg2video", "-g", "12", "-bf", "2", "-q:v", "6"]
    make("probe-av.mkv", *v, *a, *m, "-c:a", "mp2")
    make("probe-a.m4a", *a, "-c:a", "aac")
    make("probe-v.mkv", *v, *m)
    make("probe-sbs.mkv", *v[:-1], v[-1].replace("320x180", "800x240"), *a, *a,
         "-map", "0:v", "-map", "1:a", "-map", "2:a", *m, "-c:a:0", "mp2", "-c:a:1", "aac")
    make("probe-tail.mkv", *v[:-1], v[-1].replace("duration=5", "duration=2"), *a, *m, "-c:a", "mp2")
    make("probe-tiny.mkv", *v, *a, *m, "-t", "0.35", "-c:a", "mp2")
    make("probe-h264.mp4", *v, *a, "-c:v", "libx264", "-pix_fmt", "yuv420p", "-g", "24", "-c:a", "aac")
    data = (sd / "probe-av.mkv").read_bytes()
    (sd / "probe-cut.mkv").write_bytes(data[:len(data) // 2])
    (sd / "probe-bad.mkv").write_bytes(data[:50])


def prepare(out, audio_stress=False):
    if ROOT in out.parents:
        raise ValueError("Use a fresh directory outside the checkout")
    out.mkdir(parents=True, exist_ok=False)
    sd = out / "samples"
    sd.mkdir()
    fixtures(sd)
    for name in ["source", "include", "library", "resource", "romfs", "scripts"]:
        shutil.copytree(ROOT / name, out / name)
    for name in ["Makefile", "bannertool.exe"]:
        shutil.copy2(ROOT / name, out / name)
    shutil.copy2(ROOT / "scripts/runtime_probe.h", out / "source/system")

    def patch(path, old, new):
        f = out / path
        text = f.read_text(encoding="utf8")
        if text.count(old) != 1:
            raise ValueError(f"Probe insertion point changed in {path}")
        f.write_text(text.replace(old, new), encoding="utf8")

    if audio_stress:
        # Apply only to the disposable copy. Exercise a full queue across seeks,
        # switches and EOF, including several controller iterations per stall.
        patch("Makefile", "VID_PIPELINE_DIAG ?= 0", "VID_PIPELINE_DIAG ?= 1")
        patch("source/media/vid_pipeline.c", "created == VID_NOTICES ? 100 : 200",
              "created == VID_AUDIO ? 4 : (created == VID_NOTICES ? 100 : 200)")
        patch("source/media/vid_audio.c", "if(VidConveyor_is_gen_current(audio_data->seek_gen))",
              "static unsigned delay_count;\n"
              "                        if((delay_count++ % 12) == 0) Util_sleep(16000);\n"
              "                        if(VidConveyor_is_gen_current(audio_data->seek_gen))")

    menu = "source/system/menu.c"
    patch(menu, "void Menu_main(void)", '#include "runtime_probe.h"\n\nvoid Menu_main(void)')
    patch(menu, "Vid_main(slider_on);", "{Vid_main(slider_on);probe();}")
    patch(menu, "Util_hid_query_key_state(&key);", "Util_hid_query_key_state(&key);\n    probe_touch(&key);")
    patch("source/app/vid_lifecycle.c", "Vid_panel_exit();\n\n\t//Reset everything.", r'''Vid_panel_exit();
    FILE *fp=fopen("sdmc:/probe.tsv","a");
    if(fp){fprintf(fp,"SHUTDOWN OK\n");fclose(fp);}
    //Reset everything.''')
    patch("source/app/vid_lifecycle.c", '#include "vid_playback.h"', '#include <stdio.h>\n#include "vid_playback.h"')
    print(f"Build with make TARGET=probe 3dsx in {out}. Copy samples/* to an isolated SD root.")


def verify(path, audio_stress=False):
    lines = path.read_text(encoding="utf8").splitlines()
    if not lines or lines[-1] != "SHUTDOWN OK":
        raise ValueError("Missing shutdown marker")
    rows = {}
    for line in lines[:-1]:
        data = line.split("\t")
        if len(data) != 17:
            raise ValueError(f"Malformed trace line {line!r}")
        sample = dict(zip("ms step session seek phase paused home pos duration drag sbs panel waiting free".split(),
                          map(int, data[:14])))
        sample.update(zip(("name", "video", "audio"), data[14:]))
        rows.setdefault(sample["step"], []).append(sample)
    failures = []
    checks = 0

    def expect(step, description, condition):
        nonlocal checks
        checks += 1
        if not rows.get(step) or not condition(rows[step][-1]):
            failures.append(f"step {step} {description}: {rows.get(step, [None])[-1]}")

    def playing(step, name):
        expect(step, name, lambda r: r["name"] == "probe-" + name and r["phase"] == 2 and r["pos"] > 0)

    def ended(step):
        expect(step, "held last frame", lambda r: r["phase"] == 3 and r["pos"] == r["duration"] > 0)

    playing(1, "av.mkv")
    ended(2)
    expect(2, "preview across EOF", lambda r: r["drag"])
    expect(3, "paused seek", lambda r: r["phase"] == 3 and abs(r["pos"] - 1600) < 90)
    playing(4, "av.mkv")
    for step in [5, 31]:
        expect(step, "HOME pause", lambda r: r["phase"] == 3 and r["home"] and not r["paused"])
        playing(step + 1, "av.mkv")
    playing(7, "a.m4a")
    for step in (9, 10, 11):
        expect(step, "audio seek", lambda r: r["phase"] == 3 and r["paused"] and abs(r["pos"] - 3150) < 90)
    ended(12)
    playing(13, "v.mkv")
    ended(14)
    for step in (15, 16):
        expect(step, "SBS and selected audio", lambda r: r["sbs"] and r["audio"] == "aac" and r["pos"] > 0)
    playing(17, "h264.mp4")
    expect(20, "last seek wins", lambda r: r["phase"] == 2 and 850 <= r["pos"] < 4000
           and r["seek"] != rows[17][-1]["seek"]
           and any(760 <= x["pos"] <= 1200 for x in rows[20]))
    for step in (21, 42):
        expect(step, "error recovery", lambda r: not r["name"] and r["phase"] == 0 and r["panel"] == 2)
    expect(22, "truncated file held at final data", lambda r: r["phase"] == 3
           and 1800 <= r["pos"] < 3400 and r["duration"] == 5000)
    ended(23)
    ended(25)
    for step in (26, 29, 44, 47):
        expect(step, "stop", lambda r: r["phase"] == 0 and not r["name"] and not r["duration"])
    playing(27, "h264.mp4")
    for step in (33, 34, 35):
        expect(step, "user pause preserved", lambda r: r["phase"] == 3 and r["paused"])
    ended(36)
    playing(37, "av.mkv")
    expect(37, "restart from beginning", lambda r: r["pos"] < 2400)
    expect(39, "muted seek", lambda r: r["audio"] == "disabled" and r["pos"] > 2100)
    expect(41, "audio-only seek", lambda r: r["video"] == "disabled" and r["pos"] > 1500)
    playing(43, "v.mkv")
    playing(45, "h264.mp4")
    expect(50, "touch drag", lambda r: r["drag"])
    expect(52, "touch release", lambda r: not r["drag"] and r["phase"] == 3
           and r["seek"] != rows[48][-1]["seek"] and 1550 < r["pos"] < 3400)
    playing(53, "v.mkv")
    if audio_stress:
        peak, retries, sent, started, completed = map(
            int, path.with_name("probe-diag.tsv").read_text(encoding="utf8").split())
        if peak != 4 or not retries or not sent or not started or completed > started:
            failures.append("Expected a saturated four-slot queue with successful retries")
        print(f"Audio stress: peak={peak}, retries={retries}, sent={sent}, seeks={completed}/{started}")
    if failures:
        raise SystemExit("\n".join(failures))
    print(f"PASS {checks} checkpoints, {len(lines)-1} samples, shutdown")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("prepare", "verify"))
    parser.add_argument("path", type=Path)
    parser.add_argument("--audio-stress", action="store_true",
                        help="Use a four-slot audio queue and periodically stall the consumer")
    args = parser.parse_args()
    (prepare if args.action == "prepare" else verify)(args.path.resolve(), args.audio_stress)
