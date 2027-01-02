#!/usr/bin/env python3
"""Compile Enhanced Slang shaders to C/C++ SPIR-V tables.

Usage:
  build_shaders.py [--slangc PATH] [--spirv-opt PATH | --no-spirv-opt] [--out PATH] [--stamp PATH] [--check]
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ENHANCED_SHADER_DIR = ROOT / "src" / "engine" / "platform" / "video" / "shaders"
DEFAULT_ENHANCED_OUT = ENHANCED_SHADER_DIR / "psx_spv.h"
BYTES_PER_LINE = 32

STAGE_MAP = {
    "vert": "vertex",
    "frag": "fragment",
    "comp": "compute",
}

# (slang filename, C++ symbol name, extra slangc flags)
ENHANCED_SHADERS: tuple[tuple[str, str, tuple[str, ...]], ...] = (
    ("psx.vert.slang", "kPsxVertSpv", ()),
    ("psx.frag.slang", "kPsxFragSpv", ()),
    ("light_mask.frag.slang", "kLightMaskSpv", ()),
    ("battle_actor.frag.slang", "kBattleActorSpv", ()),
    ("battle_reveal.frag.slang", "kBattleRevealSpv", ()),
    ("material_normal.frag.slang", "kMaterialNormalSpv", ()),
    ("field_effects.frag.slang", "kFieldEffectsSpv", ()),
    ("light_scene.frag.slang", "kLightSceneSpv", ()),
    ("light_occupancy.comp.slang", "kLightOccupancySpv", ()),
    ("light_sole_contact.comp.slang", "kLightSoleContactSpv", ()),
    ("light_cascade.frag.slang", "kLightCascadeSpv", ()),
    ("light_ao.frag.slang", "kLightAoSpv", ()),
    ("aura_seed.frag.slang", "kAuraSeedSpv", ("-O1",)),
    ("aura_field.frag.slang", "kAuraFieldSpv", ("-O1",)),
    # Slang -O2/-O3 emits SPIR-V 1.4 scalar-condition vector OpSelect on this shader;
    # compile at -O1 and let spirv-opt -O optimize it under vulkan1.1 rules.
    ("light_composite.frag.slang", "kLightCompositeSpv", ("-O1",)),
    ("psx.frag.slang", "kPsxMsaaBlendFragSpv", ("-DPSX_MSAA_DST=1",)),
    ("layer_composite.frag.slang", "kLayerCompositeFragSpv", ()),
    ("layer_composite.frag.slang", "kFacetCompositeFragSpv", ("-DFACET_COMPOSITE=1",)),
    ("weather_particle.vert.slang", "kWeatherParticleVertSpv", ()),
    ("weather_particle.frag.slang", "kWeatherParticleFragSpv", ()),
    ("clear.vert.slang", "kClearVertSpv", ()),
    ("clear.frag.slang", "kClearFragSpv", ()),
    ("present.vert.slang", "kPresentVertSpv", ()),
    ("present.frag.slang", "kPresentFragSpv", ()),
    ("post_fxaa.frag.slang", "kPostFxaaFragSpv", ()),
    ("post_crt.frag.slang", "kPostCrtFragSpv", ()),
    ("post_crt_heavy.frag.slang", "kPostCrtHeavyFragSpv", ()),
    ("post_ntsc.frag.slang", "kPostNtscFragSpv", ()),
    ("post_lcd.frag.slang", "kPostLcdFragSpv", ()),
    ("post_selective_glow.frag.slang", "kPostSelectiveGlowFragSpv", ()),
    ("post_cool_shadows.frag.slang", "kPostCoolShadowsFragSpv", ()),
    ("post_deband.frag.slang", "kPostDebandFragSpv", ()),
    ("post_chroma.frag.slang", "kPostChromaFragSpv", ()),
    ("post_downsample.frag.slang", "kPostDownsampleFragSpv", ()),
    ("post_fsr_easu.frag.slang", "kPostFsrEasuFragSpv", ()),
    ("post_fsr_rcas.frag.slang", "kPostFsrRcasFragSpv", ()),
    ("post_smaa_edge.frag.slang", "kPostSmaaEdgeFragSpv", ()),
    ("post_smaa_weight.frag.slang", "kPostSmaaWeightFragSpv", ()),
    ("post_smaa_blend.frag.slang", "kPostSmaaBlendFragSpv", ()),
    ("post_cmaa2_edge.frag.slang", "kPostCmaa2EdgeFragSpv", ()),
    ("post_cmaa2_blend.frag.slang", "kPostCmaa2BlendFragSpv", ()),
    ("post_bloom_down.frag.slang", "kPostBloomDownFragSpv", ()),
    ("post_bloom_up.frag.slang", "kPostBloomUpFragSpv", ()),
    ("post_dof.frag.slang", "kPostDofFragSpv", ()),
    ("ui2d.vert.slang", "kUI2dVertSpv", ()),
    ("ui2d.frag.slang", "kUI2dFragSpv", ()),
    ("upscale_mmpx.comp.slang", "kUpscaleMmpxCompSpv", ()),
)


def format_xxd_bytes(data: bytes, bytes_per_line: int = BYTES_PER_LINE) -> str:
    """Format raw bytes identically to ``xxd -i -c 32`` with two-space indentation."""
    if not data:
        return ""
    lines: list[str] = []
    last_index = len(data) - 1
    for start in range(0, len(data), bytes_per_line):
        chunk = data[start : start + bytes_per_line]
        encoded = ", ".join(f"0x{byte:02x}" for byte in chunk)
        suffix = "," if start + len(chunk) <= last_index else ""
        lines.append(f"  {encoded}{suffix}")
    return "\n".join(lines)


def compile_one(
    slangc: str,
    spirv_opt: str | None,
    spirv_val: str | None,
    source: Path,
    extra_flags: tuple[str, ...],
    output: Path,
) -> bytes:
    """Compile one Slang source to Vulkan 1.1 SPIR-V 1.3, optimize, and validate."""
    stage_ext = source.name.removesuffix(".slang").rsplit(".", 1)[-1]
    stage = STAGE_MAP.get(stage_ext)
    if stage is None:
        raise RuntimeError(f"cannot infer shader stage from {source.name}")
    has_opt_flag = any(flag.startswith("-O") for flag in extra_flags)
    opt_flags = () if has_opt_flag else ("-O3",)
    cmd = [
        slangc,
        "-std",
        "2026",
        *opt_flags,
        "-target",
        "spirv",
        "-profile",
        "spirv_1_3",
        "-emit-spirv-directly",
        # Older Android Vulkan drivers reject OpSource Slang even for SPIR-V 1.3.
        "-separate-debug-info",
        "-fvk-use-entrypoint-name",
        "-entry",
        "main",
        "-stage",
        stage,
        "-I",
        str(source.parent),
        *extra_flags,
        str(source),
        "-o",
        str(output),
    ]
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        detail = (result.stdout + result.stderr).strip()
        raise RuntimeError(f"slangc failed for {source.name}:\n{detail}")
    if spirv_opt is not None:
        opt_output = output.with_suffix(".opt.spv")
        opt_res = subprocess.run(
            [
                spirv_opt,
                "-O",
                "--target-env=vulkan1.1",
                "--preserve-bindings",
                "--strip-debug",
                "--compact-ids",
                str(output),
                "-o",
                str(opt_output),
            ],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if opt_res.returncode != 0:
            detail = (opt_res.stdout + opt_res.stderr).strip()
            raise RuntimeError(f"spirv-opt failed for {source.name}:\n{detail}")
        opt_output.replace(output)
    if spirv_val is not None:
        val_res = subprocess.run(
            [spirv_val, "--target-env", "vulkan1.1", str(output)],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        if val_res.returncode != 0:
            detail = (val_res.stdout + val_res.stderr).strip()
            raise RuntimeError(f"spirv-val failed for {source.name}:\n{detail}")
    return output.read_bytes()


def _tool_fingerprint(tool: str | None) -> str:
    """Return a stable compiler identity for cache keys across hosts and upgrades."""
    if not tool:
        return "none"
    try:
        result = subprocess.run(
            [tool, "--version"],
            cwd=ROOT,
            capture_output=True,
            text=True,
            check=False,
            timeout=10,
        )
        version = (result.stdout + result.stderr).strip().splitlines()
        if version:
            return version[0].strip()
    except (OSError, subprocess.SubprocessError):
        pass
    return Path(tool).name


def shader_source_digest(shader_dir: Path) -> str:
    """Hash every Slang source so any include or entrypoint change invalidates the cache."""
    digest = hashlib.sha256(Path(__file__).read_bytes())
    for path in sorted(shader_dir.rglob("*.slang")):
        if not path.is_file():
            continue
        digest.update(path.relative_to(shader_dir).as_posix().encode("utf-8"))
        digest.update(b"\0")
        digest.update(path.read_bytes())
        digest.update(b"\0")
    return digest.hexdigest()


def _cache_path(
    cache_dir: Path,
    symbol: str,
    shader: str,
    extra_flags: tuple[str, ...],
    source_digest: str,
    tool_key: str,
) -> Path:
    key = hashlib.sha256(
        "\0".join(
            [
                "shader-cache-v1",
                source_digest,
                symbol,
                shader,
                ",".join(extra_flags),
                tool_key,
            ]
        ).encode("utf-8")
    ).hexdigest()
    return cache_dir / f"{symbol}-{key[:32]}.spv"


def _write_cache(path: Path, payload: bytes) -> None:
    if path.is_file() and path.read_bytes() == payload:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(
        dir=path.parent, prefix=f".{path.name}.", suffix=".tmp", delete=False
    ) as handle:
        handle.write(payload)
        temporary = Path(handle.name)
    try:
        os.chmod(temporary, 0o644)
        temporary.replace(path)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def compile_table(
    shader_dir: Path,
    entries: tuple[tuple[str, str, tuple[str, ...]], ...],
    slangc: str,
    spirv_opt: str | None = None,
    cache_dir: Path | None = None,
) -> dict[str, bytes]:
    """Compile every shader entry in parallel, reusing unchanged cached SPIR-V."""
    spirv_val = shutil.which("spirv-val")
    compiled: dict[str, bytes] = {}
    pending: list[tuple[str, str, tuple[str, ...], Path]] = []
    source_digest = shader_source_digest(shader_dir) if cache_dir is not None else ""
    if cache_dir is not None:
        tool_key = "\0".join(
            [_tool_fingerprint(slangc), _tool_fingerprint(spirv_opt), _tool_fingerprint(spirv_val)]
        )
        for shader, symbol, extra_flags in entries:
            cache_path = _cache_path(
                cache_dir,
                symbol,
                shader,
                extra_flags,
                source_digest,
                tool_key,
            )
            if cache_path.is_file():
                compiled[symbol] = cache_path.read_bytes()
            else:
                pending.append((shader, symbol, extra_flags, cache_path))
    else:
        pending = [(shader, symbol, extra_flags, Path()) for shader, symbol, extra_flags in entries]

    if pending:
        with tempfile.TemporaryDirectory(prefix="bof3-shaders-") as temp:
            temp_dir = Path(temp)
            workers = min(len(pending), os.cpu_count() or 1)
            with ThreadPoolExecutor(max_workers=workers) as pool:
                futures = {
                    symbol: pool.submit(
                        compile_one,
                        slangc,
                        spirv_opt,
                        spirv_val,
                        shader_dir / shader,
                        extra_flags,
                        temp_dir / f"{symbol}.spv",
                    )
                    for shader, symbol, extra_flags, _ in pending
                }
                for _shader, symbol, _extra_flags, cache_path in pending:
                    data = futures[symbol].result()
                    compiled[symbol] = data
                    if cache_dir is not None:
                        _write_cache(cache_path, data)
    return compiled


def render_enhanced(compiled: dict[str, bytes]) -> tuple[str, str]:
    """Render Enhanced C/C++ ``psx_spv.h`` and plain C ``psx_spv.c`` contents."""
    header_lines = [
        "// clang-format off",
        "#pragma once",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "#ifdef __cplusplus",
        "namespace platform::gfx",
        "{",
        'extern "C"',
        "{",
        "#endif",
    ]
    source_lines = [
        "// clang-format off",
        '#include "engine/platform/video/shaders/psx_spv.h"',
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
    ]
    for _, symbol, _ in ENHANCED_SHADERS:
        data = compiled[symbol]
        header_lines.append(f"extern const uint8_t {symbol}[];")
        header_lines.append(f"extern const size_t {symbol}Len;")
        source_lines.append(f"const uint8_t {symbol}[] = {{")
        formatted = format_xxd_bytes(data)
        if formatted:
            source_lines.append(formatted)
        source_lines.append("};")
        source_lines.append(f"const size_t {symbol}Len = {len(data)}U;")
        source_lines.append("")
    header_lines.extend(["#ifdef __cplusplus", "}", "}", "#endif"])
    return "\n".join(header_lines) + "\n", "\n".join(source_lines) + "\n"


def write_if_changed(path: Path, text: str) -> None:
    """Atomically write UTF-8 text only when file contents differ."""
    data = text.encode("utf-8")
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(
        dir=path.parent, prefix=f".{path.name}.", suffix=".tmp", delete=False
    ) as temp:
        temp.write(data)
        temporary = Path(temp.name)
    try:
        os.chmod(temporary, 0o644)
        temporary.replace(path)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def sibling_c_path(header_path: Path) -> Path:
    """Map an Enhanced header path to its generated ``.c`` companion."""
    if header_path.suffix == ".h":
        return header_path.with_suffix(".c")
    return Path(f"{header_path}.c")


def check_outputs(expected: list[tuple[Path, str]]) -> int:
    """Compare generated text against disk and return 1 if any output is stale."""
    stale = False
    for path, content in expected:
        current = path.read_bytes() if path.is_file() else b""
        if current != content.encode("utf-8"):
            print(
                f"error: {path} is stale; run 'python3 tools/build_shaders.py' "
                "to regenerate from .slang sources",
                file=sys.stderr,
            )
            stale = True
    return 1 if stale else 0


def resolve_spirv_opt(explicit: str | None, disable: bool) -> str | None:
    """Resolve explicit opt-in ``spirv-opt`` path so default builds stay deterministic across hosts."""
    if disable or not explicit:
        return None
    return explicit


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--slangc", default=os.environ.get("SLANGC", "slangc"))
    parser.add_argument("--spirv-opt", dest="spirv_opt", default=os.environ.get("SPIRV_OPT"))
    parser.add_argument("--no-spirv-opt", action="store_true")
    parser.add_argument("--out", "--output", dest="output", type=Path, default=None)
    parser.add_argument("--stamp", type=Path, default=None)
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--cache-dir", type=Path, default=None)
    parser.add_argument("--no-cache", action="store_true")
    args = parser.parse_args(argv)

    header_out = args.output if args.output is not None else DEFAULT_ENHANCED_OUT
    spirv_opt = resolve_spirv_opt(args.spirv_opt, args.no_spirv_opt)
    cache_dir = None
    if not args.no_cache:
        cache_env = os.environ.get("BOF3_SHADER_CACHE")
        cache_dir = args.cache_dir or (
            Path(cache_env) if cache_env else ROOT / "build" / "shader-cache"
        )
    try:
        compiled = compile_table(
            ENHANCED_SHADER_DIR,
            ENHANCED_SHADERS,
            args.slangc,
            spirv_opt,
            cache_dir,
        )
    except (OSError, RuntimeError) as error:
        print(error, file=sys.stderr)
        return 1

    header_text, source_text = render_enhanced(compiled)
    outputs = [(header_out, header_text), (sibling_c_path(header_out), source_text)]

    if args.check:
        return check_outputs(outputs)

    for path, content in outputs:
        write_if_changed(path, content)
    if args.stamp is not None:
        args.stamp.parent.mkdir(parents=True, exist_ok=True)
        args.stamp.touch()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
