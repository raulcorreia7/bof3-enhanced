# Agent guidance

- Work in a topic branch and worktree under `../bof3-enhanced-<topic>` with
  `git config --local core.fsmonitor false`; never edit a shared `main` or `enhanced` checkout and
  never create worktrees or build directories under `/tmp`.
- Keep `third_party/bof3-decomp` read-only (refresh pinned commits via `make sync`). Retail game
  fixes go to [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp) `main` via PR first, then
  forward-merge into `enhanced`. Mods target Enhanced; pack sources live in
  [bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks), built packs in
  [bof3-mods](https://github.com/raulcorreia7/bof3-mods), and release archives in
  [bof3-downloads](https://github.com/raulcorreia7/bof3-downloads).
- Follow [CONTRIBUTING.md](CONTRIBUTING.md) and [docs/coding-style.md](docs/coding-style.md). Start
  doc lookup at [docs/README.md](docs/README.md) and [llms.txt](llms.txt); keep one fact per home.
- Author commits and PRs as the repository owner only; omit AI co-author trailers, em/en dashes,
  spaced double-hyphens, and private runner names. Code comments explain **what** a symbol or
  invariant does in domain terms (and **why** when non-obvious), never narrating **how**.
- Run tests silently with `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy`. Pass
  `make format CHECK=1`, `cmake --build --preset linux-x64 -j`,
  `cmake --build --preset linux-x64 --target all_verify_interface_header_sets -j`,
  `ctest --preset linux-x64 --output-on-failure`, and `make lint` before reporting done. PR CI in
  `.github/workflows/check.yml` requires the `ci` or `full-ci` label.

## Architecture and breadcrumbs

- **C++23 backend and ABI:** Build all engine, runtime, renderer, audio/SPU, HTTP/VFS streaming
  (`--disc-url`, `--vfs-url`), and game backends in C++23 with `-fno-rtti -fno-exceptions` and
  narrow C/POD ABI headers for game/engine decoupling. Reserve Rust strictly for external
  application-level tools. Author all `web/` code and scripts in strict TypeScript (zero `.js`).
  Prefer Linux MinGW-w64 cross-builds for Windows CI.
- **Shaders and rendering:** Regenerate Slang shaders with `python3 tools/build_shaders.py` and
  verify with `--check`. Render/lighting/material hooks start at
  [src/engine/platform/video/render_overrides.h](src/engine/platform/video/render_overrides.h),
  [docs/mod-api.md](docs/mod-api.md), and [docs/packs.md](docs/packs.md); keep
  `src/engine/modding/script/` STL-only per `arch_rules.txt` (bridge to `platform::` in
  `src/hosts/enhanced/session_loop.cpp`). Battle behind-occluder reveal and ultrawide guardbands
  start at
  [src/engine/platform/video/shaders/battle_reveal.frag.slang](src/engine/platform/video/shaders/battle_reveal.frag.slang),
  [src/compat/psx/gpu/video.h](src/compat/psx/gpu/video.h), and
  [src/games/bof3/hooks/hook_camera.cpp](src/games/bof3/hooks/hook_camera.cpp). Motion smoothing
  (`Smooth`/`Fluid`) interpolates pre-projection 3D coordinates and `SE(3)` camera SLERP while
  locking `SceneLayer::Overlay` HUD to integer pixels ([docs/rendering.md](docs/rendering.md)).
- **UI and inspector:** Use the single canonical game-textured RmlUi overlay skin and reusable RmlUi
  game-UI primitives (no multi-theme sprawl) for player overlays, and Dear ImGui strictly for debug
  and Dev Room inspector panels. Keep layouts WCAG `>= 4.5:1`, XAG 101/102 focus-clear, SMPTE safe,
  non-stretchy (1:1 square pixels across `4:3` to `32:9`), and `<= 100ms` interruptible.
- **Mod API, packs, and schema `1`:** All mod manifests, settings, profiles, and catalogs share base
  schema `1`. `tools/ast-grep/check_boundaries.py` enforces the single `modding` namespace under
  `src/engine/modding/script/` and `src/sdk/mod/mod_api.h` (no versioned `v1`/`v2` namespaces).
  Validate `.zip` packs (legacy `.pk4` read-only fallback) with `tools/mods/validate_bundle.py` and
  Luau SDK changes with `python3 tools/check_luau.py` against `sdk/luau/bof3.d.luau`.
- **Localization, updater, SIMD, and Android:** Localization lives in
  `src/engine/ui/toolkit/localization.{h,cpp}`, `src/games/bof3/text/text_aliases.{h,cpp}`, and
  `src/engine/ui/toolkit/game_font.{h,cpp}` (`tools/l10n_tool.py`,
  [docs/localization.md](docs/localization.md)). Self-updates preserve `mod-storage/`
  (`src/engine/updater/update_apply.cpp`, `src/engine/updater/content.cpp`); build metadata lives in
  `src/engine/core/build_info.h`. Runtime SIMD dispatch uses `src/engine/core/math/simd_dispatch.h`
  with `core::CpuFeatures()` (`src/engine/platform/os/cpu.h`) while keeping release binaries at
  baseline `x86-64`. Android packaging lives in `android/` (`make android-test`, `make android`,
  [docs/building.md](docs/building.md#android-cross-build)); release archives and APKs never bundle
  game data or opening movies (`android/build.py`, `tools/check_release_assets.py`).
- **Entry points:** `src/hosts/enhanced/main.cpp`, `src/hosts/launcher/main.cpp`,
  `src/hosts/headless.cpp`, `CMakeLists.txt`, `CMakePresets.json`, `Makefile`,
  [docs/settings.md](docs/settings.md), and [docs/developer-mode.md](docs/developer-mode.md).

## Fast iteration loop

- Build single targets with Ninja: `cmake --build --preset linux-dev --target bof3-preview -j` or
  `--target bof3-enhanced bof3_game_module -j`. Hot-swap Slang shaders via `--shader-dir <dir>`.
- Disc-free real Vulkan/Slang showcase (`< 1s` per scene):
  ```bash
  SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy \
    build/linux-x64/bin/bof3-preview --synthetic-showcase \
    --scene all --preset diorama --width 1280 --height 720 --out build/preview-showcase
  ```
- Parallel before/after batch capture for `bof3-previews`:
  ```bash
  SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy \
    python3 tools/preview.py --batch-capture --out build/preview-batch \
    --scenes all --presets vanilla,enhanced,diorama --width 1280 --height 720
  ```

## Craft, zero sprawl, and visual proof

- **Visual craft:** Follow "Nostalgic Invisibility" and Black Ship `#136` localized colored bounce
  with strict actor-pigment protection. Keep persistent world lights and world shadows sovereign
  (spells and attack particles never evict or override them), eliminate shadow jitter and 1x
  squariness, keep water/caustics/fog/particles dynamic, maintain zero-reset scene transitions, and
  preserve 0-LSB `--vanilla`/Hardware parity. Test in the Dev Room against real disc assets.
- **Library-first, shift-left zero sprawl:** Prefer native tools (`rg`, `fd`, `ast-grep`, `ninja`,
  `ccache`, `CMake`, `Makefile`) and battle-tested libraries (`SDL3`, `RmlUi`, `Dear ImGui`,
  `Wuffs`, `md4c`) over custom wrappers; delete dead wrappers, duplicate tests, and bloat when
  touching an area. Turn every escaped bug into a permanent test or lint rule and verify empirically
  (format, lint, `-Werror`, CTest, Vulkan 0 VUIDs, 0-LSB `--vanilla` parity, real-disc captures).
- **Visual proof (`bof3-previews`):** Every visual, rendering, shader, lighting, shadow, water,
  spell, sprite, UI, or asset change uses `## Summary` / `## Visual Proof` / `## Verification` and
  maintains matched before/after proofs in `bof3-previews` (never `bof3-status`) with compact
  `>= 1280x720` `+faststart` H.264/AAC MP4 clips (`<= 3.5 MB`) recorded with original engine
  `--audio-out` audio only (never synthetic audio; `-an` only if genuinely silent) plus lossless
  WebP stills and 2x crops, HTTP-200 raw URLs, and zero redundant GIFs.
