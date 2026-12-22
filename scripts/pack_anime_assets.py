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


def foreground(source):
    chunks = []
    rows = (280, 480) if source.name == "auron" else (208, 336)
    for view, count in zip(("full_body", "half_body"), rows):
        body = (source / "black" / view / "body.rgba").read_bytes()
        if len(body) != 320 * count * 4:
            raise ValueError(f"Invalid foreground size in {source.name}/{view}")
        chunks.append(body)
    return b"".join(chunks)


def pack(source, output):
    extra = output / "extra"
    extra.mkdir(parents=True, exist_ok=True)
    modes = ["{}", "{}"]  # Reserve legacy mode indices used by the pose tests.
    banks = []
    keep = set()
    for folder in ("purple", "auron"):
        root = source / folder
        black, black_modes = bank(root / "black")
        white, white_modes = bank(root / "white")
        if black_modes != white_modes:
            raise ValueError(f"Background geometry mismatch for {folder}")
        payload = black + white
        body = foreground(root)
        name = f"{folder}-{hashlib.sha256(payload).hexdigest()[:12]}.bin"
        body_name = f"{folder}-body-{hashlib.sha256(body).hexdigest()[:12]}.bin"
        (extra / name).write_bytes(payload)
        (extra / body_name).write_bytes(body)
        keep.update((name, body_name))
        modes.extend(black_modes)
        banks.append(f'    {{"{name}", "{body_name}", {len(black)}}}')
    for folder in ("purple", "auron"):
        for old in extra.glob(f"{folder}-*.bin"):
            if old.name not in keep:
                old.unlink()
    (output / "companion_index.h").write_text(
        '#pragma once\n#include "avatar_math.h"\nnamespace avatar {\n'
        + 'struct CharacterBank { const char* pixels; const char* body; int stride; };\n'
        + 'inline constexpr CharacterBank banks[] = {\n' + ',\n'.join(banks) + '\n};\n'
        + 'inline constexpr Mode modes[] = {\n' + ',\n'.join(modes) + '\n};\n}\n',
        encoding="ascii")


def pack_web(source, output):
    extra = output / "extra"
    # Offline timer sound shares the assets partition, never a web route.
    alarm = (source.parent / "wake/timer.pcm").read_bytes()
    if len(alarm) != 80248:
        raise ValueError("Invalid 24 kHz timer PCM length")
    (extra / "timer.pcm").write_bytes(alarm)
    files = {"aura_auron.webp": "image/webp", "aura_purple.webp": "image/webp",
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

    for old in extra.glob("calendar-*.bin"):
        old.unlink()
    backgrounds = []
    for theme in ("day", "night"):
        data = (source / f"calendar-{theme}.rgb565").read_bytes()
        if len(data) != 320 * 480 * 2:
            raise ValueError(f"Invalid {theme} calendar background")
        digest = hashlib.sha256(data).hexdigest()[:10]
        key = f"calendar-{theme}-{digest}.bin"
        (extra / key).write_bytes(data)
        rows.append(f'    {{"/calendar-{theme}.rgb565", "{key}", "application/octet-stream", {len(data)}}},')
        backgrounds.append(f'    "{key}",')
    (output / "aura_web_assets.inc").write_text("\n".join(rows) + "\n", encoding="ascii")
    (output / "calendar_assets.inc").write_text("\n".join(backgrounds) + "\n", encoding="ascii")


if __name__ == "__main__":
    output = Path(sys.argv[2])
    pack(Path(sys.argv[1]), output)
    if len(sys.argv) == 4:
        pack_web(Path(sys.argv[3]), output)
