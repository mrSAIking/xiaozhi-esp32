"""Guard the actual LVGL startup path against raw NVS mode indexes."""

import os
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from test_startup_wake_word_hint import definition

ROOT = Path(__file__).resolve().parents[2]
BOARD = ROOT / "main/boards/anime-companion-s3"
DISPLAY = BOARD / "avatar_display.cc"


class AvatarStartupTests(unittest.TestCase):
    def test_setup_resolves_saved_visual_without_loading_character_assets(self):
        setup = definition(DISPLAY.read_text(encoding="utf-8"), "void AvatarDisplay::SetupUI()")
        self.assertNotIn("LoadMode(", setup, "SetupUI loaded raw NVS mode 0 or 1")
        self.assertIn("RequestedCharacter()", setup)
        self.assertNotIn("Assets::GetInstance()", setup)
        self.assertNotIn("kFrameBytes, MALLOC_CAP", setup)

    def test_runtime_uses_same_resolution_after_screen_transitions(self):
        tick = definition(DISPLAY.read_text(encoding="utf-8"), "void AvatarDisplay::Tick()")
        self.assertIn("RequestedCharacter()", tick)
        self.assertIn("TryCharacter(", tick)
        self.assertNotIn("requested_mode_", tick)

    def test_optional_work_does_not_gate_network_startup_or_boot_presentation(self):
        board = (BOARD / "anime_companion.cc").read_text(encoding="utf-8")
        start = definition(board, "void StartNetwork() override")
        self.assertNotIn("InitStorage(", board)
        self.assertLess(start.index("WifiBoard::StartNetwork()"), start.index("RestoreMediaAfterNetworkStart()"))
        control = definition((BOARD / "aura_http.cc").read_text(encoding="utf-8"), "void Manage(void*)")
        self.assertLess(control.index("restore_media.exchange(false)"), control.index("InitStorage()"))
        self.assertLess(control.index("state == kDeviceStateIdle && standby_reached.load()"),
                        control.index("restore_media.exchange(false)"))
        self.assertIn("state == kDeviceStateWifiConfiguring", control)
        app = (ROOT / "main/application.cc").read_text(encoding="utf-8")
        self.assertLess(app.index('Standby entered; Hey Kira monitoring'),
                        app.index("aura::AllowMediaRestoreAfterStandby()"))
        self.assertNotIn("RetireLegacyClip", control)
        tick = definition(DISPLAY.read_text(encoding="utf-8"), "void AvatarDisplay::Tick()")
        self.assertLess(tick.index("avatar::StartupScreen("), tick.index("aura::timer::Status()"))
        self.assertLess(tick.index("avatar::StartupScreen("), tick.index("media_.Tick(revision)"))
        image = tick[tick.index("    if (media) {"):tick.index("    if (view == View::Calendar) {")]
        self.assertLess(image.index("ReleaseFramebuffer()"), image.index("media_.Tick(revision)"))
        self.assertNotIn("AssetState::Ready", image)


    def test_execute_startup_selection_and_framebuffer_allocation(self):
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler or not shutil.which(compiler[0]):
            self.skipTest("requires a host C++17 compiler")
        msvc = Path(compiler[0]).stem.lower() == "cl"
        source = DISPLAY.read_text(encoding="utf-8")
        setup = definition(source, "void AvatarDisplay::SetupUI()")
        selection = setup[setup.index("    const auto request = RequestedCharacter();"):
                          setup.index("    lv_screen_load(boot_screen_);")]
        methods = "\n".join(definition(source, signature) for signature in (
            "avatar::CharacterRequest AvatarDisplay::RequestedCharacter()",
            "bool AvatarDisplay::EnsureFramebuffer()",
        ))
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            subprocess.run([sys.executable, str(ROOT / "scripts/pack_anime_assets.py"),
                            str(ROOT / "character"), str(build), str(BOARD / "web")], check=True)
            harness = (Path(__file__).parent / "avatar_startup_test.cc").read_text(encoding="utf-8")
            entry = build / "avatar_startup.cc"
            entry.write_text(harness.replace("// STARTUP_SELECTION", selection)
                             .replace("// DISPLAY_METHODS", methods), encoding="utf-8")
            include = [str(BOARD), str(build), str(ROOT / "main")]
            output = build / "avatar_startup.exe"
            if msvc:
                flags = ["/nologo", "/std:c++17", "/EHsc", *["/I" + path for path in include],
                         "/Fo" + str(build / "avatar_startup.obj"), "/Fe" + str(output)]
            else:
                flags = ["-std=c++17", *["-I" + path for path in include], "-o", str(output)]
            compiled = subprocess.run(compiler + flags + [str(entry)], capture_output=True, text=True)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(output)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
