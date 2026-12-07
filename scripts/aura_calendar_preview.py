"""Render 320x480 PNGs using the same C++ compositor as the device."""
import subprocess
import sys
import tempfile
from pathlib import Path

from PIL import Image

from aura_calendar_art import WEB

target = Path(sys.argv[2]).resolve()
target.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory() as directory:
    subprocess.run([str(Path(sys.argv[1]).resolve()), str(WEB), directory], check=True)
    for sample in ("day", "night", "six-rows"):
        name = f"calendar-{sample}-preview"
        png = target / f"{name}.png"
        with Image.open(Path(directory) / f"{name}.ppm") as image:
            assert image.size == (320, 480)
            image.save(png, optimize=True)
