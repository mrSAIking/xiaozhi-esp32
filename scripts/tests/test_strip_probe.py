import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / 'main/boards/anime-companion-s3'


class StripProbe(unittest.TestCase):
    def test_ownership(self):
        html = (BOARD / 'web/portal.html').read_text(encoding='utf8')
        http = (BOARD / 'aura_http.cc').read_text()
        for action in ('strip_start', 'strip_exit', 'strip_flash', 'saver_show'):
            self.assertNotIn(action, html)
            self.assertNotIn('"'+action+'"', http)
        for control in ('saverApply','imageCheck','saverSave','imageUpload','musicRefresh','saverKind','stripStart'):
            self.assertNotIn(f'"{control}"', html)
        self.assertIn('id="modeCalendar"',html)
        self.assertIn('id="modeImage"',html)
        cc = (BOARD / 'avatar_display.cc').read_text()
        tick = cc[cc.index('void AvatarDisplay::Tick()'):]
        self.assertIn('probe::requested', tick)
        for guard in ('!music::active', '!app.IsListeningStartPending()', 'Phase::Completed',
                      'View::Ai', 'state == kDeviceStateIdle'):
            self.assertIn(guard, tick[:tick.index('ProbeTick();')])
        self.assertTrue('lv_screen_load(avatar_screen_)' in tick[:tick.index('probe::owned = false')])
        self.assertTrue('lv_screen_active() == avatar->probe_screen_' in cc)
        event = (ROOT / 'main/application.cc').read_text().split('callbacks.on_wake_word_detected =')[1]
        self.assertTrue('strip_probe::Cancel()' in event.split('xEventGroupSetBits')[0])
        board = (BOARD / 'anime_companion.cc').read_text()
        self.assertTrue('boot_.OnPressUp(' in board and 'boot_key.Sample(!gpio_get_level(pins::boot)' in board)
        self.assertIn('strip_probe::Cancel()', board)
        self.assertIn('strip_probe::Cancel()', (ROOT / 'main/application.cc').read_text())
        self.assertIn('xSemaphoreTake(complete_', (BOARD / 'ili9488.cc').read_text())

    @unittest.skipUnless(shutil.which('g++'), 'host compiler required')
    def test_pattern(self):
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder) / 'probe'
            subprocess.run(['g++', '-std=c++17', '-O2', '-I', str(BOARD),
                            str(Path(__file__).with_name('strip_probe_test.cc')), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
