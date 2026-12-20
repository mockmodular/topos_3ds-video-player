"""Keep the UI independent of playback internals, including indirect includes."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
src = root / "source"
internal = {"frame_backend.h", "playback_session.h", "vid_progress.h", "vid_state.h", "vid_control.h", "vid_pipeline.h", "vid_conveyor.h", "vid_worker.h",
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
    # Check real accesses, not includes, comments or the name of the public header.
    body = re.sub(r"/\*.*?\*/|//[^\n]*|^[ \t]*#include[^\n]*", "", code, flags=re.S | re.M)
    assert not re.search(r"\b(?:Vid_player|vid_player)\b", body), path
    if path.stem != "vid_playback":
        assert not re.search(r"\bpublished_state\b", body), path
    if path.stem not in ("vid_conveyor", "vid_pipeline"):
        assert not re.search(r"\b(?:Vid_channel|Vid_queue_add_control|Vid_tag|Util_queue_\w+)\s*\(", body), path
    if path.parent.name in ("ui", "renderer", "storage", "timing", "app"):
        assert not re.search(r"\bVid_media_info\s*\(", body), path
    if path.parent.name == "renderer":
        assert not re.search(r"\bUtil_decoder_\w+\s*\(", body), path
    if path.stem not in ("vid_media", "vid_backend_config"):
        assert not re.search(r"(?:\.|->)(?:active_audio_track|num_of_video_tracks|num_of_audio_tracks|sub_state)\s*=(?!=)", body), path
    if path.stem not in ("vid_decode", "vid_pump"):
        assert "playback_session.h" not in code, path
    if path.stem not in ("vid_frame_backend", "vid_backend_config"):
        assert not re.search(r"\b(?:vid_select_frame_backend|Vid_backend_select)\s*\(", body), path
    if path.stem == "vid_convert":
        assert not re.search(r"\b(?:Util_converter_|Util_decoder_|Vid_texture_slot|C3D_)", body), path
    assert not re.search(r"(?:\.|->)\s*(?:receive_wait_event|send_wait_event)\b", code), path
assert "extern Vid_player" not in (root / "include/vid_state.h").read_text(encoding="utf8")
assert "const VidMediaInfo *Vid_media_info(void)" in (root / "include/vid_media.h").read_text(encoding="utf8")
print(f"PASS {len(units)} modules, {len(ui)} UI units, state, frame and track ownership")
