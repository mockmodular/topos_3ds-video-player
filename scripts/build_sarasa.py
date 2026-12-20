"""Build 3DS A4 glyph banks. Run with the hinted Sarasa Gothic SC Regular 1.0.44 TTF.
Dependencies: freetype-py, numpy. Keep the upstream license in romfs/sarasa.
"""
import argparse
import hashlib
import string
import struct
import zlib
from pathlib import Path
from concurrent.futures import ProcessPoolExecutor

import freetype as ft
import numpy as np

OUT = Path(__file__).resolve().parents[1] / "romfs" / "sarasa"
SHA256 = "9b5be484045c34fa9e606963cc44a2ee6bd57417e5056d5dd5daf074ab02082c"
SIDE = 1024
SIZES = (14, 16, 18)
BLOCK = 16


def template(px, baseline):
    """A blank, writable Citro2D font. Only live glyphs occupy the GPU texture."""
    cols = (SIDE - 1) // (px + 1)
    slots = cols * cols
    texture = SIDE * SIDE // 2
    cwdh = 128 + texture
    cmap = (cwdh + 16 + 3 * slots + 3) & ~3
    length = cmap + 20 + 65536 * 2
    buf = bytearray(length)
    struct.pack_into("<4sHHIII", buf, 0, b"CFNT", 0xfeff, 20, 0x03000000, length, 4)
    struct.pack_into("<4sIBBH4BIII4B", buf, 20, b"FINF", 32, 1, px, 0,
                     0, px, px, 1, 60, cwdh + 8, cmap + 8, px, px, baseline, 0)
    struct.pack_into("<4sI4BI6HI", buf, 52, b"TGLP", cwdh - 52, px, px,
                     baseline, px, texture, 1, 11, cols, cols, SIDE, SIDE, 128)
    struct.pack_into("<4sIHHI", buf, cwdh, b"CWDH", cmap - cwdh, 0, slots - 1, 0)
    struct.pack_into("<4sI4HI", buf, cmap, b"CMAP", length - cmap, 0, 65535, 1, 0, 0)
    buf[cmap + 20:] = b"\xff" * 131072
    return buf


def fit_rows(bitmap, limit):
    """Keep hinted strokes on their pixel grid when only a faint fringe overflows."""
    n = len(bitmap)
    if n <= limit:
        return bitmap
    if n == limit + 1:
        first, last = int(bitmap[0].max()), int(bitmap[-1].max())
        if min(first, last) < 64:
            # Fold the weaker (<25% coverage) edge into its neighbour. In 12px
            # 起 the last row is nearly empty and the penultimate is the foot.
            if last <= first:
                out = bitmap[:-1].copy()
                out[-1] = np.maximum(out[-1], bitmap[-1])
            else:
                out = bitmap[1:].copy()
                out[0] = np.maximum(out[0], bitmap[0])
            return out

    # Strong ink on both edges or a larger overflow: average pixel coverage
    # by exact overlap. Every input row contributes, including interior rows.
    src = np.arange(n, dtype=np.int32) * limit
    dst = np.arange(limit, dtype=np.int32)[:, None] * n
    overlap = np.maximum(0, np.minimum(src + limit, dst + n) - np.maximum(src, dst))
    return ((overlap @ bitmap + n // 2) // n).astype(np.uint8)


def latin_baseline(face, px):
    """Fit one common baseline to the complete hinted alphanumeric set."""
    ascent = descent = 0
    for c in string.ascii_letters + string.digits:
        face.load_char(c, ft.FT_LOAD_RENDER | ft.FT_LOAD_TARGET_NORMAL)
        g = face.glyph
        ascent = max(ascent, g.bitmap_top)
        descent = max(descent, g.bitmap.rows - g.bitmap_top)
    if ascent + descent > px:
        raise ValueError(f"{px}px Latin needs {ascent + descent} rows")
    return px - descent


def build(args):
    path, px = args
    face = ft.Face(str(path))
    face.set_pixel_sizes(0, px)
    baseline = round(px * 0.86)
    latin_y = latin_baseline(face, px)
    # The device's CFNT character maps use 16-bit keys. Store a dense record id
    # for each supported BMP code point. Aliases share their raster.
    chars = {cp: gid for cp, gid in face.get_chars() if cp < 65536 and gid}
    # Align Latin text, digits and punctuation without shifting CJK cells.
    latin = {gid for cp, gid in chars.items()
             if cp <= 0x024f or 0x1e00 <= cp <= 0x1eff or 0x2000 <= cp <= 0x206f}
    gids = {gid: i for i, gid in enumerate(dict.fromkeys(chars.values()))}
    index = np.full(65536, 65535, dtype="<u2")
    for cp, gid in chars.items():
        index[cp] = gids[gid]
    assert 0x25a1 in chars and len(chars) == 43676
    if px == 16:
        (OUT / "index.bin").write_bytes(index.tobytes())
    (OUT / f"{px}.bcfnt.z").write_bytes(zlib.compress(template(px, baseline), 9))
    cell = np.zeros((px, px), dtype=np.uint8)
    with (OUT / f"{px}.bin").open("wb") as f:
        # TSG2 has absolute offsets, including the end of the final short block.
        count = len(gids)
        blocks = (count + BLOCK - 1) // BLOCK
        f.write(struct.pack("<4s4H", b"TSG2", px, count, BLOCK, blocks))
        f.write(bytes(4 * (blocks + 1)))
        offsets = [f.tell()]
        chunk = bytearray()
        for gid in gids:
            face.load_glyph(gid, ft.FT_LOAD_RENDER | ft.FT_LOAD_TARGET_NORMAL)
            g = face.glyph
            w, h = g.bitmap.width, g.bitmap.rows
            left = g.bitmap_left
            advance = max(0, round(g.advance.x / 64))
            cell.fill(0)
            if w and h:
                bmp = np.frombuffer(bytes(g.bitmap.buffer), dtype=np.uint8).reshape(h, g.bitmap.pitch)[:, :w]
                # Keep exceptional tall accents and wide symbols inside the cell.
                if h > px:
                    bmp = fit_rows(bmp, px)
                    h = px
                if w > px:
                    bmp = fit_rows(bmp.T, px).T
                    left += (w - px) // 2
                    w = px
                origin = latin_y if gid in latin else baseline
                y = min(px - h, max(0, origin - g.bitmap_top))
                cell[y:y+h, :w] = bmp
            chunk.extend(struct.pack("<bBB", left, w, advance))
            chunk.extend(((cell[:, 0::2] >> 4) | (cell[:, 1::2] & 240)).tobytes())
            if len(chunk) == BLOCK * (3 + px*px//2):
                f.write(zlib.compress(chunk, 9))
                offsets.append(f.tell())
                chunk.clear()
        if chunk:
            f.write(zlib.compress(chunk, 9))
            offsets.append(f.tell())
        assert len(offsets) == blocks + 1
        f.seek(12)
        f.write(struct.pack(f"<{blocks+1}I", *offsets))
    return f"{px}px: {len(chars)} mappings, {len(gids)} rasters"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ttf", type=Path)
    args = parser.parse_args()
    if hashlib.sha256(args.ttf.read_bytes()).hexdigest() != SHA256:
        parser.error("Expected the hinted SarasaGothicSC-Regular.ttf v1.0.44")
    OUT.mkdir(parents=True, exist_ok=True)
    with ProcessPoolExecutor(max_workers=3) as pool:
        for result in pool.map(build, [(args.ttf, i) for i in SIZES]):
            print(result)
