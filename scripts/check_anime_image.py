"""Verify actual flashed binaries against the decoded partition table and merged image."""
import argparse
import csv
import hashlib
import json
import re
import struct
from build_default_assets import read_assets_entries
from pathlib import Path


def number(value):
    value = value.strip().upper()
    if value.endswith(("K", "M")):
        return int(value[:-1], 0) * {"K": 1024, "M": 1024**2}[value[-1]]
    return int(value, 0)


def check(build, table, hey_aura=False):
    limit = 16 * 1024**2
    slots = {}
    end = 0
    for row in csv.reader(table.read_text().splitlines(), skipinitialspace=True):
        if not row or row[0].startswith("#"):
            continue
        name = row[0].strip()
        start, size = map(number, row[3:5])
        if start < end or start + size > limit:
            raise ValueError(f"Invalid partition {name}")
        slots[name] = (start, size)
        end = start + size

    merged = (build / "merged-binary.bin").read_bytes()
    flashed = json.loads((build / "flasher_args.json").read_text())["flash_files"]
    if len(merged) > limit:
        raise ValueError("Merged firmware exceeds 16 MiB")
    by_offset = {}
    for offset, path in flashed.items():
        start = int(offset, 0)
        data = (build / path).read_bytes()
        if not data or merged[start:start+len(data)] != data:
            raise ValueError(f"Merged firmware is missing {path} at {offset}")
        by_offset[start] = len(data)

    header = Path("main/boards/anime-companion-s3/asset_boundary.h").read_text()
    reserved = int(re.search(r"^#define AURA_FIRMWARE_ASSET_LIMIT (0x[0-9a-f]+)$", header, re.M)[1], 16)
    asset_start, asset_size = slots["assets"]
    user_data_start = asset_start + reserved
    if ((asset_start, asset_size) != (0x920000, 0x6e0000) or reserved % 65536
            or reserved >= asset_size or by_offset[asset_start] > reserved or len(merged) > user_data_start):
        raise ValueError("Firmware assets or merged write overlap reserved user data")
    print(f"- Firmware asset cap: {reserved:,} bytes. Reserved user data at 0x{user_data_start:x}: {asset_size-reserved:,} bytes.")

    asset_path = next(build / path for offset, path in flashed.items()
                      if int(offset, 0) == slots["assets"][0])
    entries = read_assets_entries(asset_path)
    index = json.loads(entries["index.json"][0])
    executable = (build / "xiaozhi.bin").read_bytes()
    linkmap = (build / "xiaozhi.map").read_bytes()
    if b"/aura-media" in executable or any(name in linkmap for name in
                                          (b"saver_store.cc", b"saver_screen.cc", b"MediaScreen")):
        raise ValueError("Removed image screen saver is still linked")
    if hey_aura:
        model_path = Path("main/boards/anime-companion-s3/wake/hey_aura.tflite")
        data = model_path.read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        if len(data) != 62688 or digest != "0455a8fc00babe8555a7918b4052278d52fc9e0a87cddca7267f02262ab02b45":
            raise ValueError("Experimental wake model differs from the supplied original")
        if executable.count(data) != 1 or "srmodels" in index or "srmodels.bin" in entries:
            raise ValueError("Expected only the embedded Hey Aura model")
        print(f"- Embedded Hey Aura TFLite: {len(data):,} bytes, SHA-256 {digest}")
    else:
        bank = entries[index["srmodels"]][0]
        count, = struct.unpack_from("<I", bank)
        name, files = struct.unpack_from("<32sI", bank, 4)
        model = "wn9_heykira_tts3"
        if count != 1 or name.rstrip(b"\0").decode() != model:
            raise ValueError("Expected Hey Kira as the only packed speech model")
        official = Path("managed_components/espressif__esp-sr/model/wakenet_model") / model
        payloads = {}
        for i in range(files):
            label, start, size = struct.unpack_from("<32sII", bank, 40 + 40*i)
            payloads[label.rstrip(b"\0").decode()] = bank[start:start + size]
        if payloads != {f.name: f.read_bytes() for f in official.iterdir() if f.is_file()}:
            raise ValueError("Packed WakeNet data differs from the resolved official model")
        info = payloads["_MODEL_INFO_"].decode().strip()
        if "_Hey Kira_" not in info:
            raise ValueError(f"Unexpected model phrase metadata: {info}")
        print(f"- WakeNet model {model}: {info}, {len(bank):,} bytes packed")
    from pack_anime_assets import bank, foreground
    root = Path("character")
    for phrase in ("ack", "timer_started", "saver_open"):
        audio = Path(f"main/boards/anime-companion-s3/wake/{phrase}.ogg").read_bytes()
        if not audio.startswith(b"OggS") or audio not in executable:
            raise ValueError(f"Missing local voice acknowledgement {phrase}")
    for folder in ("purple", "auron"):
        character = root / folder
        pixels = bank(character / "black")[0] + bank(character / "white")[0]
        body = foreground(character)
        for prefix, expected in ((folder, pixels), (folder + "-body", body)):
            name = prefix + "-" + hashlib.sha256(expected).hexdigest()[:12] + ".bin"
            if entries[name][0] != expected or name.encode() not in executable:
                raise ValueError(f"Missing or mismatched portrait asset {name}")
            print(f"- Verified {name}: {len(expected):,} bytes in assets partition")
    if b"_binary_companion_pixels_bin_start" in linkmap:
        raise ValueError("Retired Classic bank is still linked")
    web = root.parent / "main/boards/anime-companion-s3/web"
    for name in ("aura_portal.html.gz", "aura_zones.json.gz"):
        data = (web / name).read_bytes()
        if data not in executable:
            raise ValueError(f"Missing or stale embedded web asset {name}")
        print(f"- Embedded {name}: {len(data):,} bytes")
    for theme in ("day", "night"):
        data = (web / f"calendar-{theme}.rgb565").read_bytes()
        key = f"calendar-{theme}-{hashlib.sha256(data).hexdigest()[:10]}.bin"
        if len(data) != 320 * 480 * 2 or entries[key][0] != data or key.encode() not in executable:
            raise ValueError(f"Missing or mismatched {theme} calendar artwork")
        if data in executable:
            raise ValueError("Calendar artwork was embedded in the application")
        print(f"- Verified {key}: {len(data):,} bytes in assets partition")
    for name in ("aura_auron.webp", "aura_purple.webp", "aura_orb.webp", "project-aura-logo.png",
                 "calendar-day.png", "calendar-night.png"):
        path = web / name
        data = path.read_bytes()
        key = f"web-{hashlib.sha256(data).hexdigest()[:16]}{path.suffix}"
        if key not in entries or entries[key][0] != data or key.encode() not in executable:
            raise ValueError(f"Missing or stale web image in assets partition: {name}")
        print(f"- Assets partition {name}: {len(data):,} bytes")
    app = by_offset[slots["ota_0"][0]]
    assets = by_offset[slots["assets"][0]]
    for name, used in (("ota_0", app), ("ota_1", app), ("assets", assets)):
        start, size = slots[name]
        if used > size:
            raise ValueError(f"{name} overflow")
        print(f"- {name} at 0x{start:x}: {used:,} / {size:,} bytes, {size-used:,} spare")
    print(f"- Merged image: {len(merged):,} bytes within {limit:,} bytes of flash")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("partitions", type=Path)
    parser.add_argument("--hey-aura", action="store_true")
    args = parser.parse_args()
    check(args.build, args.partitions, args.hey_aura)
