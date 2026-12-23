# Changelog

All user-visible changes to the port. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.7.0-rc.4] - 2026-12-23

### Added

- Built the playable `bof3-enhanced` WebAssembly engine (`wasm-web` preset with static Emscripten
  build, WebGL2/GLES2 and software fallback) replacing the shell stub, added a recursive disc folder
  picker (`showDirectoryPicker`, `webkitdirectory`, and drag-and-drop folder import) with automatic
  `Module.callMain` launch, and installed `python3-yaml` in `web.Dockerfile` (`#176`, `#177`).
- Added linear view-space `SceneDepth` and `SceneDepthMidpoint` MRT targets (`R16_FLOAT` preferred
  with fallbacks) and upgraded the shader stack with horizon-based GTAO and contact shadows,
  depth-reconstructed normals and wet Fresnel sheen, exponential depth fog with new weather and
  Oklab grades, Dual Kawase and Karis bloom, Khronos PBR Neutral tonemapping, tunable CAS sharpness,
  HD-2D tilt-shift and bokeh DoF, depth-aware SMAA, and CMAA2 (`#173`).
- Added `Time & Weather` and `Color & Surfaces` atmosphere resets, modern FX controls with curated
  HD-2D Diorama, Thunderstorm, and Chrysm Sanctum scene presets, runtime GPU feature tier probing
  and gating with a read-only status row, seven built-in area atmosphere presets, a master penalty
  floor (`>= 1`), and faster (`-1`) master lesson pace (`#174`).
- Added a Vulkan-first Android launcher with the HD splash emblem header, edition and status pills,
  native ripple and focus-ring buttons, accessible touch targets and typography, and a universal SAF
  disc picker supporting depth-3 folders, multi-file sets, custom CUE+BIN, standalone
  `.iso`/`.img`/`.bin`/`.bfs`, and ZIP archives with zip-slip validation and Redump US SHA-1
  verification (`#175`).
- Unified scaling across all 15 ability categories, combat items, equipment regen, field hazards,
  rewards, economy prices, and adventure rates, adding signed Dragon Trial (`cheats.dragon_trial`,
  `-5` to `+16`), post-battle recovery and cleanse, and encounter pack-size and reinforcement
  scaling (`#170`, `#172`).
- Added a negotiated Vulkan profile ladder (Vulkan 1.3 with anisotropy down to 1.0 baseline) with
  depth clipping enabled across graphics pipelines, startup logging of negotiated API version and
  flags, and linear sampler anisotropy gated on the negotiated device feature (`#180`, `#183`).

### Changed

- Changed the default Field Step Regen to Light (50%) (`#170`).
- Reorganized the overlay into six tabs with maximum depth 2 (`Play`, `Gameplay`, `Display`,
  `Audio`, `Controls`, `System`), placed Accessibility first under `System`, tucked custom update
  URLs behind Advanced Sources, and expanded `radiance_cascades`, `soft_shadows`, and
  `ambient_occlusion` to five levels (`off` to `ultra`) plus four-level intensity tiers (`off` to
  `strong`) for atmosphere and post FX (`#178`).
- Replaced the Android Java disc and theme stack with a C++23 disc core, C11 ABI, thin JNI bridge,
  and declarative Material XML layouts compiled via `aapt2 link --java` (`#179`, `#182`).
- Improved battle reveal outlines with an 8-connected outer rim, a 1-texel inner contrast bevel, and
  colorblind-friendly two-tone palettes for party and enemies (`#168`).
- Removed dead one-shot codemod tooling and split monolithic `engine_test`, `overlay_ui_test`, and
  `gpu_conformance_test` files into focused translation units with identical CTest coverage
  (`#181`).

### Fixed

- Stabilized Steam Deck FPS, smooth/fluid interpolation (deferred lazy fractional rendering at exact
  live alpha, continuous 60 Hz and 90 Hz pacing, relaxed camera-pair match threshold), and
  fast-forward pacing with scoped off-screen VBlank skipping (`#171`).
- Smoothed night spell lighting with bilinear plus cardinal-feathered emission filtering, continuous
  weighted emission for translucent additive quads, luminance-gated HDR emissive boost, and
  protection from ground detail sharpening and planar reflections (`#169`).
- Expanded ultrawide cull margins, raised the `Port_RingInset` overdraw margin to 128 px, and
  extended wide backdrop wing emission to opaque full-width horizontal strips (`#173`).

### Removed

- Removed desktop and Android OpenGL ES fallback modes (`RendererMode::OpenGLES`,
  `ActiveRendererBackend::HardwareGLES`) and Android manifest `glEsVersion` declarations while
  preserving the Emscripten browser WebGL2/GLES2 path (`#175`, `#180`).

## [0.7.0-rc.3] - 2026-12-22

### Added

- Added Android branded cold-launch splash screens (Android 12+ SplashScreen API and pre-31
  layer-list), 1-level SAF subdirectory disc scanning, a Launcher GPU capability badge with a
  persistent renderer picker, optional Vulkan and OpenGL ES 3.0 manifest declarations, and a native
  Vulkan, hardware OpenGL ES/OpenGL, and software fallback chain selectable via `--renderer` and
  `BOF3_RENDERER` (`#164`).

### Changed

- Regenerated Steam icons, Windows `.ico`, macOS `.icns`, Steam capsules, and the text-free library
  hero from remastered HD masters, and added Android raster mipmaps, round icons, safe-zone-padded
  adaptive foreground artwork, a monochrome icon layer, TV banner, and splash emblem.

### Fixed

- Deduplicated release CI workflows and cleared remaining `clang-tidy` and `mdformat` lint checks
  (`#163`).

## [0.7.0-rc.2] - 2026-12-22

### Changed

- Added shared `src/platform/video/quad_geometry.h` helper, switched `weather_particles` to 4-vertex
  indexed rendering with a static GPU `u16` index buffer (reducing per-frame vertex upload by
  33.3%), and deduplicated `UI2dBatcher::Render` sampler and UBO bindings (`#156`).

### Fixed

- Fixed Windows builds by calling `GetCurrentProcessId` instead of `GetCurrentProcessID` in
  `src/base/os_win32.cpp`.
- Fixed Android NDK builds by replacing floating-point `std::from_chars` with portable `std::strtof`
  and `std::strtod` in `src/engine/settings/settings_io.cpp`, `src/ui/screens/hud_layout.cpp`, and
  `src/features/mods/script/vm_codec.cpp`.
- Honored `CLANG_FORMAT` in `Makefile` and `tools/dev_tasks.py` and required `clang-format@23.1.8`
  in CI so self-hosted runners with older system `clang-format` do not fail format checks.
- Cleared `ruff` lint findings in `tools/l10n_tool.py` (`UP017`) and `tools/mods/validate_bundle.py`
  (`C901`).
- Fixed Linux ARM64 `-Werror=null-dereference` build failure in `tests/console/memcard_test.cpp`.
- Gated system `md4c` lookup behind `BOF3_PREFER_SYSTEM_LIBS` and set
  `CMAKE_POLICY_DEFAULT_CMP0077 NEW` for FetchContent `md4c` in `cmake/Dependencies.cmake` so
  release binaries link `md4c` statically instead of depending on host `libmd4c.so.0`.
- Checked `write()` return values with a `write_all` loop in
  `tests/features/catalog_transport_test.cpp` to clear `-Werror=unused-result`.
- Removed three unused constants (`kDouble`, `kDefaultGapPx`, `kDefaultGridGapPx`) in
  `src/ui/toolkit/ui_node.cpp` to clear Clang `-Werror,-Wunused-const-variable`.
- Replaced undefined `SplitHttpsURL` in WinHTTP `HTTPPostWindows`
  (`src/platform/net/http_client_os.cpp`) with `WinHttpCrackUrl` and HTTPS scheme validation.
- Replaced `std::pair<bof3::HookValueFn, bof3::HookEventFn>` with `ListenerThunkPair` in
  `src/game/hooks.cpp` to clear MinGW `-Werror=ignored-attributes`.
- Renamed `write_all` lambda parameters in `tests/features/catalog_transport_test.cpp` to clear
  `-Werror=shadow`.
- Guarded SSE2 constants in `src/engine/media/mpeg1.cpp` for macOS ARM64 builds, guarded YUV tests
  behind `ENGINE_MOD_STORE_HTTP` for `BOF3_PK4=OFF` builds, fixed `localization_test.cpp` Clang
  sign-conversion and Windows filesystem mtime bump, added an RAII fetch gate in
  `mod_store_test.cpp`, and switched `ui_components_markdown_test.cpp` to `ScopedTempDir` with
  closed file handles (`#155`).
- Cleared full-tree `clang-tidy 20.1.0` diagnostics across 75 source and test files (`#157` through
  `#161`), including unchecked optional guards (`src/game/hooks.cpp`,
  `src/platform/video/sdl/device.cpp`, `tests/features/`), a Lua stack pop balance fix on key decode
  failure (`src/features/mods/script/vm_codec.cpp`), explicit `!= nullptr` guards on
  `TextureSourceInfo` out-parameters (`src/engine/media/textures.cpp`), and a null-game guard in
  `src/app/enhanced/session_loop.cpp`.

## [0.7.0-rc.1] - 2026-12-22

### Added

- Added `video.decoupled_render` (`[display] decoupled_render`, `--decoupled-render`, locked off
  under `--vanilla`) to render and present frames at the frame limit or display refresh rate
  independently of Motion Smoothing while keeping PS1 simulation speed unchanged (`#151`).
- Reworked gameplay RNG (`[cheats.battle] rng`: `original`, `modern`, `lucky`, `raw_modern`), rate
  scaling (`escape_rate_mode` with smart pity and `escape_rate_percent`; `learn_rate_mode` with fast
  pity and `learn_rate_percent`; `steal_rate_percent`), and non-linear progression
  (`[cheats.scaling] scaling_curve` and `max_level` up to `255`) (`#153`).
- Added boot-time mod catalog refresh with explicit `core::StateMachine` catalog and pack state
  machines plus a unified Browse/Installed Mods UI built on reusable filter and detail-card
  components (`#146`, `#148`).
- Added a thin `static-web-server` WebAssembly container image (`tools/web.Dockerfile`, compiled
  Emscripten shell runtime, `make wasm-web-image`, and GHCR publishing workflow) (`#150`, `#152`).
- Added the `game_hq` (`Game HQ`) choice to `video.ui_font` (`[display.hud] ui_font = "game_hq"`,
  reset to `game` under `--vanilla`), rendering 2x Scale2x/EPX edge-smoothed BOF3 pixel glyphs with
  cached per-glyph atlas storage and original palette colors and drop-shadows.
- Added optional drop-in custom modern TTF/OTF overrides (`localization/fonts/ui.ttf` and
  `ui_bold.ttf`, or `fonts/ui.ttf` and `ui_bold.ttf` in mod/language packs; `.otf` also supported),
  validated via `stbtt_InitFont` before swapping with automatic fallback to Inter and hot-reload via
  `FontRevision()`.
- Quarantined SDL3 GPU video backend files under `src/platform/video/sdl/` (enforced by
  `arch_rules.txt`), keeping `<SDL3/SDL_gpu.h>` out of sibling video modules.
- Exact 8-bucket PS1 ordering-table Z-layer tracking (`Backdrop` through `TopFade`) with isolated
  `RGBA16F` affine-transmittance per-page `GameUI` (`ot[1]`) and `TopFade` (`ot[0]`) compositing
  after world lighting and pre-scale anti-aliasing, before display CRT/LCD/FSR1 scaling, plus the
  Dev Mode `layer [composite|world|ui|top|off]` console command. `--vanilla` remains bit-exact.
- Zero-frame-allocation SOA weather and depth-sorted particle subsystem
  (`src/platform/video/weather_particles.{h,cpp}`) with 11 presets, 8 particle archetypes,
  `schema = 1` TOML parsing, Radiance Cascades spark light extraction (up to 8 lights), and Luau
  `weather.*` / `particles.*` SDK hooks gated on `render.write` (hard-disabled under `--vanilla`).
- True HDR swapchain output (`HDR_EXTENDED_LINEAR` scRGB and `HDR10_ST2084` Rec.2020 PQ with
  automatic SDR fallback), `[display.color]` `hdr`, `hdr_peak_nits`, `hdr_paper_white_nits`, and
  `tonemap` (`none`, `reinhard`, `aces`, `agx`), keeping isolated `GameUI` at paper white while
  world lighting, weather sparks, and companion brightmaps (`_e.png`, `_brightmap.png`,
  `_emissive.png`) bloom into HDR headroom.
- Schema 1 `render_overrides` and shader controls for Radiance Cascades shadow-casting / contact
  shadows (`shadow_strength`, `shadow_softness`) and water/wet-floor screen-space planar reflections
  (`reflection_strength`, `reflection_ripple`, `reflection_zone_mask`), strictly behind `GameUI` and
  off under `--vanilla`.
- Audio Studio DSP quality options under `[audio.output]` (locked to hardware defaults under
  `--vanilla`): selectable SPU voice interpolation (`voice_interpolation`: `gaussian`,
  `cubic_hermite`, or 8-tap Kaiser windowed `sinc8` with precomputed lookup table), 32-bit float
  internal mixing and mastering pipeline (`mix_quality`: `hardware16` or `studio_float32` with 12 Hz
  1-pole DC blocker, -1.5 dBFS soft-knee mastering limiter, and direct float resampler ring path via
  `AudioRingResampler::PushFloat` and `PullFloat`), Mid/Side stereo width control (`stereo_width`:
  `0.0` to `1.5`), and runtime-dispatched SSE2/AVX2/NEON/scalar DSP kernels via
  `core::CpuFeatures()`.
- Rich ABI v2 `FeedbackEvent` metadata across battle, field, minigame, and UI emitters (`spell_id`,
  `element_mask`, `ability_category`, `aoe`, `power`, `damage_ratio`, `combo_step`, `surface_type`,
  `actor_slot`, `boss_flag`), plus new cues (`ParryBlock`, `Miss`, `SpellImpact`, `DragonRevert`,
  `SuperComboStep`, `FieldFootstep`, `FieldDash`, `DoorWarp`, `CampInn`, `FishingNibble`).
- Data-driven multi-phase `HapticEnvelope` engine (`schema = 1` TOML overrides via
  `LoadHapticProfilesToml`, priority ducking, optional `IFeedbackSink::SetWaveform` seam for Android
  Vibrator waveforms, zero per-frame heap allocations) with built-in elemental and event tactile
  profiles (`fire_crackle`, `thunder_snap`, `frost_crystalline`, `earth_seismic`, `holy_harmonic`,
  `dragon_roar`, `crit_thump`, `parry_metallic`, `miss_whisper`, `fishing_nibble`, `fishing_bite`,
  `ui_tick`, `wind_gust`, `psionic_pulse`, `breath_swell`).
- Enhanced dynamic lighting and Radiance Cascades: fixed-pool decaying elemental lighting impulses
  (`fire`, `thunder`, `frost`, `holy`, `earth`, `dragon`, `wind`, `heal`) with `schema = 1` TOML
  overrides and `--vanilla` disable gate, zero-allocation brightest-first UBO slot packing, built-in
  atmosphere presets (`camp`, `torch`, `crystal`, `sanctuary`, `lava`, `storm`),
  spectral/chroma-gated legacy brightmap extraction, expanded field light-source catalog, 3x3 Scharr
  edge-preserving normal synthesis fallback (superseded by mod companion `texMaterial` maps), and
  albedo-tinted GI bounce while preserving non-emissive spell suppression.
- Single-surface Luau SDK bindings on the existing `modding` script VM (`events.on`, `events.off`,
  `haptics.play`, `lighting.pulse`) with per-listener error isolation, bounded per-frame event
  dispatch budget, and strict type definitions in `sdk/luau/bof3.d.luau`.
- Developer mode tooling (`--dev-mode`): top-right Profiler HUD (`F10`) with rolling frame-time
  sparkline, GPU batch/triangle/hazard counters, subsystem percentiles (`p50`/`p95`/`p99`/`max`),
  and hot-reload badge; bottom Developer Inspector panel (`F11`) with `Frame`, `Profiler`,
  `Entities`, and `Reloads` tabs; upgraded Developer Console (`` ` ``) backed by `ConsoleRegistry`
  with severity-colored output, `Tab` completion hints, and `find`, `reload`, `watch`, `profiler`,
  `inspector`, and `metrics` commands; plus documentation in `docs/developer-mode.md`.
- In-world Dev Room HUD (top-center wing nameplate and nearby station prompt, top-right live 3x3
  Grand Hall minimap with built-in and modder pedestals plus return beacon, bottom quick-jump strip
  with `1-9` wing warps and `R` return), per-wing floor palettes, auto-slotted Southwest Modder Wing
  pedestals when `dev.add_station` omits `x, y`, and Diagnostics lab workbench actions wired to all
  extended runtime testing hooks.
- Added runtime-dispatched SIMD kernels backed by `core::CpuFeatures()` (AVX2, SSE4.1, SSE2, NEON,
  and portable scalar fallback, keeping baseline `x86-64` builds portable) for VRAM RGB5551/RGBA8888
  conversion, MPEG-1 BT.601 YCbCr 4:2:0 to RGBA conversion, and PSX 4bpp/8bpp/16bpp texture
  decoding, with cross-ISA parity tests.
- Added the behind-occluder reveal in battle (`display.battle_occlusion_reveal`: `silhouette`
  default, `translucent`, or `off`; disabled under `--vanilla`), drawing occluded party and enemy
  pixels with team-tinted silhouettes and subtle 1-texel rims behind foreground pillars, trees, and
  walls while keeping foreground art and battle UI untouched.
- Added `Port_RingInset` (`DECOMP_WS_RING_INSET`) to expand terrain ring overdraw margins alongside
  widescreen rendering.
- Added super-ultrawide widescreen presets (`32_10`, `32_9`) and raised the horizontal extension cap
  from 120 to 368 columns per side (plus a 48-column render guardband for diagonal and vertical
  camera rotation, supporting 21:9 `3440x1440`, 32:10, 32:9 `5120x1440`/`3840x1080`, and up to 4:1
  including Console PAR without clamping, width-mask wrap, or menu wallpaper gaps).
- Added the `render.*` modding API (`render.lighting`, `render.atmosphere`, `render.lights`, and
  `render.materials`, gated by `render.write` and dormant under `--vanilla`) covering per-spell
  lighting overrides, global and per-area atmosphere profiles (including fog density/color, solar
  azimuth, daylight phase, AO/rim/shaft/shadow multipliers, and glow swatches), up to 16 dynamic
  screen/world/actor point emitters with flicker, up to 16 data-driven VRAM light rules, and surface
  material profiles.
- Added companion PBR texture pack namespaces (`media/normals/`, `media/orm/`, `media/emissive/`),
  CLUT-independent raw VRAM hash fallback (`tex-<width>x<height>-<raw_hash>`), standalone
  companion-only resolution over vanilla VRAM, optional `MaterialNormal` G-buffer pass (mirrored
  across `MoveImage` and `FieldMotion` midpoints), and declarative `media/materials/render.toml`
  pack overrides with hot reload.
- Overhauled the in-game Dev Room into a connected 3x3 grand VR hall loop (Control Room hub, four
  cardinal halls, and four corner labs linked by perimeter corridors with generous 3x3 amber station
  pads), made Developer settings **Enter Dev Room** and console `devroom` warp straight into the
  physical hall (with **Leave Dev Room** and workbench fallbacks), fixed world-room entry/exit phase
  resets, added nine extended `machine::DevRoom` testing hooks (`warp_area_at`, `set_bgm`,
  `set_encounter_steps`, `set_party_stats`, `set_zenny`, `set_battle_all_enemies_hp`,
  `set_battle_party_full`, `hall_station_count`, `hall_station`), and added BFS reachability and
  pad-disjointness tests in `dev_room_layout_test`.
- Full-game localization improvements: lifted catalog limits (16 MiB per file, 64 MiB total, 8,192
  tables, 8,192-byte values, 256-byte keys), nested `[strings]` / `[game]` / `[master]` / `[area]`
  TOML tables, semantic game keys (`game.item.*`, `game.ability.*`, `game.dialogue.*`, etc.), plain
  fixed-name overrides without manual `{END}` padding, `localization/` subfolder merging, 0.5-second
  live hot-reload, master name localization in Party Editor, and the stdlib `tools/l10n_tool.py` CLI
  (`validate`, `extract-overlay`, `coverage`, `pack`).
- Built-in Breath of Fire III 8x12 pixel font (`src/ui/toolkit/game_font.h`) with Latin-1/Extended-A
  European diacritics, Cyrillic, Greek, punctuation, nearest-filtered RGBA atlas rendering, crisp
  drop-shadows, BOF3's eight PS1 `UI_TEXT_*` palette colors, and a selectable **UI Font** setting
  (`[display.hud] ui_font`: `game`, `pixel`, `modern`).
- Unblocked Enhanced Scripting SDK (`schema = 1`, `api = 1`, unified across all modding schemas):
  hybrid script+asset packs with `mod.read_asset`, lifted runtime/storage/canvas ceilings,
  `--unrestricted-mods`, dynamic hook handles and `mod.off`, chained multi-mod `func.replace`,
  persistent nested `mod.storage`, cross-mod `mod.export`/`mod.call`, rich 2D RGBA canvas
  primitives, full sound/BGM, party/battle/field/actor controls, input suppress/inject,
  `host.info`/`host.settings`, Dev Room extensions, custom console commands, a persistent Developer
  Console `lua` REPL, full PS1 RAM and named global access under `internals = ["ram"]`, and five new
  strict-typed `bof3/*` SDK modules (`constants`, `color`, `codec`, `canvas`, `dev`).
- Unified modding, manifest, profile, settings, localization, and catalog schemas onto a single base
  version (`1`), with `version`/`author`/`category`/`min_engine_version` metadata on all packs,
  `movie = true` / `media = true` standalone media packs, atomic in-place mod updates in
  `ModManager::Install` and `ModStore`, `mod-storage` preservation during self-updates and content
  updates, a 256 MiB ceiling for downloadable packs and optional 60fps opening movie packs,
  `display.opening_movie` resolution tier selection (`opening-1080.mpg` included), and a dedicated
  **Optional Media & 60fps Opening** section in Browse Mods. No opening movie video is bundled in
  release binaries or APKs.

### Changed

- Polished overlay menu navigation with breadcrumbs, per-page cursor memory, context footer prompts,
  and streamlined reset UX (`#145`).
- Upgraded `core::TaskPool` into a work-stealing job system with per-worker Chase-Lev deques,
  cache-line padded atomics, `PoolState` shutdown serialization, `TaskCounter` and `JobHandle`
  completion waits with caller participation, and `ParallelFor` range dispatch; added the
  `linux-x64-tsan` CMake preset, wired `ParallelFor` into large CPU MMPX texture upscales (128x128
  and larger), and added a `core::TaskPool` overload to `TextureDecodeCache::RequestAsyncDecode`.
- Added a minimal SDL-free CPU feature store (`src/base/cpu.h`) populated from SDL3's
  `SDL_HasSSE2`/`SDL_HasSSE41`/`SDL_HasAVX2`/`SDL_HasNEON` at host init (with compiler-builtin
  fallback for standalone builds) and generation-tracked runtime SIMD dispatch for the SPU reverb
  20-tap half-band FIR and chunk loop (AVX2, SSE2, NEON, and portable scalar fallback).
- Reduced `#ifdef` sprawl and tightened hook seams: removed redundant `ENHANCED_RETROACHIEVEMENTS`
  and `PORT_TEXT_HOOKS` guards via `text_service_stub.cpp`, split `asset_source.cpp` into shared
  plus PhysFS/fallback backends, extracted `session_mods.{h,cpp}` (with stub) from
  `session_boot.cpp` and `session_loop.cpp`, split `os.cpp` into shared plus POSIX/Win32 TUs,
  unified `ResolveModHookRange` with bounds checking, deduplicated
  `Symbol`/`SymbolAt`/`ScriptMemoryEx` in `mod_host_adapter.cpp`, switched generic hook dispatch to
  copy-on-write snapshots, and decomposed `NOLINT`ed helpers in `native_bindings.cpp`.
- Accelerated the SPU reverb hot path with wrap-free block pointer chunking, strict-aliasing-safe
  little-endian 16-bit loads/stores, dormant silent-buffer skipping, and SSE2/NEON-vectorized 20-tap
  half-band FIR resampling (with a portable scalar fallback), preserving 1:1 bit-exact hardware
  output alongside an optional `ReverbQuality::StudioHd` float32 stereo reverb mode.
- Consolidated `tools/build_shaders.sh` and `tools/build_classic_shaders.py` into cross-platform
  `tools/build_shaders.py` (removing `bash`/`xxd` requirements), replaced `tools/doctor.sh` with
  portable `tools/doctor.cmake`, inlined `tools/bootstrap.sh` into direct `git submodule update`
  commands in `Makefile` and CI workflows, refreshed `tools/ci_changes.py` prose paths, removed dead
  branches from `tools/check_luau.py` and `tools/package.sh`, and documented the C++ backend vs Rust
  consumer boundary, target 7-layer namespace map, and modern idTech engineering principles in
  `docs/coding-style.md` and `AGENTS.md`.
- Bumped `third_party/bof3-decomp` to `2a3eadc141` (`#4056`), consolidating split overlay/engine
  TUs, unifying `SEAM_`/`Seam_` prefixes, adding verified retail bug-fix hook toggles, and guarding
  div-zero, OOB, null, shift UB, and LP64 defects.
- Unified mod hook argument unpacking (`UnpackModHookArgs`), hook lookup and named table/cap
  override storage (`NamedOverrideStore`), canonical table-name alias resolution
  (`ModCanonicalTableName`), `ModOriginal` support probing, and field-camera seam declarations in
  `src/game/field_camera.h`; collapsed scattered `PORT_TEXT_HOOKS` and redundant resume-site
  `#ifdef` guards; added compile-time hook ID bounds checks; and removed a volatile `const_cast`
  matrix copy.
- Removed artificial caps across combat scaling, combat/field regeneration, area enemy scaling,
  economy/reward/QoL sliders, and non-retail `CalcRules` presets while preserving true ABI and
  sentinel limits (`65534` finite HP/AP, `32767` battle stats/damage, `9999` enemy level,
  `2,000,000,000` EXP/Zenny, `255` AP cost/character level).
- Made area scaling, combat scaling (`-1000%` to `+1000%`), field step regen/drain (`-1000%` to
  `+1000%`), and walking/running speed (`15%` to `400%` exact harmonic Bresenham cadence)
  bidirectional with a consistent `+10%` party advantage, custom preset/value sync, and shared
  overflow-safe helpers in `src/api/runtime/scaling_math.h`.
- Scene presets now offer **2D HD** (low lighting and shadows) and **2D HD+** (high). Both keep the
  original palette, enable ambient occlusion and environmental light, and leave water effects off.
  **HD-2D Warm** is replaced by **2D HD**; its old config key remains an accepted alias.
- Improved **Motion Smoothing** with pre-projection 3D world-space transform interpolation,
  quaternion `SE(3)` camera SLERP, discontinuity epochs for hard cuts, 3D world-anchored billboard
  tracking, crisp `SceneLayer::Overlay` HUD isolation, and arbitrary high-Hz / VRR pacing (60, 90,
  120, 144, 240, 360+ Hz) in **Smooth** and **Fluid** modes. Added
  `docs/motion-smoothing-architecture.md`.
- Upgraded **Precise Geometry (PGXP)** with a 32,768-slot two-generation vertex cache, broader
  projection capture, clamped-coordinate validation, and rigid `1/16`-pixel subpixel sprite
  placement.
- Expanded combat haptics and impact feedback with multi-hit combo escalation (including Super
  Combo, AoE, and multi-strike), elemental and heavy-visual spell flavors, severity scaling, and
  boss presence accents.
- Refactored and optimized the Vulkan rendering, radiance/shadow lighting, upscaling, and
  post-processing shaders into shared GLSL helpers without changing canonical output.
- Overhauled the Android launcher with a dark-fantasy responsive portrait/landscape/handheld UI,
  adaptive icon, launch splash theme, SAF folder and multi-file CUE+BIN import with real-time SHA-1
  verification progress, cancel/re-verify/replace flows, disc/save/mod status cards, and direct
  Settings/Mods/Saves shortcuts via `--open-menu`.
- Polished the virtual touch gamepad with customizable opacity, scale, layout presets (`Compact`,
  `Standard`, `Spread`), optional Analog Stick mode, face-button thumb rolling, smooth auto fade-out
  on physical controller connect (instant restore on disconnect), Android vibrator tactile haptics,
  and predictive Back gesture handling on Android 13+.
- Added direct touch tap and vertical drag-to-scroll support across Settings, Mods, and the Pocket
  Guide, ignoring synthesized `SDL_TOUCH_MOUSEID` duplicates.

### Fixed

- Fixed battle behind-occluder reveal (`display.battle_occlusion_reveal`) producing corrupted output
  or false positives in `silhouette` and `translucent` modes: refreshed `srcRect` from the active
  post-pass source before sampling on odd display pages and scaled renders, tagged opaque battle
  combatant primitives (including unanchored/raised models) before raised-surface checks so visible
  combatants never trigger reveal, tracked and ensured `BattleActorMidpoint` allocation and clearing
  for fractional/HFR motion replay, kept `LightMask`/`LightMidpoint` alive when lighting is off and
  battle reveal is active, resolved `MoveImage` optional mask destinations after allocation, and
  preserved HDR headroom when HDR output is active (`#149`).
- Reset collapsible menu sections when navigating between pages and improved expander UX (`#147`).
- Fixed swapped `yaw`/`roll` arguments in `BuildCameraTransform` (matching PsyQ `RotMatrix`
  `vx=pitch`, `vy=roll`, `vz=yaw`), eliminated backwards `alpha = 1.0` flashes at the start of odd
  VBlanks in `ResolveFractionalAlpha`, refreshed `pending_alpha` after software-present sleeps in
  `PacedLoop::EndTick`, kept `SceneLayer::Overlay` HUD isolation active when lighting and battle
  reveal are disabled, scaled 3D perspective motion-matching travel limits with ultrawide width
  (clamped to `2x`), fixed Android ARM64 `-Werror` unused-const warnings in `shader_hot_reload.cpp`,
  `spu.cpp`, `tex_upscale.cpp`, and `skin_atlas.cpp`, and guarded null frames in `WriteDirFrame`.
- Fixed `Smooth` and `Fluid` world-anchored billboard displacement quantization (`1/16 px` in
  `EvaluateAnchorPoint`, eliminating `split_cells` at 4x) and updated `tools/check_geometry.py`
  midpoint checks for pre-projection 3D and `SE(3)` camera SLERP curvature so all four
  `geometry_route_test_{1x,4x}_{raw,smooth}` runs pass.
- Fixed `WorldEnd` clearing `SceneEnvFlagNoEffectLight` when `UpdateWeatherAndClock` rewrote
  `environment->flags` in battle.
- Eliminated widescreen camera-rotation edge artifacts with a 16-pixel overscan render guard band,
  overscan-panning screen shake, proper `bypass_clip` fade wings, and stale margin clears.
- Fixed scene lighting and atmosphere shaders dropping out during screen fades, menus, area loads,
  battle transitions, and `MoveImage` page copies, and cleared stale inactive light-page metadata in
  snapshots.
- Restored retail 1x dialogue timing during scripted `--input` replays while keeping live confirm
  reveal-skip enabled.
- Motion Smoothing (**Smooth** and **Fluid**) no longer jitters from sub-VBlank phase noise above 60
  fps, removes Fluid velocity pulsing and camera nudge lurch, and preserves 2D sprite UV sampling
  above 1× scale.
- Radiance cascade lighting in battle no longer treats non-luminous spells (such as Influence,
  Identify, poison, wind, water, dark, and physical strike effects) as light sources while keeping
  fire, lightning, holy, and stage chrysm lighting intact.
- Exiting the Pocket Guide back to the title menu no longer bleeds input across overlay modes,
  leaves stale menu ghosts or stuck key releases, or keeps the title confirm timer running behind
  the guide; Backspace in Pocket Guide search now deletes characters instead of closing search.
- Fixed the virtual touch gamepad failing to initialize the overlay backend when other HUD elements
  were disabled, and hardened Android pause/resume/rotation lifecycle handling for display cutouts,
  safe areas, Vulkan swapchain refresh, and audio stream recovery.

## [0.6.4] - 2026-12-21

### Added

- Android **arm64-v8a** and **x86_64** APKs are now built and published with every release.
- An expandable **Dev Room** overlay (requires Developer Mode) with cozy, room-scoped halls—Control,
  World, Bestiary, Inventory and Training—covering live battle, actor, sprite, flag, asset and
  diagnostics edits, party and inventory actions, and registered mod extensions.
- A physical Dev Room reachable from any world map through a visible entrance beside the party's
  arrival point: a five-hall VR training room whose station pads open each hall, with mod-registered
  stations; stepping off and back onto the hub pad returns to the exact map position.
- The Dev Room ignores assist locks and mod extension providers, rows and physical stations are
  unbounded; standard item stacks are given up to 255 and enemy HP edits reach 65,535.
- **Leveling Speed** (`cheats.rewards.leveling_speed`, 50%–300%, default 150%; 100% is retail) is
  the single global EXP multiplier for all rewards, replacing the separate EXP Multiplier.
- **Monster Level Scaling (Area)** (`cheats.scaling.monster_level_scaling`) uses party-level bands:
  **Off**, **Under** (`P - 2`), **Close** (`P - 1`, default), **Equal** (`P`), **Over** (`P + 2`)
  and **Hard** (`P + 4`), where `P` is the party's average level. Lower-level enemies are raised to
  `L = max(L0, clamp(P + offset, 1, 999))`; HP, AP, Power and Defense scale by `L / L0`, Agility by
  `(L / L0)^0.75`, Intelligence by `(L / L0)^0.90`, and EXP by `(L / L0)^2`.

### Changed

- Haptics and impact feedback are polished: shorter UI ticks, shaped attack/sustain/release combat
  envelopes with priorities and anti-fatigue cooldowns, distinct trigger accents for outgoing and
  incoming critical hits, capped and rate-limited mod rumble, and quadratic screen shake capped at
  2.4 pixels without shaking the UI.
- UI input, dialogue and mod-store responsiveness improved: confirm and select feedback fires before
  view-changing actions, confirming during a dialogue reveal completes the page immediately, held
  navigation resumes after 300 ms across view changes, and background mod installs show an
  Installing row immediately.

### Fixed

- Battle turn-end AP regeneration now applies the restored AP and plays the heal feedback cue.
- Formula and economy fixes: healing scales with the caster's Intelligence, level-locked max-level
  characters keep their EXP, reward ceilings clamp consistently, shop buy/sell pricing cannot be
  arbitraged, and positive AP costs floor at 1.

## [0.6.1] - 2026-12-21

### Added

- A startup launcher (`bof3-launcher`) checks for and installs updates before the intro with
  backup/rollback, supports a configurable startup prompt, and preserves saves, mods and settings.
- Release archives ship the launcher, desktop entry, icon set, and Steam library artwork (capsules,
  grid, hero and logo). Fast Run speed is configurable from 100–200% (default 150%) and adjustable
  from the radial **Fast Run** wedge.

### Changed

- With Lighting enabled, lanterns, crystals, sparks and spells cast light that follows their
  animation. Dark outlines on characters and scenery stay clearer near bright effects.
- Overlay menus, settings, pickers and dialogs use calmer digital and analog navigation: immediate
  first press, slower hold-to-repeat ramping, a UI-only stick deadzone with direction hysteresis,
  and single-fire key repeats for discrete actions. Dialog navigation also accepts up/down and
  clicking the scrim cancels safely.

### Fixed

- Overlay-only input no longer leaks into gameplay: gamepad **L1/R1** reach the game again, and
  **Fast Run** speed is changed from the overlay menu instead of live shoulder, keyboard or wheel
  shortcuts.

## [0.6.0] - 2026-12-20

### Added

- **For Modders — Selectable 4x texture packs**: a `mods/` pack can set `textures = true` and ship
  labeled `media/render/<width>x<height>-<fnv64>.png` overrides (optionally with a `profile`), with
  live enable/disable toggling. `--dump-textures` now writes `.json` metadata beside each capture.
- **For Gamers — Display pacing and presets**
  - Canonical nested settings schema (`schema_version = 2`) with `[display.*]`, `[audio.*]`,
    `[gameplay.*]`, `[cheats.*]`, `[controls.*]`, `[system.*]`, `[saves]`, `[mods]` and `[disc]`
    sections. Only canonical schema version 2 keys are accepted; an unreadable or invalid settings
    file is atomically replaced with generated canonical defaults, and invalid mod profiles are
    rejected without changing the pack.
  - Simplified Look Presets: **Vanilla**, **Enhanced**, **Smooth**, **Steam Deck**, **Modern HD**
    (4x rendering) and **Custom**. Only canonical preset names are accepted.
  - **VSync** choice (`auto`, `off`, `on`) and **Frame Limit** (`vsync`, `adaptive`, `30`–`240`,
    `unlimited`; CLI `--frame-limit`), with best-ratio **Widescreen → Auto** selected by every look
    preset.
  - **Atmosphere** display page and scene presets: Vanilla, Crisp HD and HD-2D Warm are built by
    default; Cinematic GI, Christmas, Night, Golden Hour and Rainy Evening require
    `-DBOF3_EXTRA_SCENE_PRESETS=ON`. Includes selective-glow palette under `[display.atmosphere]`
    and canonical **ModProfile** sections.
  - **Random Rolls** consolidates to **Random: Original** and **Random: Modern**. Only the canonical
    `original` and `modern` values are accepted.
  - MMPX texture upscaling is the single scaler; fractional fast-forward time stretch and short
    recovery prefill avoid speed-change dropouts, with dropped-frame accounting.
  - `--frame-limit` tests and `PacedLoop` frame-limit plan coverage; audio resampler fractional
    stretch, recovery and dropped-frame tests; canonical schema reset, profile rejection and glow
    tests.
  - Runtime `core::Metrics` frame timing and input-to-present latency accounting at the session
    frame, present and input seams.
  - **Gameplay Mode Presets** (`gameplay.mode_preset`): **Vanilla**, **Modern**, **Hardcore**, and
    **Custom** at the top of **Gameplay → General**.
  - **Combat Scaling** submenu (**Cheats → Scaling**) with diminishing-returns scaling for healing
    INT, skill PWR, crit AGI, turn speed, and magic INT, plus deterministic Peco-inspired per-turn
    combat HP/AP regeneration and full post-battle status ailment cleansing.
  - **Haptics & Screen-Shake Feedback** across battle, field, minigame, and UI events with
    anti-fatigue cooldowns and domain toggles.
  - Dedicated **Async SPU Worker** with native PipeWire/PulseAudio sample-rate negotiation,
    event-driven gamepad/keyboard polling, and output-capped post-processing passes
    (`light_composite`, `field_effects`, `deband`, `fxaa`).

### Changed

- Display pages split to **Rendering & Textures**, **Screen Filters**, **Color**, **HUD** and
  **Atmosphere**; localization key `submenu.display_atmosphere.*` replaces
  `submenu.display_experimental.*`.
- Fast-forward audio decimation/recovery uses fractional ratios and reports dropped frames.

### Fixed

- Upscaled draw batches start a fresh GPU command buffer so MMPX upscaling and brightmap rendering
  no longer regress; `gpu_conformance_test` covers the fixed path.

### Removed

- Removed the unused `texture_upscale` developer tool and the legacy XBRZ, HQX, ScaleFX, OmniScale
  and Adaptive texture scaling paths; MMPX is the only texture scaler.
- Removed the deprecated `BOF3_TRACE`, `BOF3_FRAMETIME_LOG`, `BOF3_FRAME_BUDGET_US`,
  `BOF3_HOTPATH_GUARD` and `BOF3_HOTPATH_GUARD_US` environment aliases; use the `CORE_*` names.

## [0.5.0] - 2026-12-19

### Added

- **For Gamers — Click-to-play setup and updates**
  - Redesigned in-window first-run disc picker with drag-and-drop highlighting, **Choose Disc
    Image…** and **Choose Folder…** buttons, manual path entry, remembered/recent and auto-detected
    locations, immediate USA-disc validation with plain errors and success feedback, controller/
    keyboard/mouse navigation, and an optional Accessibility Presets shortcut.
  - Background update checks with a **System → Updates** page, persisted **Check for Updates
    Automatically** (`updates.check_automatically`), manual checks, **Update now** progress and
    verification, **Restart to update** / **Later** / **Skip this version**
    (`updates.skip_version`), and user-controlled download, install and restart.
  - Verified self-update: HTTPS GitHub allowlist, asset size and SHA-256 checks, safe archive
    validation, preserved user data (`saves/`, `mods/`, `guides/`, `languages/`, `bof3.toml`, logs),
    `INSTALL_DIR.previous` backup, automatic rollback on failure, atomic POSIX swap and Windows
    post-exit helper. CLI `--check-update` and `--download-update` remain for scripts.
  - One-line installers with in-place update and rollback, plus in-game Mod Store catalog browsing,
    installs, updates and removals over the shared background HTTP client.
- **For Gamers — Dynamic UI and organization**
  - Rebuilt overlay menus on a schema/registry-driven page system: six player-facing tabs (**Play,
    Gameplay, Display, Audio, Controls, System**), dynamic pages/rows/sections, deterministic
    ordering/visibility, global search with breadcrumbs and highlight, modified-only filters, reset
    page/group actions, presets, and Restart/Cheat/Hardcore/Advanced badges.
  - Accessibility preset page and cross-links; all existing custom UIs (cheats/QoL/fixes, mods and
    Mod Store, experimental, saves, memory cards, party editor, bindings, radial slots, Pocket Guide
    reader, console/developer, HUD surfaces) use shared components and input/focus rules.
  - Mod/Luau menu contributions with manifest `placement`, `menu_group`, `order`, `section`,
    visibility/enable conditions and deterministic search/cleanup when disabled.
  - Expanded the built-in Pocket Guide codex to 17 sections with markdown-aware headings, lists,
    tables and rules for built-in and local guides, plus a scrollable section sidebar.
- **For Gamers — Audio, visuals and benchmarking**
  - Selectable fast-forward audio: pitch-preserving time stretch (default), pitch-shifted
    resampling, or mute (`Fast-Forward Audio`).
  - Local gameplay benchmarking and opt-in timing/audio tracing (`CORE_TRACE`).
  - `--build-info` prints the full Git commit hash, compiler and build target; builds without Git
    metadata can stamp the commit with `-DBOF3_BUILD_COMMIT`.

### Changed

- Replaced the hardcoded `OverlayTab`/`SubViewKind` switches and ID-prefix category tables with
  `PageRegistry`, schema metadata, page providers and reusable components; renamed legacy UI acronym
  identifiers from `Ui` to `UI`.
- Reorganized settings into Play, Gameplay, Display, Audio, Controls and System, with Developer
  tools nested and shown only when developer mode is enabled.

### Fixed

- Audio distortion during normal play and across speed changes: band-limited windowed-sinc device
  resampling, slow calibrated clock-drift correction, anti-aliased fast-forward audio, click-free
  mode transitions and steadier frame pacing after stalls.
- Missing remembered discs reopen the setup window with a specific recovery message and recent
  locations instead of a dead end.
- `--check-update` and `--download-update` keep working for scripts with added release size,
  checksum, archive path and allowlist validation.
- Windows WinHTTP builds after the configurable download URL-policy change; Windows benchmark
  tooling (optional POSIX resource accounting and portable path assertions).
- Clang builds of the overlay UI tests with save states compiled out and of the audio resampler and
  stripped Release shared-module tests; Python 3.12 benchmark test imports.
- Update worker shutdown no longer blocks application exit on in-flight HTTP; failed downloads
  report plain recoverable errors.

## [0.3.0] - 2026-12-17

### Added

- **For Gamers — Video & GPU**: present at the display's rate and offer Adaptive VSync; coalesce GPU
  idle waits, keep post pipelines warm and use O(1) LRU texcache eviction; cache FontAtlas advances,
  upload dirty sub-rects, O(L) FitText and reuse backend scratch.
- **For Gamers — Visuals & Lighting**: redesigned linear-space GI/AO, world-anchored weather, Oklab
  day/night and curated presets; polish GI/shadows, hybrid textures, weather, motion and pacing.
- **For Gamers — Quality of life & Pocket Guide**: QoL suite, Pocket Guide, level-lock/steal fixes
  and overlay-UX polish.
- **For Developers — PhysFS VFS & logging**: PhysFS AssetSource VFS, image decode seam, spdlog
  backend, `--game-module` and `--allow-native-mods`.
- **For Developers — IoC/mod API**: IoC hook ABI, strict Luau SDK and resilience hardening; hardened
  Luau storage/trampoline paths; callback allowlists, IRQ masks and resident pointer validation.
- **For Developers — Loading, cache & rewind**: loading turbo-step, bounded LRU caches, UI scratch
  arena and async LZ4 rewind; hardened async rewind ring buffer, fixed rewind UI/HUD/routing and
  added fuzz tests.
- **For Developers — Android & platforms**: decomp unblock seams, platform/null backend isolation,
  slim Android Java and Classic audio/endian sync.

### Changed

- Release owned resources on every path and bound diagnostics growth.
- Wake the idle DiskWorker when `WatchFile` sets a path.
- Sync bof3-decomp `b052e6127e` and adopt renamed symbols across `game,tests`; mark bof3-decomp
  include dirs as system for port C units.

### Fixed

- Exclusive file creation on the legacy MinGW CRT; Windows exclusive creation and mod links; MinGW
  test paths and module linking; static whole-archive winpthread and exclude runtime archives from
  exports.
- macOS/Android/Windows build errors and parallelized Linux CI checks; GCC 16 test guards;
  `package.sh` Bash 3.2 empty-array expansion; guard unused PK4/PHYSFS helpers.
- Rewind UI/HUD/routing and the async rewind ring buffer.
- Statically links the vendored PhysFS so the released binary needs no system `libphysfs`.
- Release build warnings and the hotplug frame budget test; fixture timestamp failures; crash report
  ordering and the package-test Bash selection.

### Removed

- Revert the bof3-decomp `1ae7ad6509` sync (#2).

## [0.2.2] - 2026-12-15

### Changed

- Battle lighting has a shorter reach and gentler glow so overlapping spells preserve bright
  details. Soft shadows are lighter at both quality levels.

### Fixed

- Ambient occlusion now shades ground near characters and raised scenery, ignores dark texture
  details and skips the world map.
- Fixed build errors in macOS mod storage and Android crash reporting.

## [0.2.1] - 2026-12-15

### Added

- **For Gamers — Opt-in GitHub Mod Store**: Browse, install, update, and remove official `bof3-mods`
  `.pk4` packs directly from **Gameplay → Mods → Browse Official Mods (GitHub)** with zero network
  traffic on startup, strict HTTPS/host allowlist, and exact byte-size, SHA-256, and PK4 manifest
  verification.
- **For Gamers — Cheats, Party Editor & Widescreen**: Added **Never Lose Fishing Lure**
  (`cheats.keep_fishing_lure`), organized **Cheats** into five collapsible categories
  (`Rewards & Multipliers`, `Battle & Combat`, `Skills, Steal & Masters`,
  `Exploration, Fishing & Shops`, and `Party Actions`), removed redundant Level 1 reset actions from
  **Party Editor** (keeping clean **Reset to Defaults** / **Reset All Characters**), enabled
  widescreen presentation during the title panorama (`HOOK_VIEWPORT_PANORAMA`), and enabled optional
  4x RGBA texture-override `.pk4` loading (`BOF3_TEXTURE_PACK=ON`) with bounded partial PK4 reads.

### Removed

- Removed built-in `cheats.bounty` (pruned alongside legacy script packs).

### Fixed

- Added missing `[0.2.0]` / `[0.2.1]` changelog link references for `kacl-cli verify` and upgraded
  `.github/workflows/release.yml` to include Wayland SDL3 headers and clean online release builds.

## [0.2.0] - 2026-12-15

### Added

- **For Gamers — Performance & Platforms**: Startup-dispatched SIMD software rendering
  (AVX-512BW/AVX2/SSE4.1/SSE2/NEON/Scalar), specialized rasterizer loops, and a **Performance**
  preset with hardware auto-detection deliver up to 3.46x–4.32x faster low-end performance (plus 144
  Hz / mismatched-refresh VSync pacing and Gamescope/SteamOS modal safety). Added 32-bit Windows x86
  MSVC support alongside Linux x64 and Windows x64, plus on-screen touch controls from
  `TouchPadController`.
- **For Gamers — Visuals, Lighting & Resolution**: Monitor-native **Auto** defaults for Rendering
  Resolution, Window Resolution (enumerating monitor modes and standard aspect ratios), Aspect
  Ratio, Widescreen, and optional HD Opening playback (keeping `--vanilla` strictly 1x / 4:3). Added
  opt-in **Radiance Cascades GI**, soft shadows, and outdoor lighting (OFF by default on Original),
  compiled-in **Rewind** (runtime OFF by default) and **AMD FSR 1**, GPU upscalers (OmniScale,
  8x/16x texture scaling) with subpixel geometry precision (`video.precise_geometry`), automatic
  software fallback when Vulkan is unavailable, and auto-mounted local `pl_mpeg` 60 fps MPEG-1
  opening packs from `mods/`.
- **For Gamers — UI & Title Parity**: Native PSX two-pass `GFX_LAYER_UI` **Settings** title choice
  matching New Game and Continue across fade-in, focus, circular wrap-around, SFX, and fade-out.
  Unified explicit **Select-to-Edit** navigation across all tabs, subviews, Party Editor, and mod
  settings (Confirm enters edit mode, Back reverts, browse Left/Right never mutates values), with
  unclipped footer layout.
- **For Gamers — Gameplay & Quality of Life**: Per-ability escalating Examine learn pity, 4-attempt
  escalating Steal pity persisting across battles with per-slot reset, persistent **Always Sort**
  (`qol.always_sort`), per-character **Level Lock** (`cheats.level_lock`), **Free Skill Notes**
  (`cheats.free_skill_notes`), **Fish Multiplier** (`cheats.fish_multiplier`), Master Learn All and
  Master Ready alerts, Party Editor **Reset to Defaults** (preserving Skill Notes capacity and
  returning gear to the bag), Gameplay menu grouped into **Game Fixes**, **Quality of Life**, and
  **Cheats**, hold **L3** to fast-forward independently of **Tab**, 100x reward multiplier cap,
  fast-run toggle, and QoL info panel.
- **For Gamers — Save & Recovery**: **Play → Save to Card** (and its radial action) settles walking,
  transitions, and open field menus automatically, and during battles, cutscenes, shops, or on the
  world map writes an immediate suspend backup and queues the card save for the next safe field
  frame. Automatic crash backups recover cleanly after unexpected exits, and next-launch sanitized
  `<bundle>.share.zip` crash bundles exclude saves, memory cards, snapshots, and private paths.
- **For Modders — Mod API v1 & Luau Scripting**: Isolated Luau 0.750 v1 packs with named game
  records, multi-file scripts, live settings, custom menu buttons, HUD drawing, development reload,
  load-stage hook registration, callback snapshotting, SHA-256 consent keys, verified local
  texture/sound/text replacement packs (`--asset-pack`), unified `*.pk4` discovery, and 7 gameplay
  script packs ported to Mod API v1 in `bof3-mods`. See the [mod API](docs/mod-api.md).
- **For Developers — Architecture & Dependencies**: Retail game code loads as a separate shared
  module (`game.so`, `game.dylib`, or `game.dll`) built from pinned `bof3-decomp` `enhanced`
  (`42d3b76d36`, including PR #3810 battle-effect/Cyclone fixes and PR #3811 60-file playability and
  overlay table fixes). Aligned SDL3 to a direct `third_party/SDL` submodule (`release-3.4.22`),
  updated `lz4` (`v1.11.1`) and `tomlplusplus`, refactored cheats into table-driven handlers,
  reorganized `src/`, and added `menu_help_test`, `always_sort_test`, and `mod_script_test`.

### Changed

- Rewind (`BOF3_FEATURE_REWIND`) and AMD FSR 1 (`BOF3_FEATURE_FSR1`) are compiled in by default;
  runtime Rewind stays disabled by default (`rewind_enabled = false`) for zero idle overhead.
- All visual presets now keep VSync enabled (`vsync_mode = 1`) by default; `--vanilla` stays 100%
  1x/4:3/nearest.

### Fixed

- Fixed a 13-byte global buffer overflow during Dragon Gene transformations (`bof3-decomp` `#3809`,
  `battle/15`).
- Fixed six 64-bit native crash and state-corruption bugs from `bof3-decomp` `#3808` (Super Combo,
  Pilfer, Zublo, arena boss battles, Beyd's training, and exiting the fishing shop), plus Death and
  Sudden Death orbit buffers (`#3805`), Abilities help text and overlay split tables (`#3806`), and
  `scena04` laser rays (`#3807`).
- Fixed ultrawide camp/inn rest, party swap, and full-screen fade clipping so wide frames cover side
  margins cleanly (including the Desert of Death), and fixed folded-quad additive blending.
- Fixed Performance HUD typography and alignment (crisp tabular digits, clean `~` fallback, zero
  jitter across 4:3, 16:9, and 21:9).
- Fixed memory card writes to fail cleanly without corrupting existing cards, area setup streams
  continuing past their first array, field motion smoothing, projected layer alignment, and sprite
  atlas edges.

## [0.1.1] - 2026-12-13

### Changed

- All menu languages now ship in one `languages.pk4` bundle beside the executable instead of 13
  per-language packs, and the overlay themes likewise in one `themes.pk4` bundle. Bundle entries
  keep the former pack IDs, so saved language and theme choices are unchanged; neither bundle is a
  toggleable Mod Store pack. A local `localization.toml` beside your settings keeps working.
- Snapshot recording checksums and VRAM texture/palette hashing are faster, reducing recorder stalls
  and redundant work during play. Crash bundles now record the RNG mode.

## [0.1.0] - 2026-12-13

### Changed

- `make help` groups the targets. `make release` builds the release preset in its own folder;
  `make debug` is gone because `make build` already builds Debug.
- In English, the game draws **Settings** on the title screen in the same lettering as New Game and
  Load Game, built from the game's own letters plus a drawn S, T and I. It slides in, dims and fades
  with them, and moving to it, confirming and backing out play the same game sounds. Translated
  labels keep the overlay lettering.
- The settings menu keeps the same size and position on every tab and sub-menu instead of shrinking
  and moving to fit each page. Short pages leave room at the bottom and long pages scroll.
- The performance HUD and the input display use the same game-style frame, background and lettering
  as the overlay menus, and keep one size at every internal resolution.
- The input display draws its buttons with the controller icon font: the face buttons in their
  PlayStation colours, arrows on the d-pad and shoulder icons. A held button fills with its colour.
- In the settings menu, Left and Right now only move around: Left goes to the tab list and Right
  opens a sub-menu. Press Select on a slider or a multi-choice row to change it with Left and Right,
  then Select or Back to finish. On/off toggles still flip with Select.

### Fixed

- Music loops again. Every track used to play once and then stay silent until the next area, because
  loop markers and the sustain pedal reached the wrong sequencer handlers.
- Changing the internal resolution, filtering or other render settings while paused redraws the
  current frame at once instead of waiting until you close the menu.
- In widescreen, the picture no longer shrinks to 4:3 and back while the save menu checks the memory
  card or writes a file.

## [0.1.0-rc.3] - 2026-12-13

### Added

- Enhanced packages include 19 optional packs and 13 menu languages. Enable packs in **Game →
  Mods**. Gameplay changes start off. The first eligible command in a random encounter lets a script
  request extra enemy HP. Scripted battles and bosses keep their normal stats.
- Luau victory hooks can request one bonus consumable per paid victory. Each title controls which
  item IDs it accepts. Scripts can use up to 12 KiB of source. A battle-start event, read-only world
  snapshot and sound cues let scripts react to the party and encounter. A round callback reports the
  active enemy roster, status and HP.
- The title screen now draws **Settings** as a third menu choice with navigation sounds and focus
  that returns when you close the overlay.
- **Game → Message Speed** offers 1×, 2×, 4× and Instant. Confirm Text Speed to switch between
  Instant and the previous speed.
- Change **Rewind Memory** under **Saving & Recovery** without restarting. The default is 32 MiB.

### Changed

- Save and Load wait for a compatible frame during transfers. Reopen the menu to cancel a waiting
  request. Use memory cards to move saves between builds.
- Tap **G** or **R3** to open quick actions. Confirm to run one, or tap again to close.
- Adjust **Text Speed** and **Fast-Forward** directly on the radial menu with Q/E, the shoulders or
  the mouse wheel. Only Save State and Load State change the quick slot.
- The menu fits complete rows, keeps its cursor visible and aligns values. The compact performance
  display leaves more room for play. Held inputs light up in a controller layout.
- **Display → Widescreen → Automatic** fits the window in field and battle views. Switch ratios
  while paused to preview the scene without advancing the simulation. Original map edges can still
  be visible.
- The display menus offer fewer filters. Existing configurations and packs retain their settings.
  Developer mode shows the full list.
- Reuse terrain motion data and background save buffers to reduce allocations while moving.
- Enhanced reuses open controllers in the disc picker. Linux controller settings apply before video
  startup. Hot-plug bursts attempt at most one new device per input poll, even if an open fails.

### Fixed

- Keep trees, shadows and terrain visible at the edges of widescreen field views. Larger scenes now
  have room for the floor tiles and their connected walls.
- Extra steam plumes in widescreen no longer change random rolls in later battles.
- Correct the width of battle results panels and keep sliding shop lists inside the menu area.
- Fix gaps between repeating terrain tiles during motion smoothing and reduce narrow wall streaks at
  higher resolutions.
- Keep adjacent sprite textures out of upscaled artwork. Improve audio buffering at different device
  callback sizes and when switching fast-forward speeds.

## [0.1.0-rc.2] - 2026-12-13

### Added

- Open Game → Mod Store on desktop to browse the public catalog or your own HTTPS stores. Confirm
  each download, then enable it in Mods. Manual installation still works offline.
- Choose Original or PCG Mix under Game → Gameplay → Random Rolls. Save states remember the mode.
- Enable party damage feedback under Controls → Controller Vibration.
- Game → Game Fixes can correct the desert notes and keep unequipped gear when you cancel a queued
  item in battle. Both options start off.
- Choose from 13 [menu languages](docs/localization.md) in Game → Language. Auto follows your
  system. Enhanced ships with the catalogs and their additional glyphs for offline use.

### Changed

- Shortened the silent loading pause between the logo and intro. Turn off Faster Title Load for the
  original timing.
- The radial menu accepts the mouse wheel for adjustments and cancels when you return to its center.
  Confirmation dialogs show their own controls.
- Reduced allocations during archive reads, redundant seeks in extracted files and the CPU cost of
  checksumming snapshots.

### Fixed

- Saving at camp handles a full 64-byte card title without overflowing the field.
- The background logger can wake its worker safely at shutdown on Windows.
- A save now warns you if its pack list belongs to an earlier snapshot of the same slot.
- Empty mod lists show the Back action. Accented fallback letters better match the disc font.

## [0.1.0-rc.1] - 2026-12-13

### Added

- Desktop Enhanced packages include player instructions and settings. Android Enhanced includes the
  libzip notice when PK4 support is enabled.
- Enhanced adds Settings to the title screen, click and keyboard navigation, a Mods list, and
  [overlay translation catalogs and bitmap font support](docs/localization.md). Message Speed is now
  on the basic gameplay page. The detailed HUD separates display rate from simulation rate.
- [Selectable packs](docs/packs.md) combine Luau scripts, a theme and a graphics profile. Save
  states warn when pack selections or seeds differ. Battle commands and party recovery are available
  to opted-in scripts.
- Display presets now include Vanilla, Vanilla+, Enhanced and Steam Deck. Experimental Motion
  Smoothing interpolates matched field scrolling geometry without blending whole frames. Paused
  display changes preserve the simulation clock.
- Audio buffering adapts to the device period. Short fades smooth overflow recovery and live
  switches of the optional 8 kHz filter.
- Enhanced reports missing discs before the first frame. Concurrent log flushes no longer hang.
- Linux x64 release builds now check baseline CPU support before publishing. Earlier local previews
  required x86-64-v4 and failed to start on many laptops.
- Classic and Enhanced now offer an optional [RetroAchievements probe](docs/retroachievements.md).
  It checks original disc identity and area transitions offline. Live unlocks are unavailable.
- Test routes verify Classic continues from a generated camp card and check the Yraall ambush and
  Bunyan's Plate against saved story flags and inventory.
- [Android test APKs](docs/building.md#android-arm64-cross-build) support Classic and Enhanced on
  64-bit Vulkan devices from Android 7. The launcher verifies local disc files and includes touch
  controls. Enhanced includes Luau victory scripts.
- Enhanced accepts a [Luau plugin](docs/mod-api.md) for session start, area changes and victory.
  Plugins can inspect enabled features, display messages and adjust rewards at victory.
- Enhanced offers a bounded Luau victory callback and versioned C++ interfaces for gameplay, save
  data and UI assets. Game rules and content packs ship separately.
- Enhanced can load settings and trusted scripts from [PK4 archives](docs/packs.md) when built with
  libzip. Later packs override earlier ones. Mounting a pack never runs its scripts.
- Enhanced checks feature startup and cleans up in reverse order after a failure. The test routes
  now verify the McNeil Config page and keep issuing commands through defeat at 21:9.
- `tools/timing.py --shots DIR` compares consecutive RGB captures against VRAM updates to measure
  how often displayed frames actually change.
- Selective Glow highlights up to four display colors. Cool Shadows preserves bright text and
  highlights. Both filters are optional.
- Enhanced lets you adjust fast-forward speed with Q/E or the shoulder buttons while its radial
  command is selected. Release to toggle at the chosen speed.
- The offline [mod checker](tools/mods/README.md) validates draft Enhanced manifests, dependency
  graphs, texture, model and brightmap paths, and strict Luau headers. It does not load assets or
  run scripts.
- The camera inventory lists explicit projection and drawing calls at a selected Decomp revision and
  flags missing route descriptions.
- Display and Sound reset their own page from Advanced; Reset All Settings opens Game Advanced.
  Hovering a menu tab focuses it.
- Native *Breath of Fire III* overlay style (`[video] ui_style = "game" | "modern"`, default `game`,
  `--ui-style`), drawing the pause menu, settings, save states, Memory Cards, boosters, radial, and
  console with the disc's own window frames, stone tiles, 8×12 pixel font, cursor, icons, and lazily
  decoded menu SFX.
- Unified CLI switches generated from the settings and option tables (`--help`, `--help-all`,
  `-V`/`--version`, `--set KEY=VALUE`, `--fullscreen`, `--windowed`, `--save-export`,
  `--save-import`, inline `--flag=value` syntax, and nearest-match typo suggestions).
- Per-channel and per-severity logging (`error`, `warn`, `info`, `debug`, `trace`, `off`),
  structured ring buffer, `--log-channel` filtering, size-capped `.previous.log` rotation beside the
  binary, and zero-evaluation-cost disabled log macros.
- Quality-of-life feature modules: battle-only fast-forward (`gameplay.battle_fast_forward`), logo
  skip (`gameplay.skip_logo`), area-change auto-save (`gameplay.auto_save_area`), and radial cheat
  action IDs (`cheats.*`).
- Link-time optimization (`BOF3_LTO=ON`) enabled for `linux-x64-release`.
- Self-contained release packaging with generated third-party notices (`tools/notices.py`, including
  `stb`), concise player quick-start `README.md`, and `tools/verify-release.sh`.
- Input router with SDL gamepad hot-plug, rebindable keyboard (`[input.keys]`) and gamepad
  (`[input.pad]`) mappings from one registry, left-stick 8-way directions with `left_deadzone` and
  `left_diagonal` settings, right-stick L1/R1 camera turn, analog triggers as L2/R2, and chord
  modifiers (`Guide` and `L3+R3`) that hide chord buttons from the game.
- First run without a terminal: when no disc is found, a window asks you to drop the disc image or
  folder on it, or press Enter to browse (F for a folder). A wrong disc gets a plain sentence that
  names the serial found and the one supported, and the choice is remembered in `bof3.toml`. A fatal
  error shows a message box with what to do and where the log is.
- A log: `bof3.log` in the user folder (the last run is kept), one sentence per event, with
  `--log-level`, `--log-file`, `-v` and `-q`, and `[log] level` in `bof3.toml`. SDL's and PsyZ's
  messages join it.
- Music: the port plays the game's own sequences (SEQ and SEP) through the one SPU mixer.
- Run from a disc image (`.cue` and `.bin`) or from the disc's extracted files; a folder picker on
  the first launch; the disc is checked against the US release.
- The window title, a window size that is remembered, and key bindings in `bof3.toml`
  (`[input.keys]`, reloaded while the game runs). A gamepad works without setup.
- `--internal-res N` for the internal resolution.
- Headless runs for testing: random input (`--seed`), `report.json`, screenshots, VRAM dumps and a
  hang watchdog ([docs/observe.md](docs/observe.md)).
- `--audio-out FILE` records the game's sound to a WAV file in step with the frames, for tests and
  for listening to a run without a window.
- The logo movie plays: picture, sound and timing equal the PS1's; Start skips it.
- Every game function has a native body; the 112 SDK copies in the logo program, which the native
  movie player replaces, are the exception.
- Classic can [verify a US disc](docs/classic.md#strict-media-verification-for-speedruns) before a
  speedrun.
- `bof3-enhanced` includes the optional additions. [`bof3-classic`](docs/classic.md) keeps the
  PlayStation resolution, pacing, audio, CD and memory card timing.
- An in-game menu with save states in several slots, live rewind (`gameplay.rewind_enabled`),
  fast-forward at 2x, 3x, 4x, 8x or uncapped, held or toggled (`gameplay.fast_forward_speed`,
  `gameplay.fast_forward_mode`, `gameplay.mute_fast_forward`), suspend on quit
  (`gameplay.suspend_on_quit`), and a six-wedge radial quick menu configured under `[radial]`.
- Crash-safe play: a rolling backup state every `gameplay.crash_backup_minutes` (default 5, 0 turns
  it off), written in the background, and an offer to resume from it after a crash.
- Fast story (`gameplay.fast_story`, also on the radial menu): message text appears at once and
  dialogue that asks no question advances by itself.
- Widescreen rendering (`video.widescreen = "16_10" | "16_9" | "21_9"`) and aspect modes
  (`video.aspect = "display" | "integer" | "fill" | "crop_16_9"`).
- Picture options: scaling filters (`video.present_shader`), texture filtering
  (`video.tex_3d_filter`), xBRZ-style texture upscaling (`video.texture_scale`), FXAA and CRT passes
  (`video.post_filter`), dithering and 24-bit colour (`video.dither`, `video.color_24bit`), flash
  reduction (`video.flash_reduction`), and a performance HUD with four layouts
  (`video.metrics_hud_mode`).
- Sound options: master, music and effects volume, output device, latency, an analog-style low-pass
  filter, mute or pause when the window loses focus, and `--mute-audio` (`[audio]`).
- Optional cheats under `[cheats]`, all off by default: no random encounters and multipliers for
  experience, zenny and item drops.
- Comfort options: on-screen input display (`gameplay.input_display`), controller glyph style
  (`gameplay.glyph_style`), turbo confirm (`gameplay.turbo_confirm`), and a Developer tab with a
  debug console (`gameplay.developer_mode`).
- Opt-in fast CD loading (`gameplay.fast_cd_load`) that shortens ordinary reads but keeps streamed
  music and movies at the drive's rate.
- `--vanilla` runs the console without the port's additions and ignores `bof3.toml`.
- Memory cards are standard 128 KB `.mcr` images that emulators read (`[saves] card1`, `card2`).
- A flight recorder: a crash, hang or sanitizer report leaves a bundle with the log tail, build
  information and a backtrace beside the log.
- `bof3-enhanced --version` prints the release version as well as the commit and build type.

### Changed

- The [native Classic notes](docs/classic.md) document observed differences in video, audio and
  timing during the opening. The desktop preview includes no PlayStation build.
- SMAA reuses a render target, saving one third of its temporary texture memory.
- Local builds can prefer installed SDL3 and toml++ with `-DBOF3_PREFER_SYSTEM_LIBS=ON`. Release
  builds retain the pinned dependencies.
- Enhanced gives selected menu rows a clearer border, wraps help text and enlarges slider targets.
  Right opens submenus and Back takes priority over simultaneous input.
- Optional 24-bit color keeps fractional lighting through texture modulation for smoother gradients.
- Launch Enhanced with `bof3-enhanced` and Classic with `bof3-classic`. Classic reads `classic.cfg`
  and still accepts existing `chocolate.cfg` files.
- Menu values line up in one column per page, sliders leave their labels whole, and long values end
  in an ellipsis. PlayStation prompts and the input display draw ✕ ○ □ △ and pad icons instead of
  letters. The aspect ratio's display mode reads Native.
- The game runs from native code at every overlay load instead of faulting into it.
- Memory-mapped RAM and the scratchpad sit at their PS1 addresses on Linux and Windows.
- The game runs as native 64-bit code on Linux, Windows and macOS, with no PS1 code blobs loaded at
  run time.
- Frame pacing follows the PS1's progressive NTSC rate (59.826 Hz) from machine time, independent of
  the display's refresh rate; fast-forward runs several machine frames per presented frame.
- The CD drive keeps the PS1's 1x and 2x read rate and seek times by default, the logo movie is
  paced like the console's, and memory card reads and writes take as many frames as on hardware.
- The in-game menu, HUD and radial menu are drawn by the port itself instead of Dear ImGui.
- Rewind history is compressed and capped at 32 MB.
- Windows release binaries are fully static and need no MinGW DLLs.

### Fixed

- Turning Fast Story off on the radial menu restores the dialogue speed you had selected earlier in
  the session.
- [Android arm64 cross-builds](docs/building.md#android-arm64-cross-build) use Bionic file offsets,
  preserve 32-bit PsyQ types and pass plain menu labels to the C library as text.
- Enhanced honors named HUD layouts and the last command-line override at startup. The help and
  video test matrix now follow the menu's Off, Simple and Detailed modes.
- Both scrolling layers of the Enhanced desert sky and their outer haze gradients now extend to the
  wide viewport. The Classic sky keeps the original bounds.
- NTSC sound accounts for the shorter time to the first vertical blank. The opening movie now
  accounts for the first file lookup and completed fields during shutdown.
- Enhanced crops ultrawide sources horizontally in 16:9 Crop mode, keeps aligned edges sharper with
  SSAA and applies Deband at the correct scale.
- The overlay clears pending clicks on focus loss and respects flipped mouse wheel direction.
- Linux ARM64 crash and hang reports now collect the interrupted program and stack addresses.
- Release checks recognize fortified libc calls on Ubuntu. Intel Mac packaging uses Ninja when
  available without waiting for an optional compiler cache.
- Positional sound uses the PlayStation fixed-point square root to calculate distance.
- Restoring a save state preserves the links between graphics commands and checks audio playback
  positions before changing the running game.
- Enhanced visual presets preserve the selected widescreen mode. Automatic widescreen adapts to
  drawable size, with a fixed 18:9 option and separate widescreen-enabled native game objects.
- Settings given on the command line (`--set`, `--fullscreen`, `--mute-audio`) last for that run
  only; changing any option in the menu no longer writes them into `config.toml`. Mute Output in the
  menu takes effect at once.
- Cycling the performance HUD to Off with F8 no longer crashes, and a HUD turned on after starting
  with it off shows its numbers.
- Toasts and the input display draw their whole panel while fading instead of a grey inset box.
- A save written with `--save-import` loads in the game; it was listed on the card but the game said
  "Can't open file!".
- Screenshots of a 24-bit display (movies) show the picture instead of noise; the CD's audio reaches
  the speakers (the SPU's CD volume and enable were never set).
- A new game reaches the first field map under random input (the Dauna Mine); the area setup, the
  static data of overlays, reads through null pointers and the sound and reverb state were wrong
  before.
- Textures sample, wrap and round polygon UVs like the PS1 GPU, which removes seams and flicker;
  5-bit fades, semi-transparency and dithering match hardware.
- Music and sound: loop counts, sustain pedal, sequence volume, note-off and XA stepping follow the
  retail libsnd; reverb no longer carries a DC bias, and audio no longer drifts against the video.
- Crashes in battle, menus and area loads on 64-bit hosts.
- Gamepad hot-plug no longer stalls a frame, and Steam's overlay chords no longer reach the game.
- The macOS build.

[0.1.0]: https://github.com/raulcorreia7/bof3-downloads/releases/tag/v0.1.0
[0.1.0-rc.1]: https://github.com/raulcorreia7/bof3-downloads/releases/tag/v0.1.0-rc.1
[0.1.0-rc.2]: https://github.com/raulcorreia7/bof3-downloads/releases/tag/v0.1.0-rc.2
[0.1.0-rc.3]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.1.0-rc.2...v0.1.0-rc.3
[0.1.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.1.0...v0.1.1
[0.2.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.1.1...v0.2.0
[0.2.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.2.0...v0.2.1
[0.2.2]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.2.1...v0.2.2
[0.3.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.2.2...v0.3.0
[0.5.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.3.0...v0.5.0
[0.6.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.5.0...v0.6.0
[0.6.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.6.0...v0.6.1
[0.6.4]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.6.1...v0.6.4
[0.7.0-rc.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.6.4...v0.7.0-rc.1
[0.7.0-rc.2]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.7.0-rc.1...v0.7.0-rc.2
[0.7.0-rc.3]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.7.0-rc.2...v0.7.0-rc.3
[0.7.0-rc.4]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.7.0-rc.3...v0.7.0-rc.4
[unreleased]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.7.0-rc.4...HEAD
