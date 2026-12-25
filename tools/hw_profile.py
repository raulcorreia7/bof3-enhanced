#!/usr/bin/env python3
"""Run artificial hardware-profile smoke and benchmark checks for constrained targets.

Profiles constrain CPU affinity/quota (when host tools permit), enforce peak RSS budgets,
sample steady-state RSS drift on Linux, inspect ELF ISA/glibc requirements, and reuse
tools/bench.py for frame timing extraction.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any

try:
    import resource
except ImportError:
    resource = None

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import bench  # noqa: E402

SCHEMA = 1
GLIBC_RE = re.compile(r"GLIBC_(\d+\.\d+)")
ISA_HIGH_RE = re.compile(r"ISA needed:.*x86-64-v[2-9]")
ISA_LINE_RE = re.compile(r"(ISA needed:[^\n]*)")
VM_RSS_RE = re.compile(r"^VmRSS:\s+(\d+)\s+kB$", re.MULTILINE)
MAX_RSS_WARN_BYTES_LINUX = 1024.0
MAX_RSS_BYTES_DARWIN = 1024.0 * 1024.0
RSS_SAMPLE_INTERVAL_S = 0.05
VERIFY_RELEASE_SCRIPT = TOOLS_DIR / "verify_release.sh"
DEFAULT_VULKAN_ICD_DIRS = (
    Path("/etc/vulkan/icd.d"),
    Path("/usr/share/vulkan/icd.d"),
    Path("/usr/local/share/vulkan/icd.d"),
)
_SOFTWARE_ICD_TOKENS = ("lvp", "llvmpipe", "swiftshader")
_ARCH32_ICD_TOKENS = ("i686", "i386")


@dataclass(frozen=True)
class Profile:
    name: str
    description: str
    cores: int
    cpu_quota: str | None
    memory_max: str | None
    rss_budget_mib: float
    steady_rss_growth_mib: float | None
    width: int
    height: int
    renderer: str
    frames: int
    warmup_vblanks: int
    settings: tuple[tuple[str, str], ...]
    check_cross_arm64: bool = False
    check_abi: bool = False
    glibc_max: str = "2.41"


PROFILES: dict[str, Profile] = {
    "rpi3": Profile(
        name="rpi3",
        description="Raspberry Pi 3B+ (4-core affinity, 1280x720 lightweight, RSS <= 256 MiB)",
        cores=4,
        cpu_quota="200%",
        memory_max="512M",
        rss_budget_mib=256.0,
        steady_rss_growth_mib=16.0,
        width=1280,
        height=720,
        renderer="software",
        frames=3600,
        warmup_vblanks=240,
        settings=(
            ("window.width", "1280"),
            ("window.height", "720"),
            ("video.internal_res", "1"),
            ("video.widescreen", "16_9"),
            ("video.texture_scale", "off"),
            ("video.aa_mode", "off"),
            ("video.post_aa", "off"),
            ("video.display_effect", "off"),
            ("video.scene_preset", "vanilla"),
            ("video.radiance_cascades", "off"),
            ("video.soft_shadows", "off"),
            ("video.motion_interpolation", "off"),
            ("video.frame_limit", "60"),
        ),
        check_cross_arm64=True,
    ),
    "low-end": Profile(
        name="low-end",
        description="Low-end baseline (2-core affinity, 150% CPU quota, 384M MemoryMax, RSS <= 192 MiB)",
        cores=2,
        cpu_quota="150%",
        memory_max="384M",
        rss_budget_mib=192.0,
        steady_rss_growth_mib=16.0,
        width=1280,
        height=720,
        renderer="software",
        frames=3600,
        warmup_vblanks=240,
        settings=(
            ("window.width", "1280"),
            ("window.height", "720"),
            ("video.internal_res", "1"),
            ("video.widescreen", "16_9"),
            ("video.texture_scale", "off"),
            ("video.aa_mode", "off"),
            ("video.post_aa", "off"),
            ("video.display_effect", "off"),
            ("video.scene_preset", "vanilla"),
            ("video.radiance_cascades", "off"),
            ("video.soft_shadows", "off"),
            ("video.motion_interpolation", "off"),
            ("video.frame_limit", "60"),
        ),
    ),
    "steamdeck": Profile(
        name="steamdeck",
        description="Steam Deck LCD/OLED (4-core Zen 2, 1280x800 HD-2D + RC + HFR, RSS <= 512 MiB)",
        cores=4,
        cpu_quota=None,
        memory_max="1024M",
        rss_budget_mib=512.0,
        steady_rss_growth_mib=32.0,
        width=1280,
        height=800,
        renderer="vulkan",
        frames=6000,
        warmup_vblanks=240,
        settings=(
            ("window.width", "1280"),
            ("window.height", "800"),
            ("video.look_preset", "steam_deck"),
            ("video.widescreen", "16_10"),
            ("video.scene_preset", "hd2d"),
            ("video.radiance_cascades", "low"),
            ("video.motion_interpolation", "standard"),
            ("video.frame_limit", "90"),
        ),
        check_abi=True,
        glibc_max="2.41",
    ),
}


def version_tuple(ver: str) -> tuple[int, ...]:
    return tuple(int(part) for part in ver.split("."))


def parse_max_glibc(version_info_text: str) -> str | None:
    versions = GLIBC_RE.findall(version_info_text)
    if not versions:
        return None
    return max(versions, key=version_tuple)


def parse_x86_isa(notes_text: str) -> tuple[str | None, bool]:
    match = ISA_LINE_RE.search(notes_text)
    line = match.group(1).strip() if match else None
    requires_newer = bool(ISA_HIGH_RE.search(notes_text))
    return line, requires_newer


def _run_readelf(args: list[str]) -> str:
    try:
        proc = subprocess.run(
            ["readelf", *args],
            capture_output=True,
            text=True,
            timeout=15,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return ""
    return proc.stdout + proc.stderr


def check_binary_abi(binary: Path, glibc_max: str = "2.41") -> dict[str, Any]:
    if not shutil.which("readelf"):
        return {"available": False, "glibc_max": glibc_max, "targets": []}
    targets: list[Path] = [binary]
    for mod_name in ("game.so",):
        sibling = binary.parent / mod_name
        if sibling.is_file():
            targets.append(sibling)
    results: list[dict[str, Any]] = []
    for target in targets:
        ver_out = _run_readelf(["--version-info", str(target)])
        notes_out = _run_readelf(["--notes", str(target)])
        glibc = parse_max_glibc(ver_out)
        isa_line, isa_too_high = parse_x86_isa(notes_out)
        glibc_ok = glibc is None or version_tuple(glibc) <= version_tuple(glibc_max)
        results.append(
            {
                "file": target.name,
                "max_glibc": glibc,
                "glibc_ok": glibc_ok,
                "isa_needed": isa_line,
                "isa_ok": not isa_too_high,
            }
        )
    return {"available": True, "glibc_max": glibc_max, "targets": results}


def check_arm64_toolchain() -> dict[str, str | None]:
    return {
        "aarch64_compiler": shutil.which("aarch64-linux-gnu-gcc"),
        "qemu_aarch64": shutil.which("qemu-aarch64"),
    }


def _affinity_spec(cores: int) -> str | None:
    if cores < 1:
        return None
    if hasattr(os, "sched_getaffinity"):
        available = sorted(os.sched_getaffinity(0))
    else:
        count = os.cpu_count() or 0
        available = list(range(count))
    chosen = available[:cores]
    if not chosen:
        return None
    if chosen == list(range(chosen[0], chosen[0] + len(chosen))):
        return f"{chosen[0]}-{chosen[-1]}" if len(chosen) > 1 else str(chosen[0])
    return ",".join(str(cpu) for cpu in chosen)


def _systemd_scope_usable() -> bool:
    if not sys.platform.startswith("linux") or not shutil.which("systemd-run"):
        return False
    try:
        proc = subprocess.run(
            ["systemd-run", "--user", "--scope", "--quiet", "true"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            timeout=5,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return False
    return proc.returncode == 0


def _icd_sort_key(path: Path) -> tuple[int, int, str]:
    name = path.name.lower()
    is_sw = int(any(tok in name for tok in _SOFTWARE_ICD_TOKENS))
    is_32 = int(any(tok in name for tok in _ARCH32_ICD_TOKENS))
    return (is_sw, is_32, name)


def _list_icd_files(search_dirs: tuple[Path, ...]) -> list[Path]:
    seen: set[Path] = set()
    files: list[Path] = []
    for icd_dir in search_dirs:
        if not icd_dir.is_dir():
            continue
        for entry in sorted(icd_dir.glob("*.json")):
            resolved = entry.resolve()
            if resolved not in seen and resolved.is_file():
                seen.add(resolved)
                files.append(resolved)
    return sorted(files, key=_icd_sort_key)


def _icd_from_env(env: dict[str, str]) -> Path | None:
    for var in ("VK_DRIVER_FILES", "VK_ICD_FILENAMES"):
        for part in env.get(var, "").split(os.pathsep):
            if part and Path(part).is_file():
                return Path(part).resolve()
    return None


def resolve_single_icd(
    spec: str,
    search_dirs: tuple[Path, ...] = DEFAULT_VULKAN_ICD_DIRS,
    env: dict[str, str] | None = None,
) -> Path | None:
    """Resolve a single Vulkan ICD JSON file path to avoid multi-GPU RSS inflation."""
    active_env = os.environ if env is None else env
    if spec == "auto":
        env_icd = _icd_from_env(active_env)
        if env_icd is not None:
            return env_icd
        candidates = _list_icd_files(search_dirs)
        return candidates[0] if candidates else None

    candidate = Path(spec)
    if candidate.is_file():
        return candidate.resolve()
    needle = spec.lower()
    candidates = _list_icd_files(search_dirs)
    for entry in candidates:
        if entry.name.lower() == needle:
            return entry
    matches = [entry for entry in candidates if needle in entry.name.lower()]
    if matches:
        return matches[0]
    raise ValueError(f"Vulkan ICD not found: {spec}")


def _quota_to_cpus(cpu_quota: str | None, cores: int) -> str | None:
    if cpu_quota and cpu_quota.endswith("%"):
        try:
            pct = float(cpu_quota[:-1])
        except ValueError:
            pct = 0.0
        if pct > 0.0:
            cpus = pct / 100.0
            return str(int(cpus)) if cpus.is_integer() else f"{cpus:.2f}".rstrip("0").rstrip(".")
    if cores > 0:
        return str(cores)
    return None


def detect_container_runtime() -> str | None:
    for candidate in ("podman", "docker"):
        if shutil.which(candidate):
            return candidate
    return None


def _dedupe_mounts(mounts: list[tuple[Path, str]] | None) -> list[tuple[Path, str]]:
    if not mounts:
        return []
    result: list[tuple[Path, str]] = []
    by_path: dict[Path, int] = {}
    for src, mode in mounts:
        resolved = src.resolve()
        if resolved in by_path:
            idx = by_path[resolved]
            if mode == "rw" and result[idx][1] != "rw":
                result[idx] = (resolved, "rw")
            continue
        by_path[resolved] = len(result)
        result.append((resolved, mode))
    return result


def wrap_container_command(
    cmd: list[str],
    profile: Profile,
    image: str,
    *,
    env_overrides: dict[str, str] | None = None,
    mounts: list[tuple[Path, str]] | None = None,
    workdir: Path | None = None,
    runtime: str | None = None,
) -> tuple[list[str], str]:
    chosen = runtime or detect_container_runtime()
    if not chosen:
        raise RuntimeError("Container runtime not found (need podman or docker for --container)")
    wrapped = [chosen, "run", "--rm", "--network=none"]
    notes: list[str] = [f"image={image}"]
    cpus = _quota_to_cpus(profile.cpu_quota, profile.cores)
    if cpus:
        wrapped.extend(["--cpus", cpus])
        notes.append(f"cpus={cpus}")
    if profile.memory_max:
        wrapped.extend(["--memory", profile.memory_max, "--memory-swap", profile.memory_max])
        notes.append(f"memory={profile.memory_max}")
    for mount_path, mode in _dedupe_mounts(mounts):
        wrapped.extend(["-v", f"{mount_path}:{mount_path}:{mode}"])
    if workdir is not None:
        wrapped.extend(["-w", str(workdir.resolve())])
    for key, value in (env_overrides or {}).items():
        wrapped.extend(["-e", f"{key}={value}"])
    wrapped.append(image)
    wrapped.extend(cmd)
    return wrapped, f"{Path(chosen).name}(" + ",".join(notes) + ")"


def wrap_command(
    cmd: list[str],
    profile: Profile,
    *,
    use_affinity: bool = True,
    use_systemd: bool = True,
    container_image: str | None = None,
    env_overrides: dict[str, str] | None = None,
    mounts: list[tuple[Path, str]] | None = None,
    workdir: Path | None = None,
) -> tuple[list[str], list[str]]:
    if container_image:
        wrapped_ctr, label = wrap_container_command(
            cmd,
            profile,
            container_image,
            env_overrides=env_overrides,
            mounts=mounts,
            workdir=workdir,
        )
        return wrapped_ctr, [label]
    wrapped = list(cmd)
    wrappers: list[str] = []
    if use_affinity and sys.platform.startswith("linux") and shutil.which("taskset"):
        spec = _affinity_spec(profile.cores)
        if spec:
            wrapped = ["taskset", "-c", spec, *wrapped]
            wrappers.append(f"taskset -c {spec}")
    if use_systemd and (profile.cpu_quota or profile.memory_max) and _systemd_scope_usable():
        scope_args = ["systemd-run", "--user", "--scope", "--quiet"]
        notes: list[str] = []
        if profile.cpu_quota:
            scope_args.extend(["-p", f"CPUQuota={profile.cpu_quota}"])
            notes.append(f"CPUQuota={profile.cpu_quota}")
        if profile.memory_max:
            scope_args.extend(["-p", f"MemoryMax={profile.memory_max}"])
            notes.append(f"MemoryMax={profile.memory_max}")
        wrapped = [*scope_args, "--", *wrapped]
        wrappers.append("systemd-run(" + ",".join(notes) + ")")
    return wrapped, wrappers


def build_game_command(
    binary: Path,
    profile: Profile,
    disc: Path | None,
    frames: int,
    report_path: Path | None,
    extra_args: list[str] | None = None,
) -> list[str]:
    cmd = [str(binary)]
    if disc is None:
        cmd.append("--version")
        return cmd
    cmd.extend(["--disc", str(disc), "--frames", str(frames), "--fast-cd-load"])
    cmd.extend(["--offscreen", "--unthrottled"])
    if report_path is not None:
        cmd.extend(["--report", str(report_path)])
    for key, value in profile.settings:
        cmd.extend(["--set", f"{key}={value}"])
    if extra_args:
        cmd.extend(extra_args)
    return cmd


def _ru_maxrss_to_mib(raw_maxrss: float) -> float:
    divisor = MAX_RSS_BYTES_DARWIN if sys.platform == "darwin" else MAX_RSS_WARN_BYTES_LINUX
    return raw_maxrss / divisor


def read_proc_rss_mib(pid: int) -> float | None:
    if not sys.platform.startswith("linux"):
        return None
    try:
        text = Path(f"/proc/{pid}/status").read_text(encoding="utf-8")
    except OSError:
        return None
    match = VM_RSS_RE.search(text)
    if not match:
        return None
    return int(match.group(1)) / 1024.0


def compute_rss_drift(samples: list[float]) -> tuple[float | None, float | None, float | None]:
    """Compare second-half baseline RSS against tail RSS to exclude startup allocation."""
    if len(samples) < 8:
        return None, None, None
    count = len(samples)
    w_start = count // 2
    w_end = max(w_start + 1, (count * 13) // 20)
    t_start = max(w_end, (count * 17) // 20)
    warmup = statistics.median(samples[w_start:w_end])
    end = statistics.median(samples[t_start:])
    return round(warmup, 2), round(end, 2), round(end - warmup, 2)


def _sample_rss_loop(pid: int, stop: threading.Event, samples: list[float]) -> None:
    while not stop.is_set():
        rss = read_proc_rss_mib(pid)
        if rss is not None and rss > 0.0:
            samples.append(rss)
        stop.wait(RSS_SAMPLE_INTERVAL_S)


def _wait_child(proc: subprocess.Popen[bytes]) -> tuple[int, float, float, float]:
    if hasattr(os, "wait4"):
        _, status, rusage = os.wait4(proc.pid, 0)
        exit_code = os.waitstatus_to_exitcode(status)
        proc.returncode = exit_code
        return (
            exit_code,
            rusage.ru_utime,
            rusage.ru_stime,
            _ru_maxrss_to_mib(float(rusage.ru_maxrss)),
        )
    before = resource.getrusage(resource.RUSAGE_CHILDREN) if resource else None
    exit_code = proc.wait()
    after = resource.getrusage(resource.RUSAGE_CHILDREN) if resource else None
    if before is None or after is None:
        return exit_code, 0.0, 0.0, 0.0
    return (
        exit_code,
        after.ru_utime - before.ru_utime,
        after.ru_stime - before.ru_stime,
        _ru_maxrss_to_mib(float(after.ru_maxrss)),
    )


def run_measured(
    cmd: list[str],
    env: dict[str, str],
    log_path: Path,
    *,
    sample_rss: bool = False,
) -> dict[str, Any]:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    rss_samples: list[float] = []
    stop_event = threading.Event()
    started = time.monotonic()
    with log_path.open("wb") as log:
        proc = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env)
        sampler: threading.Thread | None = None
        if sample_rss and sys.platform.startswith("linux"):
            sampler = threading.Thread(
                target=_sample_rss_loop,
                args=(proc.pid, stop_event, rss_samples),
                daemon=True,
            )
            sampler.start()
        try:
            exit_code, user_s, sys_s, max_rss_mib = _wait_child(proc)
        finally:
            stop_event.set()
            if sampler is not None:
                sampler.join(timeout=1.0)
    wall_s = time.monotonic() - started
    warmup_mib, end_mib, growth_mib = compute_rss_drift(rss_samples)
    if rss_samples:
        max_rss_mib = max(max_rss_mib, max(rss_samples))
    return {
        "exit_code": exit_code,
        "wall_s": round(wall_s, 3),
        "user_s": round(user_s, 3),
        "sys_s": round(sys_s, 3),
        "cpu_s": round(user_s + sys_s, 3),
        "max_rss_mib": round(max_rss_mib, 2),
        "rss_samples": len(rss_samples),
        "rss_warmup_mib": warmup_mib,
        "rss_end_mib": end_mib,
        "rss_growth_mib": growth_mib,
    }


def extract_frame_metrics(
    trace_path: Path | None,
    report: dict[str, Any],
    warmup_vblanks: int,
) -> dict[str, Any]:
    samples = bench._read_trace(trace_path, warmup_vblanks)
    frametime = report.get("frametime", {})
    sim = frametime.get("sim_ms_per_vblank", {})
    if samples:
        return {
            "source": "trace",
            "samples": len(samples),
            "p50_ms": bench._percentile(samples, 0.50),
            "p95_ms": bench._percentile(samples, 0.95),
            "p99_ms": bench._percentile(samples, 0.99),
            "max_ms": max(samples),
            "sim_p50_ms": sim.get("p50"),
            "presents_per_second": frametime.get("host_presents_per_second"),
        }
    wall = frametime.get("wall_ms_per_presented_frame", {})
    return {
        "source": "report" if wall else "none",
        "samples": frametime.get("host_presents"),
        "p50_ms": wall.get("p50"),
        "p95_ms": wall.get("p95"),
        "p99_ms": wall.get("p99"),
        "max_ms": wall.get("max"),
        "sim_p50_ms": sim.get("p50"),
        "presents_per_second": frametime.get("host_presents_per_second"),
    }


def _check_entry(name: str, status: str, detail: str) -> dict[str, str]:
    return {"name": name, "status": status, "detail": detail}


def evaluate_checks(
    profile: Profile,
    run_result: dict[str, Any],
    abi: dict[str, Any] | None,
    *,
    strict_abi: bool,
    has_disc: bool,
) -> list[dict[str, str]]:
    checks: list[dict[str, str]] = []
    exit_code = run_result["exit_code"]
    checks.append(
        _check_entry(
            "exit_code",
            "pass" if exit_code == 0 else "fail",
            f"exit={exit_code}",
        )
    )
    rss = float(run_result["max_rss_mib"])
    checks.append(
        _check_entry(
            "rss_budget",
            "pass" if rss <= profile.rss_budget_mib else "fail",
            f"{rss:.2f} MiB <= {profile.rss_budget_mib:.0f} MiB",
        )
    )
    if has_disc and profile.steady_rss_growth_mib is not None:
        growth = run_result.get("rss_growth_mib")
        if growth is None:
            checks.append(_check_entry("steady_rss_growth", "skip", "insufficient /proc samples"))
        else:
            ok = growth <= profile.steady_rss_growth_mib
            checks.append(
                _check_entry(
                    "steady_rss_growth",
                    "pass" if ok else "fail",
                    f"delta={growth:+.2f} MiB <= {profile.steady_rss_growth_mib:.0f} MiB",
                )
            )
    if abi and abi.get("available"):
        for target in abi.get("targets", []):
            isa_status = "pass" if target["isa_ok"] else ("fail" if strict_abi else "warn")
            isa_detail = target["isa_needed"] or "no x86-64 ISA note"
            checks.append(_check_entry(f"isa:{target['file']}", isa_status, isa_detail))
            glibc_val = target["max_glibc"] or "unknown"
            glibc_status = "pass" if target["glibc_ok"] else ("fail" if strict_abi else "warn")
            checks.append(
                _check_entry(
                    f"glibc:{target['file']}",
                    glibc_status,
                    f"max={glibc_val} (SteamOS target <= {abi['glibc_max']})",
                )
            )
    return checks


def _fmt_ms(value: Any) -> str:
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        return f"{value:.2f}"
    return "-"


def format_summary(result: dict[str, Any]) -> str:
    run = result["run"]
    metrics = result["frame_metrics"]
    lines = [
        f"### Hardware profile: `{result['profile']}`",
        "",
        f"- Mode: `{result['mode']}` (renderer `{result['renderer']}`, {result['resolution']})",
        f"- Build type: `{result.get('build_type') or 'unknown'}`",
        f"- Wrappers: `{', '.join(result['wrappers']) if result['wrappers'] else 'none (host default)'}`",
    ]
    if result.get("single_icd"):
        lines.append(f"- Vulkan single ICD: `{result['single_icd']}`")
    if result.get("container"):
        lines.append(f"- Container image: `{result['container']}`")
    lines.extend(
        [
            f"- Wall / CPU: `{run['wall_s']:.3f}s` / `{run['cpu_s']:.3f}s`",
            f"- Peak RSS: `{run['max_rss_mib']:.2f} MiB` (budget `{result['rss_budget_mib']:.0f} MiB`)",
        ]
    )
    if run.get("rss_growth_mib") is not None:
        lines.append(
            f"- Steady-state RSS: warmup `{run['rss_warmup_mib']:.2f} MiB`, "
            f"end `{run['rss_end_mib']:.2f} MiB`, delta `{run['rss_growth_mib']:+.2f} MiB`"
        )
    if metrics.get("source") != "none":
        lines.append(
            f"- Frame times ({metrics['source']}, n={metrics['samples']}): "
            f"p50 `{_fmt_ms(metrics['p50_ms'])} ms`, "
            f"p95 `{_fmt_ms(metrics['p95_ms'])} ms`, "
            f"p99 `{_fmt_ms(metrics['p99_ms'])} ms`, "
            f"max `{_fmt_ms(metrics['max_ms'])} ms`"
        )
    if result.get("arm64_toolchain"):
        tc = result["arm64_toolchain"]
        lines.append(
            f"- Optional ARM64 cross tools: "
            f"gcc=`{tc['aarch64_compiler'] or 'missing'}`, "
            f"qemu=`{tc['qemu_aarch64'] or 'missing'}`"
        )
    if result.get("verify_release"):
        vr = result["verify_release"]
        lines.append(f"- `verify_release.sh`: `{vr['status']}` (exit {vr['exit_code']})")
    lines.extend(["", "| Check | Status | Detail |", "| --- | --- | --- |"])
    for item in result["checks"]:
        lines.append(f"| {item['name']} | {item['status']} | {item['detail']} |")
    return "\n".join(lines)


def _run_verify_release(package: Path) -> dict[str, Any]:
    try:
        proc = subprocess.run(
            [str(VERIFY_RELEASE_SCRIPT), str(package)],
            capture_output=True,
            text=True,
            timeout=120,
            check=False,
        )
    except (OSError, subprocess.SubprocessError) as exc:
        return {"status": "fail", "exit_code": 1, "output": str(exc)}
    return {
        "status": "pass" if proc.returncode == 0 else "fail",
        "exit_code": proc.returncode,
        "output": (proc.stdout + proc.stderr).strip(),
    }


def run_profile(
    profile: Profile,
    binary: Path,
    out_dir: Path,
    *,
    disc: Path | None = None,
    frames: int | None = None,
    renderer: str | None = None,
    package: Path | None = None,
    strict_abi: bool = False,
    no_affinity: bool = False,
    no_systemd: bool = False,
    single_icd: str | None = None,
    container: str | None = None,
    extra_args: list[str] | None = None,
) -> dict[str, Any]:
    out_dir.mkdir(parents=True, exist_ok=True)
    chosen_renderer = renderer or profile.renderer
    run_frames = frames if frames is not None else profile.frames
    resolved_bin = binary.resolve()
    resolved_disc = disc.resolve() if disc is not None else None
    report_path = (out_dir / "report.json").resolve() if resolved_disc is not None else None
    trace_path = (out_dir / "trace.csv").resolve() if resolved_disc is not None else None
    log_path = out_dir / "run.log"

    icd_path = resolve_single_icd(single_icd) if single_icd else None
    env_overrides: dict[str, str] = {
        "SDL_VIDEO_DRIVER": "offscreen",
        "SDL_AUDIO_DRIVER": "dummy",
        "BOF3_RENDERER": chosen_renderer,
    }
    if trace_path is not None:
        env_overrides["CORE_FRAMETIME_LOG"] = str(trace_path)
    if icd_path is not None:
        env_overrides["VK_DRIVER_FILES"] = str(icd_path)
        env_overrides["VK_ICD_FILENAMES"] = str(icd_path)

    container_mounts: list[tuple[Path, str]] = []
    if container:
        container_mounts.append((resolved_bin.parent, "ro"))
        container_mounts.append((out_dir.resolve(), "rw"))
        if resolved_disc is not None:
            disc_mount = resolved_disc if resolved_disc.is_dir() else resolved_disc.parent
            container_mounts.append((disc_mount, "ro"))
        if icd_path is not None:
            container_mounts.append((icd_path.parent, "ro"))

    raw_cmd = build_game_command(
        resolved_bin,
        profile,
        resolved_disc,
        run_frames,
        report_path,
        extra_args,
    )
    wrapped_cmd, wrappers = wrap_command(
        raw_cmd,
        profile,
        use_affinity=not no_affinity,
        use_systemd=not no_systemd,
        container_image=container,
        env_overrides=env_overrides if container else None,
        mounts=container_mounts if container else None,
        workdir=out_dir.resolve() if container else None,
    )
    env = os.environ.copy()
    env.update(env_overrides)

    run_result = run_measured(wrapped_cmd, env, log_path, sample_rss=resolved_disc is not None)
    report = bench._read_report(report_path) if report_path is not None else {}
    frame_metrics = extract_frame_metrics(trace_path, report, profile.warmup_vblanks)
    abi = check_binary_abi(resolved_bin, profile.glibc_max) if profile.check_abi else None
    arm64_tc = check_arm64_toolchain() if profile.check_cross_arm64 else None
    checks = evaluate_checks(
        profile,
        run_result,
        abi,
        strict_abi=strict_abi,
        has_disc=resolved_disc is not None,
    )
    verify_release = _run_verify_release(package) if package is not None else None
    if verify_release is not None:
        checks.append(
            _check_entry(
                "verify_release",
                verify_release["status"],
                f"exit={verify_release['exit_code']}",
            )
        )

    result: dict[str, Any] = {
        "schema": SCHEMA,
        "profile": profile.name,
        "description": profile.description,
        "mode": "disc-benchmark" if resolved_disc is not None else "smoke-no-disc",
        "renderer": chosen_renderer,
        "resolution": f"{profile.width}x{profile.height}",
        "build_type": bench.detect_build_type(resolved_bin),
        "rss_budget_mib": profile.rss_budget_mib,
        "wrappers": wrappers,
        "single_icd": str(icd_path) if icd_path is not None else None,
        "container": container,
        "command": wrapped_cmd,
        "run": run_result,
        "frame_metrics": frame_metrics,
        "abi": abi,
        "arm64_toolchain": arm64_tc,
        "verify_release": verify_release,
        "checks": checks,
        "passed": all(item["status"] != "fail" for item in checks),
    }
    (out_dir / "summary.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    (out_dir / "summary.md").write_text(format_summary(result) + "\n", encoding="utf-8")
    return result


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--profile", choices=sorted(PROFILES), required=True)
    parser.add_argument("--binary", type=Path, default=bench.DEFAULT_BINARY)
    parser.add_argument("--disc", type=Path, default=None)
    parser.add_argument("--out", type=Path, default=None)
    parser.add_argument("--frames", type=int, default=None)
    parser.add_argument("--renderer", choices=("auto", "vulkan", "software"), default=None)
    parser.add_argument("--package", type=Path, default=None)
    parser.add_argument("--strict-abi", action="store_true")
    parser.add_argument("--no-affinity", action="store_true")
    parser.add_argument("--no-systemd", action="store_true")
    parser.add_argument(
        "--single-icd",
        nargs="?",
        const="auto",
        default=None,
        metavar="PATH_OR_NAME",
        help="Pin a single Vulkan ICD JSON (auto or file/name) to avoid multi-GPU RSS inflation.",
    )
    parser.add_argument(
        "--container",
        default=None,
        metavar="IMAGE",
        help="Run inside podman/docker with profile --cpus, --memory, and --memory-swap limits.",
    )
    parser.add_argument("extra", nargs="*")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    profile = PROFILES[args.profile]
    if not args.binary.is_file():
        print(f"hw_profile: binary not found: {args.binary}", file=sys.stderr)
        return 2
    disc = args.disc
    if disc is None and os.environ.get("BOF3_DISC"):
        disc = Path(os.environ["BOF3_DISC"])
    out_dir = args.out or (bench.DEFAULT_OUT.parent / "hw-profile" / profile.name)
    try:
        result = run_profile(
            profile,
            args.binary,
            out_dir,
            disc=disc,
            frames=args.frames,
            renderer=args.renderer,
            package=args.package,
            strict_abi=args.strict_abi,
            no_affinity=args.no_affinity,
            no_systemd=args.no_systemd,
            single_icd=args.single_icd,
            container=args.container,
            extra_args=args.extra,
        )
    except (ValueError, RuntimeError) as exc:
        print(f"hw_profile: {exc}", file=sys.stderr)
        return 2
    print(format_summary(result))
    print(f"\nWrote {out_dir / 'summary.json'}")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
