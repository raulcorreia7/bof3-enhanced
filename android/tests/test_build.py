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
        self.assertIn('android:roundIcon="@mipmap/ic_launcher_round"', manifest)
        self.assertIn('android:banner="@drawable/tv_banner"', manifest)
        self.assertIn('android:theme="@style/Theme.Bof3Enhanced"', manifest)
        self.assertIn('android:name="android.max_aspect" android:value="4.0"', manifest)
        self.assertIn(
            'android:name="android.hardware.vulkan.version" android:version="0x00400000" '
            'android:required="false"',
            manifest,
        )
        self.assertNotIn("glEsVersion", manifest)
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
            "res/drawable/ic_launcher_monochrome.xml",
            "res/drawable-xxxhdpi/ic_launcher_fg_art.png",
            "res/drawable-xxxhdpi/splash_emblem.png",
            "res/drawable-xhdpi/tv_banner.png",
            "res/drawable/splash_screen.xml",
            "res/mipmap-anydpi-v26/ic_launcher.xml",
            "res/mipmap-mdpi/ic_launcher.png",
            "res/mipmap-hdpi/ic_launcher.png",
            "res/mipmap-xhdpi/ic_launcher.png",
            "res/mipmap-xxhdpi/ic_launcher.png",
            "res/mipmap-xxxhdpi/ic_launcher.png",
            "res/mipmap-mdpi/ic_launcher_round.png",
            "res/mipmap-hdpi/ic_launcher_round.png",
            "res/mipmap-xhdpi/ic_launcher_round.png",
            "res/mipmap-xxhdpi/ic_launcher_round.png",
            "res/mipmap-xxxhdpi/ic_launcher_round.png",
            "res/values/styles.xml",
            "res/values-v28/styles.xml",
            "res/values-v31/styles.xml",
        ):
            self.assertTrue((ANDROID_DIR / rel).is_file(), rel)

        adaptive = (ANDROID_DIR / "res/mipmap-anydpi-v26/ic_launcher.xml").read_text(
            encoding="utf-8"
        )
        self.assertIn("@drawable/ic_launcher_fg_art", adaptive)
        self.assertIn("<monochrome", adaptive)
        self.assertIn("@drawable/ic_launcher_monochrome", adaptive)

        splash = (ANDROID_DIR / "res/drawable/splash_screen.xml").read_text(encoding="utf-8")
        self.assertIn("@drawable/splash_emblem", splash)

        styles_v31 = (ANDROID_DIR / "res/values-v31/styles.xml").read_text(encoding="utf-8")
        self.assertIn("windowSplashScreenBackground", styles_v31)
        self.assertIn("windowSplashScreenAnimatedIcon", styles_v31)
        self.assertIn("windowSplashScreenIconBackgroundColor", styles_v31)
        self.assertIn("#FF0D1118", styles_v31)
        self.assertIn("@drawable/ic_launcher_fg", styles_v31)

        for rel in ("res/values/styles.xml", "res/values-v28/styles.xml"):
            xml = (ANDROID_DIR / rel).read_text(encoding="utf-8")
            self.assertIn("@drawable/splash_screen", xml, rel)

    def test_game_activity_is_minimal_sdl_bridge(self) -> None:
        game_java = (ANDROID_DIR / "Game.java").read_text(encoding="utf-8")
        self.assertIn("extends SDLActivity", game_java)
        self.assertIn('"c++_shared", "SDL3", "bof3-enhanced"', game_java)
        self.assertIn("--renderer=", game_java)
        self.assertIn("PREF_RENDERER", game_java)
        self.assertIn("Disc.primaryDisc", game_java)
        self.assertNotIn("Disc.cue", game_java)
        self.assertNotIn("PackInstaller", game_java)
        self.assertNotIn("AssetManager", game_java)
        self.assertFalse((ANDROID_DIR / "PackInstaller.java").exists())

    def test_launcher_and_saf_features(self) -> None:
        launcher_java = (ANDROID_DIR / "Launcher.java").read_text(encoding="utf-8")
        game_java = (ANDROID_DIR / "Game.java").read_text(encoding="utf-8")
        theme_java = (ANDROID_DIR / "LauncherTheme.java").read_text(encoding="utf-8")
        self.assertIn("FEATURE_VULKAN_HARDWARE_VERSION", launcher_java)
        self.assertIn("defaultRendererMode", launcher_java)
        self.assertIn('{"vulkan", "auto", "software"}', launcher_java)
        self.assertIn('{"Vulkan", "Auto", "Software"}', launcher_java)
        self.assertIn("READY", launcher_java)
        self.assertIn("NO VULKAN · SOFTWARE FALLBACK", launcher_java)
        self.assertNotIn("reqGlEsVersion", launcher_java)
        self.assertNotIn("opengles", launcher_java.lower())
        self.assertNotIn("OpenGL ES", launcher_java)
        self.assertNotIn("opengles", game_java.lower())
        self.assertIn("SharedPreferences", launcher_java)
        self.assertIn("EXTRA_RENDERER", launcher_java)
        self.assertIn("Select Folder", launcher_java)
        self.assertIn("Select Files", launcher_java)
        self.assertIn(".cue+.bin · .iso · .bfs · .zip", launcher_java)
        self.assertIn("splash_emblem", launcher_java)
        self.assertIn("FLAG_GRANT_READ_URI_PERMISSION", launcher_java)
        self.assertIn("ActivityNotFoundException", launcher_java)
        self.assertIn("Play Breath of Fire III", launcher_java)
        self.assertIn("RippleDrawable", theme_java)

        saf_java = (ANDROID_DIR / "SafDiscSource.java").read_text(encoding="utf-8")
        self.assertIn("MIME_TYPE_DIR", saf_java)
        self.assertIn("scanTree", saf_java)
        self.assertIn("installUniversal", saf_java)

        disc_java = (ANDROID_DIR / "Disc.java").read_text(encoding="utf-8")
        self.assertIn("ZipInputStream", disc_java)
        self.assertIn("primaryDisc", disc_java)
        self.assertIn("defaultRendererMode", disc_java)
        self.assertNotIn("opengles", disc_java.lower())
        self.assertNotIn("formatGlEsVersion", disc_java)
        self.assertNotIn("static File cue(", disc_java)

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
