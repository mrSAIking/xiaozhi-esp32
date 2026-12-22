"""Exercise real Calendar Showcase storage and screen code with platform doubles."""
import json
import os
import re
import shlex
import shutil
import subprocess
import tempfile
import sys
import unittest
from pathlib import Path

from test_startup_wake_word_hint import definition

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "main/boards/anime-companion-s3"


class CalendarIntegration(unittest.TestCase):
    def test_wake_event_leaves_calendar_before_opening_conversation(self):
        source = (ROOT / "main/application.cc").read_text(encoding="utf-8")
        invoke = definition(source, "void Application::BeginWakeWordInvoke(")
        self.assertLess(invoke.index("aura::timer::OnWake()"), invoke.index("SetDeviceState(kDeviceStateConnecting)"))
        buttons = (BOARD / "anime_companion.cc").read_text(encoding="utf-8")
        self.assertIn("aura::calendar::NextPress(", definition(buttons, "void PollButtons()"))
        tick = definition((BOARD / "avatar_display.cc").read_text(encoding="utf-8"),
                          "void AvatarDisplay::Tick()")
        self.assertLess(tick.index("calendar_.Close"), tick.index("PlayerTick(ms)"))
        self.assertLess(tick.index("calendar_.Tick(ms)"), tick.index("avatar::ResolveCharacterMode(character)"))

    def test_browser_design_uses_the_shared_geometry_and_bitmap_fonts(self):
        design = json.loads((ROOT / "character/calendar/design.json").read_text(encoding="utf-8"))
        browser = (BOARD / "web/portal.html").read_text(encoding="utf-8")
        self.assertEqual(json.loads(re.search(r"const calendarDesign = (.*);", browser)[1]), design)
        self.assertEqual(len(design["digits"]), 11)
        self.assertEqual(design["rows"], 6)
        self.assertNotIn('data-page="timer"', browser)
        self.assertNotIn('timerStart', browser)
        self.assertNotIn('kDot', (BOARD / 'timer_render.h').read_text())
        self.assertIn('calendar-night.rgb565', browser)

    def test_memory_failures_dirty_regions_and_nvs(self):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or not shutil.which(compiler[0]):
            self.skipTest("requires a host C++17 compiler")
        msvc = Path(compiler[0]).stem.lower() == "cl"
        with tempfile.TemporaryDirectory() as path:
            build = Path(path)
            subprocess.run([sys.executable, str(ROOT / "scripts/pack_timer.py"),
                            str(build / "timer_art.h")], check=True)
            for name in ("calendar_settings.cc", "calendar_screen.cc", "timer_screen.cc"):
                shutil.copyfile(BOARD / name, build / name)
            for name in ("lvgl.h", "assets.h", "aura_service.h", "nvs.h", "cJSON.h",
                         "esp_heap_caps.h", "esp_timer.h", "esp_log.h", "src/misc/cache/instance/lv_image_cache.h"):
                dest = build / name
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_text('#include "calendar_mocks.h"\n')
            (build / "calendar_assets.inc").write_text('"calendar-day",\n"calendar-night",\n')
            driver = Path(__file__).parent / "aura_calendar_integration.cc"
            output = build / "calendar_integration.exe"
            includes = [BOARD, build, driver.parent]
            if msvc:
                flags = ["/nologo", "/std:c++17", "/EHsc", *["/I"+str(p) for p in includes],
                         "/Fe"+str(output)]
            else:
                flags = ["-std=c++17", "-pthread", *["-I"+str(p) for p in includes], "-o", str(output)]
            sources = [driver, build / "calendar_settings.cc", build / "calendar_screen.cc",
                       build / "timer_screen.cc"]
            compiled = subprocess.run(compiler + flags + [str(p) for p in sources], cwd=build,
                                      capture_output=True, text=True)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(output)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
