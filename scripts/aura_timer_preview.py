"""Render timer stills with the firmware's procedural C++ renderer."""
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
