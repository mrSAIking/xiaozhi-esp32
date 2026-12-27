"""Stage 2 uses the exact packed Stage 7 layers, on both backgrounds."""
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
BOARD = ROOT/'main/boards/anime-companion-s3'


class LivingAvatarTest(unittest.TestCase):
    def test_fallback(self):
        source = (BOARD/'avatar_display.cc').read_text(encoding='utf8')
        self.assertIn('avatar::kAuronFull + 1', source)
        self.assertIn('living::enabled.load()', source)
        self.assertIn('PurpleTick(now_us', source)
        self.assertNotIn('malloc', (BOARD/'living_avatar.h').read_text())

    @unittest.skipUnless(shutil.which('g++'), 'host C++ tests run in Actions')
    def test_runtime(self):
        with tempfile.TemporaryDirectory() as d:
            subprocess.run([sys.executable, 'scripts/pack_anime_assets.py', 'character', d],
                           cwd=ROOT, check=True)
            exe = pathlib.Path(d)/'living'
            subprocess.run(['g++','-std=c++17','-O2','-fsanitize=address,undefined','-no-pie',
                            '-fno-sanitize-recover=all','-Wall','-Werror','-I',d,'-I',str(BOARD),
                            str(pathlib.Path(__file__).with_name('living_test.cc')), '-o',str(exe)],check=True)
            subprocess.run([str(exe)],cwd=pathlib.Path(d)/'extra',check=True)
            from PIL import Image
            import numpy as np
            folder=ROOT/'previews/living'
            folder.mkdir(parents=True,exist_ok=True)
            for file in (pathlib.Path(d)/'extra').glob('view*.rgb565'):
                v=np.fromfile(file,dtype='<u2').reshape(480,320)
                rgb=np.stack([(v>>11)*255//31,((v>>5)&63)*255//63,(v&31)*255//31],axis=-1)
                Image.fromarray(rgb.astype('uint8')).save(folder/(file.stem+'.png'))
