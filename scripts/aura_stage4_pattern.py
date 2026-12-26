"""Deterministic PC-only Stage 4 fixture. No serial or device access."""
import argparse
import hashlib
from pathlib import Path
import struct
import zipfile
import zlib


def pixel(x, y):
    if x in (0, 319) or y in (0, 479):
        return 0xffff
    if y < 32 or y >= 448:
        if x < 32:
            return 0xf800 if y < 32 else 0x001f
        if x >= 288:
            return 0x07e0 if y < 32 else 0xffe0
        if y < 32:
            return 0xffff if abs(x-160) <= (y if y < 17 else 3) else 0
        return 0xffff if y % 2 else 0
    if y < 128:
        return (0xffff,0xffe0,0x07ff,0x07e0,0xf81f,0xf800,0x001f,0)[x//40]
    r, g = x*31//319, x*63//319
    if y >= 384:
        return 0xffff if x % 2 else 0
    return (r << 11, g << 5, r, (r << 11) | (g << 5) | r)[(y-128)//64]


def fixture():
    payload = b''.join(struct.pack('<H', pixel(x,y)) for y in range(480) for x in range(320))
    header = struct.pack('<4sHHHHIQI', b'ARV3', 1, 32, 320, 480, len(payload), 1, zlib.crc32(payload))
    crc = zlib.crc32(header)
    return (header + struct.pack('<I4sIQ', crc, b'DONE', crc, 1)).ljust(4096, b'\xff'), payload


def package(path):
    meta, pixels = fixture()
    files = {'1-pixels-0xF41000.bin': pixels, '2-metadata-0xF40000.bin': meta}
    files['SHA256.txt'] = ''.join(f'{hashlib.sha256(v).hexdigest()}  {k}\n' for k,v in files.items()).encode()
    files['README.txt'] = b"""Optional disposable slot A test for Stage 4 only. No firmware inside.
Use only with the verified empty 16 MiB AURA layout and two verified backups.
Stop if storage has changed. Use stable USB power. Keep erase-all OFF.
After confirming the application and empty-storage fallback, use ESPConnect
to program 1-pixels-0xF41000.bin at 0xF41000 and verify first.
Only then program 2-metadata-0xF40000.bin at 0xF40000 and verify.
Never erase the entire chip or use a merged image. Each operation replaces
the addressed sectors. Leave B, spare, NVS and all other addresses untouched.
If interrupted, stop and inspect before retrying. No automatic restoration.
"""
    with zipfile.ZipFile(path, 'w') as archive:
        for name, value in files.items():
            archive.writestr(zipfile.ZipInfo(name), value, compress_type=zipfile.ZIP_DEFLATED)
    print(files['SHA256.txt'].decode(), hashlib.sha256(path.read_bytes()).hexdigest(), path)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('zip', type=Path)
    package(parser.parse_args().zip)
