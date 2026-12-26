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
        for action in ('strip_start', 'strip_exit'):
            self.assertTrue(action in html, action)
        cc = (BOARD / 'avatar_display.cc').read_text()
        tick = cc[cc.index('void AvatarDisplay::Tick()'):]
        self.assertIn('probe::requested', tick)
        for guard in ('!music::active', '!app.IsListeningStartPending()', 'Phase::Completed',
                      'View::Ai', 'state == kDeviceStateIdle'):
            self.assertIn(guard, tick[:tick.index('ProbeTick();')])
        self.assertIn('lv_obj_invalidate(lv_screen_active())', tick)
        self.assertIn('if (aura::strip_probe::owned)', cc)
        self.assertIn('strip_probe::Cancel()', (BOARD / 'anime_companion.cc').read_text())
        self.assertIn('strip_probe::Cancel()', (ROOT / 'main/application.cc').read_text())
        self.assertIn('xSemaphoreTake(complete_', (BOARD / 'ili9488.cc').read_text())

    @unittest.skipUnless(shutil.which('g++'), 'host compiler required')
    def test_pattern(self):
        with tempfile.TemporaryDirectory() as folder:
            exe = Path(folder) / 'probe'
            subprocess.run(['g++', '-std=c++17', '-O2', '-I', str(BOARD),
                            str(Path(__file__).with_name('strip_probe_test.cc')), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
