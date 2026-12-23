import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / 'main/boards/anime-companion-s3'


class MusicRender(unittest.TestCase):
    def test_packed_art(self):
        data = (ROOT / 'character/music/player.bin').read_bytes()
        self.assertLess(len(data), 180 * 1024)
        self.assertTrue(data.startswith(b'AURAMUS1'))

    def test_existing_surface_and_player_lifecycle(self):
        source = (BOARD / 'avatar_display.cc').read_text()
        player = source.split('void AvatarDisplay::PlayerTick(')[1]
        self.assertIn('music::Player()', player)
        self.assertIn('player_ui_.Draw(frame_', player)
        self.assertNotIn('heap_caps_aligned_alloc', player)
        self.assertIn('player_ui_.Reset()', source)
        self.assertNotIn('flare_[', source)
        self.assertIn('output_volume()', player)
        self.assertIn('lv_obj_invalidate_area', player)

    def test_music_interruption_routes(self):
        wake = (ROOT / 'main/application.cc').read_text().split(
            'void Application::HandleWakeWordDetectedEvent()')[1].split('\n}')[0]
        boot = (BOARD / 'anime_companion.cc').read_text().split(
            'boot_.OnPressDown(')[1].split('boot_.OnClick')[0]
        self.assertIn('music::Stop()', wake)
        self.assertIn('music::Stop()', boot)

    def test_player_uses_speaker_clock(self):
        source = (BOARD / 'aura_music.cc').read_text()
        self.assertIn('audio().MusicTimeMs()', source)
        self.assertIn('play_id', source.split('View Player()')[1].split('}')[0])
