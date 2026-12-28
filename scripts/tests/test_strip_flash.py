import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest
import struct
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[2]
BOARD = ROOT / 'main/boards/anime-companion-s3'
sys.path.insert(0, str(ROOT / 'scripts'))
from aura_stage4_pattern import fixture


class FlashProbe(unittest.TestCase):
    def test_package(self):
        meta, pixels = fixture()
        self.assertEqual((len(meta), len(pixels)), (4096, 307200))
        self.assertEqual(struct.unpack_from('<4sHHHHIQI', meta),
                         (b'ARV3', 1, 32, 320, 480, 307200, 1, zlib.crc32(pixels)))
        self.assertEqual(struct.unpack_from('<I4sIQ', meta, 28),
                         (zlib.crc32(meta[:28]), b'DONE', zlib.crc32(meta[:28]), 1))
        self.assertEqual(meta[48:], bytes([255])*4048)
        self.assertEqual(pixels[642:644], bytes([0,248]))

    def test_lazy_read_only(self):
        cc = (BOARD/'avatar_display.cc').read_text()
        start = cc.index('void AvatarDisplay::ProbeTick()')
        end = cc.index('void AvatarDisplay::Tick()')
        for name in ('esp_partition_find_first(', 'esp_partition_read('):
            self.assertIn(name, cc[start:end])
            self.assertNotIn(name, cc[:start]+cc[end:])
        for name in ('esp_partition_write', 'esp_partition_erase', 'heap_caps_malloc', 'xTaskCreate'):
            self.assertNotIn(name, cc[start:end])
        self.assertNotIn('saver_show', (BOARD/'web/portal.html').read_text(encoding='utf-8'))

    @unittest.skipUnless(shutil.which('g++'), 'host compiler required')
    def test_saver_controller(self):
        tests = pathlib.Path(__file__).parent
        impl = (BOARD/'saver_settings.cc').read_text()
        impl = impl[impl.index('namespace aura::saver {'):]
        harness = (tests/'saver_session.cc.in').read_text()
        with tempfile.TemporaryDirectory() as tmp:
            source = pathlib.Path(tmp)/'saver.cc'
            source.write_text(harness.replace('// CONTROLLER', impl))
            exe = pathlib.Path(tmp)/'controller'
            subprocess.run(['g++','-O2','-std=c++20','-I',str(BOARD),str(source),'-o',str(exe)],check=True)
            subprocess.run([str(exe)], input=b''.join(fixture()), check=True)

    @unittest.skipUnless(shutil.which('g++'), 'host compiler required')
    def test_flash(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = pathlib.Path(tmp)/'reader'
            subprocess.run(['g++','-O2','-std=c++17','-Wall','-Werror','-I',str(BOARD),
                            str(pathlib.Path(__file__).with_name('strip_flash_test.cc')),
                            '-o',str(exe)],check=True)
            subprocess.run([str(exe)], input=b''.join(fixture()), check=True)
            cc = (BOARD/'avatar_display.cc').read_text()
            tick = cc.split('void AvatarDisplay::Tick() {')[1]
            handoff = tick[tick.index('namespace probe ='):tick.index('if (screen != avatar::Screen::Visual')]
            render = cc[cc.index('void AvatarDisplay::ProbeTick()'):cc.index('void AvatarDisplay::Tick()')]
            harness = pathlib.Path(__file__).with_name('strip_session.cc.in').read_text()
            source = pathlib.Path(tmp)/'session.cc'
            source.write_text(harness.replace('// HANDOFF', handoff).replace('// RENDER', render))
            subprocess.run(['g++','-O2','-std=c++17','-I',str(BOARD),str(source),'-o',str(exe)],check=True)
            clip = (ROOT/'scripts/tests/media/blink.aum').read_bytes()
            hdr = struct.pack('<4sHHHHIQI', b'ARV3', 2, 32, 320, 480, len(clip), 2, zlib.crc32(clip))
            meta = hdr + struct.pack('<I4sIQ', zlib.crc32(hdr), b'DONE', zlib.crc32(hdr), 2)
            animated = meta.ljust(4096,b'\xff')+clip
            subprocess.run([str(exe)], input=b''.join(fixture())+animated.ljust(311296,b'\xff'), check=True)
