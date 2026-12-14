"""Verify the callbacks on both sides of the native game prelude."""

import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HOOKS = ROOT / "third_party/bof3-decomp/include/hooks"


@unittest.skipUnless(HOOKS.is_dir(), "Decomp headers unavailable")
class PortHooksTest(unittest.TestCase):
    def test_native_callbacks_override_game_defaults(self) -> None:
        required = {
            "HOOK_FIX": "Port_HookFix",
            "HOOK_LOGO_MOVIE": "Port_PlayLogoMovie",
            "HOOK_FRAME_BOUNDARY": "Port_OnFrameBoundary",
            "HOOK_RESUME_SITE": "Port_SetResumeSite",
            "HOOK_EMI_LOAD_ENTRY": "Port_ActivateOverlay",
            "HOOK_FIELD_CAMERA": "Port_OnFieldCamera",
            "HOOK_FIELD_CAMERA_RESET": "Port_ResetFieldCamera",
            "HOOK_BEGIN_FIELD_SPRITE": "Port_BeginFieldSprite",
            "HOOK_BEGIN_FIELD_MODEL": "Port_BeginFieldModel",
            "HOOK_END_FIELD_DRAW": "Port_EndFieldDraw",
            "HOOK_VIEWPORT_LEFT": "Port_ViewportLeft",
            "HOOK_VIEWPORT_RIGHT": "Port_ViewportRight",
        }
        defaults = "\n".join(path.read_text(encoding="utf-8") for path in HOOKS.glob("*.h"))
        prelude = (ROOT / "src/game/port.h").read_text(encoding="utf-8").replace("\\\n", "")
        for hook, callback in required.items():
            with self.subTest(hook=hook):
                self.assertIn(f"#ifndef {hook}\n", defaults)
                self.assertRegex(prelude, rf"(?m)^#define {hook}\([^)]*\)\s+{callback}\(")
