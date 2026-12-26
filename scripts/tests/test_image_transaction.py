import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
BOARD = ROOT / 'main/boards/anime-companion-s3'


class TransactionTests(unittest.TestCase):
    def test_bounded_backend(self):
        source = (BOARD / 'image_transaction.h').read_text()
        self.assertIn('Reader', source)
        self.assertNotIn('malloc', source)

    @unittest.skipUnless(shutil.which('g++'), 'requires host compiler')
    def test_power_cuts(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = pathlib.Path(tmp) / 'transaction'
            subprocess.run(['g++','-std=c++17','-Wall','-Werror','-O2','-I',str(BOARD),
                            str(pathlib.Path(__file__).with_name('image_transaction_test.cc')),
                            '-o',str(exe)],check=True)
            subprocess.run([str(exe)], check=True)

