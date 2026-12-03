"""Encode previews from the production RGB565 particle rasterizer."""
import argparse
from pathlib import Path
import subprocess
import tempfile

import numpy as np
from PIL import Image


def make_previews(executable, output):
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        raw = Path(tmp) / "orb.rgb565"
        subprocess.run([executable, raw], check=True)
        frames = []
        with raw.open("rb") as stream:
            while data := stream.read(320 * 480 * 2):
                a = np.frombuffer(data, dtype="<u2").reshape(480, 320)
                rgb = np.stack(((a >> 11) * 255 // 31, ((a >> 5) & 63) * 255 // 63,
                                (a & 31) * 255 // 31), axis=-1)
                frames.append(Image.fromarray(rgb.astype(np.uint8)).quantize(colors=128))
    frames[15].convert("RGB").save(output / "orb-standby.png")
    for name, first, end in (
        ("standby", 0, 30), ("wake-pulse", 30, 57), ("listening", 57, 100),
        ("thinking", 100, 133), ("speaking", 133, 182), ("conversation", 0, 210)
    ):
        frames[first].save(output / f"orb-{name}.gif", save_all=True,
                           append_images=frames[first+1:end], duration=70, loop=0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    make_previews(args.executable, args.output)
