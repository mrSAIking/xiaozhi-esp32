"""Pack the official ESP32-S3 Hey Buddy model for the native ESP-SR loader."""
import argparse
import struct
from pathlib import Path

MODEL = "wn10_en_heybuddy"


def pack_model(directory):
    # Espressif ships two PIE variants. Only p1 is compatible with ESP32-S3.
    model = (directory / "wn10_data_p1").read_bytes()
    info = (directory / "_MODEL_INFO_p1").read_bytes()
    if not model or not info.startswith(b"wakenet10_tts4h12q8p1_hey buddy_"):
        raise ValueError("Expected Espressif's Hey Buddy WakeNet10 model for ESP32-S3")
    payloads = ((b"wn10_data", model), (b"_MODEL_INFO_", info))
    header = struct.pack("<I32sI", 1, MODEL.encode(), len(payloads))
    offset = len(header) + len(payloads) * struct.calcsize("<32sII")
    for name, data in payloads:
        header += struct.pack("<32sII", name, offset, len(data))
        offset += len(data)
    return header + model + info


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model_directory", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_bytes(pack_model(args.model_directory))
