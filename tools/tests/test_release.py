"""Release packaging and notice generation tests."""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import tomllib
import unittest
import zipfile
from pathlib import Path
from platform import machine as host_machine
from platform import system as host_system

try:
    import yaml
except ImportError:
    yaml = None

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
DECOMP = Path(os.environ["BOF3_DECOMP_DIR"]) if os.environ.get("BOF3_DECOMP_DIR") else None
PSYZ = Path(os.environ["BOF3_PSYZ_DIR"]) if os.environ.get("BOF3_PSYZ_DIR") else None
SDL = Path(os.environ["BOF3_SDL_DIR"]) if os.environ.get("BOF3_SDL_DIR") else None
sys.path.insert(0, str(REPO_ROOT / "tools"))
NOTICES_PATH = REPO_ROOT / "tools/notices.py"
SPEC = importlib.util.spec_from_file_location("notices", NOTICES_PATH)
assert SPEC is not None and SPEC.loader is not None
notices = importlib.util.module_from_spec(SPEC)
sys.modules["notices"] = notices
SPEC.loader.exec_module(notices)
SDK_ABSENT = (
    os.getenv("TEST_WITHOUT_SDL_SDK") == "1"
    and not (REPO_ROOT / "third_party/SDL/LICENSE.txt").is_file()
)
SUBMODULES_ABSENT = (
    DECOMP is None and not (REPO_ROOT / "third_party/bof3-decomp/LICENSE").is_file()
) or (PSYZ is None and not (REPO_ROOT / "third_party/psyz/LICENSE").is_file())


def png_dimensions(data: bytes) -> tuple[int, int]:
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    return struct.unpack(">II", data[16:24])


def jpeg_dimensions(data: bytes) -> tuple[int, int]:
    if data[:2] != b"\xff\xd8":
        raise ValueError("not a JPEG")
    pos = 2
    while pos + 4 <= len(data):
        if data[pos] != 0xFF:
            pos += 1
            continue
        marker = data[pos + 1]
        if marker in (0xC0, 0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7, 0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF):
            height, width = struct.unpack(">HH", data[pos + 5 : pos + 9])
            return width, height
        if marker in (0xD8, 0xD9) or 0xD0 <= marker <= 0xD7:
            pos += 2
            continue
        pos += 2 + struct.unpack(">H", data[pos + 2 : pos + 4])[0]
    raise ValueError("JPEG has no SOF marker")


def ico_dimensions(data: bytes) -> set[tuple[int, int]]:
    reserved, kind, count = struct.unpack_from("<HHH", data, 0)
    if reserved != 0 or kind != 1:
        raise ValueError("not an ICO")
    sizes = set()
    for index in range(count):
        width, height = struct.unpack_from("<BB", data, 6 + 16 * index)
        sizes.add((width or 256, height or 256))
    return sizes


def icns_chunks(data: bytes) -> dict[str, bytes]:
    if data[:4] != b"icns":
        raise ValueError("not an ICNS")
    if struct.unpack_from(">I", data, 4)[0] != len(data):
        raise ValueError("bad ICNS length")
    chunks = {}
    pos = 8
    while pos + 8 <= len(data):
        kind = data[pos : pos + 4].decode("ascii")
        size = struct.unpack_from(">I", data, pos + 4)[0]
        if size < 8:
            raise ValueError("bad ICNS chunk size")
        chunks[kind] = data[pos + 8 : pos + size]
        pos += size
    if pos != len(data):
        raise ValueError("truncated ICNS")
    return chunks


class ReleasePackagingTest(unittest.TestCase):
    def test_vendored_trees_match_their_pins(self) -> None:
        manifest = tomllib.loads((REPO_ROOT / "third_party/vendor.toml").read_text())
        for name, row in manifest.items():
            root = REPO_ROOT / "third_party" / name
            tree = hashlib.sha256()
            files = {p.relative_to(root).as_posix(): p for p in root.rglob("*") if p.is_file()}
            # Sorted by the POSIX name, so every OS hashes in the same order.
            for key in sorted(files):
                data = files[key].read_bytes()
                tree.update(f"{key}\0{len(data)}\0".encode())
                tree.update(data)
            self.assertEqual(tree.hexdigest(), row["tree_sha256"], name)

    @unittest.skipIf(SUBMODULES_ABSENT, "bof3-decomp or psyz submodule is absent")
    def test_notice_for_build_without_sdl(self) -> None:
        text = notices.render_notices(REPO_ROOT, decomp=DECOMP, psyz=PSYZ, include_sdl=False)
        self.assertIn("PsyZ (third_party/psyz) [Upstream directory map]", text)
        self.assertIn("Unlicensed\n    psyz/include", text)
        self.assertIn("github.com/psyqz members", text)
        self.assertIn("Mozilla Public License Version 2.0", text)
        self.assertNotIn("SDL3", text)
        self.assertNotIn("MoltenVK", text)

    @unittest.skipIf(SUBMODULES_ABSENT, "bof3-decomp or psyz submodule is absent")
    def test_missing_or_empty_psyz_license_fails_generation(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for comp in notices.active_components(
                REPO_ROOT, decomp=DECOMP, psyz=PSYZ, include_sdl=False
            ):
                if comp.license_file is None:
                    continue
                for filename in (comp.license_file, *comp.related_files):
                    path = root / filename
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(filename, encoding="utf-8")
            moved = Path(tmp) / "decomp"
            (root / notices.DECOMP_LOCATION).rename(moved)
            notices.render_notices(root, include_sdl=False, decomp=moved)
            (moved).rename(root / notices.DECOMP_LOCATION)
            target = root / "third_party/psyz/psyz/src/platform/LICENSE"
            target.unlink()
            with self.assertRaises(FileNotFoundError):
                notices.render_notices(root, include_sdl=False)
            target.write_text("   \n", encoding="utf-8")
            with self.assertRaises(ValueError):
                notices.render_notices(root, include_sdl=False)

    @unittest.skipIf(SDK_ABSENT or SUBMODULES_ABSENT, "SDL SDK or port submodules are absent")
    def test_notices_cover_bundled_deps(self) -> None:
        with_default = notices.render_notices(REPO_ROOT, decomp=DECOMP, psyz=PSYZ, sdl=SDL)
        for dep in (
            "Breath of Fire III Decompilation",
            "PsyZ",
            "SDL3",
            "SDL3 HIDAPI",
            "SDL3 yuv2rgb",
            "toml++",
            "minicoro",
            "lz4",
            "stb",
            "doctest",
            "Inter Font Family",
            "PromptFont",
            "libzip",
            "SIL OPEN FONT LICENSE Version 1.1",
            "Contributors to the Breath of Fire III decompilation and native port include "
            "Kevin Kline (kerokline), masentow, and Landon Hobbs (landonhobbs9-bit).",
        ):
            self.assertIn(dep, with_default)
        self.assertNotIn("Dear ImGui", with_default)

    @unittest.skipIf(SDK_ABSENT or SUBMODULES_ABSENT, "SDL SDK or port submodules are absent")
    def test_repo_notice_matches_generator(self) -> None:
        self.assertEqual(
            (REPO_ROOT / "NOTICE").read_text(encoding="utf-8"),
            notices.render_notices(REPO_ROOT, decomp=DECOMP, psyz=PSYZ, sdl=SDL),
        )

    @unittest.skipIf(SUBMODULES_ABSENT, "bof3-decomp or psyz submodule is absent")
    def test_separate_engine_and_game_notices(self) -> None:
        engine_text = notices.render_notices(
            REPO_ROOT, decomp=DECOMP, psyz=PSYZ, include_sdl=False, scope="engine"
        )
        game_text = notices.render_notices(
            REPO_ROOT, decomp=DECOMP, psyz=PSYZ, include_sdl=False, scope="game"
        )
        contributor_line = (
            "Contributors to the Breath of Fire III decompilation and native port include "
            "Kevin Kline (kerokline), masentow, and Landon Hobbs (landonhobbs9-bit)."
        )
        self.assertIn(contributor_line, engine_text)
        self.assertNotIn(contributor_line, game_text)
        self.assertIn("PsyZ", engine_text)
        self.assertNotIn("Breath of Fire III Decompilation", engine_text)
        self.assertIn("Breath of Fire III Decompilation", game_text)
        self.assertNotIn("PsyZ", game_text)

    @unittest.skipIf(SUBMODULES_ABSENT, "bof3-decomp or psyz submodule is absent")
    def test_package_script_checks_engine_and_game_notices(self) -> None:
        package_sh = REPO_ROOT / "tools/package.sh"
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            build_dir = tmp_path / "build"
            build_dir.mkdir()
            cache_lines = ["BOF3_SDL:BOOL=OFF"]
            if DECOMP is not None:
                cache_lines.append(f"BOF3_DECOMP_DIR:PATH={DECOMP}")
            if PSYZ is not None:
                cache_lines.append(f"BOF3_PSYZ_DIR:PATH={PSYZ}")
            if SDL is not None:
                cache_lines.append(f"BOF3_SDL_DIR:PATH={SDL}")
            (build_dir / "CMakeCache.txt").write_text(
                "\n".join(cache_lines) + "\n", encoding="utf-8", newline="\n"
            )
            (build_dir / "CPackConfig.cmake").write_text(
                'set(CPACK_GENERATOR "TGZ")\n'
                'set(CPACK_PACKAGE_FILE_NAME "bof3-enhanced-0.0.0-test")\n',
                encoding="utf-8",
                newline="\n",
            )
            fake_bin = tmp_path / "bin"
            fake_bin.mkdir()
            cpack = fake_bin / "cpack"
            cpack.write_text(
                "#!/usr/bin/env bash\n"
                "set -euo pipefail\n"
                "dist=''\n"
                "while [ $# -gt 0 ]; do\n"
                '    if [ "$1" = -B ]; then dist="$2"; shift 2; else shift; fi\n'
                "done\n"
                'mkdir -p "$dist"\n'
                ': > "$dist/bof3-enhanced-0.0.0-test.tar.gz"\n',
                encoding="utf-8",
                newline="\n",
            )
            cpack.chmod(cpack.stat().st_mode | stat.S_IXUSR)
            env = dict(os.environ, PATH=f"{fake_bin}{os.pathsep}{os.environ.get('PATH', '')}")

            # Resolve the shell from PATH before Windows searches System32 for WSL.
            bash = shutil.which("bash")
            self.assertIsNotNone(bash)
            command = [bash, package_sh.as_posix(), build_dir.as_posix(), "enhanced"]

            engine_notice = notices.render_notices(
                REPO_ROOT, decomp=DECOMP, psyz=PSYZ, include_sdl=False, scope="engine"
            )
            game_notice = notices.render_notices(
                REPO_ROOT, decomp=DECOMP, psyz=PSYZ, include_sdl=False, scope="game"
            )
            (build_dir / "NOTICE").write_text(engine_notice, encoding="utf-8")
            (build_dir / "NOTICE-game").write_text(game_notice, encoding="utf-8")
            ok = subprocess.run(
                command,
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(ok.returncode, 0, ok.stdout + ok.stderr)
            archive = ok.stdout.strip()
            if os.name == "nt":
                archive = subprocess.check_output(
                    [bash, "-c", 'cygpath -w "$1"', "bash", archive], text=True
                ).strip()
            self.assertEqual(Path(archive), build_dir / "dist/bof3-enhanced-0.0.0-test.tar.gz")

            combined_notice = notices.render_notices(
                REPO_ROOT, decomp=DECOMP, psyz=PSYZ, include_sdl=False, scope="all"
            )
            (build_dir / "NOTICE").write_text(combined_notice, encoding="utf-8")
            bad_engine = subprocess.run(
                command,
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad_engine.returncode, 0)

            (build_dir / "NOTICE").write_text(engine_notice, encoding="utf-8")
            (build_dir / "NOTICE-game").write_text("stale\n", encoding="utf-8")
            bad_game = subprocess.run(
                command,
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad_game.returncode, 0)

    @unittest.skipIf(SUBMODULES_ABSENT, "bof3-decomp or psyz submodule is absent")
    def test_package_script_game_only_mode(self) -> None:
        package_sh = REPO_ROOT / "tools/package.sh"
        bash = shutil.which("bash")
        self.assertIsNotNone(bash)
        assert bash is not None
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp) / "build"
            (build_dir / "bin").mkdir(parents=True)
            cache_lines = ["BOF3_SDL:BOOL=OFF"]
            if DECOMP is not None:
                cache_lines.append(f"BOF3_DECOMP_DIR:PATH={DECOMP}")
            (build_dir / "CMakeCache.txt").write_text(
                "\n".join(cache_lines) + "\n", encoding="utf-8", newline="\n"
            )
            (build_dir / "CPackConfig.cmake").write_text(
                'set(CPACK_GENERATOR "TGZ")\n'
                'set(CPACK_PACKAGE_VERSION "0.15.1")\n'
                'set(CPACK_PACKAGE_FILE_NAME "bof3-enhanced-0.15.1-linux-x64")\n',
                encoding="utf-8",
                newline="\n",
            )
            game_notice = notices.render_notices(
                REPO_ROOT, decomp=DECOMP, psyz=PSYZ, include_sdl=False, scope="game"
            )
            (build_dir / "NOTICE-game").write_text(game_notice, encoding="utf-8")
            (build_dir / "bin/game.so").write_bytes(b"\x7fELFstub-game-module")

            ok = subprocess.run(
                [bash, package_sh.as_posix(), "--game-only", build_dir.as_posix()],
                capture_output=True,
                text=True,
            )
            self.assertEqual(ok.returncode, 0, ok.stdout + ok.stderr)
            archive_text = ok.stdout.strip()
            if os.name == "nt":
                archive_text = subprocess.check_output(
                    [bash, "-c", 'cygpath -w "$1"', "bash", archive_text], text=True
                ).strip()
            archive = Path(archive_text)
            self.assertEqual(archive.name, "bof3-game-0.15.1-abi5-linux-x64.tar.gz")
            self.assertTrue(archive.is_file())
            with tarfile.open(archive, "r:gz") as tf:
                names = sorted(tf.getnames())
            self.assertEqual(
                names,
                [
                    "bof3-game-0.15.1-abi5-linux-x64/NOTICE-game",
                    "bof3-game-0.15.1-abi5-linux-x64/game.so",
                ],
            )

            # Stale NOTICE-game must fail packaging.
            (build_dir / "NOTICE-game").write_text("stale\n", encoding="utf-8")
            bad = subprocess.run(
                [bash, package_sh.as_posix(), "--game-only", build_dir.as_posix()],
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad.returncode, 0)

    def test_forbidden_disc_entry_detector_and_archives(self) -> None:
        bad = notices.find_forbidden_disc_entries(
            [
                "bof3/bof3",
                "bof3/README.md",
                "bof3/NOTICE",
                "bof3/SLUS_004.22",
                "bof3/BIN/BTL.EMI",
                "bof3/disc.cue",
                "bof3/disc.bin",
            ]
        )
        self.assertEqual(
            bad,
            ["bof3/SLUS_004.22", "bof3/BIN/BTL.EMI", "bof3/disc.cue", "bof3/disc.bin"],
        )

        # Verify any locally packaged archive contains zero disc files and includes required docs.
        build_dir = REPO_ROOT / "build"
        archives = sorted((*build_dir.glob("*/dist/*.tar.gz"), *build_dir.glob("*/dist/*.zip")))
        for archive in archives:
            if archive.suffix == ".zip":
                with zipfile.ZipFile(archive) as zf:
                    names = zf.namelist()
            else:
                with tarfile.open(archive, "r:gz") as tf:
                    names = tf.getnames()
            base = archive.name.removesuffix(".zip").removesuffix(".tar.gz")
            if base.startswith("bof3-game-"):
                self.assertRegex(base, r"^bof3-game-[0-9].*-abi[0-9]+-(linux|windows|macos)-[^-]+$")
                self.assertEqual({name.split("/", 1)[0] for name in names}, {base})
                self.assertEqual(
                    notices.find_forbidden_disc_entries(names), [], f"{archive} contains disc files"
                )
                leaves = {Path(name).name for name in names}
                self.assertIn("NOTICE-game", leaves)
                continue
            self.assertRegex(base, r"^bof3-enhanced-[0-9].*-(linux|windows|macos)-[^-]+$")
            self.assertEqual({name.split("/", 1)[0] for name in names}, {base})
            self.assertEqual(
                notices.find_forbidden_disc_entries(names), [], f"{archive} contains disc files"
            )
            leaves = {Path(name).name for name in names}
            exe = ".exe" if archive.suffix == ".zip" else ""
            expected = {
                f"bof3-enhanced{exe}",
                f"bof3-launcher{exe}",
                "README.md",
                "NOTICE",
                "CHANGELOG.md",
            }
            self.assertTrue(expected.issubset(leaves), f"{archive} missing {expected - leaves}")
            self.assertNotIn(f"bof3-classic{exe}", leaves)
            steam_prefix = f"{base}/steam/"
            archived_steam = {
                name.removeprefix(steam_prefix)
                for name in names
                if name.startswith(steam_prefix) and not name.endswith("/")
            }
            source_steam = {
                path.name
                for path in (REPO_ROOT / "steam").iterdir()
                if path.is_file() and path.suffix in {".png", ".jpg", ".ico", ".icns", ".desktop"}
            }
            self.assertEqual(archived_steam, source_steam, archive)
            self.assertFalse(
                any(name.count("/") > 2 for name in names),
                f"{archive} contains nested release directories",
            )

    def test_steam_and_os_icon_assets(self) -> None:
        steam = REPO_ROOT / "steam"
        pngs = {
            "icon-16.png": (16, 16),
            "icon-24.png": (24, 24),
            "icon-32.png": (32, 32),
            "icon-48.png": (48, 48),
            "icon-64.png": (64, 64),
            "icon-128.png": (128, 128),
            "icon-256.png": (256, 256),
            "icon-512.png": (512, 512),
            "icon-1024.png": (1024, 1024),
            "capsule-460x215.png": (460, 215),
            "capsule-920x430.png": (920, 430),
            "capsule-keyart-460x215.png": (460, 215),
            "capsule-keyart-920x430.png": (920, 430),
            "capsule-small-462x174.png": (462, 174),
            "capsule-main-1232x706.png": (1232, 706),
            "capsule-vertical-748x896.png": (748, 896),
            "library-capsule-600x900.png": (600, 900),
            "library-hero-3840x1240.png": (3840, 1240),
            "library-logo-1280x720.png": (1280, 720),
        }
        for name, size in pngs.items():
            data = (steam / name).read_bytes()
            self.assertEqual(png_dimensions(data), size, name)
        # The library logo must carry an alpha channel (PNG color type 6).
        self.assertEqual((steam / "library-logo-1280x720.png").read_bytes()[25], 6)
        self.assertEqual(jpeg_dimensions((steam / "app-icon-184x184.jpg").read_bytes()), (184, 184))
        self.assertEqual(
            ico_dimensions((steam / "bof3.ico").read_bytes()),
            {(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)},
        )
        chunks = icns_chunks((steam / "bof3.icns").read_bytes())
        self.assertEqual(
            set(chunks),
            {
                "icp4",
                "icp5",
                "icp6",
                "ic07",
                "ic08",
                "ic09",
                "ic10",
                "ic11",
                "ic12",
                "ic13",
                "ic14",
            },
        )
        for kind, payload in chunks.items():
            self.assertEqual(payload[:8], b"\x89PNG\r\n\x1a\n", kind)
        desktop = (steam / "bof3-enhanced.desktop").read_text(encoding="utf-8")
        self.assertIn("Icon=bof3-enhanced", desktop)
        self.assertIn("Exec=bof3-launcher", desktop)
        self.assertTrue(desktop.endswith("\n"))
        self.assertEqual([path for path in steam.iterdir() if path.is_dir()], [])

    def _stage_install_sh_fixture(
        self,
        root: Path,
        *,
        target: str,
        tag: str,
        files: tuple[str, ...],
        copy_steam_assets: bool,
        uname_os: str | None = None,
        uname_arch: str | None = None,
    ) -> tuple[dict[str, str], Path, Path, Path]:
        version = tag.removeprefix("v")
        inner = root / f"stage/bof3-enhanced-{version}-{target}"
        inner.mkdir(parents=True)
        for exe_name in ("bof3-enhanced", "bof3-launcher"):
            exe = inner / exe_name
            exe.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            exe.chmod(0o755)
        for name in files:
            (inner / name).write_text("x\n", encoding="utf-8")
        if copy_steam_assets:
            steam = REPO_ROOT / "steam"
            (inner / "steam").mkdir()
            for icon in sorted(steam.glob("icon-*.png")):
                shutil.copy2(icon, inner / "steam" / icon.name)
            shutil.copy2(steam / "bof3-enhanced.desktop", inner / "steam/bof3-enhanced.desktop")
        archive = root / f"bof3-enhanced-{version}-{target}.tar.gz"
        with tarfile.open(archive, "w:gz") as tf:
            tf.add(inner, arcname=inner.name)
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        sums = root / "SHA256SUMS.txt"
        sums.write_text(f"{digest}  {archive.name}\n", encoding="utf-8")
        release = {
            "tag_name": tag,
            "assets": [
                {
                    "name": archive.name,
                    "browser_download_url": f"https://example.invalid/{archive.name}",
                },
                {
                    "name": "SHA256SUMS.txt",
                    "browser_download_url": "https://example.invalid/SHA256SUMS.txt",
                },
            ],
        }
        fake_bin = root / "bin"
        fake_bin.mkdir()
        curl_log = root / "curl.log"
        curl = fake_bin / "curl"
        curl.write_text(
            "#!/usr/bin/env bash\n"
            "set -euo pipefail\n"
            'out=""\n'
            'url=""\n'
            "while [ $# -gt 0 ]; do\n"
            '    case "$1" in\n'
            '        -o) out="$2"; shift 2 ;;\n'
            "        -H|--header) shift 2 ;;\n"
            "        -*) shift ;;\n"
            '        *) url="$1"; shift ;;\n'
            "    esac\n"
            "done\n"
            'printf "%s\\n" "$url" >> "$FAKE_CURL_LOG"\n'
            'case "$url" in\n'
            '    *releases/tags/*) printf "%s" "$FAKE_RELEASE_JSON" ;;\n'
            '    *SHA256SUMS.txt) cp "$FAKE_SUMS" "$out" ;;\n'
            '    *"$FAKE_ASSET_NAME") cp "$FAKE_ARCHIVE" "$out" ;;\n'
            "    *) exit 22 ;;\n"
            "esac\n",
            encoding="utf-8",
        )
        curl.chmod(0o755)
        gh = fake_bin / "gh"
        gh.write_text("#!/usr/bin/env bash\nexit 1\n", encoding="utf-8")
        gh.chmod(0o755)
        if uname_os and uname_arch:
            uname = fake_bin / "uname"
            uname.write_text(
                "#!/usr/bin/env bash\n"
                f'if [ "${{1:-}}" = "-m" ]; then echo {uname_arch}; else echo {uname_os}; fi\n',
                encoding="utf-8",
            )
            uname.chmod(0o755)
        xattr_log = root / "xattr.log"
        xattr = fake_bin / "xattr"
        xattr.write_text(
            '#!/usr/bin/env bash\nprintf "%s\\n" "$*" >> "$FAKE_XATTR_LOG"\n',
            encoding="utf-8",
        )
        xattr.chmod(0o755)
        install_dir = root / "install"
        env = dict(
            os.environ,
            HOME=str(root / "home"),
            INSTALL_DIR=str(install_dir),
            ENHANCED_REPO="test/repo",
            PATH=f"{fake_bin}{os.pathsep}{os.environ.get('PATH', '')}",
            FAKE_CURL_LOG=str(curl_log),
            FAKE_XATTR_LOG=str(xattr_log),
            FAKE_RELEASE_JSON=json.dumps(release),
            FAKE_SUMS=str(sums),
            FAKE_ASSET_NAME=archive.name,
            FAKE_ARCHIVE=str(archive),
        )
        return env, install_dir, curl_log, xattr_log

    @unittest.skipUnless(sys.platform.startswith("linux"), "install.sh asset setup is Linux-only")
    def test_install_sh_uses_bundled_steam_assets(self) -> None:
        bash = shutil.which("bash")
        self.assertIsNotNone(bash)
        if bash is None:
            return
        steam = REPO_ROOT / "steam"
        os_name = "macos" if host_system() == "Darwin" else "linux"
        arch = "arm64" if host_machine().lower() in ("arm64", "aarch64") else "x64"
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            env, install_dir, curl_log, _ = self._stage_install_sh_fixture(
                root,
                target=f"{os_name}-{arch}",
                tag="v0.6.0",
                files=("game.so", "README.md", "NOTICE", "NOTICE-game"),
                copy_steam_assets=True,
            )
            result = subprocess.run(
                [bash, (REPO_ROOT / "steam/install.sh").as_posix(), "v0.6.0"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            home = Path(env["HOME"])
            for icon in sorted(steam.glob("icon-*.png")):
                size = icon.stem.removeprefix("icon-")
                installed = (
                    home / ".local/share/icons/hicolor" / f"{size}x{size}/apps/bof3-enhanced.png"
                )
                self.assertEqual(installed.read_bytes(), icon.read_bytes(), icon.name)
            desktop = home / ".local/share/applications/bof3-enhanced.desktop"
            desktop_text = desktop.read_text(encoding="utf-8")
            self.assertIn(f"Exec={install_dir}/bof3-launcher", desktop_text)
            self.assertIn("Icon=bof3-enhanced", desktop_text)
            urls = curl_log.read_text(encoding="utf-8").splitlines()
            self.assertFalse(any("/main/steam/" in url for url in urls), urls)

    @unittest.skipUnless(sys.platform.startswith("linux"), "uses fake POSIX uname/xattr shims")
    def test_install_sh_clears_macos_quarantine_only_after_checksum_verification(self) -> None:
        bash = shutil.which("bash")
        self.assertIsNotNone(bash)
        if bash is None:
            return
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            env, install_dir, _, xattr_log = self._stage_install_sh_fixture(
                root,
                target="macos-arm64",
                tag="v0.18.0",
                files=("game.dylib", "README.md", "NOTICE", "NOTICE-game"),
                copy_steam_assets=False,
                uname_os="Darwin",
                uname_arch="arm64",
            )
            ok = subprocess.run(
                [bash, (REPO_ROOT / "steam/install.sh").as_posix(), "v0.18.0"],
                env=env,
                capture_output=True,
                text=True,
            )
            self.assertEqual(ok.returncode, 0, ok.stdout + ok.stderr)
            self.assertEqual(
                xattr_log.read_text(encoding="utf-8").strip(),
                f"-dr com.apple.quarantine {install_dir}",
            )

            # Corrupt checksum must abort before touching xattr.
            xattr_log.unlink()
            bad_sums = root / "SHA256SUMS-bad.txt"
            bad_sums.write_text(f"{'0' * 64}  {env['FAKE_ASSET_NAME']}\n", encoding="utf-8")
            bad = subprocess.run(
                [bash, (REPO_ROOT / "steam/install.sh").as_posix(), "v0.18.0"],
                env=dict(env, FAKE_SUMS=str(bad_sums)),
                capture_output=True,
                text=True,
            )
            self.assertNotEqual(bad.returncode, 0)
            self.assertFalse(xattr_log.exists())
