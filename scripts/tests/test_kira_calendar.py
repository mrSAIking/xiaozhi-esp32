import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / 'main/boards/anime-companion-s3'


class KiraCalendar(unittest.TestCase):
    def test_native_wake_and_calendar_only(self):
        voice = (BOARD / 'aura_voice.cc').read_text(encoding='utf-8')
        self.assertIn('Hey Kira', voice)
        self.assertIn('wn9_heykira_tts3', (ROOT / 'scripts/build.py').read_text(encoding='utf-8'))
        for path in [BOARD / 'aura_voice.h', BOARD / 'timer_render.h',
                     ROOT / 'main/audio/engines/afe_audio_engine.cc', ROOT / 'main/CMakeLists.txt']:
            source = path.read_text(encoding='utf-8').lower()
            for retired in ('hey buddy', 'hey_buddy', 'heybuddy', 'hey_aura.tflite', 'saver_store.cc'):
                self.assertNotIn(retired, source, str(path))
