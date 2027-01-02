"""Unit tests for Android SDK/NDK discovery and pack selection in android/build.py."""

from __future__ import annotations

import importlib.util
import os
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path
from unittest import mock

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
            for name in ("bof3-locale-es.pk4", "bof3-locale-es.zip", "bof3-locale-fr.pk4"):
                with zipfile.ZipFile(root / name, "w") as archive:
                    archive.writestr("assets/localizations/menu.toml", "[strings]\n")
            (root / "notes.txt").touch()
            (root / "other.zip").mkdir()
            self.assertEqual(
                android_build.collect_locale_packs(root),
                [root / "bof3-locale-es.zip", root / "bof3-locale-fr.pk4"],
            )
            self.assertEqual(android_build.collect_mod_packs(root), [])
            for suffix in ("pk4", "zip"):
                bundle = root / f"languages.{suffix}"
                with zipfile.ZipFile(bundle, "w") as archive:
                    archive.writestr("assets/localizations/en.toml", "[strings]\n")
                with zipfile.ZipFile(root / f"balance.{suffix}", "w") as archive:
                    archive.writestr(
                        "mod.toml", 'schema = 1\nid = "balance"\nprofile = "profile.toml"\n'
                    )
                    archive.writestr("profile.toml", "schema_version = 1\n")
                self.assertEqual(android_build.collect_locale_packs(root), [bundle])
                self.assertEqual(
                    android_build.collect_mod_packs(root), [root / f"balance.{suffix}"]
                )

    def test_apk_index_and_source_track_language_content(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bundle = root / "languages.zip"
            apk = root / "app.apk"
            stamps = []
            for text in (None, "OK", "Go"):
                if text:
                    with zipfile.ZipFile(bundle, "w") as pack:
                        catalog = zipfile.ZipInfo("assets/localizations/en.toml")
                        pack.writestr(catalog, f'[strings]\nok = "{text}"\n')
                with zipfile.ZipFile(apk, "w", compression=zipfile.ZIP_DEFLATED) as out:
                    android_build.write_pack_assets(
                        out, "version=1.0\n", locales=android_build.collect_locale_packs(root)
                    )
                with zipfile.ZipFile(apk) as assets:
                    self.assertEqual(
                        assets.read("assets/PACKS"), b"languages/languages.zip\n" if text else b""
                    )
                    if text:
                        self.assertEqual(
                            assets.read("assets/languages/languages.zip"), bundle.read_bytes()
                        )
                    stamps.append(assets.read("assets/SOURCE"))
            self.assertEqual(len(set(stamps)), 3)

    def test_manifest_is_enhanced_with_predictive_back(self) -> None:
        manifest = (ANDROID_DIR / "AndroidManifest.xml").read_text(encoding="utf-8")
        self.assertIn('package="org.bof3.port.enhanced"', manifest)
        self.assertIn('android:versionCode="PACKAGE_VERSION_CODE"', manifest)
        self.assertIn('android:versionName="PACKAGE_VERSION"', manifest)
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
        self.assertIn('android:hardwareAccelerated="true"', manifest)
        self.assertIn('android:glEsVersion="0x00030000" android:required="false"', manifest)
        self.assertEqual(manifest.count('android:resizeableActivity="true"'), 2)
        self.assertNotIn("EDITION", manifest)

    def test_movie_assets_are_excluded_from_apk_packs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for name in (
                "balance.pk4",
                "opening_60fps.pk4",
                "bof3-movie-hd.zip",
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
            "res/color/text_primary_btn.xml",
            "res/color/text_secondary_btn.xml",
            "res/drawable/bg_page.xml",
            "res/drawable/bg_card.xml",
            "res/drawable/bg_card_elevated.xml",
            "res/drawable/bg_card_accent.xml",
            "res/drawable/bg_emblem.xml",
            "res/drawable/bg_progress.xml",
            "res/drawable/bg_badge_ok.xml",
            "res/drawable/bg_badge_warn.xml",
            "res/drawable/bg_badge_info.xml",
            "res/drawable/bg_badge_edition.xml",
            "res/drawable/bg_banner_err.xml",
            "res/drawable/bg_banner_ok.xml",
            "res/drawable/btn_primary.xml",
            "res/drawable/btn_secondary.xml",
            "res/drawable/btn_pill.xml",
            "res/drawable/btn_pill_selected.xml",
            "res/drawable/ic_launcher_bg.xml",
            "res/drawable/ic_launcher_fg.xml",
            "res/drawable/ic_launcher_monochrome.xml",
            "res/drawable-xxxhdpi/ic_launcher_fg_art.png",
            "res/drawable-xhdpi/tv_banner.png",
            "res/drawable/splash_screen.xml",
            "res/layout/activity_launcher.xml",
            "res/layout-land/activity_launcher.xml",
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
            "res/values/colors.xml",
            "res/values/dimens.xml",
            "res/values/strings.xml",
            "res/values/styles.xml",
            "res/values-v28/styles.xml",
            "res/values-v31/styles.xml",
        ):
            self.assertTrue((ANDROID_DIR / rel).is_file(), rel)

        palette = ET.parse(ANDROID_DIR / "res/values/colors.xml")
        for color in palette.findall("color"):
            rgb = bytes.fromhex((color.text or "").removeprefix("#"))[-3:]
            self.assertEqual(len(set(rgb)), 1, color.attrib["name"])

        adaptive = (ANDROID_DIR / "res/mipmap-anydpi-v26/ic_launcher.xml").read_text(
            encoding="utf-8"
        )
        self.assertIn("@drawable/ic_launcher_fg_art", adaptive)
        self.assertIn("<monochrome", adaptive)
        self.assertIn("@drawable/ic_launcher_monochrome", adaptive)

        splash = (ANDROID_DIR / "res/drawable/splash_screen.xml").read_text(encoding="utf-8")
        self.assertIn("@drawable/ic_launcher_fg", splash)

        styles = (ANDROID_DIR / "res/values/styles.xml").read_text(encoding="utf-8")
        self.assertIn("@android:style/Theme.Material.NoActionBar", styles)
        self.assertIn("@drawable/splash_screen", styles)

        styles_v31 = (ANDROID_DIR / "res/values-v31/styles.xml").read_text(encoding="utf-8")
        self.assertIn("windowSplashScreenBackground", styles_v31)
        self.assertIn("windowSplashScreenAnimatedIcon", styles_v31)
        self.assertIn("windowSplashScreenIconBackgroundColor", styles_v31)
        self.assertIn("@color/bg_splash", styles_v31)
        self.assertIn("@drawable/ic_launcher_fg", styles_v31)

        styles_v28 = (ANDROID_DIR / "res/values-v28/styles.xml").read_text(encoding="utf-8")
        self.assertIn("@drawable/splash_screen", styles_v28)

        for layout_rel in (
            "res/layout/activity_launcher.xml",
            "res/layout-land/activity_launcher.xml",
        ):
            xml = (ANDROID_DIR / layout_rel).read_text(encoding="utf-8")
            for required_id in (
                "@+id/root_scroll",
                "@+id/content_container",
                "@+id/status_badge",
                "@+id/launch_button",
                "@+id/disc_card",
                "@+id/pick_folder_button",
                "@+id/pick_files_button",
                "@+id/stream_button",
                "@+id/export_saves_button",
                "@+id/import_mod_button",
                "@+id/gpu_badge",
                "@+id/renderer_vulkan_button",
                "@+id/renderer_opengles_button",
                "@+id/renderer_auto_button",
                "@+id/renderer_software_button",
                "@drawable/ic_launcher_fg",
            ):
                self.assertIn(required_id, xml, f"{layout_rel}: {required_id}")

        for btn_xml in (
            "res/drawable/btn_primary.xml",
            "res/drawable/btn_secondary.xml",
            "res/drawable/btn_pill.xml",
            "res/drawable/btn_pill_selected.xml",
        ):
            xml = (ANDROID_DIR / btn_xml).read_text(encoding="utf-8")
            self.assertIn("<ripple", xml, btn_xml)
            self.assertIn("<selector>", xml, btn_xml)
            self.assertIn('android:state_focused="true"', xml, btn_xml)

    def test_build_script_runs_aapt2_java_before_javac(self) -> None:
        build_py = (ANDROID_DIR / "build.py").read_text(encoding="utf-8")
        self.assertIn('"--java"', build_py)
        self.assertNotIn("DiscIndex.java", build_py)
        self.assertNotIn("generate_index", build_py)
        main_section = build_py[build_py.index("def main(") :]
        self.assertLess(
            main_section.index("compile_resources("),
            main_section.index("dex("),
            "aapt2 link --java must run before javac",
        )

    def test_java_layer_is_thin_and_vulkan_first(self) -> None:
        for removed in (
            "Disc.java",
            "LauncherTheme.java",
            "SafDiscSource.java",
            "tests/DiscTest.java",
        ):
            self.assertFalse((ANDROID_DIR / removed).exists(), removed)

        java_files = sorted(ANDROID_DIR.glob("*.java"))
        self.assertEqual(
            [p.name for p in java_files],
            ["Game.java", "Launcher.java", "NativeDisc.java", "SafPicker.java"],
        )

        game_java = (ANDROID_DIR / "Game.java").read_text(encoding="utf-8")
        self.assertIn("extends SDLActivity", game_java)
        self.assertIn('"c++_shared", "SDL3", "bof3-enhanced"', game_java)
        self.assertIn("--renderer=", game_java)
        self.assertIn("PREF_RENDERER", game_java)
        self.assertIn("NativeDisc.primaryPath", game_java)
        self.assertIn("httpRequest(", game_java)
        self.assertIn("OnAudioFocusChangeListener", game_java)
        self.assertIn("ACTION_AUDIO_BECOMING_NOISY", game_java)
        self.assertIn("onNewIntent(", game_java)
        self.assertNotIn("opengles", game_java.lower())
        self.assertNotIn("PackInstaller", game_java)
        self.assertNotIn("AssetManager", game_java)

        launcher_java = (ANDROID_DIR / "Launcher.java").read_text(encoding="utf-8")
        self.assertIn("import org.bof3.port.enhanced.R;", launcher_java)
        self.assertIn("setContentView(R.layout.activity_launcher)", launcher_java)
        self.assertIn("FEATURE_VULKAN_HARDWARE_VERSION", launcher_java)
        self.assertIn("NativeDisc.defaultRenderer", launcher_java)
        self.assertIn('{"vulkan", "opengles", "auto", "software"}', launcher_java)
        self.assertNotIn("GradientDrawable", launcher_java)
        self.assertNotIn("RippleDrawable", launcher_java)
        self.assertNotIn("reqGlEsVersion", launcher_java)
        self.assertIn("renderer_opengles_button", launcher_java)
        self.assertIn("renderer_note_opengles", launcher_java)
        strings_xml = (ANDROID_DIR / "res/values/strings.xml").read_text(encoding="utf-8")
        self.assertIn('name="renderer_opengles"', strings_xml)
        self.assertIn('name="renderer_note_opengles"', strings_xml)
        self.assertIn('name="hint_opengles"', strings_xml)
        disc_cpp = (ANDROID_DIR.parent / "src/engine/platform/android/disc_import.cpp").read_text(
            encoding="utf-8"
        )
        for mode in ('"vulkan"', '"opengles"', '"auto"', '"software"'):
            self.assertIn(mode, disc_cpp)
            self.assertIn(mode, launcher_java)
        self.assertIn("FLAG_GRANT_READ_URI_PERMISSION", launcher_java)
        self.assertIn("ActivityNotFoundException", launcher_java)

        native_java = (ANDROID_DIR / "NativeDisc.java").read_text(encoding="utf-8")
        self.assertIn('System.loadLibrary("bof3-enhanced")', native_java)
        self.assertIn("nativeImportFds", native_java)
        self.assertIn("nativeVerify", native_java)
        self.assertIn("nativeInspect", native_java)

        saf_java = (ANDROID_DIR / "SafPicker.java").read_text(encoding="utf-8")
        self.assertIn("MIME_TYPE_DIR", saf_java)
        self.assertIn("detachFd()", saf_java)
        self.assertIn("NativeDisc.isCandidate", saf_java)
        self.assertIn("NativeDisc.importFds", saf_java)

    def test_android_enables_sdl_opengles_and_diagnostics(self) -> None:
        repo_root = ANDROID_DIR.parent
        deps_cmake = (repo_root / "cmake/Dependencies.cmake").read_text(encoding="utf-8")
        marker = "if(BOF3_ANDROID_APP)"
        self.assertIn(marker, deps_cmake)
        block_start = deps_cmake.index(marker)
        block_end = deps_cmake.index("endif()", block_start)
        android_block = deps_cmake[block_start:block_end]
        self.assertIn('set(SDL_OPENGLES ON CACHE BOOL "" FORCE)', android_block)

        device_cpp = (repo_root / "src/engine/platform/video/sdl/device.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("Failed to create GPU buffers and textures", device_cpp)
        self.assertIn("Failed to create weather index buffer", device_cpp)
        self.assertIn("Failed to create GPU graphics pipelines", device_cpp)

        host_cpp = (repo_root / "src/engine/platform/window/host.cpp").read_text(encoding="utf-8")
        self.assertIn("prior_vulkan_error", host_cpp)
        self.assertIn("InitHardwareGlesFallback(mode)", host_cpp)
        self.assertIn("Software renderer unavailable", host_cpp)

        loader_cpp = (repo_root / "src/engine/runtime/game_module_loader.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn("ResolveBundledSharedLibraryPath", loader_cpp)
        shared_lib_android_cpp = (
            repo_root / "src/engine/platform/android/shared_library.cpp"
        ).read_text(encoding="utf-8")
        self.assertIn("ModuleDirectoryForAddress", shared_lib_android_cpp)

        options_cpp = (repo_root / "src/engine/settings/options.cpp").read_text(encoding="utf-8")
        self.assertIn("core::kSupportsGlesRenderer", options_cpp)
        self.assertIn('"opengles"', options_cpp)

        launcher_java = (ANDROID_DIR / "Launcher.java").read_text(encoding="utf-8")
        self.assertNotIn("HttpURLConnection", launcher_java)
        self.assertNotIn("UPDATE_API_URL", launcher_java)

    def test_cli_help_succeeds(self) -> None:
        proc = subprocess.run(
            [sys.executable, str(ANDROID_DIR / "build.py"), "--help"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn("--edition", proc.stdout)
        self.assertIn("--check-java", proc.stdout)
        self.assertIn("languages.zip", proc.stdout)
        self.assertIn("bof3-locale-*.zip", proc.stdout)

    def test_check_java_dispatches_without_build_dir(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sdk = Path(tmp) / "sdk"
            sdk.mkdir()
            platform_jar = sdk / "android.jar"
            with (
                mock.patch.dict(os.environ, {"ANDROID_HOME": str(sdk)}, clear=False),
                mock.patch.object(
                    android_build, "find_build_tools", return_value=sdk / "tools"
                ) as m_tools,
                mock.patch.object(
                    android_build, "find_platform_jar", return_value=(platform_jar, 35)
                ) as m_plat,
                mock.patch.object(
                    android_build, "compile_resources", return_value=(sdk / "a.apk", [])
                ) as m_res,
                mock.patch.object(android_build, "dex") as m_dex,
            ):
                android_build.main(["--check-java"])
            m_tools.assert_called_once_with(sdk)
            m_plat.assert_called_once_with(sdk)
            m_res.assert_called_once()
            m_dex.assert_called_once()

    def test_monotonic_semver_version_code(self) -> None:
        self.assertEqual(android_build.compute_version_code("0.17.1-dev"), 1701)
        self.assertEqual(android_build.compute_version_code("0.18.0"), 1800)
        self.assertEqual(android_build.compute_version_code("0.18.1"), 1801)
        self.assertEqual(android_build.compute_version_code("1.0.0"), 10000)
        self.assertEqual(android_build.compute_version_code("v1.2.3-rc.1"), 10203)
        self.assertEqual(android_build.compute_version_code("0.0.0-check"), 8)
        self.assertGreater(android_build.compute_version_code("0.17.1"), 7)
        self.assertLess(
            android_build.compute_version_code("0.17.1"),
            android_build.compute_version_code("0.18.0"),
        )


if __name__ == "__main__":
    unittest.main()
