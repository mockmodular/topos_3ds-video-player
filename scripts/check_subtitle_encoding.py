"""Host check: the same subtitle in every supported encoding gives the same text."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MAIN = r"""
#include "subtitle_text.h"
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv)
{
    (void)argc;
    SubFile f = {0};
    if (!Sub_load(&f, argv[1], !strcmp(argv[2], "ass"))) { puts("<none>"); return 0; }
    for (size_t i = 0; i < f.count; ++i)
        printf("%lld %lld %s\n", (long long)f.items[i].start, (long long)f.items[i].end, f.items[i].text);
    Sub_free(&f);
}
"""
LINES = ["你好，世界", "第二句：啊、喂……“引号”", "English only", "下一行\n还有一行", "鑫淼 囍 镕 丨亅", "3D 立体 {笑}"]


def srt(lines):
    return "".join(f"{i + 1}\r\n00:00:{i * 2:02d},000 --> 00:00:{i * 2 + 1:02d},500\r\n"
                   + t.replace("\n", "\r\n") + "\r\n\r\n" for i, t in enumerate(lines))


def ass(lines):
    return ("[Script Info]\r\nTitle: 测试\r\n[Events]\r\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\r\n"
            + "".join(f"Dialogue: 0,0:00:{i * 2:02d}.00,0:00:{i * 2 + 1:02d}.50,默认,,0,0,0,,"
                      + t.replace("\n", r"\N").replace("{笑}", "") + "\r\n" for i, t in enumerate(lines)))


def expected(lines, strip=False):
    return "".join(f"{i * 2000} {i * 2000 + 1500} {(t.replace('{笑}', '') if strip else t).rstrip()}\n" for i, t in enumerate(lines))


with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    (tmp / "main.c").write_text(MAIN)
    exe = tmp / "check.exe"
    subprocess.run(["gcc", "-std=gnu99", "-O2", "-Wall", "-Wextra", "-Werror", f"-I{ROOT / 'include'}", tmp / "main.c",
                    ROOT / "source/subtitles/subtitle_text.c", ROOT / "source/subtitles/gbk_table.c", "-o", exe], check=True)

    def load(data, kind="srt"):
        path = tmp / f"t.{kind}"
        path.write_bytes(data)
        return subprocess.run([exe, path, kind], check=True, capture_output=True).stdout.decode("utf-8").replace("\r\n", "\n")

    bom = b"\xff\xfe", b"\xfe\xff"
    for make, kind in ((srt, "srt"), (ass, "ass")):
        text = make(LINES)
        want = expected(LINES, kind == "ass")
        for name, data in {
            "utf-8": text.encode(), "utf-8 bom": text.encode("utf-8-sig"), "gbk": text.encode("gbk"),
            "utf-16le": bom[0] + text.encode("utf-16-le"), "utf-16be": bom[1] + text.encode("utf-16-be"),
            "utf-16le no bom": text.encode("utf-16-le"), "utf-16be no bom": text.encode("utf-16-be"),
            "gbk cr lf mix": text.encode("gbk").replace(b"\r\n", b"\n"),
        }.items():
            got = load(data, kind)
            assert got == want, (kind, name, got)

    # Every GBK character survives, also across the 4096 byte buffer edge.
    chars = [bytes((a, b)) for a in range(0xB0, 0xF8) for b in range(0xA1, 0xFF)]
    chars = "".join(c.decode("gbk", "ignore") for c in chars)
    many = [chars[i:i + 20] for i in range(0, 29 * 20, 20)]
    for pad in range(0, 3):
        assert load((" " * pad + srt(many)).encode("gbk")) == expected(many)
    whole = "1\n00:00:00,000 --> 00:00:01,500\n%s\n"
    for lead in range(0x81, 0xFF):
        row = "".join(bytes((lead, t)).decode("gbk", "ignore") for t in range(0x40, 0xFF) if t != 0x7F)
        row = "".join(c for c in row if not c.isspace())
        if row:
            assert load((whole % ("中文" * 500) + "\n" + (whole % row).replace("00:00:0", "00:01:0")).encode("gbk")
                        ).splitlines()[1].split(" ", 2)[2] == row, hex(lead)
    # A 4-byte UTF-16 character.
    assert "😀" in load(bom[0] + (whole % "a😀b").encode("utf-16-le"))

    # Not mistaken for GBK: damaged UTF-8, Latin-1 and Big5 keep the old behaviour (bad bytes skipped).
    damaged = srt(LINES * 4).encode()
    damaged = damaged.replace("好".encode(), b"\xe5\xa5", 1)
    assert "第二句" in load(damaged)
    assert load((whole % "déjà vu été").encode("latin-1")) == "0 1500 dj vu t\n"
    assert "English" in load(srt(LINES[:1] + ["English"]).encode("big5", "ignore"))
    # Broken input never crashes: cut files and odd sizes.
    for enc in ("gbk", "utf-16-le", "utf-8"):
        data = (bom[0] if enc == "utf-16-le" else b"") + srt(LINES).encode(enc)
        for n in range(0, len(data), 3):
            load(data[:n])
    assert load(b"") == "<none>\n"
print("PASS: UTF-8, UTF-16 and GBK subtitles, all GBK rows, damaged and cut files")
