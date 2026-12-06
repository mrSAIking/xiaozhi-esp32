"""Register the supplied Auron portrait and build RGB565 facial patches and body textures."""
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops

import prepare_assets as face
from aura_assets import encode
from purple_assets import clean, project

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "auron"
# Portrait view and the tiled canvas rows used by the firmware.
VIEWS = {"full_body": ((-8, -12, 1040, 1560), 280), "half_body": ((238, -12, 548, 822), 480)}
BOXES = {"eyes": (461, 117, 567, 146), "mouth": (492, 167, 541, 196)}
TRACES = [
    [(468, 129, 129, 1.5), (474, 128, 134, 3.5), (481, 128, 138, 4),
     (487, 129, 138, 4.5), (493, 131, 136.5, 4), (500, 135, 135, 1.4)],
    [(529, 134, 134, 1.2), (535, 130, 136, 3.7), (542, 127.7, 137.7, 4.7),
     (549, 127, 137.5, 4.3), (555, 127, 135, 3.5), (562, 128.5, 128.5, 1.5)],
]


def expression(master, rgb, lips, group, state):
    if state == face.STATES[group][0]:
        return master
    l, t, r, b = BOXES[group]
    y, x = np.mgrid[t:b, l:r]
    patch = rgb[t:b, l:r]
    if group == "eyes":
        for side in range(2):
            color, weight = face.eye(rgb, x, y, side, .54 if state == "half" else 1., TRACES)
            patch = face.mix(patch, color, weight)
    else:
        color, weight = face.mouth(lips, (x - 516.1) / .80 + 474.1,
                                   (y - 179.1) / .80 + 214.5, state)
        patch = face.mix(patch, color, weight)
    edit = Image.fromarray(np.rint(np.clip(patch, 0, 255)).astype(np.uint8)).convert("RGBA")
    edit.putalpha(master.getchannel("A").crop(BOXES[group]))
    output = master.copy()
    output.paste(edit, (l, t))
    return output


def body_texture(master, view, bottom):
    x, y, w, h = view
    canvas = Image.new("RGBa", (w, h))
    canvas.paste(master.convert("RGBa"), (-x, -y))
    crop = canvas.resize((320, 480), Image.Resampling.LANCZOS).crop((0, 0, 320, bottom))
    r, g, b, a = crop.split()
    return Image.merge("RGBa", (ImageChops.darker(r, a), ImageChops.darker(g, a),
                               ImageChops.darker(b, a), a)).tobytes()


def build():
    master = clean(Image.open(OUT / "original.png").convert("RGBA"))
    rgb = np.asarray(master.convert("RGB"), dtype=float)
    # Register the existing mouth shader to Auron's narrower neutral lip seam.
    lips = np.asarray(master.convert("RGB").transform(
        (530, 248), Image.Transform.AFFINE,
        (.80, 0, 516.1 - .80 * 474.1, 0, .80, 179.1 - .80 * 214.5),
        Image.Resampling.BICUBIC), dtype=float)
    # Trim isolated low-alpha source speckles from the web crop.
    opaque = master.getchannel("A").point(lambda alpha: 255 if alpha >= 128 else 0).getbbox()
    left, top, right, bottom = opaque
    artwork = master.crop((max(0, left - 12), max(0, top - 8),
                           min(master.width, right + 12), min(master.height, bottom + 8)))
    artwork.thumbnail((514, 920), Image.Resampling.LANCZOS)
    artwork.save(ROOT.parent / "main/boards/anime-companion-s3/web/aura_auron.webp",
                 quality=88, method=6)
    for view_name, (view, bottom) in VIEWS.items():
        for bg in ("black", "white"):
            folder = OUT / bg / view_name
            folder.mkdir(parents=True, exist_ok=True)
            spec = json.loads((ROOT / "purple" / bg / view_name / "manifest.json").read_text())
            spec["master_view_xywh"] = view
            spec["breathing_region_xywh"] = [81, 62, 158, 105] if view_name == "full_body" else [15, 126, 290, 170]
            spec["frames"] = {}
            base = encode(project(master, view, bg))
            (folder / "base.rgb565").write_bytes(base)
            total = len(base)
            x, y, w, h = view
            for group, states in face.STATES.items():
                (folder / group).mkdir(exist_ok=True)
                frames = spec["frames"][group] = {}
                l, t, r, b = BOXES[group]
                box = (int((l - x) * 320 / w) - 3, int((t - y) * 480 / h) - 3,
                       int((r - x) * 320 / w) + 4, int((b - y) * 480 / h) + 4)
                for state in states:
                    patch = project(expression(master, rgb, lips, group, state), view, bg).crop(box)
                    filename = f"{group}/{group}_{state}.rgb565"
                    frames[state] = dict(file=filename, x=box[0], y=box[1], width=patch.width, height=patch.height)
                    data = encode(patch)
                    (folder / filename).write_bytes(data)
                    total += len(data)
            spec["production_bytes"] = total
            (folder / "manifest.json").write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")
            if bg == "black":
                (folder / "body.rgba").write_bytes(body_texture(master, view, bottom))


if __name__ == "__main__":
    build()
