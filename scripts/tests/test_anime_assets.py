import hashlib
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[2]


class AvatarAssetsTest(unittest.TestCase):
    def test_pack_matches_both_characters_and_backgrounds(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            subprocess.run([sys.executable, str(ROOT / "scripts/pack_anime_assets.py"),
                            str(ROOT / "character"), str(out)], check=True)
            for name in ("purple", "auron"):
                expected = bytearray()
                body = bytearray()
                for bg in ("black", "white"):
                    for mode in ("full_body", "half_body"):
                        directory = ROOT / "character" / name / bg / mode
                        spec = json.loads((directory / "manifest.json").read_text())
                        expected.extend((directory / spec["base_file"]).read_bytes())
                        for group in ("eyes", "mouth"):
                            for frame in spec["frames"][group].values():
                                expected.extend((directory / frame["file"]).read_bytes())
                        if bg == "black":
                            body.extend((directory / "body.rgba").read_bytes())
                for label, payload in ((name, expected), (name + "-body", body)):
                    asset = label + "-" + hashlib.sha256(payload).hexdigest()[:12] + ".bin"
                    self.assertEqual((out / "extra" / asset).read_bytes(), payload)
            self.assertFalse((out / "companion_pixels.bin").exists())

    def test_auron_faces_and_alpha(self):
        root = ROOT / "character" / "auron"
        for view, rows in (("full_body", 280), ("half_body", 480)):
            source = (root / "black" / view / "body.rgba").read_bytes()
            rgba = np.frombuffer(source, dtype=np.uint8).reshape(rows, 320, 4)
            self.assertTrue((rgba[:, :, :3] <= rgba[:, :, 3:]).all())
            self.assertTrue((rgba[:, :5, 3] == 0).all())
            self.assertGreater(np.count_nonzero(rgba[:, :, 3] > 240), 4000)
            for bg, expected_corner in (("black", 0), ("white", 65535)):
                folder = root / bg / view
                spec = json.loads((folder / "manifest.json").read_text())
                base = np.frombuffer((folder / spec["base_file"]).read_bytes(),dtype="<u2").reshape(480, 320)
                self.assertEqual(base[0, 0], expected_corner)
                groups = spec["frames"]
                self.assertLessEqual(groups["eyes"]["open"]["y"] + groups["eyes"]["open"]["height"],
                                     groups["mouth"]["closed"]["y"])
                for group, states in groups.items():
                    patches = []
                    for state in states.values():
                        x, y, w, h = (state[k] for k in ("x","y","width","height"))
                        patch = np.frombuffer((folder / state["file"]).read_bytes(),dtype="<u2").reshape(h,w)
                        patches.append(patch)
                        if len(patches) == 1:
                            np.testing.assert_array_equal(patch, base[y:y+h,x:x+w])
                    self.assertEqual(len({p.tobytes() for p in patches}), len(patches), group)
