"""Check the native Sarasa banks, empty CFNT atlases and the two SRT fixtures."""
from pathlib import Path
import re
import string
import struct
import zlib
import hashlib

root = Path(__file__).resolve().parents[1]
asset = root / "romfs" / "sarasa"
files = [movie.with_suffix(".srt") for movie in root.glob("AvatarFireAsh*.mkv")]
assert len(files) == 2
text = files[0].read_text(encoding="utf8")
assert files[1].read_text(encoding="utf8") == text
cues = text.strip().split("\n\n")
assert len(cues) == 37
lines = []
for i, block in enumerate(cues, 1):
    number, times, first, second = block.splitlines()
    assert int(number) == i and " --> " in times
    lines.extend([first, second])
# Uncompressed record hashes of the corrected, hinted Sarasa 1.0.44 banks.
digests = {
    14: 'ee7aed8c70aff7fddd41a305955d8bec15651daa771290f0598a5d41159082af',
    16: 'a701425c79c7098ddd824a45b9e4fed82c72dcb6e934e76166c752c38cc6c110',
    18: '1729d5a3f6be815e66968b56eeac79fafb091f681c4b5b31a76f4e47334dbb04',
}
expected = {'index.bin', 'OFL.txt', 'latin.bin'} | {f'{p}.{ext}' for p in digests for ext in ('bin', 'bcfnt.z')}
assert {f.name for f in asset.iterdir()} == expected
# One independent zlib stream per native Latin size. Verify the exact set of
# glyphs and bounds before comparing decoded data (independent of zlib version).
header = (root / 'source/system/font/osd_data.h').read_text(encoding="ascii")
entries = [tuple(map(int, re.findall(r"\d+", line))) for line in header.splitlines()
           if line.strip().startswith("{")]
assert [row[0] for row in entries] == [*range(8, 17), *range(18, 33, 2)]
latin = (asset / "latin.bin").read_bytes()
digest = hashlib.sha256()


# The separately generated Latin atlases use a single measured baseline.
# Decode their tiled A4 texels to check every row of the full banks.
def spread(n):
    return (n & 1) | ((n & 2) << 1) | ((n & 4) << 2)


def texel(raw, w, x, y):
    pos = (y // 8) * w * 8 + (x // 8) * 64 + spread(x) + 2 * spread(y)
    return (raw[640 + pos // 2] >> (4 * (pos & 1))) & 15


reference = {}
cursor = texture_bytes = 0
for px, line, w, h, offset, length in entries:
    assert offset == cursor and length > 0
    cursor += length
    assert w in (64, 128, 256) and h in (64, 128, 256) and px <= line <= px + 1
    decoder = zlib.decompressobj()
    raw = decoder.decompress(latin[offset:cursor])
    assert decoder.eof and not decoder.unused_data and len(raw) == 640 + w*h//2
    texture_bytes += w*h//2
    digest.update(raw)
    allowed = string.ascii_letters + string.digits + " " + (":.-_+/%" if px == 11 else "")
    for cp in range(128):
        x, y, width, advance, left = struct.unpack_from("<4Bb", raw, cp*5)
        assert bool(advance) == (chr(cp) in allowed)
        if advance and cp != 32:
            assert width and x + width <= w and y + line <= h
            if px in digests:
                assert line == px
                pixels = bytes(texel(raw, w, x+i, y+j) if i < width else 0
                               for j in range(px) for i in range(px))
                reference[px, cp] = (left, width, advance, pixels)
assert cursor == len(latin)
assert digest.hexdigest() == "1758258a92d9150fc0ae7f994fe3acbeb61428fce792c4b41484cfc00171b0e3"
print(f"PASS {len(entries)} Latin sizes, 62 glyphs each, 7 OSD marks, {cursor} bytes, {texture_bytes//1024} KiB A4")

table = (asset / 'index.bin').read_bytes()
assert hashlib.sha256(table).hexdigest() == '968ebf7cf73d5114f53612655d7bd4972a96fdc89b6436e72979667459980892'
index = struct.unpack("<65536H", table)
assert sum(i != 65535 for i in index) == 43676
assert set(index) == set(range(43192)) | {65535}
assert all(index[cp] != 65535 for cp in range(0xac00, 0xd7a4))
for px, digest in digests.items():
    packed = (asset / f"{px}.bcfnt.z").read_bytes()
    assert len(packed) < 1024
    atlas = zlib.decompress(packed)
    assert atlas[:4] == b"CFNT" and struct.unpack_from("<I", atlas, 12)[0] == len(atlas)
    tglp, cwdh, cmap = struct.unpack_from("<3I", atlas, 36)
    cols = 1023 // (px + 1)
    assert atlas[tglp:tglp+2] == bytes([px, px])
    assert struct.unpack_from("<I6HI", atlas, tglp + 4) == (524288, 1, 11, cols, cols, 1024, 1024, 128)
    assert struct.unpack_from("<HH", atlas, cwdh) == (0, cols**2 - 1)
    assert atlas[cmap+12:] == b"\xff" * 131072
    bank = (asset / f"{px}.bin").read_bytes()
    magic, size, count, batch, blocks = struct.unpack_from("<4s4H", bank)
    assert (magic, size, count, batch, blocks) == (b"TSG2", px, 43192, 16, 2700)
    stride = 3 + px*px//2
    offsets = struct.unpack_from(f"<{blocks+1}I", bank, 12)
    assert offsets[0] == 12 + 4*(blocks+1) and offsets[-1] == len(bank)
    blob = bytearray()
    for i, (start, end) in enumerate(zip(offsets, offsets[1:])):
        assert 0 < end-start <= 16*165+64
        stream = zlib.decompressobj()
        records = stream.decompress(bank[start:end])
        assert stream.eof and not stream.unused_data
        assert len(records) == min(batch, count-i*batch)*stride
        blob.extend(records)
    for c in string.ascii_letters + string.digits:
        pos = index[ord(c)] * stride
        metrics = struct.unpack_from("<bBB", blob, pos)
        pixels = bytes(v for b in blob[pos+3:pos+stride] for v in (b & 15, b >> 4))
        assert (*metrics, pixels) == reference[px, ord(c)], (px, c, "Latin metrics or baseline")
    assert hashlib.sha256(blob).hexdigest() == digest
    assert max(blob[1::stride]) <= px
    widths = {}
    for c in set("".join(lines) + "□B05 一起穿过云层Through the clouds"):
        glyph = index[ord(c)]
        assert glyph != 65535, c
        pos = glyph * stride
        assert blob[pos+1] <= px
        assert c.isspace() or any(blob[pos+3:pos+stride]), (px, c)
        widths[c] = blob[pos+2]
    longest = max(sum(widths[c] for c in line) for line in lines)
    assert longest <= 380
    print(f"PASS {px}px, 62 Latin rasters aligned, {blocks} blocks, {len(cues)} cues, longest line {longest}px")
