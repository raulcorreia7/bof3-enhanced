#!/usr/bin/env python3
"""Developer workflow helpers invoked by the declarative Makefile."""

from __future__ import annotations

import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
PY_SOURCES = ("tools", "android/build.py", "android/tests")
MD_SOURCES = (
    "AGENTS.md",
    "README.md",
    "CONTRIBUTING.md",
    "CHANGELOG.md",
    "web/README.md",
    "docs/*.md",
)


def _tool_cmd(name: str, fallback: list[str]) -> list[str]:
    if shutil.which(name):
        return [name]
    return fallback


def _run(cmd: list[str], *, env: dict[str, str] | None = None, check: bool = True) -> int:
    result = subprocess.run(cmd, cwd=REPO_ROOT, env=env, check=False)
    if check and result.returncode != 0:
        raise SystemExit(result.returncode)
    return result.returncode


def _cmake_version() -> str:
    text = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"^project\(bof3-port VERSION ([0-9.]+)", text, re.MULTILINE)
    if not match:
        raise SystemExit("Could not parse project(bof3-port VERSION ...) from CMakeLists.txt")
    return match.group(1)


def _expand_md_sources() -> list[str]:
    paths: list[str] = []
    for pattern in MD_SOURCES:
        if "*" in pattern:
            paths.extend(str(p.relative_to(REPO_ROOT)) for p in sorted(REPO_ROOT.glob(pattern)))
        elif (REPO_ROOT / pattern).exists():
            paths.append(pattern)
    return paths


def _c_cpp_files() -> list[str]:
    out = subprocess.check_output(
        [
            "git",
            "ls-files",
            "-z",
            "src/*.c",
            "src/*.cpp",
            "src/*.h",
            "tests/*.cpp",
            "tests/*.h",
            ":!*_spv.c",
            ":!*_spv.h",
        ],
        cwd=REPO_ROOT,
    )
    return [entry.decode("utf-8") for entry in out.split(b"\0") if entry]


def _resolve_clang_format_bin() -> list[str]:
    override = os.environ.get("CLANG_FORMAT", "").strip()
    fmt = (
        shlex.split(override)
        if override
        else _tool_cmd("clang-format", ["uvx", "--quiet", "clang-format@23.1.8"])
    )
    if fmt[:1] == ["uvx"]:
        resolved = subprocess.run(
            [
                *fmt[:-1],
                "--from",
                fmt[-1],
                "python",
                "-c",
                "import shutil; print(shutil.which('clang-format') or '')",
            ],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        binary = resolved.stdout.strip()
        if resolved.returncode == 0 and binary:
            return [binary]
    return fmt


def _run_clang_format(check: bool, jobs: int) -> None:
    fmt = _resolve_clang_format_bin()
    files = _c_cpp_files()
    if not files:
        return
    args = ["--dry-run", "--Werror"] if check else ["-i"]
    if len(fmt) == 1 and shutil.which("xargs"):
        cmd = ["xargs", "-0", "-r", "-P", str(max(1, jobs)), "-n", "32", *fmt, *args]
        proc = subprocess.run(
            cmd,
            input=b"\0".join(f.encode("utf-8") for f in files) + b"\0",
            cwd=REPO_ROOT,
            check=False,
        )
        if proc.returncode != 0:
            raise SystemExit(proc.returncode)
        return
    for chunk_start in range(0, len(files), 32):
        _run([*fmt, *args, *files[chunk_start : chunk_start + 32]])


def cmd_format(args: argparse.Namespace) -> None:
    ruff = _tool_cmd("ruff", ["uvx", "--quiet", "ruff@0.17.8"])
    mdformat = _tool_cmd(
        "mdformat",
        ["uvx", "--quiet", "--with", "mdformat-gfm==0.4.1", "mdformat@0.7.21"],
    )
    if args.check:
        cmds = [
            [*ruff, "format", "--check", *PY_SOURCES],
            [*ruff, "check", *PY_SOURCES],
            [*mdformat, "--check", "--wrap", "100", *_expand_md_sources()],
        ]
        with ThreadPoolExecutor(max_workers=len(cmds) + 1) as pool:
            fmt_future = pool.submit(_run_clang_format, True, args.jobs)
            other_futures = [pool.submit(_run, cmd, check=False) for cmd in cmds]
            fmt_future.result()
            codes = [f.result() for f in other_futures]
        for code in codes:
            if code != 0:
                raise SystemExit(code)
    else:
        _run_clang_format(check=False, jobs=args.jobs)
        _run([*ruff, "format", *PY_SOURCES])
        _run([*ruff, "check", "--fix", *PY_SOURCES])
        _run([*mdformat, "--wrap", "100", *_expand_md_sources()])


def cmd_check_boundaries(args: argparse.Namespace) -> None:
    _run([sys.executable, "tools/ast-grep/check_boundaries.py", "--structure"])
    if shutil.which("ast-grep"):
        _run(
            [
                "ast-grep",
                "test",
                "--config",
                "tools/ast-grep/boundaries/sgconfig.yml",
                "--skip-snapshot-tests",
            ]
        )
        extra = shlex.split(args.boundary_base) if args.boundary_base else []
        _run([sys.executable, "tools/ast-grep/check_boundaries.py", *extra])


def cmd_lint(args: argparse.Namespace) -> None:
    ruff = _tool_cmd("ruff", ["uvx", "--quiet", "ruff@0.17.8"])
    if shutil.which("glslangValidator"):
        _run([sys.executable, "tools/build_shaders.py", "--check"])
    if shutil.which("ast-grep"):
        _run(
            [
                "ast-grep",
                "test",
                "--config",
                "tools/ast-grep/sgconfig.yml",
                "--skip-snapshot-tests",
            ]
        )
        _run(["ast-grep", "scan", "--config", "tools/ast-grep/sgconfig.yml", "src/"])
    _run([*ruff, "check", *PY_SOURCES])
    if shutil.which("ripwire"):
        _run(["ripwire", ".", "--arch=arch_rules.txt"])
    _run([sys.executable, "tools/lint.py", "--build", args.build, "--jobs", str(args.jobs)])


def cmd_release_check(args: argparse.Namespace) -> None:
    kacl = _tool_cmd("kacl-cli", ["uvx", "--quiet", "--from", "python-kacl==0.6.7", "kacl-cli"])
    _run([*kacl, "verify"])
    if not args.tag:
        return
    stripped = args.tag.removeprefix("v")
    base = stripped.split("-", 1)[0]
    cmake_ver = _cmake_version()
    if cmake_ver != base:
        raise SystemExit(
            f"CMakeLists.txt VERSION is {cmake_ver}; {args.tag} needs {base} "
            f"(make release-prepare VERSION={base})"
        )
    if stripped == base:
        rc = _run([*kacl, "get", base], check=False)
        if rc != 0:
            raise SystemExit(
                f"CHANGELOG.md has no [{base}] section (make release-prepare VERSION={base})"
            )
    print(f"{args.tag} is ready to tag")


def cmd_release_prepare(args: argparse.Namespace) -> None:
    git_cliff = _tool_cmd("git-cliff", ["uvx", "--quiet", "git-cliff@2.10.1"])
    kacl = _tool_cmd("kacl-cli", ["uvx", "--quiet", "--from", "python-kacl==0.6.7", "kacl-cli"])
    version = args.version
    if not version:
        bumped = subprocess.check_output(
            [*git_cliff, "--bumped-version"], cwd=REPO_ROOT, text=True
        ).strip()
        version = bumped.removeprefix("v")
    _run([*kacl, "release", version, "--modify", "--auto-link"])
    cmake_path = REPO_ROOT / "CMakeLists.txt"
    updated = re.sub(
        r"^(project\(bof3-port VERSION )[0-9.]+",
        rf"\g<1>{version}",
        cmake_path.read_text(encoding="utf-8"),
        count=1,
        flags=re.MULTILINE,
    )
    cmake_path.write_text(updated, encoding="utf-8")
    cmd_release_check(argparse.Namespace(tag=f"v{version}"))


def cmd_test_asan(args: argparse.Namespace) -> None:
    extra = shlex.split(args.cmake_args) if args.cmake_args else []
    _run(
        [
            "cmake",
            "--preset",
            args.preset,
            f"-DBOF3_DECOMP_DIR={args.decomp_dir}",
            *extra,
        ]
    )
    _run(["cmake", "--build", "--preset", args.preset, "-j", str(args.jobs)])
    env = os.environ.copy()
    env.setdefault("SDL_VIDEO_DRIVER", "offscreen")
    env.setdefault("SDL_AUDIO_DRIVER", "dummy")
    _run(["ctest", "--preset", args.preset, "--output-on-failure", "-j", str(args.jobs)], env=env)


def _find_emcmake() -> str:
    found = shutil.which("emcmake")
    if found:
        return found
    for candidate in ("/usr/lib/emscripten/emcmake",):
        if Path(candidate).is_file():
            return candidate
    raise SystemExit("emcmake not found; install Emscripten or add it to PATH")


def cmd_wasm(args: argparse.Namespace) -> None:
    emcmake = _find_emcmake()
    preset = args.preset
    extra = shlex.split(args.cmake_args) if args.cmake_args else []
    _run([emcmake, "cmake", "--preset", preset, *extra])
    _run(
        [
            "cmake",
            "--build",
            "--preset",
            preset,
            "--target",
            "bof3_base_suite",
            "-j",
            str(args.jobs),
        ]
    )
    if args.test:
        _run(
            [
                "ctest",
                "--test-dir",
                f"build/{preset}",
                "--output-on-failure",
                "-R",
                "^(wasm_smoke_test|core_test|dev_room_layout_test|mod_dispatch_test)$",
            ]
        )


def cmd_wasm_web_image(args: argparse.Namespace) -> None:
    if shutil.which("docker") is None:
        raise SystemExit("docker not found; install Docker or add it to PATH")
    _run([sys.executable, "tools/check_release_assets.py", "web"])
    cmd = ["docker", "build", "-f", "tools/web.Dockerfile", "-t", args.tag]
    if args.platform:
        cmd.extend(["--platform", args.platform])
    if args.push:
        cmd.append("--push")
    cmd.append(".")
    _run(cmd)


def cmd_bench(args: argparse.Namespace) -> None:
    extra = shlex.split(args.bench_args) if args.bench_args else []
    cmd = [
        sys.executable,
        "tools/bench.py",
        "--binary",
        f"build/{args.preset}/bin/bof3-enhanced",
        "--out",
        f"build/{args.preset}/bench",
    ]
    if args.disc:
        cmd.extend(["--disc", args.disc])
    cmd.extend(extra)
    _run(cmd)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    fmt = sub.add_parser("format", help="Format or verify C++, Python, and Markdown files.")
    fmt.add_argument("--check", action="store_true")
    fmt.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    fmt.set_defaults(func=cmd_format)

    bounds = sub.add_parser("check-boundaries", help="Run architecture boundary checks.")
    bounds.add_argument("--boundary-base", default="")
    bounds.set_defaults(func=cmd_check_boundaries)

    lint = sub.add_parser("lint", help="Run shader check, ast-grep, ruff, ripwire, and lint.py.")
    lint.add_argument("--build", required=True)
    lint.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    lint.set_defaults(func=cmd_lint)

    rel_chk = sub.add_parser("release-check", help="Validate CHANGELOG.md and optional tag.")
    rel_chk.add_argument("--tag", default="")
    rel_chk.set_defaults(func=cmd_release_check)

    rel_prep = sub.add_parser("release-prepare", help="Cut [Unreleased] into a release version.")
    rel_prep.add_argument("--version", default="")
    rel_prep.set_defaults(func=cmd_release_prepare)

    asan = sub.add_parser("test-asan", help="Configure, build, and run ASan/UBSan tests.")
    asan.add_argument("--preset", default="linux-x64-asan")
    asan.add_argument("--decomp-dir", default="third_party/bof3-decomp")
    asan.add_argument("--cmake-args", default="")
    asan.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    asan.set_defaults(func=cmd_test_asan)

    wasm = sub.add_parser("wasm", help="Configure, build, and optionally test WebAssembly preset.")
    wasm.add_argument("--preset", default="wasm-dev")
    wasm.add_argument("--cmake-args", default="")
    wasm.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    wasm.add_argument("--test", action="store_true")
    wasm.set_defaults(func=cmd_wasm)

    wasm_img = sub.add_parser(
        "wasm-web-image", help="Build the public WebAssembly static web container image."
    )
    wasm_img.add_argument("--tag", default="bof3-enhanced-web:local")
    wasm_img.add_argument("--platform", default="")
    wasm_img.add_argument("--push", action="store_true")
    wasm_img.set_defaults(func=cmd_wasm_web_image)

    bench = sub.add_parser("bench", help="Run local gameplay benchmarks.")
    bench.add_argument("--preset", default="linux-x64-release")
    bench.add_argument("--disc", default="")
    bench.add_argument("--bench-args", default="")
    bench.set_defaults(func=cmd_bench)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    args.func(args)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
