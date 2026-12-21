import unittest
import subprocess
import tempfile
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

class TimerArt(unittest.TestCase):
    def test_pack(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'timer_art.h'
            subprocess.run([sys.executable, str(ROOT / 'scripts/pack_timer.py'), str(path)], check=True)
            self.assertIn('background[153600]', path.read_text())
            self.assertIn('glyphs[11][2580]', path.read_text())
