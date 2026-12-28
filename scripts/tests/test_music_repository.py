import gzip
import unittest
from pathlib import Path

BOARD = Path(__file__).resolve().parents[2] / 'main/boards/anime-companion-s3'


class MusicRepository(unittest.TestCase):
    def test_hotspot_uses_repository(self):
        html = gzip.decompress((BOARD/'web/aura_portal.html.gz').read_bytes()).decode()
        self.assertIn("GitHub Repository URL", html)
        self.assertNotIn("songs.json", html)
        self.assertNotIn("music_refresh", html)

    def test_title_only_and_late_duration(self):
        renderer = (BOARD/'music_disc.h').read_text(encoding="utf-8")
        self.assertNotIn("song.artist", renderer)
        self.assertIn("duration_!=song.duration", renderer)

    def test_stream_and_discovery_separate(self):
        stream = (BOARD/'music_stream.cc').read_text(encoding="utf-8")
        self.assertIn("If-None-Match", stream)
        self.assertIn("Retry-After", stream)
        self.assertIn("esp_mp3_dec_decode", stream)
        self.assertNotIn("Manifest(", stream)
