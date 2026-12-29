import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
BOARD = ROOT / 'main/boards/anime-companion-s3'


class TransactionTests(unittest.TestCase):
    def test_single_display_router(self):
        for file in ['anime_companion.cc','../../application.cc']:
            self.assertTrue('saver::Request(' in (BOARD/file).read_text(encoding='utf8'), file)
        self.assertFalse('strip_probe::custom' in (BOARD/'aura_http.cc').read_text())
        self.assertTrue('selection_v3' in (BOARD/'saver_settings.cc').read_text())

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
            subprocess.run([str(exe)], input=(ROOT/'scripts/tests/media/blink.aum').read_bytes(),check=True)
            cc = (BOARD / 'aura_http.cc').read_text()
            route = cc[cc.index('namespace image_store {'):cc.index('esp_err_t Api(')]
            # Use the actual URI table, Host gate and binary POST dispatch. Stub only
            # unrelated JSON handlers and the ESP-IDF network/flash interfaces.
            route = (cc[cc.index('int ap_marker'):cc.index('std::string Header(')] +
                     cc[cc.index('bool PortalHost('):cc.index('namespace image_store {')] +
                     route + cc[cc.index('esp_err_t Api('):cc.index('        if (Header(r, "X-Aura-Request")')] +
                     '    } return ESP_FAIL; }\n' +
                     cc[cc.index('esp_err_t Routes('):cc.index('}  // namespace',cc.index('esp_err_t Routes('))])
            harness = pathlib.Path(__file__).with_name('image_route.cc.in').read_text()
            source = pathlib.Path(tmp) / 'route.cc'
            source.write_text(harness.replace('// ROUTE', route))
            subprocess.run(['g++','-std=c++20','-O2','-I',str(BOARD),str(source),'-o',str(exe)],check=True)
            subprocess.run([str(exe)], check=True)
