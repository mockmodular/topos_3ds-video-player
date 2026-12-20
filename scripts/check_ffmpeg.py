"""Compare ARM playback symbols to the 0.12.4.1 decoder/demuxer baseline."""
from pathlib import Path
import os
import re
import shutil
import subprocess

here = Path(__file__).resolve().parent
lib = here.parent / 'library' / 'lib'
nm = shutil.which('arm-none-eabi-nm')
if not nm:
    arm = Path(os.environ.get('DEVKITARM', '/opt/devkitpro/devkitARM'))
    nm = shutil.which('arm-none-eabi-nm', path=str(arm / 'bin'))
if not nm:
    raise SystemExit("Set DEVKITARM or add arm-none-eabi-nm to PATH")
symbols = subprocess.check_output([nm, '--defined-only', lib / 'libavcodec.a',
                                   lib / 'libavformat.a'], text=True)
found = set(re.findall(r'\bff_\w+_(?:decoder|demuxer|protocol|parser|encoder|muxer)\b', symbols))
expected = set((here / 'ffmpeg_playback.txt').read_text(encoding='ascii').splitlines())
if found != expected:
    raise SystemExit(f'Missing {sorted(expected - found)}, unexpected {sorted(found - expected)}')
print(f'PASS {len(found)} playback symbols, no encoder or muxer registrations')
