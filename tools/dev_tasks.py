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
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent


def _default_jobs() -> int:
    cpus = os.cpu_count() or 4
    raw = os.environ.get("BOF3_MAX_JOBS", "").strip()
    if raw.isdigit() and int(raw) >= 1:
        return min(cpus, int(raw))
    return cpus


def _load_limit(args: argparse.Namespace) -> int:
    explicit = getattr(args, "load_limit", None)
    if explicit and explicit >= 1:
        return explicit
    raw = os.environ.get("BOF3_LOAD_LIMIT", "").strip()
    if raw.isdigit() and int(raw) >= 1:
        return int(raw)
    return max(1, getattr(args, "jobs", _default_jobs()))


def _ninja_load_args(load_limit: int) -> list[str]:
    if sys.platform.startswith("win"):
        return []
    return ["--", "-l", str(max(1, load_limit))]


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
        fmt_jobs = min(max(1, jobs), 8)
        cmd = ["xargs", "-0", "-r", "-P", str(fmt_jobs), "-n", "32", *fmt, *args]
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
    if not shutil.which("ast-grep"):
        _run([sys.executable, "tools/ast-grep/check_boundaries.py", "--structure"])
        return
    extra = shlex.split(args.boundary_base) if args.boundary_base else []
    cmds = [
        [sys.executable, "tools/ast-grep/check_boundaries.py", "--all", *extra],
        [
            "ast-grep",
            "test",
            "--config",
            "tools/ast-grep/boundaries/sgconfig.yml",
            "--skip-snapshot-tests",
        ],
    ]
    with ThreadPoolExecutor(max_workers=len(cmds)) as pool:
        codes = list(pool.map(lambda c: _run(c, check=False), cmds))
    for code in codes:
        if code != 0:
            raise SystemExit(code)


def cmd_lint(args: argparse.Namespace) -> None:
    t_start = time.monotonic()
    ruff = _tool_cmd("ruff", ["uvx", "--quiet", "ruff@0.17.8"])
    extra = shlex.split(args.boundary_base) if getattr(args, "boundary_base", "") else []
    tasks = [
        lambda: _capture_step("luau", [sys.executable, "tools/check_luau.py"]),
        lambda: _capture_step("ruff", [*ruff, "check", *PY_SOURCES]),
    ]
    if shutil.which("ast-grep"):
        tasks.append(
            lambda: _capture_steps(
                "boundaries",
                [
                    [sys.executable, "tools/ast-grep/check_boundaries.py", "--all", *extra],
                    [
                        "ast-grep",
                        "test",
                        "--config",
                        "tools/ast-grep/boundaries/sgconfig.yml",
                        "--skip-snapshot-tests",
                    ],
                ],
            )
        )
        tasks.append(
            lambda: _capture_steps(
                "ast-grep",
                [
                    [
                        "ast-grep",
                        "test",
                        "--config",
                        "tools/ast-grep/sgconfig.yml",
                        "--skip-snapshot-tests",
                    ],
                    ["ast-grep", "scan", "--config", "tools/ast-grep/sgconfig.yml", "src/"],
                ],
            )
        )
    else:
        tasks.append(
            lambda: _capture_step(
                "boundaries",
                [sys.executable, "tools/ast-grep/check_boundaries.py", "--structure"],
            )
        )
    if shutil.which("slangc"):
        tasks.append(
            lambda: _capture_step("shaders", [sys.executable, "tools/build_shaders.py", "--check"])
        )
    if shutil.which("ripwire"):
        tasks.append(lambda: _capture_step("ripwire", ["ripwire", ".", "--arch=arch_rules.txt"]))

    with ThreadPoolExecutor(max_workers=min(len(tasks), max(1, args.jobs))) as pool:
        results: list[_StepResult] = list(pool.map(lambda fn: fn(), tasks))

    for r in results:
        if r.status == "FAIL" and r.output:
            print(f"\n=== {r.name} FAILED ===\n{r.output}", file=sys.stderr)
    _print_preflight_summary(results, time.monotonic() - t_start)
    if any(r.status == "FAIL" for r in results):
        raise SystemExit(1)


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
    load_limit = _load_limit(args)
    _run(
        [
            "cmake",
            "--build",
            "--preset",
            args.preset,
            "-j",
            str(args.jobs),
            *_ninja_load_args(load_limit),
        ]
    )
    env = os.environ.copy()
    env.setdefault("SDL_VIDEO_DRIVER", "offscreen")
    env.setdefault("SDL_AUDIO_DRIVER", "dummy")
    _run(
        [
            "ctest",
            "--preset",
            args.preset,
            "--output-on-failure",
            "-j",
            str(args.jobs),
            "--test-load",
            str(load_limit),
        ],
        env=env,
    )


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
    load_limit = _load_limit(args)
    _run(
        [
            "cmake",
            "--build",
            "--preset",
            preset,
            "--target",
            "base_suite",
            "-j",
            str(args.jobs),
            *_ninja_load_args(load_limit),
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


@dataclass
class _StepResult:
    name: str
    status: str  # PASS | FAIL | SKIP
    elapsed: float
    detail: str = ""
    output: str = ""


def _capture_step(
    name: str,
    cmd: list[str],
    *,
    env: dict[str, str] | None = None,
) -> _StepResult:
    t0 = time.monotonic()
    proc = subprocess.run(cmd, cwd=REPO_ROOT, env=env, capture_output=True, text=True, check=False)
    elapsed = time.monotonic() - t0
    if proc.returncode == 0:
        return _StepResult(name, "PASS", elapsed)
    return _StepResult(
        name,
        "FAIL",
        elapsed,
        detail=f"exit {proc.returncode}",
        output=(proc.stdout + proc.stderr).strip(),
    )


def _capture_steps(
    name: str, cmds: list[list[str]], *, env: dict[str, str] | None = None
) -> _StepResult:
    t0 = time.monotonic()
    chunks: list[str] = []
    for cmd in cmds:
        proc = subprocess.run(
            cmd, cwd=REPO_ROOT, env=env, capture_output=True, text=True, check=False
        )
        if proc.returncode != 0:
            chunks.append(f"$ {' '.join(cmd)}\n{(proc.stdout + proc.stderr).strip()}")
            return _StepResult(
                name,
                "FAIL",
                time.monotonic() - t0,
                detail=f"exit {proc.returncode}",
                output="\n\n".join(chunks),
            )
    return _StepResult(name, "PASS", time.monotonic() - t0)


def _default_boundary_base() -> str:
    for ref in ("origin/main", "HEAD^1"):
        proc = subprocess.run(
            ["git", "rev-parse", "--verify", "-q", ref],
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if proc.returncode == 0:
            return ref
    return ""


def _find_android_sdk() -> Path | None:
    sdk = Path(os.environ.get("ANDROID_HOME") or (Path.home() / "Android/sdk"))
    if (sdk / "platforms").is_dir() and (sdk / "build-tools").is_dir():
        return sdk
    return None


def _print_preflight_summary(results: list[_StepResult], total: float) -> None:
    width = max((len(r.name) for r in results), default=12)
    print(f"\n{'step':<{width}}  {'status':<6}  {'time':>7}  detail")
    print(f"{'-' * width}  {'-' * 6}  {'-' * 7}  ------")
    for r in results:
        print(f"{r.name:<{width}}  {r.status:<6}  {r.elapsed:>6.2f}s  {r.detail}")
    print(f"{'-' * width}  {'-' * 6}  {'-' * 7}  ------")
    failed = sum(1 for r in results if r.status == "FAIL")
    print(f"{'total':<{width}}  {'FAIL' if failed else 'PASS':<6}  {total:>6.2f}s  {failed} failed")


def _preflight_stage1_tasks(args: argparse.Namespace, sdk: Path | None) -> list:
    boundary_base = args.boundary_base.strip() or _default_boundary_base()
    base_args = shlex.split(boundary_base) if boundary_base else []
    kacl = _tool_cmd("kacl-cli", ["uvx", "--quiet", "--from", "python-kacl==0.6.7", "kacl-cli"])
    tasks = [
        lambda: _capture_step(
            "format",
            [sys.executable, "tools/dev_tasks.py", "format", "--check", "--jobs", str(args.jobs)],
        ),
        lambda: _capture_step(
            "luau", [sys.executable, "tools/check_luau.py", "--allow-missing-tools"]
        ),
        lambda: _capture_step(
            "tools-tests", [sys.executable, "-m", "unittest", "discover", "-s", "tools/tests"]
        ),
    ]
    if args.skip_release_check:
        tasks.append(lambda: _StepResult("release-check", "SKIP", 0.0, "skipped"))
    else:
        tasks.append(
            lambda: _capture_step(
                "release-check",
                [sys.executable, "tools/dev_tasks.py", "release-check", "--tag", args.tag]
                if args.tag
                else [*kacl, "verify"],
            )
        )
    if not args.skip_android:
        tasks.append(
            lambda: _capture_step(
                "android-tests",
                [sys.executable, "-m", "unittest", "discover", "-s", "android/tests"],
            )
        )
        sdl_java = REPO_ROOT / "third_party/SDL/android-project/app/src/main/java"
        if not sdl_java.is_dir():
            tasks.append(lambda: _StepResult("android-java", "SKIP", 0.0, "no SDL submodule"))
        elif shutil.which("javac") and sdk is not None:
            env = os.environ.copy()
            env.setdefault("ANDROID_HOME", str(sdk))
            tasks.append(
                lambda: _capture_step(
                    "android-java",
                    [sys.executable, "android/build.py", "--check-java"],
                    env=env,
                )
            )
        else:
            tasks.append(lambda: _StepResult("android-java", "SKIP", 0.0, "no javac/SDK"))

    if shutil.which("ast-grep"):
        tasks.append(
            lambda: _capture_steps(
                "boundaries",
                [
                    [sys.executable, "tools/ast-grep/check_boundaries.py", "--all", *base_args],
                    [
                        "ast-grep",
                        "test",
                        "--config",
                        "tools/ast-grep/boundaries/sgconfig.yml",
                        "--skip-snapshot-tests",
                    ],
                ],
            )
        )
        tasks.append(
            lambda: _capture_steps(
                "ast-grep",
                [
                    [
                        "ast-grep",
                        "test",
                        "--config",
                        "tools/ast-grep/sgconfig.yml",
                        "--skip-snapshot-tests",
                    ],
                    ["ast-grep", "scan", "--config", "tools/ast-grep/sgconfig.yml", "src/"],
                ],
            )
        )
    else:
        tasks.append(
            lambda: _capture_step(
                "boundaries",
                [sys.executable, "tools/ast-grep/check_boundaries.py", "--structure"],
            )
        )
        tasks.append(lambda: _StepResult("ast-grep", "SKIP", 0.0, "no ast-grep"))

    if shutil.which("ripwire"):
        tasks.append(lambda: _capture_step("ripwire", ["ripwire", ".", "--arch=arch_rules.txt"]))
        tasks.append(lambda: _capture_step("ripwire-quality", ["ripwire", ".", "--quality-delta"]))
    else:
        tasks.append(lambda: _StepResult("ripwire", "SKIP", 0.0, "no ripwire"))

    if shutil.which("slangc"):
        tasks.append(
            lambda: _capture_step("shaders", [sys.executable, "tools/build_shaders.py", "--check"])
        )
    else:
        tasks.append(lambda: _StepResult("shaders", "SKIP", 0.0, "no slangc"))
    return tasks


def _preflight_build_stage(args: argparse.Namespace) -> list[_StepResult]:
    out: list[_StepResult] = []
    build_dir = REPO_ROOT / "build" / args.preset
    if not (build_dir / "build.ninja").is_file():
        cfg = _capture_step(
            "configure",
            [
                "cmake",
                "--preset",
                args.preset,
                f"-DBOF3_DECOMP_DIR={args.decomp_dir}",
                "-DBOF3_GAME=ON",
                "-DBOF3_PK4=ON",
            ],
        )
        out.append(cfg)
        if cfg.status == "FAIL":
            return out

    load_limit = _load_limit(args)
    bld = _capture_step(
        "build",
        [
            "cmake",
            "--build",
            "--preset",
            args.preset,
            "-j",
            str(args.jobs),
            *_ninja_load_args(load_limit),
        ],
    )
    out.append(bld)
    if bld.status != "PASS":
        return out

    env = os.environ.copy()
    env.setdefault("SDL_VIDEO_DRIVER", "offscreen")
    env.setdefault("SDL_AUDIO_DRIVER", "dummy")
    out.append(
        _capture_step(
            "ctest",
            [
                "ctest",
                "--preset",
                args.preset,
                "-L",
                "small|medium",
                "--output-on-failure",
                "-j",
                str(args.jobs),
                "--test-load",
                str(load_limit),
            ],
            env=env,
        )
    )
    return out


def _preflight_full_stage(args: argparse.Namespace, sdk: Path | None) -> list[_StepResult]:
    out = [
        _capture_step(
            "asan",
            [
                sys.executable,
                "tools/dev_tasks.py",
                "test-asan",
                "--decomp-dir",
                args.decomp_dir,
                "--jobs",
                str(args.jobs),
            ],
        )
    ]
    ndk = os.environ.get("ANDROID_NDK_HOME") or str(
        (sdk / "ndk/30.0.16248370") if sdk is not None else Path("/opt/android-ndk")
    )
    if sdk is not None and (Path(ndk) / "build/cmake/android.toolchain.cmake").is_file():
        out.append(
            _capture_step(
                "android-apk",
                [
                    "make",
                    "android",
                    f"ANDROID_HOME={sdk}",
                    f"ANDROID_NDK_HOME={ndk}",
                    f"BOF3_DECOMP_DIR={args.decomp_dir}",
                    f"JOBS={args.jobs}",
                ],
            )
        )
    else:
        out.append(_StepResult("android-apk", "SKIP", 0.0, "no Android NDK"))
    return out


def cmd_preflight(args: argparse.Namespace) -> None:
    t_start = time.monotonic()
    sdk = _find_android_sdk()
    tasks = _preflight_stage1_tasks(args, sdk)
    with ThreadPoolExecutor(max_workers=len(tasks)) as pool:
        results: list[_StepResult] = list(pool.map(lambda fn: fn(), tasks))

    if not args.skip_build:
        results.extend(_preflight_build_stage(args))
    if args.full and not any(r.status == "FAIL" for r in results):
        results.extend(_preflight_full_stage(args, sdk))

    for r in results:
        if r.status == "FAIL" and r.output:
            print(f"\n=== {r.name} FAILED ===\n{r.output}", file=sys.stderr)
    _print_preflight_summary(results, time.monotonic() - t_start)
    if any(r.status == "FAIL" for r in results):
        raise SystemExit(1)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)

    fmt = sub.add_parser("format", help="Format or verify C++, Python, and Markdown files.")
    fmt.add_argument("--check", action="store_true")
    fmt.add_argument("--jobs", type=int, default=_default_jobs())
    fmt.set_defaults(func=cmd_format)

    bounds = sub.add_parser("check-boundaries", help="Run architecture boundary checks.")
    bounds.add_argument("--boundary-base", default="")
    bounds.set_defaults(func=cmd_check_boundaries)

    lint = sub.add_parser(
        "lint", help="Run boundaries, Luau, shader check, ast-grep, ruff, and ripwire."
    )
    lint.add_argument("--boundary-base", default="")
    lint.add_argument("--jobs", type=int, default=_default_jobs())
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
    asan.add_argument("--jobs", type=int, default=_default_jobs())
    asan.add_argument("--load-limit", type=int, default=0)
    asan.set_defaults(func=cmd_test_asan)

    wasm = sub.add_parser("wasm", help="Configure, build, and optionally test WebAssembly preset.")
    wasm.add_argument("--preset", default="wasm-dev")
    wasm.add_argument("--cmake-args", default="")
    wasm.add_argument("--jobs", type=int, default=_default_jobs())
    wasm.add_argument("--load-limit", type=int, default=0)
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

    preflight = sub.add_parser(
        "preflight", help="Run fast parallel local CI-parity checks and optional dev build/test."
    )
    preflight.add_argument("--preset", default="linux-dev")
    preflight.add_argument("--decomp-dir", default="third_party/bof3-decomp")
    preflight.add_argument("--boundary-base", default="")
    preflight.add_argument("--jobs", type=int, default=_default_jobs())
    preflight.add_argument("--load-limit", type=int, default=0)
    preflight.add_argument("--skip-build", action="store_true")
    preflight.add_argument("--skip-android", action="store_true")
    preflight.add_argument("--skip-release-check", action="store_true")
    preflight.add_argument("--full", action="store_true")
    preflight.add_argument("--tag", default="")
    preflight.set_defaults(func=cmd_preflight)

    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    args.func(args)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
