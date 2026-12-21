from pathlib import Path
import unittest

BOARD = Path(__file__).resolve().parents[2] / "main/boards/anime-companion-s3"


class RamWallpaper(unittest.TestCase):
    def test_no_storage_or_worker(self):
        code = (BOARD / "rgb_wallpaper.h").read_text(encoding="utf-8")
        for token in ["esp_partition", "jpeg_dec", "xTaskCreate", "nvs_", "mmap"]:
            self.assertNotIn(token, code)
        http = (BOARD / "aura_http.cc").read_text(encoding="utf-8")
        self.assertIn('"/aura-rgb565"', http)
        self.assertNotIn("InitStorage(", http)
        self.assertNotIn("RestoreMediaAfterNetworkStart", http)
        display = (BOARD / "avatar_display.cc").read_text(encoding="utf-8")
        self.assertLess(display.index("lv_image_cache_drop(&wallpaper_descriptor_)"),
                        display.index("wallpaper.Release()", display.index("void AvatarDisplay::CloseWallpaper")))
        self.assertNotIn("jpeg_dec", display)
