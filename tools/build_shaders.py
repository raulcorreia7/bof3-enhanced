#!/usr/bin/env python3
"""Compile Enhanced or Classic GLSL shaders to C++ SPIR-V tables.

Usage:
  build_shaders.py [--target enhanced|classic] [--glslang PATH]
                   [--out PATH] [--stamp PATH] [--check]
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
ENHANCED_SHADER_DIR = ROOT / "src" / "platform" / "video" / "shaders"
CLASSIC_SHADER_DIR = ROOT / "src" / "platform" / "classic" / "video" / "shaders"
DEFAULT_ENHANCED_OUT = ENHANCED_SHADER_DIR / "psx_spv.h"
BYTES_PER_LINE = 32

# (glsl filename, C++ symbol name, extra glslang flags)
ENHANCED_SHADERS: tuple[tuple[str, str, tuple[str, ...]], ...] = (
    ("psx.vert.glsl", "kPsxVertSpv", ()),
    ("psx.frag.glsl", "kPsxFragSpv", ()),
    ("light_mask.frag.glsl", "kLightMaskSpv", ()),
    ("light_mask.frag.glsl", "kLightMaskNoDepthSpv", ("-DLIGHT_MASK_DEPTH_MRT=0",)),
    ("battle_actor.frag.glsl", "kBattleActorSpv", ()),
    ("battle_reveal.frag.glsl", "kBattleRevealSpv", ()),
    ("material_normal.frag.glsl", "kMaterialNormalSpv", ()),
    ("field_effects.frag.glsl", "kFieldEffectsSpv", ()),
    ("light_scene.frag.glsl", "kLightSceneSpv", ()),
    ("light_cascade.frag.glsl", "kLightCascadeSpv", ()),
    ("light_ao.frag.glsl", "kLightAoSpv", ()),
    ("light_composite.frag.glsl", "kLightCompositeSpv", ()),
    ("psx.frag.glsl", "kPsxMsaaBlendFragSpv", ("-DPSX_MSAA_DST=1",)),
    ("psx.frag.glsl", "kPsxLayerFragSpv", ("-DPSX_LAYER_PASS=1",)),
    ("layer_composite.frag.glsl", "kLayerCompositeFragSpv", ()),
    ("weather_particle.vert.glsl", "kWeatherParticleVertSpv", ()),
    ("weather_particle.frag.glsl", "kWeatherParticleFragSpv", ()),
    ("clear.vert.glsl", "kClearVertSpv", ()),
    ("clear.frag.glsl", "kClearFragSpv", ()),
    ("present.vert.glsl", "kPresentVertSpv", ()),
    ("present.frag.glsl", "kPresentFragSpv", ()),
    ("post_fxaa.frag.glsl", "kPostFxaaFragSpv", ()),
    ("post_crt.frag.glsl", "kPostCrtFragSpv", ()),
    ("post_crt_heavy.frag.glsl", "kPostCrtHeavyFragSpv", ()),
    ("post_ntsc.frag.glsl", "kPostNtscFragSpv", ()),
    ("post_lcd.frag.glsl", "kPostLcdFragSpv", ()),
    ("post_selective_glow.frag.glsl", "kPostSelectiveGlowFragSpv", ()),
    ("post_cool_shadows.frag.glsl", "kPostCoolShadowsFragSpv", ()),
    ("post_deband.frag.glsl", "kPostDebandFragSpv", ()),
    ("post_chroma.frag.glsl", "kPostChromaFragSpv", ()),
    ("post_downsample.frag.glsl", "kPostDownsampleFragSpv", ()),
    ("post_fsr_easu.frag.glsl", "kPostFsrEasuFragSpv", ()),
    ("post_fsr_rcas.frag.glsl", "kPostFsrRcasFragSpv", ()),
    ("post_smaa_edge.frag.glsl", "kPostSmaaEdgeFragSpv", ()),
    ("post_smaa_weight.frag.glsl", "kPostSmaaWeightFragSpv", ()),
    ("post_smaa_blend.frag.glsl", "kPostSmaaBlendFragSpv", ()),
    ("post_cmaa2_edge.frag.glsl", "kPostCmaa2EdgeFragSpv", ()),
    ("post_cmaa2_blend.frag.glsl", "kPostCmaa2BlendFragSpv", ()),
    ("post_bloom_down.frag.glsl", "kPostBloomDownFragSpv", ()),
    ("post_bloom_up.frag.glsl", "kPostBloomUpFragSpv", ()),
    ("post_dof.frag.glsl", "kPostDofFragSpv", ()),
    ("post_vignette.frag.glsl", "kPostVignetteFragSpv", ()),
    ("ui2d.vert.glsl", "kUI2dVertSpv", ()),
    ("ui2d.frag.glsl", "kUI2dFragSpv", ()),
    ("upscale_mmpx.comp.glsl", "kUpscaleMmpxCompSpv", ()),
)

CLASSIC_SHADERS: tuple[tuple[str, str, tuple[str, ...]], ...] = (
    ("psx.vert.glsl", "kPsxVertSpv", ()),
    ("psx.frag.glsl", "kPsxFragSpv", ()),
    ("clear.vert.glsl", "kClearVertSpv", ()),
    ("clear.frag.glsl", "kClearFragSpv", ()),
    ("present.vert.glsl", "kPresentVertSpv", ()),
    ("present.frag.glsl", "kPresentFragSpv", ()),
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
    glslang: str,
    spirv_opt: str | None,
    source: Path,
    extra_flags: tuple[str, ...],
    output: Path,
) -> bytes:
    """Compile one GLSL source to SPIR-V bytes and optionally run ``spirv-opt``."""
    stage = source.name.removesuffix(".glsl").rsplit(".", 1)[-1]
    cmd = [glslang, "-V", "--target-env", "vulkan1.0", "-S", stage, *extra_flags]
    cmd.extend([str(source), "-o", str(output)])
    result = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        detail = (result.stdout + result.stderr).strip()
        raise RuntimeError(f"glslangValidator failed for {source.name}:\n{detail}")
    if spirv_opt is not None:
        optimized = output.with_suffix(".opt.spv")
        opt_cmd = [
            spirv_opt,
            "--target-env=vulkan1.0",
            "-Os",
            "--strip-debug",
            str(output),
            "-o",
            str(optimized),
        ]
        opt_res = subprocess.run(opt_cmd, cwd=ROOT, capture_output=True, text=True, check=False)
        if opt_res.returncode != 0:
            detail = (result.stdout + result.stderr + opt_res.stdout + opt_res.stderr).strip()
            raise RuntimeError(f"spirv-opt failed for {source.name}:\n{detail}")
        optimized.replace(output)
    return output.read_bytes()


def compile_table(
    shader_dir: Path,
    entries: tuple[tuple[str, str, tuple[str, ...]], ...],
    glslang: str,
    *,
    optimize: bool,
) -> dict[str, bytes]:
    """Compile every shader entry in parallel and return ``symbol -> SPIR-V bytes``."""
    spirv_opt = shutil.which("spirv-opt") if optimize else None
    with tempfile.TemporaryDirectory(prefix="bof3-shaders-") as temp:
        temp_dir = Path(temp)
        workers = min(len(entries), os.cpu_count() or 1)
        with ThreadPoolExecutor(max_workers=workers) as pool:
            futures = {
                symbol: pool.submit(
                    compile_one,
                    glslang,
                    spirv_opt,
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
        "namespace platform",
        "{",
        'extern "C"',
        "{",
        "#endif",
    ]
    source_lines = [
        "// clang-format off",
        '#include "platform/video/shaders/psx_spv.h"',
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


def render_classic(compiled: dict[str, bytes]) -> str:
    """Render Classic inline constexpr ``psx_spv.h`` contents."""
    lines = [
        "// clang-format off",
        "#pragma once",
        "#include <cstddef>",
        "#include <cstdint>",
        "namespace platform {",
    ]
    for _, symbol, _ in CLASSIC_SHADERS:
        data = compiled[symbol]
        encoded = ",".join(f"0x{byte:02x}" for byte in data) + ","
        lines.append(f"inline constexpr std::uint8_t {symbol}[] = {{{encoded}}};")
        lines.append(f"inline constexpr std::size_t {symbol}Len = sizeof({symbol});")
    lines.append("}")
    return "\n".join(lines) + "\n"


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


def check_outputs(expected: list[tuple[Path, str]], target: str) -> int:
    """Compare generated text against disk and return 1 if any output is stale."""
    stale = False
    for path, content in expected:
        current = path.read_bytes() if path.is_file() else b""
        if current != content.encode("utf-8"):
            print(
                f"error: {path} is stale; run 'python3 tools/build_shaders.py --target {target}' "
                "to regenerate from .glsl sources",
                file=sys.stderr,
            )
            stale = True
    return 1 if stale else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=("enhanced", "classic"), default="enhanced")
    parser.add_argument("--glslang", default="glslangValidator")
    parser.add_argument("--out", "--output", dest="output", type=Path, default=None)
    parser.add_argument("--stamp", type=Path, default=None)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)

    if args.target == "classic":
        if args.output is None:
            parser.error("--out/--output is required for --target classic")
        shader_dir, entries, optimize = CLASSIC_SHADER_DIR, CLASSIC_SHADERS, False
    else:
        shader_dir, entries, optimize = ENHANCED_SHADER_DIR, ENHANCED_SHADERS, True

    header_out = args.output if args.output is not None else DEFAULT_ENHANCED_OUT
    try:
        compiled = compile_table(shader_dir, entries, args.glslang, optimize=optimize)
    except (OSError, RuntimeError) as error:
        print(error, file=sys.stderr)
        return 1

    if args.target == "classic":
        outputs = [(header_out, render_classic(compiled))]
    else:
        header_text, source_text = render_enhanced(compiled)
        outputs = [(header_out, header_text), (sibling_c_path(header_out), source_text)]

    if args.check:
        return check_outputs(outputs, args.target)

    for path, content in outputs:
        write_if_changed(path, content)
    if args.stamp is not None:
        args.stamp.parent.mkdir(parents=True, exist_ok=True)
        args.stamp.touch()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
