"""Verify the browser backup with the firmware parser and preview RGB565 colors."""

from io import BytesIO
from pathlib import Path
import subprocess
import sys

from PIL import Image


path = Path(sys.argv[2]) / "saver-image-encoded.aura"
subprocess.run([sys.argv[1], str(path)], check=True)
blob = path.read_bytes()
with Image.open(BytesIO(blob[20:])) as decoded:
    assert decoded.size == (320, 480)
    rgb = decoded.convert("RGB")
    pixels = rgb.get_flattened_data() if hasattr(rgb, "get_flattened_data") else rgb.getdata()
    out = bytearray()
    for r, g, b in pixels:
        out.extend(((r & 248) | (r >> 5), (g & 252) | (g >> 6), (b & 248) | (b >> 5)))
output = Path(sys.argv[3])
output.mkdir(parents=True, exist_ok=True)
Image.frombytes("RGB", (320, 480), bytes(out)).save(output / "saver-image-tft.png")
print(f"Image: {len(blob):,} bytes, verified backup and simulated 320x480 RGB565 colors")
