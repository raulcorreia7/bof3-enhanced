#!/usr/bin/env python3
"""Generate and verify third-party software and font license notices from one list."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class NoticeComponent:
    name: str
    location: str
    license_name: str
    license_file: str | None = None
    inline_notice: str | None = None
    sdl_only: bool = False
    game_only: bool = False
    related_files: tuple[str, ...] = ()


COMPONENTS: tuple[NoticeComponent, ...] = (
    NoticeComponent(
        name="Breath of Fire III Decompilation",
        location="third_party/bof3-decomp",
        license_name="Contributor notice and CC0-1.0 text",
        license_file="third_party/bof3-decomp/LICENSE",
        game_only=True,
        related_files=("third_party/bof3-decomp/NOTICE",),
    ),
    NoticeComponent(
        name="PsyZ",
        location="third_party/psyz",
        license_name="Upstream directory map",
        license_file="third_party/psyz/LICENSE",
    ),
    NoticeComponent(
        name="PsyZ decompilation",
        location="third_party/psyz/decomp",
        license_name="MIT",
        license_file="third_party/psyz/decomp/LICENSE",
    ),
    NoticeComponent(
        name="PsyZ runtime",
        location="third_party/psyz/psyz/src/psyz",
        license_name="MPL-2.0",
        license_file="third_party/psyz/psyz/src/psyz/LICENSE",
    ),
    NoticeComponent(
        name="PsyZ platform",
        location="third_party/psyz/psyz/src/platform",
        license_name="MPL-2.0",
        license_file="third_party/psyz/psyz/src/platform/LICENSE",
    ),
    NoticeComponent(
        name="SDL3",
        location="third_party/SDL",
        license_name="zlib",
        license_file="third_party/SDL/LICENSE.txt",
        sdl_only=True,
    ),
    NoticeComponent(
        name="SDL3 HIDAPI",
        location="third_party/SDL/src/hidapi",
        license_name="Upstream alternatives",
        license_file="third_party/SDL/src/hidapi/LICENSE.txt",
        related_files=(
            "third_party/SDL/src/hidapi/LICENSE-gpl3.txt",
            "third_party/SDL/src/hidapi/LICENSE-bsd.txt",
            "third_party/SDL/src/hidapi/LICENSE-orig.txt",
        ),
        sdl_only=True,
    ),
    NoticeComponent(
        name="SDL3 yuv2rgb",
        location="third_party/SDL/src/video/yuv2rgb",
        license_name="BSD-3-Clause",
        license_file="third_party/SDL/src/video/yuv2rgb/LICENSE",
        sdl_only=True,
    ),
    NoticeComponent(
        name="MoltenVK",
        location="bundled at package time on macOS/iOS for SDL3 Vulkan GPU backend",
        license_name="Apache-2.0",
        sdl_only=True,
        inline_notice=(
            "Copyright (c) 2015-2026 The Brenwill Workshop Ltd. (https://github.com/KhronosGroup/MoltenVK)\n"
            "Licensed under the Apache License, Version 2.0 (Apache-2.0)."
        ),
    ),
    NoticeComponent(
        name="toml++",
        location="third_party/tomlplusplus",
        license_name="MIT",
        license_file="third_party/tomlplusplus/LICENSE",
    ),
    NoticeComponent(
        name="minicoro",
        location="third_party/minicoro",
        license_name="Unlicense OR MIT-0",
        license_file="third_party/minicoro/LICENSE",
    ),
    NoticeComponent(
        name="lz4",
        location="third_party/lz4",
        license_name="BSD-2-Clause",
        license_file="third_party/lz4/LICENSE",
    ),
    NoticeComponent(
        name="pl_mpeg",
        location="MPEG-1 opening decoder in Enhanced builds with BOF3_PK4",
        license_name="MIT",
        license_file="third_party/pl_mpeg/LICENSE",
    ),
    NoticeComponent(
        name="libzip",
        location="statically linked into Enhanced builds with BOF3_PK4",
        license_name="BSD-3-Clause",
        license_file="third_party/libzip/LICENSE",
    ),
    NoticeComponent(
        name="PhysFS",
        location="third_party/physfs, statically linked into Enhanced builds with BOF3_USE_PHYSFS",
        license_name="BSD-2-Clause",
        license_file="third_party/physfs/LICENSE.txt",
    ),
    NoticeComponent(
        name="zlib",
        location="statically linked with libzip into the Windows build",
        license_name="zlib",
        license_file="third_party/zlib/LICENSE",
    ),
    NoticeComponent(
        name="PicoSHA2",
        location="third_party/picosha2, included in Enhanced builds with BOF3_PK4",
        license_name="MIT",
        license_file="third_party/picosha2/LICENSE",
    ),
    NoticeComponent(
        name="Luau",
        location="third_party/luau, statically linked into Enhanced builds with BOF3_PK4",
        license_name="MIT",
        license_file="third_party/luau/LICENSE.txt",
    ),
    NoticeComponent(
        name="Lua",
        location="third_party/luau, the parts of Luau derived from Lua",
        license_name="MIT",
        license_file="third_party/luau/lua_LICENSE.txt",
    ),
    NoticeComponent(
        name="SHA-1 in C++",
        location="third_party/sha1",
        license_name="Public domain",
        inline_notice=(
            "Steve Reid, Bruce Guenter, Volker Diels-Grabsch, Eugene Hopkinson "
            "and Zlatko Michailov.\n"
            "https://github.com/vog/sha1/tree/3f8a4aa032d144309d00dbfe972906a49b3631b9"
        ),
    ),
    NoticeComponent(
        name="doctest",
        location="third_party/doctest, used by Enhanced unit tests",
        license_name="MIT",
        license_file="third_party/doctest/LICENSE.txt",
    ),
    NoticeComponent(
        name="stb",
        location="third_party/stb",
        license_name="MIT OR Unlicense",
        license_file="third_party/stb/LICENSE",
    ),
    NoticeComponent(
        name="ankerl::unordered_dense",
        location="third_party/unordered_dense",
        license_name="MIT",
        license_file="third_party/unordered_dense/LICENSE",
    ),
    NoticeComponent(
        name="yyjson",
        location="third_party/yyjson",
        license_name="MIT",
        license_file="third_party/yyjson/LICENSE",
    ),
    NoticeComponent(
        name="mimalloc",
        location="third_party/mimalloc, statically linked into Release desktop builds",
        license_name="MIT",
        license_file="third_party/mimalloc/LICENSE",
    ),
    NoticeComponent(
        name="Wuffs",
        location="third_party/wuffs",
        license_name="Apache-2.0 OR MIT",
        license_file="third_party/wuffs/LICENSE",
    ),
    NoticeComponent(
        name="Inter Font Family",
        location="embedded in src/engine/ui/toolkit/data_fonts.cpp",
        license_name="OFL-1.1",
        license_file="third_party/fonts/OFL-1.1.txt",
        inline_notice="Copyright 2016 The Inter Project Authors (https://github.com/rsms/inter)",
    ),
    NoticeComponent(
        name="PromptFont",
        location="embedded in src/engine/ui/toolkit/data_fonts.cpp",
        license_name="OFL-1.1",
        license_file="third_party/fonts/OFL-1.1.txt",
        inline_notice=(
            "Copyright 2018-2023, Yukari Hafner (https://github.com/shinmera/promptfont)\n"
            "Copyright 2011-2016, Severin Meyer"
        ),
    ),
    NoticeComponent(
        name="MMPX Pixel-Art Magnification",
        location="clean-room implementation in src/engine/platform/video/tex_upscale.cpp",
        license_name="MIT",
        inline_notice=(
            "Based on Morgan McGuire and Mara Gagiu, 'MMPX Style-Preserving Pixel-Art "
            "Magnification' (JCGT 2021).\n"
            "Reference specification published under the MIT License."
        ),
    ),
    NoticeComponent(
        name="AMD FidelityFX FSR 1.0 (EASU/RCAS) and CAS",
        location="clean-room GLSL shaders in src/engine/platform/video/shaders/",
        license_name="MIT",
        inline_notice=(
            "Based on AMD GPUOpen FidelityFX FSR 1.0 (EASU + RCAS) and CAS formulations.\n"
            "Original FidelityFX SDK published under the MIT License."
        ),
    ),
    NoticeComponent(
        name="SMAA (Subpixel Morphological Anti-Aliasing)",
        location="clean-room Slang shaders in src/engine/platform/video/shaders/post_smaa_*.frag.slang",
        license_name="MIT",
        inline_notice=(
            "Based on Jorge Jimenez, Jose I. Echevarria, Tiago Sousa, and Diego Gutierrez,\n"
            "'SMAA: Enhanced Subpixel Morphological Antialiasing' (Eurographics 2012).\n"
            "Original reference implementation published under the MIT License."
        ),
    ),
    NoticeComponent(
        name="CRT-Lottes Beam & Shadow-Mask Formulation",
        location="clean-room Slang shader in src/engine/platform/video/shaders/post_crt_heavy.frag.slang",
        license_name="Public Domain",
        inline_notice=(
            "Inspired by Timothy Lottes' public-domain CRT Gaussian scanline and shadow-mask "
            "shader formulation."
        ),
    ),
    NoticeComponent(
        name="BOF3 Player software rasterizer",
        location="C++ adaptation in src/engine/platform/video/software_video.cpp",
        license_name="MIT",
        inline_notice=(
            "https://github.com/raulcorreia7/bof3-player/blob/"
            "df6ac88cd4cef01fd581d49c084c19617f1b6381/psx-machine/src/gpu/raster.rs\n"
            "\n"
            "Copyright (c) 2026 Raúl Correia and BOF3 contributors\n"
            "\n"
            "Permission is hereby granted, free of charge, to any person obtaining a copy\n"
            'of this software and associated documentation files (the "Software"), to deal\n'
            "in the Software without restriction, including without limitation the rights\n"
            "to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n"
            "copies of the Software, and to permit persons to whom the Software is\n"
            "furnished to do so, subject to the following conditions:\n"
            "\n"
            "The above copyright notice and this permission notice shall be included in all\n"
            "copies or substantial portions of the Software.\n"
            "\n"
            'THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n'
            "IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n"
            "FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n"
            "AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n"
            "LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n"
            "OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n"
            "SOFTWARE."
        ),
    ),
)

FORBIDDEN_DISC_NAMES = frozenset({"slus_004.22", "system.cnf"})
FORBIDDEN_DISC_EXTENSIONS = frozenset({".cue", ".bin", ".iso"})


def find_forbidden_disc_entries(entries: list[str] | tuple[str, ...]) -> list[str]:
    """Return any package archive member paths that look like PS1 disc data."""
    bad: list[str] = []
    for raw in entries:
        norm = raw.replace("\\", "/").lstrip("./")
        parts = [p for p in norm.split("/") if p]
        lower_parts = [p.lower() for p in parts]
        if not lower_parts:
            continue
        leaf = lower_parts[-1]
        if leaf in FORBIDDEN_DISC_NAMES or "bin" in lower_parts[:-1]:
            bad.append(raw)
            continue
        if Path(leaf).suffix in FORBIDDEN_DISC_EXTENSIONS:
            bad.append(raw)
    return bad


DECOMP_LOCATION = "third_party/bof3-decomp"
PSYZ_LOCATION = "third_party/psyz"
SDL_LOCATION = "third_party/SDL"


def source_path(
    repo_root: Path,
    filename: str,
    decomp: Path | None,
    psyz: Path | None = None,
    sdl: Path | None = None,
) -> Path:
    if decomp is not None and filename.startswith(f"{DECOMP_LOCATION}/"):
        return decomp / filename.removeprefix(f"{DECOMP_LOCATION}/")
    if psyz is not None and filename.startswith(f"{PSYZ_LOCATION}/"):
        return psyz / filename.removeprefix(f"{PSYZ_LOCATION}/")
    if sdl is not None and filename.startswith(f"{SDL_LOCATION}/"):
        return sdl / filename.removeprefix(f"{SDL_LOCATION}/")
    return repo_root / filename


def active_components(
    repo_root: Path,
    *,
    include_sdl: bool = True,
    scope: str = "all",
    decomp: Path | None = None,
    psyz: Path | None = None,
    sdl: Path | None = None,
) -> list[NoticeComponent]:
    if scope not in ("all", "engine", "game"):
        raise ValueError(f"Unknown notice scope: {scope}")
    selected: list[NoticeComponent] = []
    for comp in COMPONENTS:
        if scope == "engine" and comp.game_only:
            continue
        if scope == "game" and not comp.game_only:
            continue
        if not include_sdl and comp.sdl_only:
            continue
        if comp.license_file is not None:
            lic_path = source_path(repo_root, comp.license_file, decomp, psyz=psyz, sdl=sdl)
            if not lic_path.is_file():
                raise FileNotFoundError(f"Missing required license file: {lic_path}")
        selected.append(comp)
    return selected


def render_notices(
    repo_root: Path,
    *,
    include_sdl: bool = True,
    scope: str = "all",
    decomp: Path | None = None,
    psyz: Path | None = None,
    sdl: Path | None = None,
) -> str:
    if scope == "game":
        sections: list[str] = [
            "Third-Party Software Notices (Game Module)",
            "==========================================",
            "",
            "Generated from tools/notices.py for the loadable game module.",
            "",
        ]
    elif scope == "engine":
        sections = [
            "Third-Party Software and Font Notices (Engine)",
            "==============================================",
            "",
            "Generated from tools/notices.py for the engine executable. Components vary by build.",
            "",
        ]
    else:
        sections = [
            "Third-Party Software and Font Notices",
            "=====================================",
            "",
            "Generated from tools/notices.py. Components vary by build.",
            "",
        ]
    if scope != "game":
        sections.extend(
            (
                "Contributors to the Breath of Fire III decompilation and native port include "
                "Kevin Kline (kerokline), masentow, and Landon Hobbs (landonhobbs9-bit).",
                "",
            )
        )
    sources: dict[str, str] = {}
    for comp in active_components(
        repo_root, include_sdl=include_sdl, scope=scope, decomp=decomp, psyz=psyz, sdl=sdl
    ):
        heading = f"{comp.name} ({comp.location}) [{comp.license_name}]"
        sections.append(heading)
        sections.append("-" * len(heading))
        if comp.license_file is None:
            if not comp.inline_notice:
                raise ValueError(f"Missing notice text for {comp.name}")
            sections.extend((comp.inline_notice.strip(), ""))
            continue

        if comp.inline_notice:
            sections.extend((comp.inline_notice.strip(), ""))
        for filename in (comp.license_file, *comp.related_files):
            text = source_path(repo_root, filename, decomp, psyz=psyz, sdl=sdl).read_text(
                encoding="utf-8"
            )
            body = "\n".join(line.rstrip() for line in text.splitlines()).strip()
            if not body:
                raise ValueError(f"Empty required notice file: {filename}")
            if filename != comp.license_file:
                sections.extend(("", filename, ""))
            if body in sources:
                sections.append(f"Same text as {sources[body]} above.")
            else:
                sources[body] = comp.location
                sections.append(body)
        sections.append("")
    return "\n".join(sections).rstrip() + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate or check NOTICE file.")
    parser.add_argument(
        "--repo",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root directory",
    )
    parser.add_argument(
        "--decomp", type=Path, help="Decomp checkout (default: third_party/bof3-decomp)"
    )
    parser.add_argument("--psyz", type=Path, help="PsyZ checkout (default: third_party/psyz)")
    parser.add_argument("--sdl", type=Path, help="SDL checkout (default: third_party/SDL)")
    parser.add_argument("--output", type=Path, help="Output file path")
    parser.add_argument("--check", type=Path, help="Verify file matches generated output")
    parser.add_argument("--no-sdl", action="store_true", help="Omit SDL3 and MoltenVK notices")
    parser.add_argument(
        "--scope",
        choices=("all", "engine", "game"),
        default="all",
        help="Notice scope (all, engine, or game)",
    )
    args = parser.parse_args(argv)

    text = render_notices(
        args.repo.resolve(),
        include_sdl=not args.no_sdl,
        scope=args.scope,
        decomp=args.decomp.resolve() if args.decomp is not None else None,
        psyz=args.psyz.resolve() if args.psyz is not None else None,
        sdl=args.sdl.resolve() if args.sdl is not None else None,
    )
    if args.check is not None:
        current = args.check.read_text(encoding="utf-8") if args.check.exists() else ""
        if current != text:
            print(f"{args.check} is out of date; run tools/notices.py --output {args.check}")
            return 1
        return 0
    if args.output is not None:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        if not args.output.exists() or args.output.read_text(encoding="utf-8") != text:
            args.output.write_text(text, encoding="utf-8")
        return 0
    print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
