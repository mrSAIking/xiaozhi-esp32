import json
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2] / "character/purple"

class PurpleBankTest(unittest.TestCase):
    def test_facial_states_and_restoration(self):
        for bg in ("black", "white"):
            for view in ("full_body", "half_body"):
                folder = ROOT / bg / view
                spec = json.loads((folder / "manifest.json").read_text())
                base = (folder / spec["base_file"]).read_bytes()
                self.assertEqual(len(base), 320 * 480 * 2)
                self.assertEqual(base[:2], bytes([255 if bg == "white" else 0]) * 2)
                for group, neutral in (("eyes", "open"), ("mouth", "closed")):
                    states = spec["frames"][group]
                    first_body_row = 72 if view == "full_body" else 152
                    data = []
                    for name, patch in states.items():
                        x, y, w, h = (patch[k] for k in ("x", "y", "width", "height"))
                        self.assertLessEqual(y+h, first_body_row)
                        pixels = (folder / patch["file"]).read_bytes()
                        self.assertEqual(len(pixels), w*h*2)
                        data.append(pixels)
                        if name == neutral:
                            self.assertEqual(pixels, b"".join(base[(i*320+x)*2:(i*320+x+w)*2] for i in range(y, y+h)))
                    self.assertEqual(len(set(data)), len(states))
