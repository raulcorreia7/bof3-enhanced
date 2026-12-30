#!/usr/bin/env python3
"""Compile Enhanced Slang shaders to C/C++ SPIR-V tables.

Usage:
  build_shaders.py [--slangc PATH] [--spirv-opt PATH | --no-spirv-opt] [--out PATH] [--stamp PATH] [--check]
"""

from __future__ import annotations

import argparse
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
    ("light_mask.frag.slang", "kLightMaskNoDepthSpv", ("-DLIGHT_MASK_DEPTH_MRT=0",)),
    ("battle_actor.frag.slang", "kBattleActorSpv", ()),
    ("battle_reveal.frag.slang", "kBattleRevealSpv", ()),
    ("material_normal.frag.slang", "kMaterialNormalSpv", ()),
    ("field_effects.frag.slang", "kFieldEffectsSpv", ()),
    ("light_scene.frag.slang", "kLightSceneSpv", ()),
    ("light_occupancy.comp.slang", "kLightOccupancySpv", ()),
    ("light_cascade.frag.slang", "kLightCascadeSpv", ()),
    ("light_ao.frag.slang", "kLightAoSpv", ()),
    ("light_ao.frag.slang", "kLightAoSingleSpv", ("-DLIGHT_AO_VIS_MRT=0",)),
    # Slang -O2/-O3 emits SPIR-V 1.4 scalar-condition vector OpSelect on this shader;
    # compile at -O1 and let spirv-opt -O optimize it under vulkan1.1 rules.
    ("light_composite.frag.slang", "kLightCompositeSpv", ("-O1",)),
    ("psx.frag.slang", "kPsxMsaaBlendFragSpv", ("-DPSX_MSAA_DST=1",)),
    ("psx.frag.slang", "kPsxLayerFragSpv", ("-DPSX_LAYER_PASS=1",)),
    ("layer_composite.frag.slang", "kLayerCompositeFragSpv", ()),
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


def compile_table(
    shader_dir: Path,
    entries: tuple[tuple[str, str, tuple[str, ...]], ...],
    slangc: str,
    spirv_opt: str | None = None,
) -> dict[str, bytes]:
    """Compile every shader entry in parallel and return ``symbol -> SPIR-V bytes``."""
    spirv_val = shutil.which("spirv-val")
    with tempfile.TemporaryDirectory(prefix="bof3-shaders-") as temp:
        temp_dir = Path(temp)
        workers = min(len(entries), os.cpu_count() or 1)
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
                for shader, symbol, extra_flags in entries
            }
            return {symbol: future.result() for symbol, future in futures.items()}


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
    args = parser.parse_args(argv)

    header_out = args.output if args.output is not None else DEFAULT_ENHANCED_OUT
    spirv_opt = resolve_spirv_opt(args.spirv_opt, args.no_spirv_opt)
    try:
        compiled = compile_table(ENHANCED_SHADER_DIR, ENHANCED_SHADERS, args.slangc, spirv_opt)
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
