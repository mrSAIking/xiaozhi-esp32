"""Export a bounded premultiplied Purple body texture for each display crop."""
import json
from pathlib import Path

from PIL import Image


def build(root):
    master = Image.open(root / "master.png").convert("RGBa")
    for view, top, bottom in (("full_body", 64, 272), ("half_body", 144, 480)):
        folder = root / "black" / view
        x, y, w, h = json.loads((folder / "manifest.json").read_text())["master_view_xywh"]
        canvas = Image.new("RGBa", (w, h))
        canvas.paste(master, (-x, -y))
        body = canvas.resize((320,480), Image.Resampling.LANCZOS).crop((0,top,320,bottom))
        # A premultiplied color channel must never exceed its coverage.
        r, g, b, a = body.split()
        from PIL import ImageChops
        body = Image.merge("RGBa", tuple(ImageChops.darker(channel, a) for channel in (r,g,b)) + (a,))
        (folder/"body.rgba").write_bytes(body.tobytes())


if __name__ == "__main__":
    build(Path(__file__).resolve().parents[1]/"purple")
