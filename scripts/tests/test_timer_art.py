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

    def test_four_and_footer(self):
        import importlib.util
        from PIL import Image
        spec = importlib.util.spec_from_file_location('packer', ROOT / 'scripts/pack_timer.py')
        packer = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(packer)
        four = Image.frombytes('L', (43,60), bytes(packer.glyph(4,None)))
        self.assertLess(four.getpixel((21,23)), 32)  # open counter
        self.assertGreater(four.getpixel((31,49)), 225)
        self.assertGreater(four.getpixel((8,36)), 225)
        with Image.open(packer.SOURCE) as source:
            art = source.convert('RGB').resize((320,480), Image.Resampling.LANCZOS)
        for digit in range(10):
            mask = Image.frombytes('L',(43,60),bytes(packer.glyph(digit, art)))
            left,top,right,bottom = mask.point(lambda x:255 if x>=128 else 0).getbbox()
            self.assertLessEqual(abs(left+right-43), 4, digit)
            self.assertTrue(top<=5 and bottom>=56, digit)
        canvas = Image.new('RGB',(320,480))
        packer.footer(canvas)
        x,y,r,b = canvas.getbbox()
        self.assertTrue(y>=444 and b<=476 and abs(x+r-320)<=2)
