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

    def test_public_configuration_and_recovery(self):
        code = (BOARD/'music_catalog.h').read_text()
        http = (BOARD/'aura_http.cc').read_text()
        stream = (BOARD/'music_stream.cc').read_text()
        self.assertNotIn("mrSAIking",code)
        self.assertNotIn("/git/trees/main",stream)
        self.assertIn("Content-Range",stream)
        self.assertNotIn("aura-control",http)
        self.assertNotIn('"music_list"',http)
        self.assertNotIn('mrSAIking',gzip.decompress((BOARD/'web/aura_portal.html.gz').read_bytes()).decode())

    def test_mpeg_frame_scratch_is_outside_task_stack(self):
        stream = (BOARD/'music_stream.cc').read_text(encoding='utf8')
        self.assertIn('heap_caps_malloc(capacity + frame_capacity, MALLOC_CAP_SPIRAM', stream)
        self.assertIn('storage.get() + capacity', stream)
        self.assertIn('bytes > int(frame_capacity)', stream)

    def test_release_logging(self):
        for path,tokens in {
            'application.cc':['"<< %s"', '">> %s"', 'Received custom message: %s'],
            'mcp_tools.cc':['Snapshot screen result: %s','upgrade from URL: %s','bytes to %s'],
            'assets.cc':['assets from %s'],
            'protocols/websocket_protocol.cc':['Failed to send text: %s']
        }.items():
            source=(BOARD.parents[1]/path).read_text(encoding='utf-8')
            for token in tokens:
                self.assertNotIn(token,source)

    def test_catalog_recovery_is_on_existing_clock(self):
        app=(BOARD.parents[1]/'application.cc').read_text(encoding='utf8')
        self.assertIn('aura::PollMusic()',app.split('if (bits & MAIN_EVENT_CLOCK_TICK)')[1])
        http=(BOARD/'aura_http.cc').read_text()
        self.assertIn('mode==WIFI_MODE_STA',http)
        self.assertIn('IsConnected()',http)
        self.assertNotIn('music_play',http)
        self.assertNotIn('music_stop',http)
        self.assertNotIn('timer::Command',http)
        self.assertNotIn('timer::AddStatus',http)
        self.assertNotIn('options_v1',(BOARD/'aura_timer.cc').read_text())
        self.assertIn('audio_queue_cv_.wait_for', (BOARD.parents[1]/'audio/audio_service.cc').read_text())
