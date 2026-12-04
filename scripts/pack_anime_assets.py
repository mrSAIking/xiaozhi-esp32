"""Pack existing little-endian RGB565 files and emit their C++ manifest index."""
import hashlib
import json
import sys
from pathlib import Path


def initializer(values):
    return "{" + ", ".join(map(str, values)) + "}"


def bank(source):
    pixels = bytearray()
    modes = []
    for name in ("full_body", "half_body"):
        folder = source / name
        spec = json.loads((folder / "manifest.json").read_text())
        if (spec["canvas"], spec["pixel_format"], spec["byte_order"]) != ([320, 480], "RGB565", "little"):
            raise ValueError(f"Unsupported pixel layout in {name}")

        def append(filename, rect):
            x, y, w, h = rect
            if not (0 <= x < x+w <= 320 and 0 <= y < y+h <= 480):
                raise ValueError(f"Rectangle outside canvas: {rect}")
            path = folder / filename
            data = path.read_bytes()
            if path.suffix != ".rgb565" or len(data) != w*h*2:
                raise ValueError(f"Invalid RGB565 data: {path}")
            offset = len(pixels)
            pixels.extend(data)
            return offset

        base = append(spec["base_file"], (0, 0, 320, 480))
        fields = [base]
        for group, states in (("eyes", ("open", "half", "closed")),
                              ("mouth", ("closed", "small", "medium", "wide", "round"))):
            offsets = []
            geometry = None
            for state in states:
                f = spec["frames"][group][state]
                rect = tuple(f[k] for k in ("x", "y", "width", "height"))
                if geometry is not None and geometry != rect:
                    raise ValueError(f"Inconsistent {group} rectangle")
                geometry = rect
                offsets.append(append(f["file"], rect))
            fields.extend((initializer(geometry), initializer(offsets)))
        blink = spec["blink"]
        speech = spec["speech"]
        if blink["sequence"] != ["open", "half", "closed", "half", "open"] or (
            speech["states_by_increasing_level"] != ["closed", "small", "medium", "wide"]
        ):
            raise ValueError("Unsupported facial sequence")
        if len(pixels) - base != spec["production_bytes"]:
            raise ValueError(f"Byte count mismatch for {name}")
        fields.extend((initializer(spec["breathing_region_xywh"]), initializer(blink["hold_ms"]),
                       initializer(blink["interval_ms"]), initializer(f"{v}f" for v in speech["thresholds"]),
                       speech["update_ms"]))
        modes.append(initializer(fields))

    return pixels, modes


def foreground(purple):
    chunks = []
    for view, rows in (("full_body",208),("half_body",336)):
        body = (purple/"black"/view/"body.rgba").read_bytes()
        if len(body) != 320*rows*4:
            raise ValueError(f"Invalid Purple foreground size in {view}")
        chunks.append(body)
    return b"".join(chunks)


def pack(source, output):
    pixels, modes = bank(source)
    white, white_modes = bank(source.parent)
    if modes != white_modes:
        raise ValueError("Background banks must share all animation offsets and geometry")
    stride = len(pixels)
    pixels.extend(white)
    output.mkdir(parents=True, exist_ok=True)
    (output / "companion_pixels.bin").write_bytes(pixels)
    purple = source.parent / "purple"
    black, purple_modes = bank(purple / "black")
    light, light_modes = bank(purple / "white")
    if purple_modes != light_modes:
        raise ValueError("Purple background geometry mismatch")
    payload = black + light
    filename = "purple-" + hashlib.sha256(payload).hexdigest()[:12] + ".bin"
    extra = output / "extra"
    extra.mkdir(exist_ok=True)
    (extra / filename).write_bytes(payload)
    body = foreground(purple)
    body_file = "purple-body-" + hashlib.sha256(body).hexdigest()[:12] + ".bin"
    (extra / body_file).write_bytes(body)
    for old in extra.glob("purple-*.bin"):
        if old.name not in (filename,body_file):
            old.unlink()
    modes.extend(purple_modes)
    (output / "companion_index.h").write_text(
        '#pragma once\n#include "avatar_math.h"\nnamespace avatar {\n'
        + f'inline constexpr int background_stride = {stride};\n'
        + f'inline constexpr int purple_stride = {len(black)};\n'
        + f'inline constexpr char purple_file[] = "{filename}";\n'
        + f'inline constexpr char purple_body_file[] = "{body_file}";\n'
        + 'inline constexpr Mode modes[] = {\n' + ',\n'.join(modes) + '\n};\n}\n'
    )

def pack_web(source, output):
    extra = output / "extra"
    files = {"aura_classic.webp": "image/webp", "aura_purple.webp": "image/webp",
             "aura_orb.webp": "image/webp", "project-aura-logo.png": "image/png"}
    for old in extra.glob("web-*"):
        old.unlink()
    rows = []
    for filename, mime in files.items():
        data = (source / filename).read_bytes()
        digest = hashlib.sha256(data).hexdigest()[:16]
        key = f"web-{digest}{Path(filename).suffix}"
        (extra / key).write_bytes(data)
        url = filename.replace("_", "-")
        rows.append(f'    {{"/{url}", "{key}", "{mime}", {len(data)}}},')
    (output / "aura_web_assets.inc").write_text("\n".join(rows) + "\n", encoding="ascii")


if __name__ == "__main__":
    output = Path(sys.argv[2])
    pack(Path(sys.argv[1]), output)
    if len(sys.argv) == 4:
        pack_web(Path(sys.argv[3]), output)
