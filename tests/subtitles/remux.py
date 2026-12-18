"""Build both four-track fixtures from the original trailers, without transcoding."""
from pathlib import Path
import subprocess

here = Path(__file__).resolve().parent
root = here.parents[1]
tracks = [
    ("Avatar-MPEG2.effect.ass", "eng", "A ASS"),
    ("Avatar-H264.ass", "SdF-~GS3Fweg_Ab!9.X?", "B ASS"),
    ("Avatar-MPEG2.srt", "zho", "C SRT"),
    ("Avatar-H264.simple.srt", "jpn", "D SRT"),
]
for source, output in [
    ("AvatarFireAsh_trailter_h264.mkv", "Avatar-H264.mkv"),
    ("AvatarFireAsh_trailer_mpeg2.mkv", "Avatar-MPEG2.mkv"),
]:
    cmd = ["ffmpeg", "-v", "error", "-n", "-i", root / source]
    for filename, _, _ in tracks:
        cmd.extend(["-i", here / filename])
    cmd.extend(["-map", "0"])
    for i, (_, language, title) in enumerate(tracks):
        cmd.extend(["-map", f"{i + 1}:s", f"-metadata:s:s:{i}", f"language={language}",
                    f"-metadata:s:s:{i}", f"title={title}"])
    subprocess.run(cmd + ["-c", "copy", here / output], check=True)
