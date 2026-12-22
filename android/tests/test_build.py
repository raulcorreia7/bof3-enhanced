"""Unit tests for Android SDK/NDK discovery and pack selection in android/build.py."""

from __future__ import annotations

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ANDROID_DIR = Path(__file__).resolve().parent.parent
SPEC = importlib.util.spec_from_file_location("android_build", ANDROID_DIR / "build.py")
assert SPEC is not None and SPEC.loader is not None
android_build = importlib.util.module_from_spec(SPEC)
sys.modules["android_build"] = android_build
SPEC.loader.exec_module(android_build)


class AndroidBuildTest(unittest.TestCase):
    def test_find_ndk_strip_across_host_layouts(self) -> None:
        cases = (
            ("linux-x86_64", "llvm-strip"),
            ("darwin-x86_64", "llvm-strip"),
            ("windows-x86_64", "llvm-strip.exe"),
        )
        for host, binary in cases:
            with self.subTest(host=host), tempfile.TemporaryDirectory() as tmp:
                ndk = Path(tmp) / "ndk"
                expected = ndk / "toolchains/llvm/prebuilt" / host / "bin" / binary
                expected.parent.mkdir(parents=True)
                expected.write_bytes(b"")
                self.assertEqual(android_build.find_ndk_strip(ndk), expected)

    def test_find_ndk_cpp_shared(self) -> None:
        cases = (
            ("arm64-v8a", "aarch64-linux-android"),
            ("x86_64", "x86_64-linux-android"),
        )
        for abi, triple in cases:
            with self.subTest(abi=abi), tempfile.TemporaryDirectory() as tmp:
                ndk = Path(tmp) / "ndk"
                expected = (
                    ndk
                    / "toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib"
                    / triple
                    / "libc++_shared.so"
                )
                expected.parent.mkdir(parents=True)
                expected.write_bytes(b"")
                self.assertEqual(android_build.find_ndk_cpp_shared(ndk, abi), expected)
        with tempfile.TemporaryDirectory() as tmp:
            ndk = Path(tmp) / "ndk"
            (ndk / "toolchains/llvm/prebuilt/linux-x86_64").mkdir(parents=True)
            with self.assertRaises(FileNotFoundError):
                android_build.find_ndk_cpp_shared(ndk, "arm64-v8a")
            with self.assertRaises(ValueError):
                android_build.find_ndk_cpp_shared(ndk, "armeabi-v7a")

    def test_find_latest_build_tools_and_platform(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp) / "sdk"
            for ver in ("34.0.0", "35.0.0", "36.1.0"):
                tool = sdk / "build-tools" / ver / "aapt2"
                tool.parent.mkdir(parents=True)
                tool.write_bytes(b"")
            (sdk / "build-tools" / "99.0.0").mkdir(parents=True)  # incomplete dir ignored
            self.assertEqual(android_build.find_build_tools(sdk), sdk / "build-tools/36.1.0")

            for api in (34, 35, 36):
                jar = sdk / "platforms" / f"android-{api}" / "android.jar"
                jar.parent.mkdir(parents=True)
                jar.write_bytes(b"")
            (sdk / "platforms/android-99").mkdir(parents=True)  # missing android.jar ignored
            self.assertEqual(
                android_build.find_platform_jar(sdk),
                (sdk / "platforms/android-36/android.jar", 36),
            )

    def test_pack_discovery_filters_locales_and_mods(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in ("languages.pk4", "bof3-locale-es.pk4", "balance.pk4", "notes.txt"):
                (root / name).write_bytes(b"pk4")
            self.assertEqual(
                [p.name for p in android_build.collect_locale_packs(root)], ["languages.pk4"]
            )
            self.assertEqual(
                [p.name for p in android_build.collect_mod_packs(root)], ["balance.pk4"]
            )

    def test_manifest_is_enhanced_with_predictive_back(self) -> None:
        manifest = (ANDROID_DIR / "AndroidManifest.xml").read_text(encoding="utf-8")
        self.assertIn('package="org.bof3.port.enhanced"', manifest)
        self.assertIn('android:enableOnBackInvokedCallback="true"', manifest)
        self.assertIn("android.permission.VIBRATE", manifest)
        self.assertIn('android:icon="@mipmap/ic_launcher"', manifest)
        self.assertIn('android:theme="@style/Theme.Bof3Enhanced"', manifest)
        self.assertIn('android:name="android.max_aspect" android:value="4.0"', manifest)
        self.assertEqual(manifest.count('android:resizeableActivity="true"'), 2)
        self.assertNotIn("EDITION", manifest)

    def test_movie_assets_are_excluded_from_apk_packs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in (
                "balance.pk4",
                "opening_60fps.pk4",
                "bof3-movie-hd.pk4",
                "intro.mp4",
                "cutscene.mkv",
            ):
                (root / name).write_bytes(b"data")
            self.assertEqual(
                [p.name for p in android_build.collect_mod_packs(root)], ["balance.pk4"]
            )
            self.assertTrue(android_build.is_forbidden_movie_asset("opening_60fps.pk4"))
            self.assertTrue(android_build.is_forbidden_movie_asset("intro.mp4"))
            self.assertFalse(android_build.is_forbidden_movie_asset("balance.pk4"))

    def test_android_resources_exist(self) -> None:
        for rel in (
            "res/drawable/ic_launcher_bg.xml",
            "res/drawable/ic_launcher_fg.xml",
            "res/mipmap-anydpi-v26/ic_launcher.xml",
            "res/values/styles.xml",
            "res/values-v28/styles.xml",
        ):
            self.assertTrue((ANDROID_DIR / rel).is_file(), rel)

    def test_game_activity_is_minimal_sdl_bridge(self) -> None:
        game_java = (ANDROID_DIR / "Game.java").read_text(encoding="utf-8")
        self.assertIn("extends SDLActivity", game_java)
        self.assertIn('"c++_shared", "SDL3", "bof3-enhanced"', game_java)
        self.assertNotIn("PackInstaller", game_java)
        self.assertNotIn("AssetManager", game_java)
        self.assertFalse((ANDROID_DIR / "PackInstaller.java").exists())

    def test_cli_help_succeeds(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(ANDROID_DIR / "build.py"), "--help"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn("--edition", proc.stdout)


if __name__ == "__main__":
    unittest.main()
