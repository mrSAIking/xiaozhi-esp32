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

    def test_logo_matte(self):
        import struct
        data = (ROOT / 'character/music/player.bin').read_bytes()
        offset = struct.unpack_from('<I', data, 12)[0]
        tile = struct.unpack_from('<6348H', data, offset)
        self.assertEqual(tile[0], 0x0822)
        from PIL import Image
        with Image.open(BOARD / 'web/project-aura-logo.png') as logo:
            rgba = logo.resize((138, 46), Image.Resampling.LANCZOS)
        matte = Image.new('RGBA', rgba.size, (10, 6, 18, 255))
        expected = Image.alpha_composite(matte, rgba).convert('RGB')
        self.assertEqual(tile, tuple((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3)
                                     for r, g, b in zip(*[c.tobytes() for c in expected.split()])))

    def test_temporary_pressure_can_recover(self):
        source = (BOARD / 'music_disc.h').read_text()
        self.assertNotIn('if (!headroom) frozen_=true', source)
        self.assertNotIn('++stalls_', source)

    def test_music_listening_path(self):
        worker = (BOARD / 'aura_music.cc').read_text()
        app = (ROOT / 'main/application.cc').read_text()
        self.assertIn('audio().SpeakerDrained()', worker)
        self.assertIn('app.ListenAfterMusic()', worker)
        handoff = app.split('void Application::ListenAfterMusic()')[1].split('\n}')[0]
        self.assertIn('ContinueOpenAudioChannel(GetDefaultListeningMode())', handoff)
        self.assertIn('audio_service_.EnableVoiceProcessing(true)', app)
        self.assertIn('kListeningModeAutoStop', app)
        self.assertIn('audio.IsAudioProcessorRunning()', (BOARD / 'avatar_display.cc').read_text())

    def test_disc_and_volume_refresh_are_independent(self):
        src = (BOARD / 'avatar_display.cc').read_text()
        tick = src.split('void AvatarDisplay::PlayerTick(')[1]
        self.assertLess(tick.index('output_volume()'), tick.index('ms < player_next_'))
        self.assertIn('player_ui_.UpdateVolume(', tick)
        self.assertIn('player_spi_us_', src)
        self.assertIn('player_interval_min_', src)

    def test_only_small_highlights_move(self):
        src = (BOARD / 'music_disc.h').read_text()
        self.assertNotIn('Rotate(', src)
        self.assertNotIn('DiscBands(', src)
        self.assertIn('if (first) DrawDisc(', src)
        self.assertIn('MoveHighlights(', src)
        move = src.split('void MoveHighlights(')[1].split('inline int Progress')[0]
        self.assertNotIn('fill_n', move)
        self.assertNotIn('memset', move)
        self.assertIn('Asset(data, 0)', move)
