"""Render browser-encoded samples through the firmware RGB565 scaler."""

from io import BytesIO
from pathlib import Path
import struct
import subprocess
import sys

from PIL import Image


def render(executable, dashboard, out, kind):
    path = dashboard / f"saver-{kind}-encoded.aura"
    blob = path.read_bytes()
    magic, width, height, fps, count, duration = struct.unpack_from("<4s4HI", blob)
    assert magic == b"AUM1"
    sizes = struct.unpack_from(f"<{count}I", blob, 16)
    offset = 16 + 4 * count
    native = bytearray()
    for size in sizes:
        with Image.open(BytesIO(blob[offset:offset + size])) as decoded:
            assert decoded.size == (width, height)
            rgb = decoded.convert("RGB")
            pixels = rgb.get_flattened_data() if hasattr(rgb, "get_flattened_data") else rgb.getdata()
            for r, g, b in pixels:
                native.extend(struct.pack("<H", (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)))
        offset += size
    assert offset == len(blob)
    result = subprocess.run([executable, str(path), kind], input=native, capture_output=True, check=True).stdout
    length = 320 * 480 * 2
    assert len(result) == length * count
    frames = []
    for start in range(0, len(result), length):
        pixels = bytearray()
        for value, in struct.iter_unpack("<H", result[start:start + length]):
            r, g, b = value >> 11, (value >> 5) & 63, value & 31
            pixels.extend(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))
        frames.append(Image.frombytes("RGB", (320, 480), bytes(pixels)))
    frames[0].save(out / f"saver-{kind}-tft.png")
    if fps:
        frames[0].save(out / "saver-video-tft.gif", save_all=True, append_images=frames[1:],
                       loop=0, duration=round(duration / count))
    print(f"{kind}: {count} frames at {width}x{height}, {len(blob):,} bytes, simulated 320x480 TFT output")


if __name__ == "__main__":
    output = Path(sys.argv[3])
    output.mkdir(parents=True, exist_ok=True)
    for mode in ("image", "video"):
        render(sys.argv[1], Path(sys.argv[2]), output, mode)
