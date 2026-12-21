import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / 'main/boards/anime-companion-s3'


class KiraCalendar(unittest.TestCase):
    def test_native_wake_and_image_isolation(self):
        voice = (BOARD / 'aura_voice.cc').read_text(encoding='utf-8')
        self.assertIn('Hey Kira', voice)
        self.assertIn('wn9_heykira_tts3', (ROOT / 'scripts/build.py').read_text(encoding='utf-8'))
        for path in [BOARD / 'aura_voice.h', BOARD / 'timer_render.h',
                     ROOT / 'main/audio/engines/afe_audio_engine.cc', ROOT / 'main/CMakeLists.txt']:
            source = path.read_text(encoding='utf-8').lower()
            for retired in ('hey buddy', 'hey_buddy', 'heybuddy', 'hey_aura.tflite'):
                self.assertNotIn(retired, source, str(path))

        http = (BOARD / 'aura_http.cc').read_text(encoding='utf-8')
        self.assertIn('StreamImage(', http)
        self.assertNotIn('heap_caps_malloc(size', http)
        self.assertIn('esp_partition_mmap(', (BOARD / 'saver_store.cc').read_text())
        self.assertNotIn('Buffer<uint8_t>', (BOARD / 'saver_screen.cc').read_text())

    def test_voice_upgrade(self):
        import shutil
        from test_aura_transitions import build_and_run, method
        path = 'main/boards/anime-companion-s3/aura_voice.cc'
        source = (ROOT / path).read_text(encoding='utf-8')
        self.assertIn('nvs_set_i32(h, kSettingsKey, value)', source)
        self.assertIn('value{LoadControls()}', source)
        if not (shutil.which('c++') or shutil.which('cl')):
            self.skipTest('requires a host C++ compiler')
        build_and_run(r"""
#include <cassert>
#include <map>
#include <string>
std::map<std::string, int> saved;
struct Settings {
    Settings(const char*) {}
    int GetInt(std::string key, int fallback) {
        return saved.count(key) ? saved.at(key) : fallback;
    }
};
""" + source[source.index("constexpr int defaults"):source.index("int LoadControls()")] +
                      method(path, "int LoadControls()") + r"""
int main() {
    assert(LoadControls() == 13);
    saved["wakenet_v1"] = (6100 << 8) | 13;
    assert(LoadControls() == saved["wakenet_v1"]);
    saved["tflite_v1"] = (8500 << 8) | 3;
    assert(LoadControls() == ((6100 << 8) | 3));
    saved["buddy_v1"] = (7900 << 8) | 2;
    assert(LoadControls() == ((6100 << 8) | 2));
    saved.erase("wakenet_v1");
    assert(LoadControls() == 2);
    saved["kira_v2"] = 0;
    assert(LoadControls() == 0);
}
""")
