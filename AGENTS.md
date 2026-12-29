# Agent guidance

- Keep the workspace checkout clean. Work in your own topic branch and worktree, never in a shared
  `main` or `enhanced` checkout. Decomp changes use a pull request in the Decomp repository. Never
  leak the private workspace repository into public repositories.
- Keep `third_party/bof3-decomp` read-only (refresh pinned commits via `make sync`).
- Retail game fixes go to `bof3-decomp` `main` as a pull request first, then sync through
  `bof3-decomp` `enhanced` into Enhanced. Mods target Enhanced and base hook/mod work on the
  `enhanced` branch or an Enhanced worktree; pack sources live in `bof3-modpacks` and releases in
  `bof3-mods`.
- Author commits and PRs as the repository owner only; omit AI co-author trailers.
- Run tests silently with `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy`.
- Pass `make format CHECK=1`, `cmake --build --preset linux-x64 -j`,
  `cmake --build --preset linux-x64 --target all_verify_interface_header_sets -j`,
  `ctest --preset linux-x64 --output-on-failure`, and `make lint` before reporting done.
- When touching rendering, overlays, input, or boot/gameplay paths, capture and visually inspect
  offscreen Vulkan screenshots (`--headless --shot ...`) against a real disc image, and link
  before/after visual previews from `bof3-previews` (`Shorts`, `Matrix`, `Tracks`, `<1.5 MB` silent
  `+faststart` H.264 shorts, shareable URLs, and one-click in-game repro snippets) in the pull
  request description. Keep `bof3-status` strictly status-only.
- Code comments and docstrings (C, C++, Luau, Python) must explain **what** a symbol or invariant
  does in domain terms (and **why** where non-obvious), never narrating **how** the code works
  step-by-step.
- For render, lighting, atmosphere, material, and companion PBR pack hooks, start at
  [src/engine/platform/video/render_overrides.h](src/engine/platform/video/render_overrides.h),
  [docs/mod-api.md](docs/mod-api.md), and [docs/packs.md](docs/packs.md). Keep
  `src/engine/modding/script/` STL-only per `arch_rules.txt` (bridge to `platform::` in
  `src/hosts/enhanced/session_loop.cpp`).
- For battle behind-occluder reveal (`display.battle_occlusion_reveal`), super-ultrawide (32:9 /
  32:10 / up to 4:1, `kMaxWidescreenExtraCols = 368`), and the 48-px widescreen/rotation overdraw
  guardband (`kWidescreenRenderGuardCols`, `Port_RingInset`), start at
  [src/engine/platform/video/shaders/battle_reveal.frag.slang](src/engine/platform/video/shaders/battle_reveal.frag.slang),
  [src/compat/psx/gpu/video.h](src/compat/psx/gpu/video.h), and
  [src/games/bof3/hooks/hook_camera.cpp](src/games/bof3/hooks/hook_camera.cpp).
- Follow [CONTRIBUTING.md](CONTRIBUTING.md) for engineering rules and checks, and
  [docs/coding-style.md](docs/coding-style.md) for naming, prefix, `#ifdef`, decomposition, and
  language/ABI boundary standards.
- Start documentation lookup at [docs/README.md](docs/README.md) (index of all pages and owner
  subsystems) and [llms.txt](llms.txt) (curated discovery guide). Keep one fact in one home and link
  to the owning doc.

## Architecture and breadcrumbs

- **Unified base schema (`1`):** Mod manifests (`schema = 1` or `api_version = 1`; `scripts = true`
  or `api = 1`), settings (`schema_version = 1` or `schema = 1`), mod profiles, localization
  catalogs, mod store catalogs, and content registry/state documents all share base version `1`.
  Pack metadata (`version`, `author`, `category`, `min_engine_version`) is supported on all packs.
  See [docs/mod-api.md](docs/mod-api.md) and [docs/packs.md](docs/packs.md).
- **Single mod API boundary:** `tools/ast-grep/check_boundaries.py` enforces that all mod API
  surfaces live under `src/engine/modding/script/` and `src/sdk/mod/mod_api.h` (namespace
  `modding`). Do not introduce a versioned mod API directory or `modding::v1`/`modding::v2`
  namespace. Run `python3 tools/ast-grep/check_boundaries.py --structure` to verify `arch_rules.txt`
  layer coverage and ast-grep rule globs; full `python3 tools/ast-grep/check_boundaries.py` also
  checks the boundary baseline and mod API rule.
- **Language and ABI boundary:** Implement all engine, runtime, renderer, audio/SPU, format, and
  game backends in C++ under `src/` with narrow C ABI headers for external consumers. Reserve Rust
  strictly for application-level consumers (CLIs, editors, packaging/inspection tools, and
  `tools/reference/`). See [docs/coding-style.md](docs/coding-style.md#language-and-abi-boundary).
- **Optional packs and validator:** `tools/mods/validate_bundle.py` validates selectable `.zip`
  packs (with legacy `.pk4` read-only fallback; `.zip` takes precedence over `.pk4` for the same
  pack ID), including hybrid script+asset packs and standalone `movie = true` / `media = true` packs
  up to 256 MiB and 1,024 entries. Custom user `theme = "theme.toml"` packs are supported. Check
  Luau SDK changes with `python3 tools/check_luau.py` against `sdk/luau/bof3.d.luau`.
- **Localization and pixel font:** `src/engine/localization.{h,cpp}` supports flat and nested TOML
  catalogs (`[strings]`, `[game]`, `[master]`, `[area]`), `localization/` subfolders, and live
  hot-reload. `src/games/bof3/text/text_aliases.{h,cpp}` maps semantic game keys (`game.item.*`,
  `game.ability.*`, `game.dialogue.*`, etc.). `src/engine/ui/toolkit/game_font.{h,cpp}` provides the
  built-in 8x12 BOF3 pixel font and `UI_TEXT_*` palettes (`[display.hud] ui_font`: `game`, `pixel`,
  `modern`). Validate and package catalogs with `tools/l10n_tool.py`. See
  [docs/localization.md](docs/localization.md).
- **Updater and 60fps opening movie:** Self-updates and content updates preserve `mod-storage/`
  (`src/engine/updater/update_apply.cpp`, `src/engine/updater/content.cpp`).
  `src/engine/updater/component_updater.h` adds a transport-agnostic `schema = 1` component updater
  (`engine`, `game_module` with `LoadedGameModule::Probe` ABI check, `assets`, and `mod`) with
  SHA-256 verification, atomic backups/rollback, and forbidden bundled opening movie rejection
  matching `tools/check_release_assets.py`. `src/engine/core/build_info.h` embeds Engine, Game
  module (version, commit, ABI), and Decomp commits surfaced in `--version`, `--build-info`,
  `--doctor`, Settings, and Dev Room Diagnostics. `ModManager::Install` and `ModStore` handle
  in-place `.zip` pack replacement and stale `bof3-<id>.zip` / legacy `bof3-<id>.pk4` cleanup.
  `display.opening_movie` selects `auto`, `native`, `720`, `1080`, or `1440` when an optional 60fps
  movie pack is installed.
- **Android client and touch controls:** Packaging and launcher sources live under `android/` (see
  [Android cross-build](docs/building.md#android-cross-build)). Run `make android-test` after
  changing importer, manifest, resource, or packaging code, and `make android` to build and verify
  an APK. Never bundle 60fps, movie, or opening video assets into Android APKs (`android/build.py`
  and `tools/check_release_assets.py` enforce this). Touch overlay settings live under
  `[controls.touch]` in [docs/settings.md](docs/settings.md).
- **High-refresh-rate motion smoothing and rendering:** `Smooth` and `Fluid` interpolate
  pre-projection 3D world coordinates, `SE(3)` camera SLERP (`FieldCameraSnapshot`), and 3D
  world-anchored billboards with `CameraHistory` discontinuity epochs while keeping
  `SceneLayer::Overlay` HUD locked to integer pixels. See [docs/rendering.md](docs/rendering.md).
- **Runtime SIMD dispatch:** Use `src/engine/core/math/simd_dispatch.h` with `core::CpuFeatures()`
  and `core::CpuFeaturesGeneration()` (`src/engine/platform/os/cpu.h`), populated once from SDL3's
  `<SDL3/SDL_cpuinfo.h>` at host init, for runtime-dispatched kernels across SPU reverb, VRAM
  RGB5551/RGBA8888 conversion, MPEG-1 YCbCr 4:2:0 conversion, and PSX texture decode. Keep release
  objects free of `x86 ISA needed` notes above baseline `x86-64`.
- **Key entry points:**
  - Enhanced desktop: `src/hosts/enhanced/main.cpp`, `src/hosts/launcher/main.cpp`
  - Classic headless runner: `src/hosts/headless.cpp` (desktop Classic lives in `bof3-classic`)
  - Android host: `android/` (see [docs/building.md](docs/building.md#android-cross-build))
  - Build and check entry points: `CMakeLists.txt`, `CMakePresets.json`, `cmake/`, `Makefile`
  - Developer tooling docs: [docs/developer-mode.md](docs/developer-mode.md) (hotkeys, hot reload,
    console, Profiler HUD, Inspector) and fast preset `linux-dev` in
    [docs/building.md](docs/building.md#fast-iterative-preset-linux-dev)
- **Public cross-project links:** Pack sources live in
  [bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks), published packs and `catalog.toml`
  live in [bof3-mods](https://github.com/raulcorreia7/bof3-mods), retail fixes go through
  [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp), and release archives are published to
  [bof3-downloads](https://github.com/raulcorreia7/bof3-downloads).
- **Limitations:** Release desktop and Android archives never bundle opening movie videos or game
  data. `--vanilla` disables mods and scripts. PR CI in `.github/workflows/check.yml` is gated on
  `ci` or `full-ci` labels, so run the local gates listed above before opening or updating a PR.

## Fast Iteration Loop

- **Single-target incremental Ninja builds:** Build only the target you are iterating on instead of
  rebuilding the whole tree (`cmake --build --preset linux-dev --target bof3-preview -j` or
  `--target bof3-enhanced bof3_game_module -j`).
- **Live Slang shader hot reload:** Pass `--shader-dir <dir>` to `bof3-enhanced` or
  `bof3-preview --synthetic-showcase` to compile and hot-swap Slang/SPIR-V overrides without
  recompiling C++.
- **Disc-free real Vulkan/Slang showcase (`< 1s` per scene):** Render clean-room procedural scenes
  (`lighting`, `shadows`, `water`, `occlusion`, `wind`, `particles`, or `all`) through the real
  Vulkan/Slang passes without a PlayStation disc:
  ```bash
  SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy \
    build/linux-x64/bin/bof3-preview --synthetic-showcase \
    --scene all --preset diorama --width 1280 --height 720 --out /tmp/showcase
  ```
- **Parallel Before/After batch capture for `bof3-previews`:** Sweep presets (disc-free) or local
  recorded routes (with `--disc`) in parallel and emit lossless PNG pairs plus `pack-input.json`:
  ```bash
  SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy \
    python3 tools/preview.py --batch-capture --out /tmp/batch \
    --scenes all --presets vanilla,enhanced,diorama --width 1280 --height 720
  ```

## Craft, UI, and engineering discipline

- **Visual and lighting craft:** Follow the **"Nostalgic Invisibility"** north star alongside Black
  Ship `#136` localized colored bounce and strict actor-pigment protection: every visual, lighting,
  shadow, water, weather, occlusion, sprite, and UI enhancement must augment and complement the
  original PS1 art, mood, and readability without ever overriding it ("Wait, the original wasn't
  like this?", seamless like the game in players' memory, brought to modern standards with zero loud
  or gaudy shader artifacts). Keep persistent world lights and world shadows sovereign: spells and
  weapon/attack particles (such as Momo's attack) must never evict world lights or clear/override
  world shadows (subtle localized secondary accents only). Prevent shadow jitter and 1x squariness;
  keep water, caustics, refraction, fog, particles, and auras dynamic rather than static. Maintain
  seamless zero-reset transitions across overworld, field, battle, casting (`bmagic`), camp, and
  menus, and preserve 0-LSB `--vanilla`/Hardware parity. Align rendering and feel changes with
  [docs/rendering.md](docs/rendering.md) and the game craft and feel invariants.
- **Authentic Universal Dev Room Sandbox:** Use real disc assets, characters, enemies, bosses,
  spells, and retail scenes for previewing, rendering, and testing rather than generic placeholders.
- **Fast-Track Hotfixes and Game/Engine Decoupling:** Prioritize game-breaking bugfixes at maximum
  speed, verify thoroughly locally shift-left, consolidate related work into larger clean PRs, and
  keep game modules cleanly decoupled from the engine over a stable C/POD ABI for independent rapid
  updates.
- **Native UI and Live Preview:** Build modern, research-backed layouts (WCAG `>= 4.5:1` with an AAA
  option, XAG 101/102 non-color focus indicators, SMPTE safe zones, `<= 100ms` zero-lockout
  interruptible feel). Never stretchy (1:1 uniform square-pixel aspect, aspect-aware clamped logical
  bounds across `4:3` through `32:9`) and never boxy (soft radii, layered translucent surfaces,
  delicate hairlines, generous whitespace, crisp focus pills). Offer iterative selectable options
  for layout density (`Modern`, `Compact`, `Handheld`, `Classic`), themes, motion feel (`Instant`,
  `Crisp`, `Fluid`), and compare behaviors. Keep Live Preview compact (`<= 27%` drawer, A/B split
  compare, dirty-draft "Apply display changes? [Yes / No]" confirmation).
- **Library-first, zero sprawl:** Prefer battle-tested libraries and native tools (`Dear ImGui`,
  `SDL3`, `Wuffs`, `md4c`, `rg`, `fd`, `ast-grep`, `CMake`, `Makefile`) over custom
  wheel-reinvention. Actively delete dead wrappers, duplicate tests, and bloat when touching an
  area.
- **Shift-left verification:** Turn every escaped bug or visual defect into a permanent automated
  regression test, lint rule, or checklist item. Verify claims empirically (format, lint, `-Werror`,
  CTest, Vulkan 0 VUIDs, 0-LSB `--vanilla` parity, real-disc captures) and report caveats honestly.
  Avoid em/en dashes, spaced double-hyphen separators, and private runner names in code and prose.
- **Visual, asset, and UI PR evidence:** Every PR touching visuals, shaders, lighting, shadows,
  water, particles, assets, or native UI must use `## Summary` / `## Visual Proof` /
  `## Verification`, publish allowlisted visual proof to `raulcorreia7/bof3-previews` (never
  `bof3-status`) with HTTP-200 verified raw URLs in the PR body, include before/after lossless WebP
  comparisons (with 2x crops and shareable track links), cover setting/aspect/quality permutations
  (`4:3`, `16:10`, `16:9`, `21:9`/`4:1`, presets, Vanilla 0-LSB control checks), and include silent
  looping MP4/GIF shorts (`<= 1.5 MB`, `-an -movflags +faststart`) for animated, motion, water,
  battle, or UI-feel changes.
