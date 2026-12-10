import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from pack_aura_wake_model import MODEL, pack_model


class AuraWakeBankTest(unittest.TestCase):
    def test_only_esp32s3_slice_and_one_model(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            samples = b"ESP32-S3 PIE"
            info = b"wakenet10_tts4h12q8p1_hey buddy_3_0.588_0.6083\n"
            (path / "wn10_data_p1").write_bytes(samples)
            (path / "_MODEL_INFO_p1").write_bytes(info)
            (path / "wn10_data_p2").write_bytes(b"wrong chip")
            (path / "_MODEL_INFO_p2").write_bytes(b"wrong model metadata")
            bank = pack_model(path)
            count, name, files = struct.unpack_from("<I32sI", bank)
            self.assertEqual((count, name.rstrip(b"\0").decode(), files), (1, MODEL, 2))
            payloads = {}
            for index in range(files):
                label, offset, size = struct.unpack_from("<32sII", bank, 40 + index * 40)
                self.assertGreaterEqual(offset, 120)
                if label.rstrip(b"\0") == b"wn10_data":
                    self.assertEqual(offset % 4, 0)
                payloads[label.rstrip(b"\0").decode()] = bank[offset:offset + size]
            self.assertEqual(payloads, {"wn10_data": samples, "_MODEL_INFO_": info})

    def test_never_falls_back_to_another_chip_or_phrase(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)
            (path / "wn10_data_p2").write_bytes(b"wrong chip")
            (path / "_MODEL_INFO_p1").write_bytes(b"wakenet10_tts4h12q8p1_hey buddy_1")
            with self.assertRaises(FileNotFoundError):
                pack_model(path)
            (path / "wn10_data_p1").write_bytes(b"ESP32-S3 PIE")
            (path / "_MODEL_INFO_p1").write_bytes(b"wakenet10_tts4h12q8p1_wrong phrase_1")
            with self.assertRaises(ValueError):
                pack_model(path)
