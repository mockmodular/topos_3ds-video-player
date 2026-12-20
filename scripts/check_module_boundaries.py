"""Keep the UI independent of playback internals, including indirect includes."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
src = root / "source"
internal = {"vid_state.h", "vid_control.h", "vid_pipeline.h", "vid_worker.h",
            "vid_decode.h", "vid_sync.h", "vid_texture.h", "vid_layout.h",
            "vid_media.h", "vid_lifetime.h", "vid_playback.h", "vid_seek_internal.h"}


def check_ui(path, chain):
    if path in chain:
        return
    code = path.read_text(encoding="utf8")
    assert not re.search(r"\bvid_player\s*\.(?!h\")|Vid_channel\(|\bUtil_decoder_", code), path
    for name in re.findall(r'^\s*#include\s+"([^"]+\.h)"', code, re.M):
        assert Path(name).name not in internal, " -> ".join(p.name for p in chain + [path, Path(name)])
        child = path.parent / name
        if not child.exists():
            child = root / "include" / name
        if child.is_file() and (name.startswith("vid") or child.parent == src / "ui"):
            check_ui(child.resolve(), chain + [path])


units = list(src.rglob("vid_*.c"))
ui = [p for p in units if p.parent.name == "ui"]
assert {"vid_input", "vid_panel", "vid_panel_settings_view", "vid_panel_files_view",
        "vid_panel_player_view", "vid_classic", "vid_skin"} <= {p.stem for p in ui}
for path in ui + [src / "storage/vid_watch.c"]:
    check_ui(path, [])
assert not list(src.glob("vid_*.c")), "Assign each source to a module"
for path in units:
    code = path.read_text(encoding="utf8")
    if path.stem != "vid_frames":
        assert not re.search(r"(?:\.|->)\s*(next_store_index|next_draw_index|video_buffer_pts)\b", code), path
    if path.parent.name in ("player", "media", "timing"):
        assert not re.search(r"\b(?:Vid_panel|VID_PANEL)_|vid_(?:panel|seekbar|screen)\.h|system/util/hid\.h", code), path
    if path.parent.name == "timing" or path.stem in ("vid_frames", "vid_display", "vid_playback", "vid_seek_engine"):
        assert "vid_player." not in code, path
    if path.stem != "vid_playback":
        assert not re.search(r"\bpublished_state\b", code), path
    if path.stem not in ("vid_media", "vid_lifecycle"):
        assert not re.search(r"vid_player\.(?:active_audio_track|num_of_video_tracks|num_of_audio_tracks)\s*=(?!=)", code), path
    assert not re.search(r"vid_player\.(?:state|user_playback_paused|large_image|texture_init_free_lock)\b", code), path
print(f"PASS {len(units)} modules, {len(ui)} UI units, state, frame and track ownership")
