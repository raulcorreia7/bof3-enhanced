"""Release asset, pack and binary verification tests."""

from __future__ import annotations

import importlib.util
import io
import os
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile
from contextlib import redirect_stderr
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))
import check_release_assets  # noqa: E402
from mods import validate_bundle  # noqa: E402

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


class SelectableBundleTest(unittest.TestCase):
    def test_presentation_only_archives(self) -> None:
        manifest = b'schema = 1\nid = "style"\nname = "Style"\n'
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "style.zip"
            for name in (
                "assets/materials/areas/024/ground.mat.toml",
                "assets/spells/bmagic_381.vfx.toml",
                "assets/lighting/global.toml",
                "assets/sprites/actors/hero/walk/front.rgba",
                "ASSETS/TEXTURES/ground.PNG;1",
                "assets/materials/areas/024/mask.webp",
            ):
                with self.subTest(name=name):
                    doc = name.endswith(".toml")
                    payload = b"schema = 1" if doc else b"rgba"
                    path.write_bytes(make_pk4_bytes({"mod.toml": manifest, name: payload}))
                    validate_bundle.validate(path)
                    invalid = b"schema = true" if doc else b""
                    path.write_bytes(make_pk4_bytes({"mod.toml": manifest, name: invalid}))
                    with self.assertRaises(ValueError):
                        validate_bundle.validate(path)
            path.write_bytes(
                make_pk4_bytes(
                    {
                        "mod.toml": manifest,
                        "assets/textures/ground.png": b"base",
                        "ASSETS/TEXTURES/ground.PNG;1": b"other",
                    }
                )
            )
            with self.assertRaisesRegex(ValueError, "unsupported archive entry"):
                validate_bundle.validate(path)
            mixed = {
                "mod.toml": manifest,
                "assets/lighting/global.toml": b"schema = 1",
                "media/materials/render.toml": b"schema = 1",
            }
            path.write_bytes(make_pk4_bytes(mixed))
            with self.assertRaisesRegex(ValueError, "textures = true"):
                validate_bundle.validate(path)
            mixed["mod.toml"] += b"textures = true\n"
            path.write_bytes(make_pk4_bytes(mixed))
            validate_bundle.validate(path)


class ReleaseLanguagesTest(unittest.TestCase):
    manifest = (
        b'schema = 1\nid = "languages"\ncategory = "language"\n[[languages]]\nid = "locale-en"\n'
    )
    catalog = "assets/localizations/en.toml"
    bundle = make_pk4_bytes({"mod.toml": manifest, catalog: b'[strings]\nok = "OK"\n'})

    def test_exact_bundle_on_desktop_and_android(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source = root / "languages.zip"
            source.write_bytes(self.bundle)
            desktop = "pkg/languages/languages.zip"
            windows = root / "pkg.zip"
            windows.write_bytes(make_pk4_bytes({desktop: self.bundle}))
            android = root / "app.apk"
            index = b"languages/languages.zip\n"
            asset = "assets/languages/languages.zip"
            android.write_bytes(make_pk4_bytes({asset: self.bundle, "assets/PACKS": index}))
            unix = root / "pkg.tar.gz"
            with tarfile.open(unix, "w:gz") as archive:
                info = tarfile.TarInfo(desktop)
                info.size = len(self.bundle)
                archive.addfile(info, io.BytesIO(self.bundle))
            args = ["--languages-pack", str(source), str(windows), str(unix), str(android)]
            self.assertEqual(check_release_assets.main(args), 0)

            for path, entries in (
                (windows, {}),
                (windows, {desktop: self.bundle + b"stale"}),
                (windows, {"pkg/languages/languages.pk4": self.bundle}),
                (windows, {desktop: self.bundle, "pkg/mods/demo.zip": self.bundle}),
                (android, {asset: self.bundle}),
                (android, {asset: self.bundle, "assets/PACKS": index + b"mods/demo.zip\n"}),
            ):
                with self.subTest(path=path, names=list(entries)):
                    path.write_bytes(make_pk4_bytes(entries))
                    self.assertTrue(
                        check_release_assets.verify_archive(path, languages_pack=self.bundle)
                    )

            with tarfile.open(unix, "w:gz") as archive:
                for _ in range(2):
                    archive.addfile(info, io.BytesIO(self.bundle))
            self.assertTrue(check_release_assets.verify_archive(unix, languages_pack=self.bundle))

    def test_reference_must_contain_a_declared_language_catalog(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "languages.zip"
            desktop = Path(tmp) / "pkg.zip"
            for payload in (
                b"",
                make_pk4_bytes({self.catalog: b"data"}),
                make_pk4_bytes(
                    {
                        "mod.toml": self.manifest + b'[[languages]]\nid = "locale-fr"\n',
                        self.catalog: b"data",
                    }
                ),
                make_pk4_bytes(
                    {
                        "mod.toml": self.manifest.replace(b'"languages"', b'"demo"'),
                        self.catalog: b"data",
                    }
                ),
                make_pk4_bytes(
                    {"mod.toml": self.manifest, "assets/localizations/fr.toml": b"data"}
                ),
                make_pk4_bytes({"mod.toml": self.manifest, self.catalog: b""}),
            ):
                source.write_bytes(payload)
                desktop.write_bytes(make_pk4_bytes({"pkg/languages/languages.zip": payload}))
                with self.subTest(size=len(payload)), redirect_stderr(io.StringIO()):
                    self.assertEqual(
                        check_release_assets.main(["--languages-pack", str(source), str(desktop)]),
                        1,
                    )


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
                for member_name in ("pkg/mods/demo.zip", "pkg/mods/legacy.pk4"):
                    info = tarfile.TarInfo(member_name)
                    info.size = len(normal_pk4)
                    tar.addfile(info, io.BytesIO(normal_pk4))
            self.assertEqual(check_release_assets.verify_archive(tgz), [])

            zpath = root / "bof3-enhanced-v0.14.0-windows-x64.zip"
            with zipfile.ZipFile(zpath, "w") as zf:
                zf.writestr("pkg/bof3-enhanced.exe", b"mz")
                zf.writestr("pkg/mods/demo.zip", normal_pk4)
                zf.writestr("pkg/mods/legacy.pk4", normal_pk4)
            self.assertEqual(check_release_assets.verify_archive(zpath), [])

            apk = root / "bof3-enhanced-arm64-v8a-release.apk"
            with zipfile.ZipFile(apk, "w") as zf:
                zf.writestr("assets/mods/demo.zip", normal_pk4)
                zf.writestr("assets/mods/legacy.pk4", normal_pk4)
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

            zip_movie_tgz = root / "bof3-enhanced-linux-x64-zipmovie.tar.gz"
            with tarfile.open(zip_movie_tgz, "w:gz") as tar:
                payload = b"stub"
                info = tarfile.TarInfo("pkg/mods/opening-60fps.zip")
                info.size = len(payload)
                tar.addfile(info, io.BytesIO(payload))
            self.assertTrue(check_release_assets.verify_archive(zip_movie_tgz))

            standalone_movie_zip = root / "bof3-opening-60fps.zip"
            with zipfile.ZipFile(standalone_movie_zip, "w") as zf:
                zf.writestr("mod.toml", b'schema = 1\nid = "opening-60fps"\n')
            self.assertTrue(check_release_assets.verify_archive(standalone_movie_zip))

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
                for ext in (".zip", ".pk4"):
                    apk = root / f"{label}{ext}.apk"
                    with zipfile.ZipFile(apk, "w") as zf:
                        zf.writestr(f"assets/mods/renamed{ext}", payload)
                    hits = check_release_assets.verify_archive(apk)
                    self.assertTrue(hits, f"expected violation for {label}{ext}")

    def test_rejects_disc_files_in_archives_and_bundled_packs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pack = make_pk4_bytes({"archive/AREA024.EMI": b"data", "disc.bin": b"track"})
            apk = root / "enhanced.apk"
            with zipfile.ZipFile(apk, "w") as archive:
                archive.writestr("assets/disc.CUE", b"cue")
                archive.writestr("assets/mods/custom.pk4", pack)
            hits = "\n".join(check_release_assets.verify_archive(apk))
            for forbidden in ("disc.CUE", "custom.pk4!archive/AREA024.EMI", "custom.pk4!disc.bin"):
                self.assertIn(forbidden, hits)
            tgz = root / "enhanced.tar.gz"
            with tarfile.open(tgz, "w:gz") as archive:
                archive.addfile(tarfile.TarInfo("game.iso"))
            self.assertIn("game.iso", "\n".join(check_release_assets.verify_archive(tgz)))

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
        verify_sh = (REPO_ROOT / "tools/verify_release.sh").read_text(encoding="utf-8")
        self.assertIn("opening-60fps*.zip", verify_sh)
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
        android_yml = (REPO_ROOT / ".github/workflows/android.yml").read_text(encoding="utf-8")
        self.assertIn("tools/check_release_assets.py", android_yml)

    def test_verify_directory_clean_web_shell_and_rejects_disc_images(self) -> None:
        self.assertEqual(check_release_assets.verify_directory(REPO_ROOT / "web"), [])
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "game.bin").write_bytes(b"disc")
            (root / "game.cue").write_text("FILE game.bin BINARY\n", encoding="utf-8")
            (root / "opening-60fps.pk4").write_bytes(b"movie")
            (root / "bof3-opening-60fps.zip").write_bytes(b"movie")
            violations = check_release_assets.verify_directory(root)
            joined = "\n".join(violations)
            for forbidden in (
                "game.bin",
                "game.cue",
                "opening-60fps.pk4",
                "bof3-opening-60fps.zip",
            ):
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
                zf.writestr("languages/languages.zip", lang_pk4)
                zf.writestr("languages/languages.pk4", lang_pk4)
            self.assertEqual(check_release_assets.verify_archive(archive), [])

    def test_elf_abi_glibc_and_isa_parsers(self) -> None:
        self.assertEqual(
            check_release_assets.parse_max_glibc("GLIBC_2.2.5\nGLIBC_2.39\nGLIBC_2.41\nGLIBC_2.34"),
            "2.41",
        )
        self.assertIsNone(check_release_assets.parse_max_glibc("no glibc symbols"))

        isa_ok, too_high = check_release_assets.parse_x86_isa("Property: x86 ISA needed: x86-64\n")
        self.assertEqual(isa_ok, "ISA needed: x86-64")
        self.assertFalse(too_high)

        isa_v3, too_high_v3 = check_release_assets.parse_x86_isa(
            "Property: x86 ISA needed: x86-64-v3\n"
        )
        self.assertEqual(isa_v3, "ISA needed: x86-64-v3")
        self.assertTrue(too_high_v3)


def make_pe_bytes(
    *,
    machine: int = 0x8664,
    opt_magic: int = 0x020B,
    dll_names: tuple[str, ...] = ("KERNEL32.dll", "USER32.dll"),
) -> bytes:
    """Build a minimal synthetic PE32+ binary with an .idata section and import descriptors."""
    e_lfanew = 0x40
    dos_header = bytearray(e_lfanew)
    dos_header[:2] = b"MZ"
    struct.pack_into("<I", dos_header, 0x3C, e_lfanew)

    size_of_opt = 240
    coff = struct.pack("<HHIIIHH", machine, 1, 0, 0, 0, size_of_opt, 0x0022)

    idata_rva = 0x1000
    idata_raw_ptr = 0x200
    desc_table_size = (len(dll_names) + 1) * 20
    name_blobs = [name.encode("ascii") + b"\x00" for name in dll_names]
    idata = bytearray(desc_table_size)
    cursor = desc_table_size
    for idx, blob in enumerate(name_blobs):
        name_rva = idata_rva + cursor
        struct.pack_into("<IIIII", idata, idx * 20, 0, 0, 0, name_rva, 0)
        idata.extend(blob)
        cursor += len(blob)

    opt = bytearray(size_of_opt)
    struct.pack_into("<H", opt, 0, opt_magic)
    struct.pack_into("<I", opt, 108, 16)
    if dll_names:
        struct.pack_into("<II", opt, 120, idata_rva, desc_table_size)

    section = struct.pack(
        "<8sIIIIIIHHI",
        b".idata\x00\x00",
        len(idata),
        idata_rva,
        len(idata),
        idata_raw_ptr,
        0,
        0,
        0,
        0,
        0xC0000040,
    )

    headers = bytes(dos_header) + b"PE\x00\x00" + coff + bytes(opt) + section
    assert len(headers) <= idata_raw_ptr
    return headers.ljust(idata_raw_ptr, b"\x00") + bytes(idata)


class ReleasePeCheckTest(unittest.TestCase):
    def test_valid_pe32_plus_passes(self) -> None:
        pe = make_pe_bytes(dll_names=("KERNEL32.dll", "WS2_32.dll", "ole32.dll"))
        self.assertEqual(check_release_assets.verify_pe_bytes(pe, "bof3-enhanced.exe"), [])
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "bof3-enhanced.exe"
            exe.write_bytes(pe)
            self.assertEqual(check_release_assets.main(["--check-pe", str(exe)]), 0)

    def test_wrong_arch_fails(self) -> None:
        pe_x86 = make_pe_bytes(machine=0x014C)
        violations = check_release_assets.verify_pe_bytes(pe_x86, "game.dll")
        self.assertEqual(len(violations), 1)
        self.assertIn("0x014c", violations[0])

    def test_forbidden_dll_imports_fail(self) -> None:
        for bad_dll in (
            "libstdc++-6.dll",
            "libgcc_s_seh-1.dll",
            "libwinpthread-1.dll",
            "libssp-0.dll",
            "SDL3.dll",
            "zlib1.dll",
            "sdl3.DLL",
        ):
            pe = make_pe_bytes(dll_names=("KERNEL32.dll", bad_dll))
            violations = check_release_assets.verify_pe_bytes(pe, "bof3-enhanced.exe")
            self.assertTrue(
                any(bad_dll in v for v in violations),
                f"expected forbidden DLL violation for {bad_dll}, got {violations}",
            )
        with tempfile.TemporaryDirectory() as tmp:
            bad_exe = Path(tmp) / "bof3-enhanced.exe"
            bad_exe.write_bytes(make_pe_bytes(dll_names=("KERNEL32.dll", "libstdc++-6.dll")))
            self.assertEqual(check_release_assets.main(["--check-pe", str(bad_exe)]), 1)

    def test_verify_release_uses_python_pe_checker_not_objdump(self) -> None:
        verify_sh = (REPO_ROOT / "tools/verify_release.sh").read_text(encoding="utf-8")
        self.assertIn("--check-pe", verify_sh)
        self.assertNotIn("objdump", verify_sh)

    @staticmethod
    def _make_windows_pkg_dir(root: Path) -> Path:
        pkg = root / "bof3-enhanced-0.8.8-windows-x64"
        pkg.mkdir()
        pe = make_pe_bytes(dll_names=("KERNEL32.dll", "USER32.dll"))
        for name in ("bof3-enhanced.exe", "bof3-launcher.exe", "game.dll"):
            path = pkg / name
            path.write_bytes(pe)
            path.chmod(path.stat().st_mode | stat.S_IXUSR)
        (pkg / "README.md").write_text("readme\n", encoding="utf-8")
        (pkg / "NOTICE").write_text("stb\n", encoding="utf-8")
        (pkg / "NOTICE-game").write_text("Breath of Fire III Decompilation\n", encoding="utf-8")
        steam = pkg / "steam"
        steam.mkdir()
        for asset in (
            "bof3-enhanced.desktop",
            "bof3.ico",
            "bof3.icns",
            "app-icon-184x184.jpg",
            "icon-16.png",
            "icon-24.png",
            "icon-32.png",
            "icon-48.png",
            "icon-64.png",
            "icon-128.png",
            "icon-256.png",
            "icon-512.png",
            "icon-1024.png",
            "capsule-460x215.png",
            "capsule-920x430.png",
            "capsule-keyart-460x215.png",
            "capsule-keyart-920x430.png",
            "capsule-small-462x174.png",
            "capsule-main-1232x706.png",
            "capsule-vertical-748x896.png",
            "library-capsule-600x900.png",
            "library-hero-3840x1240.png",
            "library-logo-1280x720.png",
        ):
            (steam / asset).write_bytes(b"x")
        return pkg

    @unittest.skipUnless(sys.platform == "linux", "wine probe runs on Linux")
    def test_verify_release_wine_probe_skips_when_broken_and_runs_when_healthy(self) -> None:
        verify_sh = REPO_ROOT / "tools/verify_release.sh"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pkg = self._make_windows_pkg_dir(root)

            broken_wine = root / "broken-wine"
            broken_wine.write_text("#!/usr/bin/env bash\nexit 139\n", encoding="utf-8")
            broken_wine.chmod(0o755)
            env_broken = os.environ.copy()
            env_broken["VERIFY_WINE"] = str(broken_wine)
            res_broken = subprocess.run(
                ["bash", str(verify_sh), str(pkg)],
                capture_output=True,
                text=True,
                env=env_broken,
                check=False,
            )
            self.assertEqual(res_broken.returncode, 0, res_broken.stderr)
            self.assertIn("wine unavailable or non-functional", res_broken.stdout)

            ok_wine = root / "ok-wine"
            ok_wine.write_text(
                "#!/usr/bin/env bash\n"
                "set -euo pipefail\n"
                '[ -n "${WINEPREFIX:-}" ] && [ "${WINEDEBUG:-}" = "-all" ] || exit 99\n'
                'if [ "${1:-}" = "cmd" ]; then exit 0; fi\n'
                "shift\n"
                'case "${1:-}" in\n'
                '  --version) echo "bof3-enhanced 0.8.8" ;;\n'
                "  --help) echo usage ;;\n"
                "  --vanilla)\n"
                '    if [[ "$*" == *"--out no-disc"* ]]; then\n'
                "      mkdir -p no-disc\n"
                "      printf '\"bof3-enhanced DISC\", put bof3-enhanced beside\\n' > no-disc/log.txt\n"
                "      exit 2\n"
                "    fi\n"
                '    echo "failed to load game module: game.dll" >&2\n'
                "    exit 2\n"
                "    ;;\n"
                "esac\n",
                encoding="utf-8",
            )
            ok_wine.chmod(0o755)
            env_ok = os.environ.copy()
            env_ok["VERIFY_WINE"] = str(ok_wine)
            res_ok = subprocess.run(
                ["bash", str(verify_sh), str(pkg)],
                capture_output=True,
                text=True,
                env=env_ok,
                check=False,
            )
            self.assertEqual(res_ok.returncode, 0, res_ok.stderr)
            self.assertIn("bof3-enhanced 0.8.8", res_ok.stdout)


if __name__ == "__main__":
    unittest.main()
