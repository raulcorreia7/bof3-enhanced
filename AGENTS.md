# Agent guidance

- Work in a topic branch and worktree under `../bof3-enhanced-<topic>` with
  `git config --local core.fsmonitor false`; never edit a shared `main` or `enhanced` checkout and
  never place worktrees or build directories under `/tmp`.
- Keep `third_party/bof3-decomp` read-only (refresh pinned commits via `make sync`). Retail game
  fixes go to [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp) `main` via PR first, then
  forward-merge into `enhanced`. Mods target Enhanced; pack sources live in
  [bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks), built packs in
  [bof3-mods](https://github.com/raulcorreia7/bof3-mods), and release archives in
  [bof3-downloads](https://github.com/raulcorreia7/bof3-downloads).
- Fix fundamental root causes over workarounds. Design shallow interfaces backed by deep, cohesive
  implementations (`CCN <= 15`, hard cap `< 25`). Prefer native tools (`rg`, `fd`, `ast-grep`,
  `ninja`, `ccache`, `CMake`, `Makefile`) and battle-tested libraries (`SDL3`, `RmlUi`,
  `Dear ImGui`, `Wuffs`, `md4c`) over custom wrappers. Aggressively ablate dead scripts, redundant
  tools, and low-value or duplicate tests whenever touching an area.
- Author commits and consolidated PRs as the repository owner only; omit AI co-author trailers,
  em/en dashes, spaced double-hyphens, private repository names, local paths, and runner names.
  Follow [CONTRIBUTING.md](CONTRIBUTING.md), [docs/coding-style.md](docs/coding-style.md),
  [docs/README.md](docs/README.md), and [llms.txt](llms.txt); keep one fact per home.
- Run shift-left gates silently with `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy`:
  `make format CHECK=1`, `make lint`, `make -C web typecheck`, `make -C web test`,
  `python3 -m unittest discover -s tools/tests`, `cmake --build --preset linux-x64 -j`,
  `cmake --build --preset linux-x64 --target all_verify_interface_header_sets -j`, and
  `ctest --preset linux-x64 --output-on-failure`. PR CI in `.github/workflows/check.yml` requires
  the `ci` or `full-ci` label.

## Architecture and WebAssembly

- **C++23 backend and ABI:** Keep engine, runtime, renderer, audio/SPU, HTTP/VFS streaming
  (`--disc-url`, `--vfs-url`), and game backends in C++23 (`-fno-rtti -fno-exceptions`) with narrow
  C/POD ABI boundaries. Reserve Rust for external application-level tools. Prefer Linux MinGW-w64
  cross-builds for Windows CI.
- **Shaders, mods, and schema `1`:** Regenerate Slang shaders with `python3 tools/build_shaders.py`
  (`--check` to verify). Start render/lighting hooks at
  [src/engine/platform/video/render_overrides.h](src/engine/platform/video/render_overrides.h),
  [docs/mod-api.md](docs/mod-api.md), and [docs/packs.md](docs/packs.md). Keep
  `src/engine/modding/script/` STL-only per `arch_rules.txt` and bridge to `platform::` in
  `src/hosts/enhanced/`. All manifests, settings, profiles, and catalogs use schema `1`; validate
  `.zip` packs with `tools/mods/validate_bundle.py` and Luau types with
  `python3 tools/check_luau.py` against `sdk/luau/bof3.d.luau`.
- **UI, localization, updater, SIMD, and Android:** Port all BOF3 UI, HUD, and menus to the single
  canonical RmlUi skin so they match original BOF3 1:1 in behavior, look, sound, and feel
  (navigation, cursor cadence, authentic SPU SFX, real retail disc textures, CLUTs, and proportions;
  zero multi-theme sprawl), with modern, resolution-independent, flexible capabilities layered
  cleanly on top. Keep Dear ImGui strictly for debug and DevRoom panels. Enforce WCAG `>= 4.5:1`,
  XAG 101/102 focus-clear, SMPTE safe, 1:1 square pixels across `4:3` to `32:9`, and `<= 100ms`
  interruptibility. Self-updates preserve `mod-storage/`; runtime SIMD dispatch keeps release
  binaries at baseline `x86-64`; Android and release archives never bundle game data or opening
  movies (`tools/check_release_assets.py`).
- **Zero-bug WebAssembly (`web/`):** Author all `web/` code and scripts in strict TypeScript (zero
  committed `.js`). Enforce `-Wl,--fatal-warnings` on Emscripten links so `wasm-ld` function
  signature mismatches fail at build time instead of trapping with `unreachable`. Keep `$Browser`
  linked for software fallback when WebGL is unavailable, mount extracted disc folders directly to
  `/disc`, ship a comment-only `sources.toml` placeholder (overridable via bind-mount with zero 404
  console errors), and maintain a flagship responsive theater UX (`_engine_web_dev_exec`, live
  telemetry, accessible focus traps, mobile touch pad, and `?embed=studio`).

## Fast iteration, DevRoom, and previews

- **Targeted native builds:** Build single targets with Ninja
  (`cmake --build --preset linux-dev --target bof3-preview -j` or
  `--target bof3-enhanced bof3_game_module -j`), hot-swap Slang shaders via `--shader-dir <dir>`,
  and run disc-free Vulkan/Slang checks with `bof3-preview --synthetic-showcase --scene all`.
- **Extensible scriptable DevRoom:** Drive repeatable scene, spell, and regression workflows via the
  unified console and scriptable DevRoom (`--dev-script`, `--dev-ipc`, `capture_all_spells` driven
  by `third_party/bof3-decomp/exports/encounter_table.json`).
- **Local and PR previews (`bof3-previews`):** Run `make preview` (add `DISC=<path>` for real-disc
  replays), `python3 tools/preview.py --batch-capture`, or `make -C web build` +
  `make wasm-web-image` for browser verification. Author visual proofs in `bof3-previews` as pure
  JSON track data and media assets (zero source edits in `bof3-previews`), validate paired PR
  bundles (`make preview-pr PR=<N>` where available in the workspace), and link HTTP-200 proofs in
  `## Visual Proof`.

## Visual craft and verification

- **1:1 fidelity and hue-faithful craft:** Preserve 0-LSB `--vanilla` parity alongside "Nostalgic
  Invisibility" and localized colored bounce with strict actor-pigment protection using real retail
  disc textures. Route crystal glow and fixtures (`src/games/bof3/field/field_environment.cpp`,
  `src/games/bof3/field/fixtures.cpp`) through `evalHueLockedCrystalEmission` in
  `src/engine/platform/video/shaders/material_crystal_lava.slang` for subtle, reactive, hue-locked
  purple/amethyst glow and dielectric sheen (hue delta `<= 2 deg`, zero cyan/green shift or white
  washout). Keep persistent world lights and shadows sovereign, eliminate shadow jitter and 1x
  squariness, keep water/caustics/fog/particles dynamic, and preserve zero-reset scene transitions.
- **Empirical and independent verification:** Turn every escaped bug into a permanent test or lint
  rule. Require independent visual, UI, and adversarial verification alongside format, lint,
  `-Werror`, CTest, Vulkan 0 VUIDs, 0-LSB `--vanilla` parity, and real-disc captures before merge.
- **Visual proof standard (`bof3-previews`):** Visual, rendering, shader, lighting, shadow, water,
  spell, sprite, UI, or asset PRs use `## Summary` / `## Visual Proof` / `## Verification` with
  matched before/after proofs in `bof3-previews` (never `bof3-status`): `>= 1280x720` `+faststart`
  H.264/AAC MP4 clips capturing full arcs (before lead-in/telegraph, during cast/impact, after
  damage/recoil/settle; ~6-12s `<= 8 MB`, or `<= 3.5 MB` for short clips) with original engine
  `--audio-out` audio only (`-an` only if genuinely silent), lossless WebP stills and 2x crops, and
  zero GIFs.
