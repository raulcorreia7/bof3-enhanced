"""Tests ensuring optional 60fps opening movie assets are excluded from releases."""

from __future__ import annotations

import importlib.util
import io
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))
import check_release_assets  # noqa: E402

ANDROID_SPEC = importlib.util.spec_from_file_location(
    "android_build", REPO_ROOT / "android/build.py"
)
assert ANDROID_SPEC is not None and ANDROID_SPEC.loader is not None
android_build = importlib.util.module_from_spec(ANDROID_SPEC)
ANDROID_SPEC.loader.exec_module(android_build)


def make_pk4_bytes(entries: dict[str, bytes]) -> bytes:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w") as archive:
        for name, data in entries.items():
            archive.writestr(name, data)
    return buf.getvalue()


class ReleaseMovieGuardTest(unittest.TestCase):
    def test_clean_archives_pass(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            normal_pk4 = make_pk4_bytes(
                {
                    "mod.toml": b'schema = 1\nscripts = true\nid = "demo"\nname = "Demo"\n',
                    "scripts/control.luau": b"return {}\n",
                }
            )
            tgz = root / "bof3-enhanced-1.0.0-linux-x64.tar.gz"
            with tarfile.open(tgz, "w:gz") as tar:
                info = tarfile.TarInfo("pkg/mods/demo.pk4")
                info.size = len(normal_pk4)
                tar.addfile(info, io.BytesIO(normal_pk4))
            self.assertEqual(check_release_assets.verify_archive(tgz), [])

            zpath = root / "bof3-enhanced-1.0.0-windows-x64.zip"
            with zipfile.ZipFile(zpath, "w") as zf:
                zf.writestr("pkg/bof3-enhanced.exe", b"mz")
                zf.writestr("pkg/mods/demo.pk4", normal_pk4)
            self.assertEqual(check_release_assets.verify_archive(zpath), [])

            apk = root / "bof3-enhanced-arm64-v8a-release.apk"
            with zipfile.ZipFile(apk, "w") as zf:
                zf.writestr("assets/mods/demo.pk4", normal_pk4)
            self.assertEqual(check_release_assets.verify_archive(apk), [])

    def test_rejects_opening_pack_and_mpg_in_tar_zip_apk(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            tgz = root / "bof3-enhanced-linux-x64.tar.gz"
            with tarfile.open(tgz, "w:gz") as tar:
                payload = b"stub"
                info = tarfile.TarInfo("pkg/mods/opening-60fps.pk4")
                info.size = len(payload)
                tar.addfile(info, io.BytesIO(payload))
            self.assertTrue(check_release_assets.verify_archive(tgz))

            zpath = root / "bof3-enhanced-windows-x64.zip"
            with zipfile.ZipFile(zpath, "w") as zf:
                zf.writestr("pkg/media/movies/opening-1080.mpg", b"\x00\x00\x01\xb3")
            self.assertTrue(check_release_assets.verify_archive(zpath))

            apk = root / "bof3-enhanced-arm64-v8a-release.apk"
            with zipfile.ZipFile(apk, "w") as zf:
                zf.writestr("assets/mods/opening-60fps-v1.pk4", b"stub")
            self.assertTrue(check_release_assets.verify_archive(apk))

    def test_rejects_renamed_movie_pk4_by_manifest_or_member(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            by_manifest = make_pk4_bytes(
                {
                    "mod.toml": b'schema = 1\nid = "custom"\nname = "Custom"\nmovie = true\n',
                }
            )
            by_member = make_pk4_bytes(
                {
                    "mod.toml": b'schema = 1\nid = "custom"\nname = "Custom"\nmedia = true\n',
                    "media/movies/opening-720.mpg": b"\x00\x00\x01\xb3",
                }
            )
            for label, payload in (("manifest", by_manifest), ("member", by_member)):
                apk = root / f"{label}.apk"
                with zipfile.ZipFile(apk, "w") as zf:
                    zf.writestr("assets/mods/renamed.pk4", payload)
                hits = check_release_assets.verify_archive(apk)
                self.assertTrue(hits, f"expected violation for {label}")

    def test_android_collect_mod_packs_excludes_movie_packs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            mods = Path(tmp)
            good = mods / "gameplay.pk4"
            good.write_bytes(
                make_pk4_bytes(
                    {
                        "mod.toml": b'schema = 1\nscripts = true\nid = "gameplay"\nname = "Gameplay"\n',
                        "scripts/control.luau": b"return {}\n",
                    }
                )
            )
            (mods / "opening-60fps.pk4").write_bytes(b"stub")
            (mods / "renamed-movie.pk4").write_bytes(
                make_pk4_bytes(
                    {
                        "mod.toml": b'schema = 1\nid = "renamed-movie"\nname = "Movie"\nmovie = true\n',
                        "media/movies/opening-1080.mpg": b"\x00\x00\x01\xb3",
                    }
                )
            )
            collected = android_build.collect_mod_packs(mods)
            self.assertEqual(collected, [good])

    def test_packaging_entrypoints_wire_guard(self) -> None:
        pkg_sh = (REPO_ROOT / "tools/package.sh").read_text(encoding="utf-8")
        self.assertIn("check_release_assets.py", pkg_sh)
        verify_sh = (REPO_ROOT / "tools/verify_release.sh").read_text(encoding="utf-8")
        self.assertIn("opening-60fps*.pk4", verify_sh)
        self.assertIn("opening-*.mpg", verify_sh)
        self.assertIn("check_release_assets.py", verify_sh)
        android_py = (REPO_ROOT / "android/build.py").read_text(encoding="utf-8")
        self.assertIn("verify_archive(aligned)", android_py)
        self.assertIn("_is_forbidden_pack", android_py)
        release_yml = (REPO_ROOT / ".github/workflows/release.yml").read_text(encoding="utf-8")
        self.assertIn("opening-60fps*.pk4", release_yml)
        self.assertIn("opening-*.mpg", release_yml)
        self.assertIn("check_release_assets.py", release_yml)

    def test_verify_directory_clean_web_shell_and_rejects_disc_images(self) -> None:
        self.assertEqual(check_release_assets.verify_directory(REPO_ROOT / "web"), [])
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "game.bin").write_bytes(b"disc")
            (root / "game.cue").write_text("FILE game.bin BINARY\n", encoding="utf-8")
            (root / "opening-60fps.pk4").write_bytes(b"movie")
            violations = check_release_assets.verify_directory(root)
            joined = "\n".join(violations)
            for forbidden in ("game.bin", "game.cue", "opening-60fps.pk4"):
                self.assertIn(forbidden, joined)

    def test_verify_archive_allows_bundled_languages_pk4(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "bof3-enhanced-test.zip"
            lang_pk4 = make_pk4_bytes(
                {
                    "assets/localizations/en.toml": b'[strings]\n"ok" = "OK"\n',
                    "assets/localizations/en/game_data.toml": b'[game.item]\n"0" = "Herb"\n',
                }
            )
            with zipfile.ZipFile(archive, "w") as zf:
                zf.writestr("languages/languages.pk4", lang_pk4)
            self.assertEqual(check_release_assets.verify_archive(archive), [])


if __name__ == "__main__":
    unittest.main()
