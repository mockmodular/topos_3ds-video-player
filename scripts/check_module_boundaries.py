"""Keep the UI independent of playback internals, including indirect includes."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
src = root / "source"
internal = {"vid_state.h", "vid_control.h", "vid_pipeline.h", "vid_worker.h",
            "vid_decode.h", "vid_sync.h", "vid_texture.h"}


def check_ui(path, chain):
    if path in chain:
        return
    code = path.read_text(encoding="utf8")
    assert not re.search(r"\bvid_player\s*\.(?!h\")", code), path
    for name in re.findall(r'^\s*#include\s+"(vid[^"]+\.h)"', code, re.M):
        assert name not in internal, " -> ".join(p.name for p in chain + [path, Path(name)])
        check_ui(root / "include" / name, chain + [path])


for pattern in ("panel*", "skin*", "input", "classic*", "watch", "cmd", "seekbar"):
    for path in src.glob("vid_" + pattern + ".c"):
        check_ui(path, [])
for path in src.glob("vid_*.c"):
    code = path.read_text(encoding="utf8")
    if path.stem != "vid_frames":
        assert not re.search(r"(?:\.|->)\s*(next_store_index|next_draw_index|video_buffer_pts)\b", code), path
    if path.stem in ("vid_decode", "vid_worker", "vid_pipeline", "vid_frames", "vid_clock", "vid_sync"):
        assert not re.search(r"\b(?:Vid_panel|VID_PANEL)_|vid_panel\.h", code), path
print("PASS UI dependency graph, frame ownership and decoder/panel isolation")
