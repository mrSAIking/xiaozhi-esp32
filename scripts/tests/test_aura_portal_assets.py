import gzip
import json
import re
import unittest
from pathlib import Path
from PIL import Image
import numpy as np

WEB = Path(__file__).resolve().parents[2] / 'main/boards/anime-companion-s3/web'

class AuraPortalAssets(unittest.TestCase):
    def test_embedded_page_matches_source(self):
        self.assertEqual(gzip.decompress((WEB/'aura_portal.html.gz').read_bytes()), (WEB/'portal.html').read_text(encoding='utf-8').encode())

    def test_web_previews_use_separate_transparent_assets(self):
        for character in ("classic", "purple", "orb"):
            with Image.open(WEB / f"aura_{character}.webp") as art:
                self.assertEqual(art.format, "WEBP")
                self.assertGreaterEqual(art.width, 260)
                self.assertGreaterEqual(art.height, 260)
                self.assertEqual(art.mode, "RGBA")
                minimum, maximum = art.getchannel("A").getextrema()
                self.assertEqual(minimum, 0)
                self.assertGreaterEqual(maximum, 250)

    def test_zone_options_match_firmware_and_country_list_is_complete(self):
        options = json.loads(gzip.decompress((WEB / "aura_zones.json.gz").read_bytes()))
        identifiers = [zone for zone, _ in options]
        rules = (WEB.parent / "aura_zones.inc").read_text(encoding="ascii")
        self.assertEqual(identifiers, re.findall(r'\{"([^"]+)", "', rules))
        self.assertGreater(len(identifiers), 500)
        self.assertIn(["Asia/Kolkata", "IN"], options)
        html = (WEB / "portal.html").read_text(encoding="utf-8")
        codes = re.search(r'const isoCodes="([A-Z ]+)"', html)[1].split()
        self.assertEqual(len(set(codes)), 249)
        self.assertTrue({"AU", "GB", "IN", "JP", "US"} <= set(codes))

    def test_project_aura_logo_has_black_matte_removed(self):
        with Image.open(WEB / "project-aura-logo.png") as logo:
            self.assertEqual((logo.format, logo.mode), ("PNG", "RGBA"))
            self.assertGreaterEqual(logo.width, 500)
            self.assertGreater(logo.width / logo.height, 2.8)
            pixels = np.asarray(logo)
            self.assertEqual(int(pixels[0, 0, 3]), 0)
            self.assertGreater(np.sum((pixels[:, :, :3] > 243).all(axis=2) & (pixels[:, :, 3] > 240)), 1000)
            self.assertGreater(np.sum((pixels[:, :, 0] > 170) & (pixels[:, :, 2] > 195) &
                                      (pixels[:, :, 1] < 140) & (pixels[:, :, 3] > 170)), 1000)

    def test_boot_pixels_and_preview_match(self):
        image = np.asarray(Image.open(WEB/'boot-preview.png'), dtype=np.uint16)
        self.assertEqual(image.shape, (480,320,3))
        words = ((image[:,:,0]>>3)<<11) | ((image[:,:,1]>>2)<<5) | (image[:,:,2]>>3)
        self.assertEqual(words.astype('<u2').tobytes(), (WEB/'aura_boot.rgb565').read_bytes())

