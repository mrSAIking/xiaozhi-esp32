"""Render timer stills and animation with the firmware's procedural C++ renderer."""
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

output = Path(sys.argv[2]).resolve()
output.mkdir(exist_ok=True, parents=True)
with tempfile.TemporaryDirectory() as temp:
    subprocess.run([str(Path(sys.argv[1]).resolve()), temp], check=True)
    for path in Path(temp).glob("timer-*.ppm"):
        with Image.open(path) as im:
            assert im.size == (320, 480)
            im.save(output / (path.stem + ".png"), optimize=True)
    frames = []
    for path in sorted(Path(temp).glob("frame-*.ppm")):
        with Image.open(path) as im:
            frames.append(im.convert("RGB"))
    assert len(frames) == 57
    frames[0].save(output / "timer-countdown.gif", save_all=True, append_images=frames[1:],
                   duration=200, loop=0, optimize=True)
