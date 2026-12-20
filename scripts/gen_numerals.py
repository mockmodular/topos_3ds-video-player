"""Draw the large numerals and the word "topos" and write source/ui/vid_numerals.c.

The shapes are single lines drawn for this player (no font file is used). Each glyph is a path in
pixels: cap height 44, baseline at y = 44. They are stroked with one width, rasterized with
anti-aliasing and stored as a 512x128 8-bit alpha texture in the 3DS tile order.
"""
import math
from pathlib import Path
import sys

TEX_W, TEX_H, SS = 512, 128, 8
STROKE = 3.6
PAD = 3            # stroke overhang around a path
SHELF = 60         # the second row of glyphs starts here

# name: (advance, path). Digits share one advance so that the time never jitters.
DIGIT = 30
GLYPHS = {
    "0": (DIGIT, "M0 14.5 C0 5 4.6 0 11 0 C17.4 0 22 5 22 14.5 V29.5 C22 39 17.4 44 11 44 C4.6 44 0 39 0 29.5 Z"),
    "1": (DIGIT, "M3.5 9.5 L14 0.8 V45.8"),
    "2": (DIGIT, "M0.6 12 C0.6 4.6 5 0 11 0 C17 0 21.2 4.2 21.2 10.4 C21.2 15.4 18.8 19 14.4 24.2 L-0.4 44 H23.4"),
    "3": (DIGIT, "M1.2 9.4 C2.2 3.6 6 0 11.2 0 C17 0 20.8 4 20.8 10.2 C20.8 16.6 16.8 20.4 10.4 20.4 H7.4 M10.4 20.4 C17.6 20.4 22 25 22 32 C22 39.4 17.4 44 11 44 C5 44 0.8 40.2 0 33.8"),
    "4": (DIGIT, "M16.8 45.8 V3.4 L-0.4 32.4 H24"),
    "5": (DIGIT, "M20.8 0 H3.6 L2 20.4 C4.4 17.8 7.4 16.6 11 16.6 C17.6 16.6 22 22 22 30 C22 38.6 17.4 44 10.8 44 C5 44 0.8 40.6 0 34.8"),
    "6": (DIGIT, "M15.6 -0.6 C8.4 9.4 0 19.8 0 31 C0 39 4.6 44 11 44 C17.4 44 22 39 22 31.2 C22 23.4 17.6 18.4 11.4 18.4 C5.4 18.4 0 22.8 0 31"),
    "7": (DIGIT, "M-0.6 0 H22 L7 46"),
    "8": (DIGIT, "M11 0 C16.8 0 20.6 4 20.6 10.2 C20.6 16.4 16.8 20.4 11 20.4 C5.2 20.4 1.4 16.4 1.4 10.2 C1.4 4 5.2 0 11 0 Z M11 20.4 C17.6 20.4 22 25 22 32.2 C22 39.4 17.6 44 11 44 C4.4 44 0 39.4 0 32.2 C0 25 4.4 20.4 11 20.4 Z"),
    "9": (DIGIT, "M6.4 44.6 C13.6 34.6 22 24.2 22 13 C22 5 17.4 0 11 0 C4.6 0 0 5 0 12.8 C0 20.6 4.4 25.6 10.6 25.6 C16.6 25.6 22 21.2 22 13"),
    ":": (14, "M0 13 H4.4 M0 33 H4.4"),
    "+": (28, "M0 24 H20 M10 14 V34"),
    "-": (28, "M0 24 H20"),
    ">": (28, "M2 8 L25 22 L2 36 Z"),
    "|": (28, "M5 7 V37 M19 7 V37"),
    "t": (19, "M6 2 V30.5 C6 35.4 8.4 38 13.2 38 H15.4 M0 12 H15"),
    "o": (33, "M0 25 C0 17.4 5.2 12 13 12 C20.8 12 26 17.4 26 25 C26 32.6 20.8 38 13 38 C5.2 38 0 32.6 0 25 Z"),
    "p": (33, "M0 10.2 V51 M0 25 C0 17.4 5.2 12 13 12 C20.8 12 26 17.4 26 25 C26 32.6 20.8 38 13 38 C5.2 38 0 32.6 0 25"),
    "s": (25, "M18.8 17.4 C17.4 13.8 14 12 9.8 12 C4.4 12 1 14.6 1 18.6 C1 23 4.6 24.2 9.8 25 C15.4 25.9 19.4 27.2 19.4 31.4 C19.4 35.6 15.4 38 10 38 C5 38 1.4 36 0 32.2"),
}
NAMES = "0123456789:+-tops>|"


def flatten(path):
    """[(points, closed)] of a path with absolute M L H V C Z."""
    out, pts, cmd, pos = [], [], "", (0.0, 0.0)
    tokens = path.replace("Z", " Z ").split()
    values, i = [], 0

    def need():
        return {"M": 2, "L": 2, "H": 1, "V": 1, "C": 6}[cmd]

    while i < len(tokens):
        t = tokens[i]
        i += 1
        if t[0] in "MLHVCZ":
            cmd, t = t[0], t[1:]
            if cmd == "Z":
                out.append((pts, True))
                pts = []
                continue
            if cmd == "M" and pts:
                out.append((pts, False))
                pts = []
            values = []
            if not t:
                continue
        values.append(float(t))
        if len(values) < need():
            continue
        v, values = values, []
        if cmd == "M":
            pos = (v[0], v[1])
        elif cmd == "L":
            pos = (v[0], v[1])
        elif cmd == "H":
            pos = (v[0], pos[1])
        elif cmd == "V":
            pos = (pos[0], v[0])
        else:
            p0, p1, p2, p3 = pos, v[0:2], v[2:4], v[4:6]
            for n in range(1, 24):
                s = n / 24
                a, b, c, d = (1 - s) ** 3, 3 * s * (1 - s) ** 2, 3 * s * s * (1 - s), s ** 3
                pts.append(tuple(a * p0[k] + b * p1[k] + c * p2[k] + d * p3[k] for k in (0, 1)))
            pos = tuple(p3)
        if not pts or math.dist(pts[-1], pos) > 1e-6:
            pts.append(pos)
    if pts:
        out.append((pts, False))
    return out


def stroke(grid, gw, gh, path, ox, oy):
    """Union of the stroked path in the SS-times larger grid: butt ends, mitred corners."""
    r = STROKE / 2

    def fill(poly):
        xs, ys = [p[0] for p in poly], [p[1] for p in poly]
        n = len(poly)
        area = sum(poly[k][0] * poly[(k + 1) % n][1] - poly[(k + 1) % n][0] * poly[k][1] for k in range(n))
        if abs(area) < 1e-9:
            return
        sign = 1 if area > 0 else -1
        edges = [(poly[k], poly[(k + 1) % n]) for k in range(n)]
        for gy in range(max(0, int((min(ys) + oy) * SS)), min(gh, int((max(ys) + oy) * SS) + 2)):
            y = (gy + 0.5) / SS - oy
            for gx in range(max(0, int((min(xs) + ox) * SS)), min(gw, int((max(xs) + ox) * SS) + 2)):
                x = (gx + 0.5) / SS - ox
                if all(sign * ((b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0])) >= -1e-7 for a, b in edges):
                    grid[gy * gw + gx] = 1

    for pts, closed in flatten(path):
        if closed and math.dist(pts[0], pts[-1]) < 1e-6:
            pts = pts[:-1]
        n = len(pts)
        segments = [(pts[k], pts[(k + 1) % n]) for k in range(n if closed else n - 1)]
        normals = []
        for a, b in segments:
            length = math.dist(a, b)
            nx, ny = -(b[1] - a[1]) / length * r, (b[0] - a[0]) / length * r
            normals.append((nx, ny))
            fill([(a[0] + nx, a[1] + ny), (b[0] + nx, b[1] + ny), (b[0] - nx, b[1] - ny), (a[0] - nx, a[1] - ny)])
        for k in range(0 if closed else 1, len(segments)):
            (ax, ay), (bx, by), p = normals[k - 1], normals[k], segments[k][0]
            cross, dot = ax * by - ay * bx, ax * bx + ay * by
            if abs(cross) < 1e-9:
                continue
            side = -1 if cross > 0 else 1
            m = 1 / (1 + dot / (r * r))
            tip = (p[0] + side * (ax + bx) * m, p[1] + side * (ay + by) * m)
            fill([p, (p[0] + side * ax, p[1] + side * ay), tip, (p[0] + side * bx, p[1] + side * by)])


def build():
    image = [[0] * TEX_W for _ in range(TEX_H)]
    table, x, y = [], 0, 0
    for name in NAMES:
        advance, path = GLYPHS[name]
        pts = [p for part, _ in flatten(path) for p in part]
        x0 = math.floor(min(p[0] for p in pts)) - PAD
        y0 = math.floor(min(p[1] for p in pts)) - PAD
        # Even sizes and an even origin: the half size version is an exact 2x2 average.
        x0 -= x0 % 2
        y0 -= y0 % 2
        w = math.ceil(max(p[0] for p in pts)) + PAD - x0
        h = math.ceil(max(p[1] for p in pts)) + PAD - y0
        w += w % 2
        h += h % 2
        if x + w > TEX_W:
            x, y = 0, y + SHELF
        assert x + w <= TEX_W and h <= SHELF - 2 and y + h <= TEX_H, (name, x, w, h)
        gw, gh = w * SS, h * SS
        grid = bytearray(gw * gh)
        stroke(grid, gw, gh, path, -x0, -y0)
        for py in range(h):
            for px in range(w):
                n = sum(sum(grid[(py * SS + k) * gw + px * SS:(py * SS + k) * gw + px * SS + SS]) for k in range(SS))
                image[y + py][x + px] = round(n * 255 / (SS * SS))
        table.append((name, x, y, w, h, x0, y0, advance))
        x += w + 2
    return image, table


def morton(x, y):
    v = sum(((x >> b & 1) << 2 * b) | ((y >> b & 1) << 2 * b + 1) for b in range(3))
    return ((y >> 3) * (TEX_W >> 3) + (x >> 3)) * 64 + v


if __name__ == "__main__":
    image, table = build()
    data = bytearray(TEX_W * TEX_H)
    for y in range(TEX_H):
        for x in range(TEX_W):
            data[morton(x, y)] = image[y][x]
    out = ["/* Generated by scripts/gen_numerals.py. */", '#include "vid_numerals.h"', "",
           "/* texture x, y, width, height, offset from the pen (x) and the cap line (y), advance */",
           "const VidNumeral vid_numerals[VID_NUMERAL_COUNT] = {"]
    out += [f"\t{{ {x}, {y}, {w}, {h}, {ox}, {oy}, {adv} }}, /* {n} */" for n, x, y, w, h, ox, oy, adv in table]
    out += ["};", "", "const uint8_t vid_numerals_tex[VID_NUMERAL_TEX_W * VID_NUMERAL_TEX_H] __attribute__((aligned(4))) = {"]
    out += ["\t" + ",".join(map(str, data[i:i + 64])) + "," for i in range(0, len(data), 64)]
    out += ["};", ""]
    root = Path(__file__).resolve().parents[1]
    (root / "source/ui/vid_numerals.c").write_text("\n".join(out), encoding="ascii", newline="\n")
