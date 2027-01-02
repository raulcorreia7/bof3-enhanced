# Changelog

All user-visible changes to the port. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.18.0] - 2027-01-02

### Added

- **DevRoom Sanctuary and Practice Arena**: Animated Chrysm veins, lamps, and water in the Sanctuary
  with smooth plaza transitions, separated nearby prompts, and a Sanctuary-only Balio and Sunder
  Reverse-Story practice session with replenishing opponents, protected party stats, and immediate
  bookmark return.
- **Modular ZIP Overrides and Material/Spell Recipes**: ZIP mods can replace menu and in-game fonts,
  individual icons, buttons, the cursor, full font pages, and layered
  `assets/{materials,spells,lighting}` recipes over retail art with dependency/priority ordering,
  manifest-only collections, Tokuyoshi/Toksvig specular anti-aliasing, an OKLCH hue guard, and the
  four-pack built-in catalog.
- **WebAssembly AudioWorklet, PWA, and Ultrawide**: Web player wires the off-main-thread lock-free
  `SharedArrayBuffer` `AudioWorklet` pipeline, installable PWA manifest, `21:9` and `32:9` aspect
  ratios, and multi-file save backup archives (`card1.mcr`, `card2.mcr`, and `.b3s` quick saves).
- **Android Play-Anywhere Packaging and Services**: Android builds ship both `arm64-v8a` and
  `x86_64` APKs with 16 KiB page alignment, monotonic SemVer `versionCode`, optional release
  keystore signing, native `HttpURLConnection` GET/POST networking, audio focus and
  headset-disconnect pause/ducking, direct-APK `languages.zip` loading, and SAF save backup export
  plus local `.zip`/`.pk4` mod import.
- **Desktop Launcher Input and Software Fallback**: Desktop launcher adds WASD and left analog stick
  navigation, automatic fallback to remaining controllers on unplug, and an `SDL_Renderer` software
  fallback when Vulkan is unavailable.
- **Development Module Hot-Reload**: Added lightweight development-build reloading for the decoupled
  game module.

### Changed

- **Authentic Default UI and Modern Controls**: Restored the original Breath of Fire III overlay
  colors as the default palette (with a neutral fallback theme), added Modern JRPG default controls
  alongside Classic mappings, and organized Settings with original menu textures into Play, Display,
  and expandable Atmosphere sections.
- **Tailored Battle Auras and Warm Diorama Grading**: Battle auras follow character silhouettes,
  ailments, forms, and action timing; restored warm Diorama midtones and subtle, pigment-matched
  Chrysm radiance in Dauna Mine with scene-specific grading for fields and battles.
- **Hot-Path Performance and Flat Layout**: Eliminated steady-state UI/HUD frame allocations, added
  an 11.84x faster coroutine pool and lock-free SPSC SPU audio handoff with music-only SFX ducking,
  trimmed WebAssembly output by 812 KiB, and flattened source and mod proof paths to depth 5 or less
  while preserving layer boundaries.
- **Bundled Localization and Release Verification**: Official desktop archives and Android APKs now
  bundle `languages.zip`; release workflows include `sbom.spdx.json` in `SHA256SUMS.txt` with
  integrity verification, retire the moving `nightly` tag, and clear macOS quarantine attributes in
  `steam/install.sh` after checksum and attestation verification.

### Fixed

- **Vulkan Validation, Idle HUD, and In-Game Localization**: Matched Vulkan overlay pipelines to the
  active color attachment format (resolving RADV `VUID-02684`), discarded stale title-screen
  Settings draws when the HUD goes idle, and synchronized in-game `TextRuntime` localization with
  scanout while keeping translated names and popups clipped cleanly inside native menu windows.
- **3-Driver Rendering, Shadows, and Sprite Joins**: Aligned SMAA footprints across color targets,
  grounded character shadows on ramps, ledges, and moving platforms, kept Dauna Mine standing lamps
  illuminating the floor while panning or rotating, locked Chrysm violet hues under colored light
  and fog, kept water reflections and ripples tied to their selected strength, joined cross-page
  upscaled sprites including Sample 9 and Gaist upper wing contours, stabilized high-refresh pacing,
  and fixed first-frame HP/AP updates on Dragon transformations and Restore Form.
- **Safari/iOS and Web Controls**: Resumed Safari/iOS `"interrupted"` `AudioContext` states, flushed
  IDBFS saves on `visibilitychange`/`pagehide`, deferred `URL.revokeObjectURL` for reliable
  downloads, added `AbortSignal.any` and OPFS Dedicated Worker `createSyncAccessHandle` fallbacks,
  and fixed swapped `16:9`/`16:10` presets, missing `32:9` aspect support, and retail BOF3 labels in
  the web controls dialog.
- **Audio Hotplug, Apple Silicon ProMotion, and Coroutine Leaks**: Recovered SDL audio automatically
  across device hotplugs, unplugged explicit devices, and Steam Deck suspend/resume, classified
  Apple Silicon GPUs (`Apple M*`, `Apple GPU`, `AGX`) as performance APUs so 120 Hz ProMotion Macs
  are not capped to 60 Hz, moved macOS caches to `~/Library/Caches/<app>`, and fixed `CloseTh`
  coroutine cleanup leaks.
- **Android Landscape and Clang 21 Builds**: Fixed missing `stream_button` on Android landscape
  layouts, stale `Intent` handling under `FLAG_ACTIVITY_SINGLE_TOP`, and Clang 21 `consteval`
  structured-binding captures in field runtime code.
- **CLI and DevRoom Scene Parity**: Command-line flags and DevRoom now apply the same Diorama scene
  settings as the menu.

## [0.17.1] - 2026-12-30

### Fixed

- Statically linked the C++ and winpthread runtimes into `bof3-launcher` so Windows and Linux
  release archives launch cleanly without unbundled MinGW or GCC runtime DLLs.

## [0.17.0] - 2026-12-30

### Added

- **Cooperative Shader Unification**: Unified lighting, shadows, global illumination, water,
  weather, stylized shading, and bloom onto a modular shader architecture with data-driven scene
  emitter rules, single-pass HDR bloom extraction, and a 2-pass compute sole-contact pass for boss
  and party shadows, trimming the compiled shader bundle by 22.7% while preserving exact 0-LSB
  Vanilla parity.
- **Live Modding & Modular Localization**: Added live mod reloading, expanded Luau scripting and UI
  hooks, modular Unicode NFC localization support, and a Classic RmlUi overlay skin with
  multi-script fallback fonts.

### Changed

- Water has softer ripples, moving glints, and more natural shoreline light, evaluated once in the
  unified lighting pass to prevent double shading. Fishing uses less GPU time while keeping the
  original gauge and lure clear.
- Hardened mod-pack font validation, multi-script RmlUi fallback chains, and WebAssembly network
  transport reliability.

### Fixed

- Modern shadows follow tall fighters and wide stances across sloping floors, including when another
  character covers their feet.
- Kept multi-part sprites joined with precise geometry and made added artwork follow target flashes
  and palette fades with the rest of the character.
- Motion smoothing keeps Kyrie's rainbow and other spell bands connected with scene lighting off.
- Fixed Chrysm crystal shading and battle aura lighting edge cases across field and arena scenes.

## [0.16.0] - 2026-12-29

### Added

- **Optional Smooth Sprite Outlines**: Added an optional Smooth Sprite Outlines toggle under
  Advanced Display > Textures to gently soften jagged pixel edges on upscaled sprites while
  preserving crisp pixel-art character detail.
- **11-Mode Character Occlusion Reveal**: Expanded silhouette visibility behind foreground scenery
  to 11 selectable reveal styles, including Backlit Rim (now the default), Dithered Stipple, and
  Soft Cutaway.
- **Luminous Regional Materials & Atmospheric Wind**: Added warm material glows for chrysm ore, the
  Angel Tower seal, the Hall of Fire, and Emitai's jade, alongside subtle drifting wind wisps,
  sunlit dust motes, and refined weather particles.
- **Alive-World Field & Battle Cues**: Added subtle visual feedback for personal field actions,
  contact bursts, EX turns, and victory moments.
- **Authentic Dev Room Sandbox & Disc-Free Showcase**: Upgraded the Dev Room into an interactive
  sandbox featuring real retail characters, bosses, spells, battle encounters, scene staging, and
  live before-and-after comparisons, alongside a disc-free showcase mode.
- **Seamless Sprite Composition & Unlimited Mod Packs**: Added a unified sprite composition format
  for seamless multi-part replacement art, enabled chunked custom-data streaming for mods, and
  lifted fixed pack, archive, and file-size quotas while retaining strict path-traversal and
  zip-slip protection.
- **On-Demand Network Disc & Asset Streaming**: Added partial on-demand HTTP disc and virtual
  filesystem streaming for desktop (`--disc-url` and `--vfs-url`), Android (with a new launcher
  stream setup dialog), and WebAssembly, allowing instant boot and play over the network without
  downloading an entire disc image upfront.
- **Fast-Track Gameplay Hotfix Updates**: Decoupled the game module cleanly from the engine and
  added lightweight gameplay-only hotfix updates with automatic rollback protection.

### Changed

- **Unified Modern Overlay UI & Resolution Independence**: Consolidated the overlay menu system on a
  single hardware-accelerated layout host with authentic game-extracted textures and crisp
  three-tier scaling across Steam Deck, 1080p, 4K, and Retina displays, while enforcing a strict
  zero-pixel bypass in Classic and Vanilla modes so original gameplay stays completely untouched.
- **Linux-First CI & Web Container Publishing**: Streamlined release builds and web container
  publishing on Linux hosts with persistent registry build caching and optional manual macOS skip
  handling for emergency multi-platform releases.

### Fixed

- **Universal Grounded Character Shadows**: Grounded character shadows cleanly beneath actors across
  all elevations and cameras with smooth subtexel soft edges, fixing floating and detached shadows
  in areas such as Myria Station.
- **Dauna Mine Suspended Lantern Pools**: Restored warm lantern light pools cast beneath the
  suspended lantern cages in Dauna Mine.
- **Middle Sea Water & Cloud Depth**: Properly separated paired Middle Sea sky and cloud layers so
  water reflections and ocean depth remain intact day and night.
- **Kyrie Shine & Spell Particle Cohesion**: Removed stray enemy specular shine during Kyrie and
  tightened spell particle alignment during casts.
- **Seamless Scene & Weather Transitions**: Tightened transition page ownership so lighting, sky
  tone, and weather stay steady across area changes, menus, and battles.

## [0.15.3] - 2026-12-29

### Fixed

- **Android Release Build & NDK Compatibility**: Ensured Android release builds always select
  Android NDK r30 instead of an older preinstalled NDK and added portable floating-point number
  parsing and formatting fallbacks so Android builds compile and ship reliably alongside Linux,
  Windows, and macOS.

## [0.15.2] - 2026-12-29

### Fixed

- **Zig's Boat, Caer Xhan & Myria Station Progression Fixes**: Fixed a progression stall during
  Zig's ocean voyage and Shisu arrival, guarded busy scenes in Caer Xhan, Dragnier, and Myria
  Station so full character pools cannot freeze cutscenes, and protected field interactions and
  chapter scripts against out-of-bounds table lookups.
- **Android & Windows Release Builds**: Updated the internal cache pool and party swap editor for
  strict Android and Windows compiler compatibility so Linux, Windows, macOS, and Android builds all
  ship cleanly together.

## [0.15.1] - 2026-12-29

### Fixed

- **Boss Battle Crash Fixes**: Fixed crashes triggered when bosses open with party-wide attacks,
  including Stallion, Dragon Zombie, and Samples 10 through 12, as well as a crash when the Whelp is
  knocked out during the mine battle.
- **Angler Lightning Visuals & Targeting**: Fixed Thunder Clap bolts tearing into broken segments
  under smooth camera motion, brought Thunder Clap ground glare under the Flash Reduction and Spell
  Impact FX settings, and fixed enemy spell lighting and feedback targeting the boss instead of the
  party on Thunder Clap, Thunder Strike, and side-wide breath attacks.
- **Widescreen Frost Breath RNG Accuracy**: Kept Frost Breath's extra widescreen ice rings from
  advancing the battle random-number generator, preserving identical turn rolls and timing between
  4:3 and widescreen play.
- **macOS & Android Release Builds**: Fixed strict compiler errors in upscaled sprite pack loading
  so macOS and Android builds ship cleanly alongside Linux and Windows.

## [0.15.0] - 2026-12-29

### Added

- **Dynamic Water & Mist**: Added animated water currents, sunlit water shimmer, drifting mist, and
  flowing spell auras.
- **Battle Silhouette Reveal Modes**: Added Glass Rim and Chrysm Echo highlight options to keep
  characters clearly visible behind foreground scenery in battle.
- **Filmic Neutral Color & Dynamic Sky**: Added a Filmic Neutral color grading option alongside
  smooth sun and weather sky transitions and cleaner surface lighting.
- **Modern Menu Options & Live Preview Controls**: Added menu layout, theme, and motion feel
  settings, plus an unsaved-changes prompt when leaving Live Preview, split-screen comparison, quick
  preset cycling, and cleaner compact spacing.
- **Cleaner Audio Mixing**: Added a Studio volume limiter to prevent audio clipping, cleaner reverb
  clarity, and automatic music ducking during loud sound effects.
- **Modular Sprite Art Packs**: Added support for loading custom sprite extension packs from mods.
- **Widescreen Boss Framing & 2+1 Party HUD**: Wide Boss Framing now fills in full, natural wing
  shapes for Gaist and Sample 9, introduces a clean 2+1 party gauge layout for tall boss fights,
  gives Dragon Lord extra breathing room at 16:9 and 16:10, and works even when Diorama Details are
  turned off.

### Changed

- **Steam Deck Updater Redesign**: Redesigned the in-app updater layout, download progress steps,
  and text sizing so everything reads clearly on Steam Deck's 1280x800 screen.
- **Indoor Shadows, Character Colors & Lamp Coverage**: Improved indoor shadows so they angle
  naturally away from windows and wall lamps without bleeding through walls, preserved original
  character sprite colors under bright lighting, removed stray outlines around riders on the Hall of
  Fire lift, tuned Chrysm Dragon lighting and colorblind-friendly HP, AP, and Regen feedback, and
  extended dynamic lighting to every wall lamp mount.
- **Smoother Lighting Performance & Faster Startup**: Preloaded lighting pipelines at startup to
  reduce first-frame hitches and upgraded bounce lighting for sharper indoor shadows with lower GPU
  overhead.

### Fixed

- **Thunder Clap & Battle Spell Softlocks**: Fixed battle freezes caused by Thunder Clap and 11
  related spell animations stopping mid-cast.
- **Split-Screen Spell Flash Reduction**: Fixed Thunder Strike and four other split-screen battle
  flashes so both halves of the screen honor Spell Impact FX and Flash Reduction.
- **Grounded Battle Shadows & Auras**: Kept character shadows and ground auras anchored cleanly
  beneath fighters during heavy spell flashes and cannon attacks.
- **48 Spell & Status Effect Visual Fixes**: Audited the full spell, dragon breath, and status aura
  catalog to keep glow spill balanced on characters and fixed 48 individual spell and status
  visuals.
- **Seamless Area & Battle Transitions**: Kept lighting, weather, and widescreen framing steady when
  moving between areas, menus, and battles.
- **Smooth High-Refresh Camera & Input**: Eliminated camera stutter when scenes resume and prevented
  held buttons from carrying accidental inputs across transitions.

## [0.14.1] - 2026-12-29

### Fixed

- Removed RTTI-dependent `std::function::target<OverlayModLookup>()` calls from `mods_view.cpp` in
  favor of a direct typed `OverlayModsConfig::lookup` callback so macOS (`macos-arm64`) and Android
  (`arm64-v8a`) `libc++` `-fno-rtti` release builds compile cleanly. This is the first public
  4-platform release carrying all `0.14.0` improvements (modern directional shadows and indoor boot
  grounding, radiance bleed fix, built-in `BOF3-Modern` fonts, Mods UI v2 Live Preview, Dark Chrysm
  Lab v2, elevator shimmer fix, Gaist forge and typed widescreen boss framing, Camera Interp v2, and
  plain `.zip` / 1,024-pack support).

## [0.14.0] - 2026-12-29

### Added

- **Clean-Room Built-In `BOF3-Modern` Fonts**: Bundled clean-room Regular and Bold `BOF3-Modern` TTF
  fonts with Classic and Modern UI font selection and quantized metric fitting.
- **Mods UI v2 & Live Preview**: Added instant reversible Display and Mods live preview, Peek
  comparison (`Space` / `Y` / `Triangle`), bulk controls respecting dependencies and consent, and
  200% scale banner polish.
- **Dark Chrysm Lab Dev Room v2**: Wired colored Chrysm, Amber, and Mixed global illumination
  emitters, multidirectional shadows, illuminated console art, and interactive workbench stations.
- **Plain `.zip` Packs & 1,024-Pack Discovery**: Migrated primary mod packaging to plain `.zip`
  (retaining legacy `.pk4` fallback), unified `kModArchiveLimits` (`8,192` entries / `256 MiB`), and
  raised `kMaxCatalogPacks` from `256` to `1,024` so large modular pack sets load from a single
  `mods/` folder.

### Changed

- **Modern Directional Shadows & Indoor Boot Grounding**: Added wall-occluded C1+C0 directional flux
  steering, monotone 25..250% shadow contrast with lift deck receivers, actor foreground support
  rejection, and a dedicated indoor ambient boot pool so modern shadows look grounded indoors and
  outdoors even with painted shadows hidden.
- Increased the reach and color of lamps, windows, and spells. Scene presets now step up light,
  shadow, and material effects while keeping scenery brightness at 100%. Expanded the ranges for
  light intensity, reach, shadow strength, and scenery brightness.
- Spell particles follow active casts and dragon breaths. Combat hits, impact rings, status auras
  and elemental lighting now work independently of Diorama. Scripted particles can opt into animated
  shapes with `animated_lifetime`.

### Fixed

- **Shadow Continuity & 145x SwiftShader Wet-Support Speedup**: Eliminated shadow contact stride
  holes (18/18 one-pixel toe samples), flat-tile depth stair-steps, directional cast cliffs, doubled
  1x boot stamps, and RADV/SwiftShader integral probe-edge mismatches. Hoisted wet-support depth
  tests out of the first-hit loop to eliminate SwiftShader compile stalls.
- Stopped lift textures and riders from shimmering as the camera moves with them.
- Kept sprite colors and reflected light from spilling across character outlines and depth edges
  when changing lighting, time of day, or internal resolution.
- Restored Gaist and both torch flames in the Cliff preview. The battle preview now plays his
  transformation and uses the duel camera. Added a typed Field/Battle `SpriteCompletion` registry
  preserving Dragon Lord and keeping the cropped wing of Gaist and Sample 9 anchored at the screen
  edge in widescreen.
- Camera turns in the field, on the world map and in battle keep scenery, sprites and lighting
  aligned between frames, including projected clouds and the edges of ultrawide displays.
- Centralized transient VFX, particle, and feedback resets across scene and snapshot transitions,
  and suppressed synthetic feedback cues across asynchronous `--sim-setup` stage previews.

## [0.13.0] - 2026-12-28

### Added

- **Decoupled Modern Shadows & Basic-Tier Lighting Toggles**: Decoupled `video.modern_shadows`
  (projected sprite shadows, 3D raymarched local shadows, and GTAO) from `diorama_details` so modern
  shadows run cleanly on bright original PS1 visuals. Exposed Basic-tier Settings UI toggles for
  every lighting, shadow, darkening, and color grading control (all locked off under `--vanilla`).
- **Enemy Action Ticket Director**: Added a toggleable modern action ticket director
  (`gameplay.enemy_action_tickets` plus 6 sub-toggles for attackers, AoE, support, defend,
  anti-dogpile targeting, and examine/observe) wired to `HOOK_FUNC_BATTLE_CHOOSE_ENEMY_ACTION_POST`
  for oversized (`> 3` living non-boss) enemy formations, with natural rotation debt, anti-dogpile
  target spreading, duplicate buff/AoE suppression, and strict bypass for `<= 3` enemies, bosses,
  scripted encounters, and `--vanilla`.

### Changed

- **Bright Original Visual Defaults**: Stopped forcing scenery dimming (`base_light = 100`), Filmic
  Neutral tone mapping (`color_grade = 0`), or Deep Shadows (`experimental_shadow_mode = 0`) in
  visual presets so the default presentation preserves Breath of Fire III's bright retail look while
  keeping every enhancement opt-in.

### Fixed

- **Urkan Tapa, Angel Tower, Steel Beach & Scenario Softlocks**: Synced `third_party/bof3-decomp` to
  `#4115` and `#4116` (`13bf58181b`), merging split dispatch tables in `scena10` (Urkan Tapa High
  Priest and Cliff Gaist) and `area075` (Steel Beach `0xDE 8..12`), adding `!MATCHING` dispatch,
  script, and message bounds guards with single-evaluation `Safety_AreaScriptTest`, and adding
  `Scene_SetupParty` recovery hooks and missing archive-switch defaults across scenarios and areas.

## [0.12.0] - 2026-12-28

### Added

- **Sanctuary Dev Room Overhaul & Shared-Map Entrances**: Rebuilt all ten Sanctuary exhibits into
  individual chambers with doors, explanatory tablets, corrected McNeil exhibit palettes, Dark Lab
  refinements, and retail shared-map entrance coordinates across Wyndia, Rhapala, Beyd, Emitai,
  Plant, Black Ship, and Myria Station.
- **Authored Lighting, Hearth Campfires & Reactive Shadows**: Added positive companion-mask
  depth-projected local light and shadow support, VRAM light rule precedence under additive flames
  and battle effects, single-point field projection depth (restoring Wyndia's basement candle and
  the Plant prism), projected Hearth campfire geometry with preserved additive flame detail, and
  interpolated motion-geometry fixture attachment (eliminating battle camera wall-shadow drift).
  Bumped game module ABI to version 3 for the expanded `FieldProjection` hook payload.
- **Radiance Cascade Culling, Smart Terrain & MMPX Upscaling**: Added conservative 2x2 radiance
  cascade occupancy culling (`light_occupancy.comp.slang`), a fast Smart terrain shader path without
  redundant address remapping, a unified CPU/compute MMPX upscaling schedule, and display-deadline
  software pacing with continuous `--offscreen --shot-present` SDR composition.

### Fixed

- Fixed divergent GGX screen-space derivatives in `pbr_brdf.slang` and `light_composite.frag.slang`
  with dark-probe pruning, eliminating RADV and SwiftShader masked-edge glints.
- Fixed shadow-ray thin-wall light leaks in `ao_shadow_maps.slang` by evaluating all four coarse
  `solidStepMask` candidates within budget and charging the step budget only on continuous-depth
  refinement, backed by thin-wall GPU conformance regression coverage.
- Fixed a second MinGW GCC 14 `-O3 -Werror=array-bounds` release build failure in
  `PrepareLightEmitters` (`scene_lights.cpp`) by replacing `std::ranges::sort` on the 6-slot
  `LocalSelection` span with selection sort.
- Synced `third_party/bof3-decomp` to `#4114` (`2e807626cf`), removing 11 `FAKE_REG` pins and 2
  multi-statement area helper macros.

## [0.11.1] - 2026-12-28

### Fixed

- Fixed a MinGW GCC 14 `-O3 -Werror=array-bounds` release build failure in
  `SelectSixCombatantAnchors` (`scene_lights.cpp`) by replacing `std::sort` on small fixed-capacity
  combatant arrays with a bounds-checked insertion sort.

## [0.11.0] - 2026-12-28

### Added

- **Unified 5-Bucket Architecture, UI Typography & Modding Hardening**
  - Reorganized the source tree into shallow 5-bucket layers (`src/sdk/`, `src/engine/`,
    `src/compat/psx/`, `src/games/bof3/`, `src/hosts/`), separated `engine/platform/<os>/` headless
    OS adapters from SDL3 host adapters, and enforced zero `features -> ui_toolkit`,
    `launcher -> engine`, and `engine_core -> upper-layer` edges via `arch_rules.txt` and ast-grep.
  - Sharpened UI typography and overlay layouts with DPI-aware 2x2 oversampled glyph outlines, pair
    kerning, pixel-aligned PS1 bitmap text, crisp controller/keyboard prompt badges, and adaptive
    sizing across 4:3, 16:9, and 21:9 screens.
  - Added grounded worldmap cloud shadows, aerial cloud interpolation, companion pack discovery
    (normals, ORM, emissive, `render.toml`), source-lighting & rule-priority fixes, Factorio-style
    mod lifecycle and unified `ModuleError*` ABI hardening, bumped game module ABI to version 2 for
    expanded `ProjectionHooks` and `SceneOwnerHooks`, and consolidated canonical `core::<domain>::`
    primitives with deduplicated math/endian/SPU/JSON helpers.
- Visit the Dark Lab from the Visual Lab. Choose Drizzle, Blizzard or Changing Skies, adjust Scenery
  Brightness and reveal more of large bosses at their original size on wide screens.
- Review 200 areas, 55 encounters and 12 Dev Room spaces in the preview dashboard. Compare stages at
  different widths, export a short clip with optional local sound effects or run `make review` to
  check saves and replays with your own disc.
- **Wave 2 3D Shadows, Multi-Light Visibility & Battle FX**
  - Integrated 1 directional key light + up to 3 independently shadowed 3D local lights (`LightVis`
    MRT with single-output `kLightAoSingleSpv` fallback), pose-following character cast shadows with
    Dauna battle floor depth fix, PCSS cast and actor contact shadows, 6-combatant party/enemy
    presence, 12 new battle `ParticleKind` SDF shapes (28 total) with 25 animated procedural combat
    motifs, locked impact poses, bounded luminous prism and element tinting, scale-aware combat
    sizing and lifetime animation encoding, rotated tangent normal maps, and independent ORM/normal
    synthesis across all 45 SPIR-V 1.3 shaders.
  - Organized Day/Night Cycle, Weather, and Color Grade choices chronologically and by category
    while preserving all saved TOML/CLI IDs, and coupled solar-arc elevation, weather/overcast
    shadow penumbra diffusion, outdoor-gated wetness, and time-of-day/weather fog palettes in
    `scene_lights.cpp`.
- **Frametime Pacing, Low-Power GPU & Compiler Optimizations**
  - Added cross-platform adaptive coarse-sleep + spin-tail frame pacing (`core::SleepPreciseNs`)
    across Linux (`clock_nanosleep`), macOS (`nanosleep`), and Windows (high-resolution waitable
    timers + thread priority / EcoQoS control).
  - Added low-power iGPU adapter detection (`is_low_power_igpu`), `R11G11B10_UFLOAT` Radiance
    Cascade targets and 4-tap terrain anisotropic cap on handheld/low-power GPUs, zero-drift
    temporal `LightingGatherCache`, Bloom pyramid PSO collapse (5 fewer Vulkan PSOs), active-setting
    post pipeline warmup, HDR swapchain warmup ordering, SPU SIMD voice/reverb optimizations, and
    expanded platform Release compiler/linker tuning (`linux-x64-v3-release`, `macos-arm64-release`,
    Android `-O3`/ThinLTO cache, MSVC `/Gw /Gy /OPT:REF,ICF`).

### Fixed

- Corrected party placement, combat introductions, joined sprite edges and the extra figure in
  Myria's battle preview. Wide framing preserves the original Dragon Lord camera and tree overlap.
- Improved light and shadow placement indoors and near water. Kept bright spells from casting solid
  shadows, reduced glare and kept characters sharp with Depth of Field enabled.
- Preserved more scene geometry, lighting and texture detail across saves and window size changes.
- **Combat Feedback Polish, Zero-Alloc Light Selection, Ultrawide Anchoring & Cascade Throughput**
  - Added battle `HOOK_ITEM_USE`, `HOOK_ABILITY_EFFECT`, `HOOK_HIT_AP`, and `HOOK_HIT_CHANCE` kind-4
    feedback routing in `feedback_battle.cpp` via exact retail `g_BattleCategoryEffectIds` effect
    IDs (covering pure AP items, Mind Shield AP drain, fresh-`STATUS_BLIND` gated `0x7D` Ink
    Blindness, semantic proxies for `0x52` Angler / `0x5F` Ivory Dice / `0x76` Mandrake, the 5
    stat-buff item overlays, zero-HP ability AP/status receivers for RottenBreath / Depress /
    Temptation, and action-ID priority for abilities), wired elemental weapon regular hits via
    `ResolveElementalSignature` under `diorama_details`, enabled `animated_lifetime` on
    Dragon/KO/Defeat/Status/Victory/Preemptive/LevelUp combat motifs, replaced wall-clock AoE
    throttling with deterministic per-battle action serials, and gated Tiamat continuous aura ribbon
    emissive + form/gene shift pulse hues.
  - Replaced `std::stable_partition` in `scene_lights.cpp` with zero-allocation ascending loops and
    cleared `LocalLightTracker` across disabled-lighting and zero-light gaps, and unified ultrawide
    21:9/32:9 guest feedback bounds with exact in-view `MapScreenToVisualCoord` centers and
    offscreen culling.
  - Grouped 4-tap independent field fetches and simplified standalone C0 merging in
    `light_cascade.frag.slang` for 8.1-22.3% lower Radiance Cascades pass latency on low-power RADV
    GPUs with bit-exact output.
- **Dragon AP Loss, Wyndia Soft-Lock & Runtime Safety**
  - Hardened Dragon AP upkeep across positive regen (increment), negative regen (decrement),
    `dragon_ap_percent` scaling, and losing the form (`FormReverted` vs `Reverted` phase separation,
    `SyncBattleRegenSign` + `Rewards_Configure` cache invalidation, and `Hook_StepDragonAP` `s16`
    overflow clamp + saturating AP subtraction in `bof3-decomp#4100`).
  - Fixed inverted `Hook_ApplySceneSetupRecovery` polarity, added Wyndia Castle case 22 stuck-entry
    recovery and scripted-walk release, and guarded field party rebuilds against solo-leader areas
    (`bof3-decomp#4100` + `party_lineup_sync.cpp`).
  - Fixed inverted `BATTLE_STATE_EFFECT_PLAYING` polarity in `PopulateBattleEnvironment`, stale
    battle item ability fallback in `feedback_battle.cpp`, stale `g_SaveData.area_id` reads in
    `feedback_field.cpp`, missing `StateRestored`/`GameLoaded` resets, null/empty VRAM transfer
    guards + PS1 top-to-bottom `MoveImage` overlap, redundant `WaitGPUIdle()`/`FlushBuffer()`
    stalls, torn seams and missing strips on scrolling-UV semi-transparent battle spells under
    widescreen motion interpolation, Oklab particle inverse-matrix blue-channel sign corruption,
    `SelfOrigin` spell afterglow anchoring, and `kFrameLimitFollowVsync` preservation on Gamescope
    handheld sessions.
- **Steam Deck & Handheld APU GPU Usage Fix**
  - Detected Steam Deck / SteamOS (`SteamDeck` / `SteamOS`) and handheld APUs (Van Gogh, Sephiroth,
    Phoenix, Hawk Point, Rembrandt, Z1 Extreme) in `ProbeHostHardware` and
    `ProbeGpuFeatureCapabilities`, capping `ClassifyGpuTier` at `Standard` and `Auto` internal
    resolution at `2x` instead of classifying the 15W APU as desktop `Ultra` at `4x` (`1536x960`).
  - Tuned `LookPreset::SteamDeck` (`2x` internal resolution, MSAA off, MMPX off, `PixelArtAA`,
    `Standard` motion pacing, coupled presentation) and automatically applied it on first-run Steam
    Deck hardware defaults instead of desktop `ModernHd`.
  - Kept `SDL_GPU_PRESENTMODE_VSYNC` in `ConfigureVSync` on handheld/Gamescope sessions instead of
    dropping to `MAILBOX` spin on 90 Hz OLED or 40-45 Hz refresh limits, and added a running
    static/idle-frame present cache in `PresentToSwapchain` so redundant 60/90/144 Hz presents on
    unchanged 30 fps frames skip repeating multi-pass lighting/post shaders.
- **GitHub Releases Updater HTTP 403 Fix & Rate-Limit Fallback**
  - Set a versioned `bof3-enhanced/<version>` `User-Agent` header on all `libcurl`, POSIX `curl`,
    and WinHTTP GET requests and scoped `Accept: application/vnd.github+json` and
    `X-GitHub-Api-Version` headers strictly to `api.github.com`, fixing deterministic HTTP 403
    rejections on GitHub release checks introduced with the `libcurl` transport.
  - Added an automatic fallback to `https://github.com/<owner>/<repo>/releases.atom` when the
    default GitHub API release feed fails (such as unauthenticated 60 req/hr IP rate limits),
    preserving strict tag validation, channel selection, and `SHA256SUMS.txt` verification.
- **All-Ratio UI Isolation, Exact-Crop Alignment & Target Recovery**
  - Routed `diorama_details` at 4:3 with zero overscan through an isolated 320-wide scene target
    (`NeedsSceneTarget`) so opaque HUD elements remain unaffected by scene tone-mapping (AgX), and
    extended exact logical source-crop tracking (`DisplayViewport` `src_x0/src_y0/src_w/src_h`)
    across all aspect ratios (`9:16` portrait through `48:9` super-ultrawide) and all aspect modes
    (`Fit`, `FitCrt`, `Integer`, `ZoomFill`, `Stretch`).
  - Aligned depth/coverage rects (`BuildDepthRectUbo`, DoF, SMAA depth edges, Terrain-only AA,
    sprite-aware SSAA, FieldEffects ground focus), layer composite UVs (`ComputeLayerUvRect`),
    CRT/LCD/NTSC console-dot density, weather parallax, localized `TextLayer` runs, `TitleMenu`, and
    HiDPI `DrawFlashDamp` to the exact presented source crop.
  - Added `DispatchLayerFlushTarget` fallback to the scene target when isolated layer allocation
    fails, and invalidated failed scene-target allocation latches in `IsInternalResUpToDate` when
    internal resolution or MSAA changes across any aspect ratio.

## [0.10.1] - 2026-12-27

### Fixed

- **Cross-Platform Release Build Fixes (macOS, Android, Windows)**
  - Moved internal C++ `MoveImage` helpers in `src/engine/platform/video/sdl/vram.cpp` out of the
    `extern "C"` block to resolve Clang `-Werror,-Wreturn-type-c-linkage` on macOS arm64 and Android
    arm64-v8a release builds.
  - Suppressed GCC 14 `std::optional` `-Wmaybe-uninitialized` false positives in `post_filters`
    (`src/engine/platform/CMakeLists.txt`) for MinGW Windows `-O3` cross-compilation.

## [0.10.0] - 2026-12-27

### Added

- **Optional Diorama Preset, Diorama Details & Visual Accessibility**
  - Added the optional **Diorama** scene preset combining local lighting with party and battle
    target focus, plus separate shaded and sunlit terrain tinting for material packs.
  - Added **Diorama Details** (FP16 linear lighting, haze, and bloom; scene tone curve before HUD
    composition; terrain-only FXAA/SMAA/CMAA2 and sprite-aware SSAA; grounded foot shade and warm
    floor bounce; distant depth haze; lamp beams and dust; per-texel VRAM emitter panes; and ORM
    red-channel ambient occlusion).
  - Added **Reduced Motion** (disabling added shake, flicker, particles, and impact ripples) and
    independent controls for spell sparks and combat hit effects.
- **Friendly Gamer CLI Flags**
  - Added ergonomic top-level flags (`--disc`, `--save-dir`, `--widescreen`, `--preset`,
    `--difficulty`, `--dragon-tier`, `--fps`, `--vsync`, `--scale`, `--mute`, `--fullscreen`,
    `--windowed`, `--shader-dir`, `--update-dir`, `--replay-config-dir`, `--trace-file`,
    `--frametime-log`, `--gpu-debug`) that take precedence over legacy environment variables.
- **Diegetic Walk-In Dev Room & Enemy Menagerie**
  - Added Room 10 (`Enemy Menagerie`) with 24 visible characters across Grand Hall, Story Boss
    Coliseum, Endgame & Superboss Sanctum, Enemy Menagerie, Barracks & Armory, and utility rooms.
  - Added direct in-arena boss and area-formation combat launch (`LaunchInArenaEncounter`,
    `LaunchInArenaFormation`) with zero warping, blocking-area entry guards
    (`CanSafelyEnterDevRoomFromField`), and Area 190 encounter suppression.
- **Virtual-Memory Arenas & Scratch Allocator**
  - Added `core::memory::VirtualArena` (reserve/commit VM-backed linear arena) and 2-slot
    `ScopedScratch` in `src/engine/core/memory/` with cross-platform POSIX/Win32/WASM virtual-memory
    backing.

### Changed

- **Khronos Slang 2026 Shader Pipeline & Vulkan 1.1+ / SPIR-V 1.3**
  - Migrated all 57 shader sources from GLSL to Khronos Slang (`v2026.24.2`, `-std 2026`) targeting
    production-stable SPIR-V 1.3 (`vulkan1.1`) across build, CI, and live shader hot-reload, with
    Vulkan 1.1+ device negotiation and clean software-renderer fallback on older drivers.
- **Bit-Exact SPU SIMD Micro-Kernels**
  - Added runtime-dispatched 0-LSB SSE2 and AVX2 Gaussian voice mix-add kernels
    (`src/compat/psx/spu/spu_voice.cpp`) and 4-wide SSE2 Studio HD comb filtering
    (`src/compat/psx/spu/spu_reverb.cpp`).
- **Physical-Leading Combat Scaling, Dragon Tier 0-20 & Linear-JRPG Glossary**
  - Extended both-sides Dragon Tier scaling up to `DT 20` with physical-leading damage balance,
    dynamic seeded enemy pack counts (`RollDynamicReinforcementCount`), single-shout AoE spell crit
    deduplication, linear-JRPG progression documentation, and a plain-language Scaling Glossary
    across docs and the in-game Pocket Guide.
  - Verified 392,810 combat permutations in `balance-sim` with 0 invariant violations and 0 stalls,
    and regenerated all 6 Python balance curve charts in `docs/assets/scaling/`.
- **Shift-Left Architecture, Monolith Dismantles & Zero-Alloc Hotpaths**
  - Dismantled 6 monolith source/header files (`src/compat/psx/spu/spu.cpp`,
    `src/engine/platform/video/sdl/internal.h`, `src/engine/ui/screens/dev_room.cpp`,
    `src/engine/ui/screens/menu.cpp`, `src/hosts/enhanced/session_boot.cpp`,
    `src/engine/updater/content.cpp`) and deleted duplicate headers (`src/engine/feature_flags.h`,
    `src/engine/platform/video/simd_dispatch.h`), shrinking `FILE_SIZE_BASELINE` from 20 to 14 with
    0 `ripwire` architecture violations.
  - Eliminated per-frame HUD heap allocations (`src/engine/ui/screens/hud.cpp`) using fixed stack
    formatting buffers and skipped per-batch render-override mutex lookups when no overrides are
    loaded (`src/engine/platform/video/sdl/draw.cpp`).
  - Consolidated documentation into focused guides (`docs/rendering.md`, `docs/overlay.md`,
    `docs/testing.md`, `docs/scaling-balance.md`, `docs/dev-room.md`) with plain player-facing copy.

### Fixed

- **Wyndia Castle Save-Load Soft-Lock, World Map Widescreen & Slowdown Input**
  - Expanded native GPU primitive ring 7.1x (`0x9000` -> `0x40000` per page), expanded native actor
    and panel capacities (`AREA_GRID_ACTOR_CAPACITY` `40 -> 128`, `PANEL_SORT_ITEM_CAPACITY`
    `100 -> 256`, `AREA_DRAW_ACTOR_CAPACITY` `30 -> 64`), and depth-sorted extended widescreen cell
    records per slice so World Map fishing spots and dense town props remain visible.
  - Hardened party rebuild, Wyndia Castle basement script recovery, message/scenario load resets,
    and widescreen UI panel dispatch (`bof3-decomp` #4097 and #4098) to prevent dialog soft-locks
    after loading saves.
  - Preserved retail walk/slowdown speed when Fast Run is active and resolved fast-forward
    hold/toggle override races.
- **HD-2D Depth, Lighting, HDR, Display Filters & Widescreen Capture Fixes**
  - Restored scene depth for focus blur, fog, surface normals, and occlusion (including focus blur
    with lighting off) and preserved isolated interface layers when changing effects.
  - Corrected Earth and Wind spell lighting, suppression rules, particle light spill, shadow
    strength, and game-tick weather pacing across presentation rates.
  - Kept HDR supersampling in floating point, preserved display encoding when FSR1 falls back,
    preserved menu whites under scene tone curves across SDR/scRGB/PQ, eliminated colored stripes
    from CRT/LCD/NTSC filters on small displays, kept scenery edges stable when menus open, and
    fixed sporadic widescreen battle capture shifts, stale material cache reuse on pack switch, and
    plain physical attacks firing stale resident spell lighting or `SpellImpact` feedback cues.
  - Eliminated Radiance Cascades wall light leaks by requiring per-corner visibility for lit far
    intervals, preserved Pixel Art Smooth brightmaps and Polygons Only sprite corners, resolved
    numeric `--set` choice names (such as `display.opening_movie=1080`) before stored IDs, and
    hardened `All Textures` MMPX caching against dense-map pointer invalidation and unclaimed-window
    Vulkan defrag reordering.
  - Unified renderer texture creation behind `CreateFrameTexture2D` to prevent headless post-pass
    defragmentation black frames, switched MSAA per-sample destination reads to `Texture2DMS`
    storage bindings so `--gpu-debug` passes SDL and Vulkan validation, and clamped SwiftShader
    render targets to its 8192 px attachment limit (`VUID-00964`).
- **Victory Screen Confirmation & Battle-Entry Hardening**
  - Added `VictoryInputGuard` so the victory EXP/Zenny/Loot screen waits for explicit mapped Confirm
    action input (respecting in-game and host button remapping) instead of skipping through on held
    input.
  - Hardened battle-entry and reinforcement spawns against stale pending spawns, unready/null area
    maps, null encounter tables, and invalid enemy IDs across both regular gameplay and Dev Room
    arena launches.
- **Fast CD Loading, GPU VRAM Sync & Dynamic Widescreen**
  - Fixed `--fast-cd-load` EMI ring-buffer overflows during multi-VBlank stalls by gating fast
    bursts on `PendingVBlanks() <= 1` and restoring `CdlModeRT` timing guards for real-time XA/STR
    streams (`src/compat/psx/cdrom/cd.cpp`).
  - Added `FlushBuffer()` synchronization before `ClearImage` and `MoveImage`
    (`src/compat/psx/gpu/gpu.cpp`), cleared stale VRAM frames across RGB24 movie transitions
    (`src/compat/psx/cdrom/movie.cpp`), and marked dynamic widescreen dirty on display
    horizontal/vertical range and PAL/NTSC mode changes (`src/engine/platform/video/sdl/draw.cpp`).

## [0.9.0] - 2026-12-25

### Added

- **Memory-Safe Image & JSON Decoders**
  - Added a Wuffs v0.4 image decoder backend (`PNG`, `JPEG`, `BMP`, `GIF`, `TGA`, `WebP`, `QOI`) in
    `src/engine/media/image_decode.cpp` with `stb_image` fallback for unrecognized formats.
  - Added `core::json` (`src/engine/core/json/`) backed by vendored `yyjson` 0.12.0 behind a private
    TU boundary, replacing hand-rolled JSON parsing and serialization in
    `src/engine/updater/update.cpp` and `src/games/bof3/save_codec.cpp`.

### Changed

- **Allocators, Hash Tables & Base Layout**
  - Vendored `mimalloc` v3.7.2 (`BOF3_ALLOCATOR=auto|mimalloc|system`), enabled by default on Linux
    and macOS Release non-sanitizer builds of `bof3-enhanced` and automatically disabled under
    sanitizers, Windows MinGW, Android, and WASM.
  - Vendored `ankerl::unordered_dense` v5.4.0 (`core::memory::StringMap` / `StringSet`) across
    `BoundedLruCache`, `EmiFastLoadCache`, disc path maps, `tex_scale_cache`, render overrides, and
    UI toolkit tables, while encapsulating `FontAtlas`, `UIDataStore`, and `TextureDecodeCache`
    behind `Impl` pointers so public headers stay free of third-party map headers.
  - Organized `src/engine/core/` into topic folders (`memory/`, `jobs/`, `json/`, `log/`, `fs/`,
    `math/`, `os/`, `text/`).
- **Per-Spell Battle VFX**
  - Replaced the generic display-rate spell sparkle stream with per-spell visual profiles and
    `SpellAnchorRole` targeting across Fire, Frost, Thunder, Wind, Earth, Holy, Shadow, Breath,
    Heal, Drain, and Transform skills, suppressing unanchored screen-center fallbacks, deduplicating
    AoE waves, and softening spell aura shader flicker.
- **Presets, Both-Sides Dragon Tiers & AI Director**
  - Streamlined game presets to `Off`, `Balanced`, `Dynamic`, `Challenge`, and `Overdrive` (plus
    `Custom`), collapsed scaling curves to match with distinct per-curve scaling `%` defaults and
    order-independent TOML customization preservation, and removed the redundant hidden
    `ScalingPreset` setting, `overdrive_scaling` boolean, and legacy config aliases.
  - Unified enemy and party Dragon Tier (`0`-`10`) scaling into closed-form `WorldTierProfile`
    formulas verified across 5 game phases (Childhood through Post-Game `Lv 100`-`255`) by
    `balance-sim` with zero 1-damage walls or overflows, paired with superlinear EXP/Zenny/drop
    rewards, a clean-victory momentum streak bonus, and higher weakness, spell-crit, and comeback
    payoffs.
  - Promoted the AI Director (`cheats.dragon_trial_director`) to the Basic tier, wired it to drive
    live effective Dragon Tier and monotonic enemy target levels, and added live escalation/relief
    toasts with a larger centered pulsing HUD badge.
  - Simplified core scaling formulas in `scaling_math.{h,cpp}` onto five bounded, overflow-safe
    primitives (`SafeScale`, `EvalLevelRatio`, `EvalHyperbolicBonus`, `EvalOpposedRatio`, and
    `EvalWorldTierProfile`), removing redundant piecewise curve and coupling layers.
- **Display Scaling, Modern Look Presets & GPU Fill-Rate**
  - Clarified display settings into three orthogonal axes (`Render Resolution`,
    `Viewport (Widescreen)` with sequential `Off`/`Auto`/`16:10`/`16:9`/`21:9`/`32:9`, and
    `Screen Scaling` with `Fit`/`FitCrt`/`Integer`/`ZoomFill`/`Stretch`), upgraded `ModernHd`,
    `SteamDeck`, `Smooth`, and `Enhanced` look presets to crisp `Auto (Match Display)` resolution
    and `Smooth` fractional motion interpolation out of the box, and capped pre-scale post-FX,
    Bloom, layer composite, and SMAA/CMAA2 passes to output resolution to cut supersampled GPU
    fill-rate waste.
- **CPU, GPU, High-Hz VSync & Handheld Power Efficiency**
  - Added a paused scene cache (`paused_scene_tex`) to eliminate redundant paused-frame GPU
    post-FX/lighting passes while keeping the overlay UI live at full refresh rate, fixed
    minimized/background paused spin loops, added hardware `LOADOP_CLEAR` fast-clears and targeted
    MSAA resolves, deduplicated `UI2dBatcher` scissor calls, cached per-frame motion-tracking camera
    transforms and sub-frame SLERP quaternions, tightened 144-360 Hz fractional alpha precision, and
    cut redundant fragment shader texture fetches in `psx.frag.glsl` and
    `post_cmaa2_blend.frag.glsl`.
  - Added Harmonic VSync Lock for 60/90/120/150/180/240 Hz displays (`kVsyncAuto` keeping driver
    VSync active on high-Hz displays in `Smooth` mode without idle-present drops), enabled native
    SDL3 GPU transient post-target cycling and Android `frames_in_flight = 1`, replaced the fixed 1
    ms software pacing busy-spin with an adaptive OS-jitter sleep margin (capped on battery and
    handheld/Gamescope sessions), added native OS thread QoS/timer-slack tuning and screensaver
    release on background/minimize, skipped idle cursor syscalls during gamepad play, added a
    lock-free audio callback fast-path for idle UI SFX, and reduced background `DiskWorker` and
    `TaskPool` wakeups.

### Fixed

- **Video, Widescreen & Sprite Stitching**
  - Prevented black-screen flashes during field turns, widescreen toggles, and fractional motion by
    bumping `third_party/bof3-decomp` (`ac163bf4f5`, clamping extended ring rows, covering inset
    flanks, and guarding near-plane `SZ`), deferring `motion.target` presentation until geometry is
    drawn, and refreshing camera margins on widescreen changes.
  - Fixed fast-run (`150%`-`300%`) terrain texture stitching with camera-predicted previous-frame
    surface matching and dynamic travel limits, and fixed scaled and clipped multi-cell sprite quad
    stitching (such as Weretiger `DRG02`) across shaders and texture caching.
- **Party Editor, Audio & Fast-Load Sync**
  - Fixed Party Editor active slots 1-3 to use real `CharacterId` values with decoded names, era/ID
    labels, Empty options for slots 2-3, lead-slot blank protection, and roster-slot deduplication.
  - Eliminated turbo audio aliasing, overrun pops, and XA/AsyncSPU races with a polyphase
    Kaiser-windowed sinc resampler, refined WSOLA parameters, synchronous SPU pulls during turbo,
    `DrainSPUWorker()` around XA mutations, and retail-ordered 1-frame EMI fast-load handoff (never
    triggering `LoadingTurbo` during XA playback or battle walk-in/setup).
- **Updater & Mod Store Progress States**
  - Fixed update and mod-pack download phase transitions so `SessionUpdater`, `component_updater`,
    and `ModStoreWorker` emit strict monotonic `Checking` / `Downloading` / `Verifying` /
    `Extracting` / `Staging` / `Applying` (and `Downloading` / `Verifying` / `Installing`) states
    and reset cleanly on completion or failure.

## [0.8.9] - 2026-12-25

### Changed

- **Performance & Memory**
  - Cached decoded SPU ADPCM blocks, tightened voice mixing and resampler loops, and batched GPU
    texture uploads with a VRAM `RegionIndex`.
  - Moved HD texture decoding onto `core::jobs::SharedTaskPool()` during interactive play, added
    parallel EMI predecode on boot scaled to host RAM (`16 MiB` / `32 MiB` / `64 MiB`), and added
    MSVC CPUID probing in `core::CPUFeatures()`.
  - Replaced per-task heap allocations in `core::jobs::TaskPool` with a lock-free slot pool,
    simplified `core::memory::Arena` to direct `StackArena` and `HeapArena` types, moved
    `SharedScratchPool` to `thread_local`, pre-reserved GPU hot buffers on device init, and reused
    `ScopedBatchState` vectors across frames.
  - Marked `rewind` and `ui_toolkit` as `HOT` (`-O3`) libraries and enabled
    `-fno-semantic-interposition` on Linux and Android hot targets.
- **Architecture, Encapsulation & Hygiene**
  - Encapsulated `DiskWorker`, `SessionObserver`, `Localization`, `AudioOut`, `RewindBuffer`,
    `ModManager`, `ModStoreWorker`, `ScriptSession`, and `UITextureBank` behind `Impl` pointers with
    lazy allocation where unused, cutting direct header includes and hardening RAII teardown and
    thread safety.
  - Organized core and platform subsystems into `core::cache`, `core::memory`, `core::jobs`,
    `platform::memory`, `platform::{audio,gfx,input,net,media}`, and `runtime::data`, and
    standardized PascalCase `UI` acronym casing across C++ identifiers.
  - Parallelized `make lint` and accelerated `tools/ast-grep/check_boundaries.py`.

## [0.8.8] - 2026-12-25

### Changed

- **Performance & Hot Paths**
  - Replaced heap-node `std::list` LRUs in `GPUTexScaleCache`, `AssetCache`, and
    `TextureDecodeCache` with a shared flat SIEVE cache pool (`core::SlotLruPool`) and
    `std::shared_mutex` read-hit locking, added `core::SharedTaskPool()` and `core::ScopedScratch`
    RAII scopes, and reused scratch buffers in `tex_upscale`.
  - Replaced hash-map lookups in `ui::toolkit` (`PixelFontAtlas` and native texture tables) with
    contiguous sorted vectors and a generational slot table.
  - Replaced remaining `std::map` lookups in the mod script VM (`Pending::counts`,
    `Pending::settings`, `m_specs`, `m_data_overrides`) with flat vectors and transparent unordered
    maps.
- **Data Tables & Architecture**
  - Added optional runtime TOML override files (`data/data_encounter_tiers.toml` and
    `data/data_mechanic_catalog.toml`) that fall back to compiled-in defaults when absent or
    invalid.
  - Grouped game and engine subsystems into cohesive folders
    (`src/games/bof3/{dev,field,mods,party,sim}/`, `src/engine/{assets,data}/`), moved cross-layer
    headers (`snapshot_codec`, `hud_layout`) to their owning layers, tightened `arch_rules.txt`, and
    banned `using namespace` in headers.
  - Flattened high-complexity functions and removed duplicate helpers across app, base, platform,
    audio, UI, updater, and game code.

### Fixed

- **Release Verification**
  - Probed Wine in an isolated temporary prefix inside `tools/verify_release.sh` before running
    Windows smoke tests on Linux hosts so container environments where Wine crashes skip cleanly
    after static PE verification passes.
  - Carries forward all `0.8.7` build-system, runtime, overlay, rendering, and
    `third_party/bof3-decomp` sync updates into a complete multi-platform release.

## [0.8.7] - 2026-12-25

### Changed

- **Build System & Packaging**
  - Modularized CMake configuration, unified dependency resolution, and removed hardcoded target
    lists and redundant shared-module aliases across `cmake/` and `src/`.
  - Streamlined CI workflows and replaced `objdump` PE inspection in `tools/verify_release.sh` with
    a cross-platform Python PE32+ and import verifier (`tools/check_release_assets.py --check-pe`).
- **Runtime, Overlays & Rendering**
  - Cleaned up the EMI overlay registry, fault-tolerant composition paths, and compile-time
    feature/platform seams (`if constexpr` / `core::k*`), and flattened session boot, loop, option
    parsing, and mod script dispatch helpers.
  - Synced `third_party/bof3-decomp` to 428/428 byte-matching `main` + `enhanced` (`ab0bc6bb84`),
    consolidating 28 fragmented engine/overlay translation units and migrating 56 `Seam_*` call
    sites to `common/bounds.h`.
  - Polished rendering paths and replaced hot-path `std::map` lookups in the mod script runtime with
    `std::unordered_map`.

### Fixed

- **Compiler Warnings & Release Verification**
  - Fixed a GCC `-Wstringop-overflow=` warning in `src/games/bof3/dev_room.cpp` by clamping
    formation slot bounds.
  - Fixed a Windows release verifier crash when inspecting PE32+ binaries on hosts without GNU
    `objdump` PE support.

## [0.8.6] - 2026-12-24

### Fixed

- **World Map & Overlays**
  - Fixed a crash when leaving the Rei/Weretiger battle toward the Yraal world map caused by wrong
    native overlay module IDs (all 424 native images now match retail EMI tables, including
    `area016`).
  - Fixed an off-by-one evasion threshold in combat scaling and a dragon AP upkeep/revert race.
  - Fixed `always_sort` so saved user sort orders apply immediately and stay synced across battle
    members and turns.
  - Hardened CD read bounds, EMI fast loader limits and sound bank closing, desert direction text
    range, mod table expansion, and shared decomp seam guards for zero-divisor, zero-entry, shift,
    and overflow-slot safety.
- **Graphics, Turbo & UI**
  - Smoothed turbo acceleration and frame pacing without screen flicker or graphics glitches.
  - Added GPU blend paths (`HwSub` and `HwMix50`), live actor anchors for spell effects, and
    widescreen scaling for 4:3 spell bands, screen shake, and weather.
  - Placed `Adaptive` first among active scaling curve and enemy pack options and refined RNG
    smoothing order (`Modern`, `Modern (Smooth)`, `Lucky`).
- **Maintenance & Testing**
  - Migrated C++ test suites to `doctest`, removed dead code across `src/` and UI toolkit, and fixed
    `machine_test` calling `CHECK` before its `doctest` context starts.
  - Updated seam names and cleared archive header warnings.

## [0.8.5] - 2026-12-24

### Fixed

- **Android**
  - Fixed missing `Uri` and `IOException` imports in `Launcher.java` that blocked APK compilation.
  - Includes all Android 10 through Android 16 fixes from 0.8.4: `libgame.so` module loading,
    `--renderer=opengles` support, 16 KB ELF page alignment, and on-screen startup error dialogs.
- **Gameplay & Battle**
  - Includes the Adult Dauna Mine Garr mine-cart fix on 64-bit builds and the battle buff /
    foreground spell occlusion fix (Shield, Speed, Might, Protect, Barrier, Focus, Leech Power, Fire
    Whip, and related overlays).

### Changed

- **Overlay Menus & License**
  - Includes the plain-language settings menu overhaul, UI scale percentage, page-scoped Gameplay
    reset, and restored `MITNC-1.0` project license.

## [0.8.4] - 2026-12-24

### Fixed

- **Android**
  - Fixed the startup crash on Android devices (including Android 10 through Android 16) where the
    launcher could not open the packaged `libgame.so` module because it looked for `game.so` without
    the Android `lib` soname prefix.
  - Accepted `--renderer=opengles` on Android to match the launcher's OpenGL ES option instead of
    exiting during startup argument parsing.
  - Added 16 KB ELF page alignment (`-Wl,-z,max-page-size=16384`) for Android shared libraries and
    surfaced startup module errors via `SDL_LogError` and an on-screen error dialog.
- **Battle & Gameplay**
  - Fixed battle buff and foreground spell occlusion (Shield, Speed, Might, Protect, Barrier, Focus,
    Leech Power, Fire Whip, and related battle effect overlays) so active spells draw solidly in
    front of characters instead of fading behind occlusion silhouettes.
  - Fixed the Adult Dauna Mine Garr mine-cart interaction on 64-bit native builds with portable
    `FIELD_DELTA` / `SIBLING_ADDR` / `SIBLING_REF` sibling-field pointer macros.

### Changed

- **Overlay Menus & Navigation**
  - Simplified labels and descriptions across Gameplay, Display, Controls, and System menus so every
    control reads clearly in plain language.
  - Added page-scoped **Reset Gameplay Settings** (moving **Reset All Settings** to
    `System > Diagnostics`), organized `Controls` into **Bindings & Wheel**, **Prompts & Input**,
    and **Rumble & Feedback**, grouped `System` links cleanly, and enabled natural 3-level
    breadcrumbs for `Gameplay > Balance & Scaling > Stat & Combat Formulas`.
  - Renamed `Post AA` to **Screen-Space Anti-Aliasing** and made **Visual Effects & Polish** and
    **Experimental Visuals** collapsible by default under `Display > Atmosphere & Lighting`.
- **Build Performance**
  - Enabled `BOF3_DECOMP_NATIVE_BUNDLE=ARCHIVE` for faster builds after aligning `area030` fishing
    shop declarations and fixing `ccache` macro-only PCH invalidation (`CCACHE_DEPEND=1`).

## [0.8.3] - 2026-12-24

### Fixed

- **Build & Packaging**
  - Enabled `OBJCXX` on macOS (`CMakeLists.txt`) so Apple platforms configure and build cleanly with
    SDL3 Objective-C++ sources.
  - Disabled `UNITY_BUILD` for vendored `libzip` on Windows (`cmake/Dependencies.cmake`) to fix the
    MinGW `zip.h` macro collision (`ZIP_ET_NONE`/`ZIP_ET_SYS`/`ZIP_ET_LIBZIP`) under
    `-DDWORD_MAX=MAXDWORD -DWIN32_LEAN_AND_MEAN`.

## [0.8.2] - 2026-12-24

### Added

- **For Players**
  - Added `--safe-mode` and automatic `boot.lock` crash recovery: if a previous run exits before
    presenting a frame, the next launch starts with conservative defaults without modifying
    `bof3.toml` (`#220`).
  - Added Modern defaults and cleaner rendering presets (`90 fps`, VSync off, fullscreen on, 4×
    internal and texture resolution, CMAA2, MSAA 2×, translucent battle occlusion, Standard 60 fps
    motion smoothing, decoupled renderer, pause when unfocused, rewind and save states off, and
    Modern XP 125% / Zeny 2× / drops 3× / items 2× / bench XP 25% / fish 3×) (`#210`).
  - Added four guarded shader and upscaling upgrades (off in `--vanilla`/Classic): triangular-PDF
    Interleaved Gradient Noise dithering in `post_deband.frag.glsl`, transparent-border RGB edge
    dilation in `tex_upscale.cpp`, shared Khronos PBR Neutral tone mapping in `color_space.glsl`,
    and a guarded `fwidth()` sharp bilinear path in `present.frag.glsl` (`#220`).
  - Added Steam Deck (`linux-x64-steamdeck`) and native (`linux-x64-native`) Release presets driven
    by target-scoped `CPU_ARCH` (`portable`, `x86-64-v2`, `x86-64-v3`, `steamdeck`, `native`)
    (`#219`).
  - Added an opt-in C++23 data-driven balance simulator (`-DBALANCE_SIM=ON`, `balance-sim`) with
    non-compounding scaling parity and built-in `--self-test` (`#208`).

### Changed

- **For Developers**
  - Implemented Wave 5A (`platform_api`): introduced zero-SDL3 platform interfaces, opaque handles,
    backend factories, `EngineServices`, `core::IMemoryView`, pure C++23 `utf8`, aligned directory
    layers, and shrank the boundary baseline from 31 to 7 (`#217`).
  - Implemented Wave 5B: split `options.h` into 7 domain settings headers with backward-compatible
    `bof3.toml` keys, added `ISettingsRegistry`, extracted pure `menu_contracts.h`, and refreshed
    `docs/architecture.md` (`#218`).
  - Consolidated desktop test executables from 48 down to 12 (7 domain suites + 5 standalone) and
    scoped first-party compile flags to `bof3_project_options` with zero directory-scope leaks
    (`#215`).
  - Simplified CMake scripts, consolidated modules, purged embedded Classic desktop targets and
    deprecated knobs (`#209`, `#213`), and bumped `third_party/bof3-decomp` to `d3beb7dc` and
    `third_party/psyz` to `eca5239c` (`#219`).
  - Removed `tools/decomp_python.py` and wrapper scripts in favor of `BOF3_DECOMP_NATIVE_CACHE`
    (`#219`), trimmed releases to the four shipped platforms (`linux-x64`, `windows-x64`,
    `macos-arm64`, Android `arm64-v8a`) plus Web with `languages.pk4` bundled (`#202`), and expanded
    `tools/tests/test_workflows.py` to guard against private refs, Pillow/PIL, and prose dashes
    (`#220`).
  - Split strict contract headers, modularized engine/frontend (`#204`), and cleared `ast-grep`
    errors, complexity suppressions, and dead code (`#207`).

### Fixed

- **For Players**
  - Routed spell critical voices per caster, lowered crit rates, and eliminated compounding across
    scaling modifiers (`#214`).
  - Removed widescreen edge seams, stabilized turbo frame pacing, and fixed battle actor reveal
    ordering (`#211`).
  - Improved runtime performance with a guarded direct host EMI loader and LRU cache (zero timeskip)
    (`#216`), removed redundant GPU stalls with non-blocking swapchain acquire (`#212`), and
    eliminated per-frame UI allocations, double glyph hash lookups, and fine-grained particle/FX
    locks (`#220`).
  - Updated `docs/play.md`, `docs/releasing.md`, and `README.md` to accurately reflect bundled
    `languages.pk4`, Modern defaults, and the Wave 5 architecture.
  - Matched formatted display version in `overlay_ui_test` (`#205`).

## [0.8.1] - 2026-12-24

### Added

- **For Players**
  - Added opt-in modern HD-2D and Tatsuya Yoshikawa visual remaster controls (`video.pbr_shading`,
    `video.shadow_maps`, `video.combat_particles`, `video.status_aura_fx`, `video.battle_modern_fx`,
    `video.yoshikawa_style`, plus experimental lab paths `video.experimental_pbr_mode`,
    `video.experimental_shadow_mode`, and `video.experimental_spell_aura_mode` and scene presets
    `Modern HD-2D` and `Experimental Remaster`), all defaulting to `Off` and bypassed under
    `--vanilla`. Covers 16 procedural particle SDFs, 2.5D shadow maps, PBR microfacet shading,
    foot-to-crown gouache and ink shading for party characters, field sprites, regular enemies,
    bosses, and luminous spells, Yoshikawa watercolor battle occlusion silhouettes, and
    retail-derived visual cues across all 228 abilities, 18 Dragon genes, 26 Dragon and Weretiger
    forms, and 17 status states.
- **For Modders**
  - Decomposed the Enhanced GLSL pipeline into reusable single-responsibility shader modules
    (`color_space`, `shader_noise`, `particle_sdf`, `pbr_brdf`, `spell_light_profiles`,
    `yoshikawa_stylize`, `depth_normals`, `ao_shadow_maps`, `radiance_gi`, `battle_aura_fx`, and
    `field_grading_weather`) and added `VisualFxSystem` multi-channel particle, light-impulse, and
    impact-wave choreography.

### Fixed

- **For Players**
  - Fixed a startup crash when packaged language bundles are present by indexing merged locale packs
    correctly.

## [0.8.0] - 2026-12-23

### Added

- **For Players**
  - Added `cheats.party_change_anywhere` (`Off`, `Anywhere (Joined)`, `Anywhere (All)`) and live
    slot-swap controls in the Party Editor keeping field order and live character IDs in sync. Exact
    retail `PL`/`PLP`/`BPLD`/`BPLU` archive slots (`0..18`) are used when available; non-retail
    triples fall back to the closest donor retail archive (`FindBestDonorPartyArchive`, preferring a
    lead-member match) with `Party_MemberLoadSprite` and area-table bounds safety guards (runtime
    CD/EMI section splicing is deferred to post-v0.8.0).
  - Added nine combat scaling curves (`Classic`, `Balanced`, `Dynamic`, `Tactical`, `Overdrive`,
    `Glass Cannon`, `Arcane Surge`, `Iron Vanguard`, and `Chaos Trial`), six curated scaling
    presets, mutually exclusive difficulty modes (`Off`, `Dragon Trial`, and `Enemy Level`), the
    `DragonTrialDirector` pacing system, `cheats.overdrive_scaling`, `cheats.enemy_pack_scaling`
    (including `Adaptive`), and `cheats.boss_scaling_mode` (`Native/Off`, `Level Matched`, and
    `Tiered Bosses`).
  - Added encounter tier classification across all 56 retail encounter IDs (`Normal`,
    `ScriptedEvent`, `MiniBoss`, `MajorBoss`, `SuperBoss`), `EnemyFamily` matching, stateful
    `xoshiro256++` RNG with restrained Modern/Lucky bonuses, Dragon Trial coupling, and unified
    `HitChanceMode` rules (`Raise Dead` and revive items never miss in Modern/Lucky RNG or when
    scaling is active; ally buffs/heals/cleanse always hit; status/debuff hit rates scale smoothly
    with opposed INT).
  - Added a battle-inspect EX-turn badge (`2x` Agility threshold), concise `Wk`/`Rs` elemental tags,
    elemental hit feedback cues, Sound DSP presets, tactile Feedback presets, opt-in impact audio
    ducking, and Master Growth preview in the Party Editor (zero-floor stat deltas and levels to the
    next skill).
  - Added opt-in Eye Candy polish, a `Remaster+` scene preset, the experimental Yoshikawa HD-2D
    sprite and spell suite (`sprite_lighting`, `spell_particles`, `spell_geometry_polish`,
    `gi_bounce`; all default `0`, zero GPU cost when off), diagonal corner smoothing, character
    micro FX, transition polish, reactive breathing lighting, drifting godrays, organic water
    (defaults off), `radiance_all_lighting`, and anti-aliased battle occlusion silhouettes.
  - Added midnight-azure and brass widescreen side-gap framing (`DrawWidescreenGapFrame`) and
    pack-bundled theme sprite loading (`panel_9slice.png`, `dialog_frame_9slice.png`,
    `gauge_bar_9slice.png`, `safe_vignette.png`) for the `widescreen-hud.pk4` pack.
  - Redesigned Android touch controls with slim perimeter proportions (`Menu`, `Wheel`, and
    `FastHold` icons), a frosted top-center utility dock, slim bottom-center micro-capsules (`FF`,
    `Sel`, `Start`), lifted D-Pad and face clusters, a non-overlapping four-arm D-Pad around a
    recessed pivot dish, vector PlayStation face symbols, analog stick preservation in touch merge,
    `ComputeTouchSafePlayRect`, idle auto-dimming (`gameplay.touch_auto_dim`, default `true`), and
    an explicit `TouchVisibilityState` state machine with keyboard/mouse auto-hide and automatic
    hiding while any overlay or update prompt is open.
  - Added Android HIDAPI controller parity (including embedded `src/engine/platform/classic/` guard)
    for broader USB and Bluetooth gamepad support.
  - Added Android 3-tier renderer fallback (`Vulkan` -> hardware `OpenGL ES` -> `Software`) with
    `"auto"` as the default renderer and a 2x2 `opengles` selector pill in `Launcher.java` (keeping
    desktop renderer parsing unchanged), plus subtle touch glyphs on software fallback and
    `SDLK_AC_BACK` exit handling when no overlay is active.
  - Restricted virtual touch controls and settings to touch-first mobile platforms.
  - Redesigned the Pocket Guide into a responsive, color-coded 19-section Codex scaling from 720p
    and Steam Deck to 4K and mobile, adding **Combat Mechanics & Scaling**, **Bosses &
    Superbosses**, and the **Master Progression & Build Advisor** with explicit
    `Childhood | Mid Adult | Endgame` phase columns for all 7 playable characters.
  - Added end-to-end pre-launch and in-game self-update flows (`SessionUpdater`,
    `pending_update.toml`, next-launch staging, `Force Reinstall / Repair`, `Verify Files`,
    `stable`/`beta`/`dev` channels, a four-choice update prompt banner, and an Android launcher
    release banner), plus `debug.noclip` and an expanded Developer Sanctuary (Area 190) with 16
    talking NPCs, party snapshots with six loadouts, and in-arena custom squad battles.
  - Expanded the built-in 8x12 pixel font (`game_font`) for Latin-1, Latin Extended-A/B (including
    Vietnamese), Cyrillic (including Ukrainian, Belarusian, Serbian, and Macedonian), complete
    Greek, smart quotes/guillemets, currency, and RPG symbols, bundled full-game `languages.pk4` in
    desktop and Android releases, localized Developer Room labels, and added a live `Game Text`
    status row on the Language settings page.
  - Unified version, prerelease badge, and commit formatting (`v0.8.0 (abc1234)`,
    `v0.8.0 RC 1 (abc1234)`) across CLI output, Settings, Developer Room, and the overlay menu.
- **For Modders**
  - Added composable `BrightmapRuleSystem` (`schema = 1`,
    `src/engine/media/brightmap_rules.{h,cpp}`) loading `brightmaps.toml`, `mapping.toml`, and
    `rules/*.toml` from brightmap packs with neutral white UI rejection, excluded keyword checks,
    alpha/luma/saturation ramps, and subtle gain caps, connected to spectral fallback mask
    generation.
  - Added modular translator-ready TOML text export (`ui.toml`, `items.toml`, `equipment.toml`,
    `abilities.toml`, `characters.toml`, `enemies.toml`, `masters.toml`, `areas.toml`,
    `battle_messages.toml`, `dialogue/<area>.toml`, and `credits.toml`), recursive hot-reload for
    `localization/dialogue/*.toml`, and pure-stdlib `tools/import_localization.py` for importing
    user-supplied regional PS1/PSP discs or PC-port text into deterministic `bof3-locale-<lang>.pk4`
    packs.
  - Reworked Developer, Update, and Mod menus with task-first hierarchy, active preset summary
    pills, `Page` reset badges, search clear (`Ctrl+U`), FPS budget pills, SHA-256 verification
    badges, and grouped store filters.
- **For Developers**
  - Added header-only `ScalingSystem` (`src/sdk/runtime/scaling_system.h`) with flat value types
    (`ScalingContext`, `ScalingPlan`, `ScalingDomain`, `OutcomeKind`, `EnemyScalingDomain`),
    unaliased `economy_curve_mult` and `difficulty_bonus_mult` slots, pure single-pass `double`
    ratios across all `Build*Plan` builders, duplicate-domain guards, and single final
    `ResolveOnce(plan)` rounding.
  - Added `ScopedCopyPass`, `ScopedRenderPass`, and `ScopedComputePass` RAII wrappers in
    `src/engine/platform/video/sdl/internal.h` covering all GPU pass sites across Enhanced and
    embedded `src/engine/platform/classic/` (zero unguarded `SDL_BeginGPU*Pass` calls remain in
    `src/engine/platform/video/`).
  - Added an atomic `SurfaceLifecycleState` FSM (`Active`, `Backgrounded`, `ResumePending`)
    preventing UI-thread Vulkan races, plus dynamic swapchain format rebuild for `TouchOverlay`,
    `UI2dBatcher`, and `OverlayState`.
  - Added `RuntimeLifecycleRegistry` (`GameLoaded`, `SessionReset`, `BattleStart`, `BattleEnd`, and
    `StateRestored` dispatched on save-state restore), `PartyLineupSync` (`FlushAndRebuild`,
    `RebuildFromSaveParty`, `SyncMemberPreservingId`), `OverlayFocusOwner` (`Game`, `Menu`,
    `UpdateBanner`), `OverlayBackendPhase` (`Uninstalled`, `InstalledPendingGpu`, `Ready`),
    `GameplayTurboController` (`kRenderTailVBlanks = 2U`, `kMaxBatchMs = 10`),
    `TickPacingPolicy::IsGameplayTurbo()`, `bof3::QolSystem`, `bof3::HookSystem` with move-only RAII
    (`ScopedHook`, `ScopedHookSlot`, `ScopedHookListener`) and self-maintaining override channels,
    `src/engine/settings/paths.h`, and standalone `src/games/bof3/text_presentation.h`.
  - Added `tools/sim_scaling.cpp` (`3,180,492` scenarios), vectorized Python
    `tools/sim_scaling_py.py` and `tools/sim_full_catalog_py.py` (73 enemies/bosses, 64 spells, 17
    masters, all 8 dragon forms, single-pass `ScalingSystem::Build*Plan` + `ResolveOnce` parity with
    `int_drift = 0` and `float_drift_2dp = 0.000000`), refreshed `SuperBoss` `18k/20k` HP +
    `32767`-cap sweet spots (`Classic 63.85`, `Modern 78.67`, `Challenge++ 66.49`, `Tactical 64.97`,
    `Hardcore 63.50`, `Overdrive 73.00`, SVD `146.31`), pure-stdlib SVG dashboards under
    `docs/assets/`, and `build_info_test` / `runtime_lifecycle_test` / `party_swap_test`.

### Changed

- **For Players**
  - Made `video.area_atmospheres` opt-in (default `false`), kept `monster_level_scaling` off by
    default across all six `GameplayPreset` and six `ScalingPreset` modes so Dragon Tier stays the
    single primary scaling knob, decoupled `always_run` from `fast_run`, kept non-Modern presets
    visually clean with neutral camps and `water_effects` off, and enabled `fast_run` at `125%` with
    `always_run` in `Modern`.
  - Restrained post-processing and lighting ceilings so no effect overpowers original pixel art or
    dark ink linework: union shadow cap `0.40` field / `0.30` battle, additive `baseCap` `0.18`
    field / `0.11` battle, `qualityGain` `1.04`, bloom threshold `0.85` / strength `0.09` (max `1`
    in presets), DoF strength `0.28` / radius `2.0` with foreground protection, vignette corner
    darkening capped at `0.18`, mist `0.065`/`0.04`, depth fog `0.48`, water glint `0.07`, light
    shafts `0.05`, and softer weather/micro-mote particles.
  - Aligned `Settings::battle_occlusion_reveal` default with `LookPreset::Vanilla` (`Off`, keeping
    `Silhouette` on `Enhanced`/`Smooth`/`SteamDeck`/`ModernHd`) and made
    `LookPresetSpec::motion_interpolation` explicit so switching away from `ModernHd` resets it
    cleanly.
  - Recalibrated enemy tier exponents, Dragon Trial scaling (slower Defense growth and post-99
    logarithmic progression), post-99 character HP growth floor, defensive opposed-modifier caps
    (physical `<= 100%`, magic/dragon/drain `<= 112%`), and extra-spawn visual clearance with
    formation-first search and smaller Normal companion fallback.
  - Isolated `loading_turbo` to pure blocking loads (`GameLoadPhase`) with 128-VBlank batches and
    added non-blocking tail-render gameplay turbo so even-multiple fast-forward (`2x`, `4x`, `6x`,
    `8x`, `Uncapped`) keeps 30/20 FPS rendering and input responsive.
- **For Developers**
  - Split `src/games/bof3/hooks.cpp` (1,507L) into `src/games/bof3/hooks/` (`hook_internal.h`,
    `hook_registry.cpp`, `hook_camera.cpp`, `hook_port_bridge.cpp`), split
    `src/games/bof3/cheats/rewards.cpp` (4,462L) into focused subsystems (`rewards_internal.h`,
    `rewards.cpp`, `recovery_system.cpp`, `economy_loot_system.cpp`, `combat_scaling_system.cpp`,
    `encounter_spawn_system.cpp`), moved `src/games/bof3/qol_hud.{h,cpp}` to
    `src/games/bof3/qol/hud.{h,cpp}`, and consolidated 21 single-file unit test executables into 4
    per-layer doctest suites (`features_test`, `platform_test`, `updater_test`, `game_unit_test`)
    without dropping assertions.
  - Enforced the explicit 8-stage `RenderPassPlan` pipeline order across live presentation and
    headless capture, improved HDR handoff so FSR1/upscalers never run twice, gated `ScenePostFmt`
    on `HdrActive()` and `supports_hdr_float`, and hardened Android Vulkan compatibility
    (`RGBA8_UNORM` fallback, Vulkan 1.1 no-anisotropy profile and 1.1-to-1.0 ladder, generic SPIR-V
    safe defaults, SDR/VSync defaults, 4096px target cap, 1x non-MSAA OOM retry, deferred shader
    warming, pipeline invalidation on resume, and embedded `src/engine/platform/classic/` mobile
    parity).
  - Updated `docs/settings.md` against live code (`Monster Level Scaling` default `Off`, `Modern`
    preset `125%` run speed and level scaling `Off`, 9 scaling curves, tiered exponents,
    `4=Adaptive` pack scaling, Dragon Trial `1.10^t` HP / `1.06^t` AP / `1.14^t` EXP, enemy HP/AP
    cap `32767` keeping `65535` sentinels, honest `party_change_anywhere` donor fallback notes, and
    Android `Auto` renderer order), added the missing separator between `[Downloads]` and `[Tools]`
    in `README.md`, and collapsed scattered recovery and Dev Room flags into explicit
    `PostBattleRecoveryState` and `DevRoomStateMachine` enums.
  - Renamed widescreen viewport hooks from `DECOMP_WS_*` to `VIEWPORT_*` (including
    `VIEWPORT_RING_INSET` in `src/games/bof3/port.h`, zero `DECOMP_WS_*` references left), and
    enforced architecture boundaries (`python3 tools/ast-grep/check_boundaries.py` exit `0`) by
    decoupling `src/hosts/enhanced/main.cpp` via `platform::ResolveConfigDir`, replacing raw
    `SDL_Event` in `src/engine/ui/screens/update_prompt.h` with `const platform::HostEvent&`, adding
    `SyncOverlayInputLayer` and `QuerySwapchainFormat`, and removing `EnsureSwapchainPipeline()`
    from `TouchOverlay::OnRender()`.
  - Updated `third_party/bof3-decomp` `enhanced` pin to `80bd55b48f` (including PR `#4065`
    `2850bad722` and PR `#4066`): matching-safe widescreen hooks, `Actor_RockIsCellBlocked`
    UB/bounds fix, `area091`/`area039` live-leader checks, 14 typed `SEAM_HELPER static inline`
    generic primitives + 5 typed facades under `!MATCHING`, and arithmetic/underflow/overflow,
    sentinel, and bounds hardening across battle, shop, EXP, and party routines.

### Fixed

- **For Players**
  - Fixed the update prompt banner stealing keyboard/gamepad input over active gameplay or menus and
    risking accidental `UpdateNow` restarts; added offline reuse of staged updates, staged manifest
    cleanup on `SkipVersion()`, manual re-prompting after **Later**, codepoint-safe UTF-8 summary
    truncation/wrapping, and direct left-click/finger input handling.
  - Fixed cross-save stale runtime state by invoking `Rewards_ResetRuntime()`, `CheatsReset()`,
    `PartyEditorReset()`, `ResetPartySwapState()`, `QolResetTelemetry()` (preserving
    `s_desert_compass_enabled`), and `ClearDevRoomSessionState()` (clearing `s_party_snapshot`) on
    `HOOK_GAME_LOADED` and `ResetGameplay()`.
  - Fixed `Lineup`, `PartyEditorSwapSlot`, and `DevRoomRestorePartySnapshot` party-order desyncs
    (flushing live field HP/AP before rewriting slots, syncing `character_id` and `header.flags`,
    flooring `party_size >= 1`, guarding live battle slots) so Eastern Wyndia Fairy Pond
    (`area091`), rock kicks, and other leader-gated triggers work reliably.
  - Fixed Dragon form AP upkeep subtracting AP twice (preventing `u16` underflow) and running after
    turn-end AP regen instead of before it; AP regen is skipped while mid-revert.
  - Fixed premature post-battle recovery at `HOOK_BATTLE_END` `1`/`3` (deferred until `result == 4`
    after `Battle_GivePartyExp` KO checks and `Battle_WriteBackParty`, guarded against
    `BATTLE_RESULT_DEFEAT`), cleared `party_flags & 0x04` and deferred field status timers, and
    fixed `ApplyFieldStepRegen` (`STATUS_LOW_HP`, `STATUS_KO`, `ResolveSavedCharacterForSlot`).
  - Expanded post-battle recovery to four distinct modes (`Cleanse`, `Revive`, `Revive + Cleanse`,
    `Full Restore`) applied to all active, field, and benched joined party members. Captured
    battle-KO state before retail writeback so `Revive` restores willpower and reverts the KO
    fatigue penalty without removing unrelated ailments, and copied rebuilt stats into saved
    character records before applying recovery.
  - Seeded interactive console sessions (`m_rand_seed` and `xoshiro256++`) from wall and monotonic
    clock entropy on launch so re-entering areas across fresh launches does not repeat the same
    opening random encounters, while keeping replay, recording, headless, vanilla, hardcore, and
    soak runs deterministic.
  - Fixed Issue `#193` on Android by enabling `SDL_OPENGLES ON` inside `BOF3_ANDROID_APP`, reporting
    concrete `SetHostInitError` causes when GPU buffers or pipelines fail, preserving prior Vulkan
    init errors across Auto fallback, retrying OpenGL ES (`opengles2`) if software init fails, and
    guarding the `HardwareGLES` compatibility modal to `__EMSCRIPTEN__`/`__ANDROID__`.
  - Fixed overlay touch bleed-through (`TouchInput::SetSuppressed`, `CSDLInput::SetLayer`), faded
    touch-pad visibility (`TouchPadController::Visible` checking `ExternalInputHidden()`), and
    horizontal `DPad`/face cluster bounds in `ComputeTouchSafePlayRect`.
  - Fixed `kEnemyHpCap` and `kEnemyApCap` overflow by lowering both to `32767` (`INT16_MAX`,
    preserving `65535` infinite sentinels), fixed heal-on-undead double scaling by hoisting
    `HasHealScaled(target)` above `value < 0` in both item and ability paths, and added
    `IsGuaranteedFullHeal` so negative `healing_int_scaling` never shrinks full heals or revives.
  - Fixed absorbed elemental abilities and equipment/item effects (such as Frost Strike vs
    ice-absorb and `Snooze`) being misrouted into heal/triage scaling, gated ally triage off undead
    heal-as-damage, eliminated enemy spell/dragon/`DrainHp`/`DrainAp`/heal double-scaling, and
    replaced single `heal_scaled_in_hook` bool with per-target `heal_scaled_target_mask`.
  - Fixed walk-speed re-entrancy double-step (`s_scaled_walk_depth`), reclassified `Paralyzer`
    (`id=139`) to `CAT_HYBRID_PHYSICAL`, fixed `u8` AP cost overflow (`kApCostCeiling = 255`),
    clamped `ApplyLearnRatePercent` to `[1, 255]`, fixed floor/hazard Dragon Tier scaling and
    `HandleHitChanceHook` magic/healing flags, cleared stale `s_casino_payout_scaled`, added
    `auto_sort.cpp` and `enemy_records[]` upper-bound guards, and added `ApplyCombatRegenDelta`
    underflow guard.
  - Fixed `Port_ResetFieldCamera()` clearing stale `s_last_field_camera_valid`, fixed
    `DevRoomStateMachine::RollbackPending()` on `kDevPendingDeadlineTicks` timeout, fixed Android
    edge-to-edge viewport centering and notch gaps, fixed `SoftwareVideo` background/surface-loss
    recovery (`RecreateRendererAndTexture()` retry on Android without quitting on transient surface
    loss), fixed `TextLayer` vertical centering and drop-shadow alignment, fixed spell critical hit
    feedback cues, and replaced 13 UI toast em dashes and 2 `tools/checkpoints.py` en dashes with
    plain punctuation.
- **For Developers**
  - Fixed `TouchOverlay::OnPrepare`/`OnRender` null guards, added `upscale_compute_pipe_failed`
    latch in `texcache.cpp`, reset `swapchain_acquire_warned` on successful acquire in
    `present.cpp`, removed `SDL_touch.h`/`SDL_FingerID` and raw `SDL_Event` from `update_prompt.h`,
    split `UsesSdlRendererFallback()`/`IsCpuSoftwareRenderer()` in `host.{h,cpp}`, and cleared
    `#ifdef HOOK_*` temporary guards after the `bof3-decomp` pin bump.

## [0.7.2] - 2026-12-23

### Fixed

- **For Developers**
  - Anchored `sim_start` and aligned the fractional motion-alpha tolerance in
    `tests/runtime/engine_test.cpp` so paced-loop high-refresh and Steam Deck tests stay stable
    under ASan runner jitter.
  - Wrapped `std::array` range lookups in `std::span` across `hud_layout.cpp`, `overlay.cpp`,
    `mod_theme.cpp`, `render_overrides.cpp`, and `game_font.cpp` for portable `clang-tidy`
    compliance across libstdc++, libc++, and MSVC STL.
  - Split reinforcement placement, spell-crit helpers, and scaling tests into smaller helpers with
    direct includes, named splitmix constants, and `std::ranges::any_of` in `rewards.cpp` and
    `engine_test_scaling.cpp`.

## [0.7.1] - 2026-12-23

### Fixed

- **For Developers**
  - Removed unused `kMenuOrderScaling` and `kMenuOrderSeventh` constants in
    `src/engine/ui/screens/settings_pages.cpp` that broke Clang, Emscripten, macOS, and Android
    `-Werror` builds.
  - Replaced C++ `nullptr` with `NULL` in `tests/game/message_speed_test.c` for strict C17 GCC
    compilation.

## [0.7.0] - 2026-12-23

### Added

- **For Players**
  - Built the playable `bof3-enhanced` WebAssembly engine (`wasm-web` preset, WebGL2/GLES2 and
    software fallback) with a recursive disc folder picker (`showDirectoryPicker`,
    `webkitdirectory`, and drag-and-drop) and automatic launch (`#150`, `#152`, `#176`, `#177`).
  - Added `cheats.spell_crit_percent` (1.5x damage, INT and opposed-INT scaling, party edge,
    dedicated side-channel RNG, and crit cues; default `10%` on `Modern`, `Story`, `FastGrind`, and
    `Sandbox`, `0%` on `Vanilla` and `Hardcore`) (`#189`).
  - Added multi-device widescreen detection (`platform::DetectWidescreenLayout`) with safe-area
    clamping, PAR support, a deadzone above `4:3`, centered pillarbox fit beyond
    `kMaxWidescreenExtraCols`, and live HiDPI refresh on resize (`#185`, `#187`).
  - Upgraded lighting and post-processing with `SceneDepth` and `SceneDepthMidpoint` MRT targets,
    GTAO and contact shadows, depth-reconstructed normals, wet Fresnel sheen, exponential depth fog,
    Dual Kawase and Karis bloom, Khronos PBR Neutral tonemapping, tunable CAS sharpness, HD-2D
    tilt-shift and bokeh DoF, depth-aware SMAA, and CMAA2 (`#173`).
  - Added `Time & Weather` and `Color & Surfaces` atmosphere resets, HD-2D Diorama, Thunderstorm,
    and Chrysm Sanctum scene presets, seven built-in area atmosphere presets (gated on
    `!vanilla && environment_light`), a master penalty floor (`>= 1`), and faster (`-1`) master
    lesson pace (`#174`, `#189`).
  - Added `video.decoupled_render` to render and present at the frame limit or display refresh rate
    while keeping PS1 simulation speed unchanged (`#151`).
  - Reworked gameplay RNG (`original`, `modern`, `lucky`, `raw_modern`), smart escape/learn pity,
    steal rate scaling, non-linear progression (`scaling_curve`, `max_level` up to `255`), signed
    Dragon Trial (`-5` to `+16`), post-battle recovery and cleanse, and encounter pack-size and
    reinforcement scaling (`#153`, `#170`, `#172`).
  - Added the `game_hq` (`Game HQ`) 2x Scale2x/EPX font choice and drop-in custom TTF/OTF overrides
    with Inter fallback and hot reload, plus an expanded full-game localization system and built-in
    8x12 pixel font.
  - Added Audio Studio DSP options (Gaussian, cubic Hermite, or `sinc8` interpolation; `hardware16`
    or `studio_float32` mastering; Mid/Side `stereo_width`), true HDR swapchain output (scRGB/HDR10
    PQ with SDR fallback), behind-occluder battle reveal, super-ultrawide presets (`32_10`, `32_9`),
    optional 60fps opening movie pack discovery, and a connected 3x3 VR hall Dev Room.
  - Added a Vulkan-first Android launcher with branded splash screens, HD emblem header, edition and
    status pills, ripple and focus-ring buttons, larger touch targets, and universal SAF disc import
    (folders, CUE+BIN, `.iso`/`.img`/`.bin`/`.bfs`, and guarded ZIP archives) (`#164`, `#175`).
  - Added boot-time mod catalog refresh and a unified Browse/Installed Mods UI (`#146`, `#148`).
- **For Modders**
  - Added rich ABI v2 `FeedbackEvent` metadata, multi-phase `HapticEnvelope` TOML profiles,
    elemental Radiance Cascades lighting impulses, `events.on/off`, `haptics.play`,
    `lighting.pulse`, and `render.*` Luau APIs with companion PBR texture namespaces
    (`media/normals/`, `media/orm/`, `media/emissive/`), unified `schema = 1` manifests/profiles,
    and the unblocked Enhanced Scripting SDK.
  - Added `tools/l10n_tool.py` and live localization hot-reload.
- **For Developers**
  - Added the negotiated Vulkan profile ladder (Vulkan 1.3 down to 1.0 baseline) with depth clipping
    and startup API/feature logging (`#180`, `#183`).
  - Added the `static-web-server` container image (`tools/web.Dockerfile`, `make wasm-web-image`,
    and GHCR workflow) with `python3-yaml` installed.
  - Added exact 8-bucket PS1 ordering-table Z-layer tracking (`Backdrop` through `TopFade`) with
    isolated `RGBA16F` per-page compositing, SOA weather/particle subsystem, and Developer Mode
    tooling (`--dev-mode`: Profiler HUD `F10`, Developer Inspector `F11`, Console, `layer` command,
    `docs/developer-mode.md`).

### Changed

- **For Players**
  - Updated `GameplayPreset::Modern` defaults (`max_level = 255`, six scaling sliders at `125%`,
    `monster_level_scaling = Close (-1)`, `leveling_speed = 150%`, `message_speed = 2`,
    `always_run = true`, `always_sort = true`, `master_learn_all = true`, `fast_run = false` at
    `100%`, `vibration_strength = 75%`; `0%` on `Vanilla`) (`#186`, `#189`).
  - Lowered enemy and boss scaling exponents by 10% (regular `1.17 / 0.95 / 0.97 / 0.58 / 0.81`,
    boss `1.30 / 1.04 / 1.04 / 0.65 / 0.90`; EXP `2.00` and Zenny `1.60` unchanged) and raised AP
    regen slightly (`kTurnRegenApBaseBp` `150U` to `225U`, `kFieldRegenBaseApRate` `15U` to `20U`,
    `kFieldRegenBaseApFlat` `400U` to `550U`) (`#189`).
  - Kept **Crisp HD**, **2D HD**, and **2D HD+** clean (`environment_light = false`,
    `ambient_particles = 0`), defaulted Field Step Regen to Light (50%), reorganized the overlay
    into six tabs (`Play`, `Gameplay`, `Display`, `Audio`, `Controls`, `System`), expanded
    lighting/AO to five levels (`off` to `ultra`) and FX to four levels (`off` to `strong`), and
    improved battle reveal outlines with colorblind-friendly palettes (`#168`, `#170`, `#178`,
    `#186`).
  - Regenerated Steam, Windows `.ico`, macOS `.icns`, and Android raster/adaptive/splash artwork
    from HD masters.
- **For Developers**
  - Replaced the Android Java disc and theme stack with a C++23 disc core, C11 ABI, thin JNI bridge,
    and Material XML layouts via `aapt2 link --java` (`#179`, `#182`).
  - Replaced scattered turbo skip booleans with `HostSkipState` (`#187`), quarantined SDL3 GPU
    backend files under `src/engine/platform/video/sdl/`, added indexed `quad_geometry.h` particles
    (33.3% less vertex upload), upgraded `core::TaskPool` to Chase-Lev work stealing, added SIMD SPU
    reverb dispatch, consolidated `tools/build_shaders.py` and `tools/doctor.cmake`, improved Motion
    Smoothing (`SE(3)` SLERP and VRR pacing), upgraded PGXP, polished the virtual touch gamepad, and
    split monolithic test suites (`#145`, `#156`, `#181`).
  - Bumped `third_party/bof3-decomp` through `e8824ebd91` (`#4056`, `#4060`, `#4061`) for
    widescreen/rotated cell packet storage, wider cull margins, extended outer terrain rings, and
    dual-buffer `Area_CellUpload` (`#188`).

### Fixed

- **For Players**
  - Fixed black semi-transparent effects, textured subtractive (`ABR=2`) overlays inside `GameUI`
    and `TopFade`, rotating camera gaps/stutter/effect detachment, and frozen frames during
    multi-VBlank Turbo/fast-forward (`#187`, `#188`).
  - Fixed camp darkness and fireflies forcing on when `environment_light = false` (`#189`).
  - Fixed reinforcement enemy spawn overlap using exact retail placement and reach clearance without
    force-spawning (`#189`).
  - Stabilized Steam Deck FPS, smooth/fluid interpolation, fast-forward pacing, night spell
    lighting, ultrawide cull margins (`Port_RingInset` 128 px), wide backdrop wing strips, battle
    behind-occluder reveals, collapsible menu reset UX, camera `yaw`/`roll`, widescreen rotation
    edges, Pocket Guide input bleed, touch gamepad init, and Android lifecycle recovery (`#149`,
    `#155`, `#157` through `#161`, `#163`, `#169`, `#171`, `#173`).
- **For Developers**
  - Fixed static `md4c` linking, Windows/macOS/Android/Linux ARM64 compiler errors, release CI
    deduplication, and full-tree `clang-tidy 20.1.0` and `ruff` diagnostics (`#155`, `#157` through
    `#161`, `#163`).

### Removed

- **For Players**
  - Removed desktop and Android OpenGL ES fallback modes and Android manifest `glEsVersion`
    declarations while preserving the browser WebGL2/GLES2 path (`#175`, `#180`).

## [0.6.4] - 2026-12-21

### Added

- Android **arm64-v8a** and **x86_64** APKs are now built and published with every release.
- An expandable **Dev Room** overlay (requires Developer Mode) with cozy, room-scoped halls
  (Control, World, Bestiary, Inventory and Training) covering live battle, actor, sprite, flag,
  asset and diagnostics edits, party and inventory actions, and registered mod extensions.
- A physical Dev Room reachable from any world map through a visible entrance beside the party's
  arrival point: a five-hall VR training room whose station pads open each hall, with mod-registered
  stations; stepping off and back onto the hub pad returns to the exact map position.
- The Dev Room ignores assist locks and mod extension providers, rows and physical stations are
  unbounded; standard item stacks are given up to 255 and enemy HP edits reach 65,535.
- **Leveling Speed** (`cheats.rewards.leveling_speed`, 50%-300%, default 150%; 100% is retail) is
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
  grid, hero and logo). Fast Run speed is configurable from 100%-200% (default 150%) and adjustable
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

- **For Modders: Selectable 4x texture packs**: a `mods/` pack can set `textures = true` and ship
  labeled `media/render/<width>x<height>-<fnv64>.png` overrides (optionally with a `profile`), with
  live enable/disable toggling. `--dump-textures` now writes `.json` metadata beside each capture.
- **For Players: Display pacing and presets**
  - Canonical nested settings schema (`schema_version = 2`) with `[display.*]`, `[audio.*]`,
    `[gameplay.*]`, `[cheats.*]`, `[controls.*]`, `[system.*]`, `[saves]`, `[mods]` and `[disc]`
    sections. Only canonical schema version 2 keys are accepted; an unreadable or invalid settings
    file is atomically replaced with generated canonical defaults, and invalid mod profiles are
    rejected without changing the pack.
  - Simplified Look Presets: **Vanilla**, **Enhanced**, **Smooth**, **Steam Deck**, **Modern HD**
    (4x rendering) and **Custom**. Only canonical preset names are accepted.
  - **VSync** choice (`auto`, `off`, `on`) and **Frame Limit** (`vsync`, `adaptive`, `30`-`240`,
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

- **For Players: Click-to-play setup and updates**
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
- **For Players: Dynamic UI and organization**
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
- **For Players: Audio, visuals and benchmarking**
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

- **For Players: Video & GPU**: present at the display's rate and offer Adaptive VSync; coalesce GPU
  idle waits, keep post pipelines warm and use O(1) LRU texcache eviction; cache FontAtlas advances,
  upload dirty sub-rects, O(L) FitText and reuse backend scratch.
- **For Players: Visuals & Lighting**: redesigned linear-space GI/AO, world-anchored weather, Oklab
  day/night and curated presets; polish GI/shadows, hybrid textures, weather, motion and pacing.
- **For Players: Quality of life & Pocket Guide**: QoL suite, Pocket Guide, level-lock/steal fixes
  and overlay-UX polish.
- **For Developers: PhysFS VFS & logging**: PhysFS AssetSource VFS, image decode seam, spdlog
  backend, `--game-module` and `--allow-native-mods`.
- **For Developers: IoC/mod API**: IoC hook ABI, strict Luau SDK and resilience hardening; hardened
  Luau storage/trampoline paths; callback allowlists, IRQ masks and resident pointer validation.
- **For Developers: Loading, cache & rewind**: loading turbo-step, bounded LRU caches, UI scratch
  arena and async LZ4 rewind; hardened async rewind ring buffer, fixed rewind UI/HUD/routing and
  added fuzz tests.
- **For Developers: Android & platforms**: decomp unblock seams, platform/null backend isolation,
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

- **For Players: Opt-in GitHub Mod Store**: Browse, install, update, and remove official `bof3-mods`
  `.pk4` packs directly from **Gameplay → Mods → Browse Official Mods (GitHub)** with zero network
  traffic on startup, strict HTTPS/host allowlist, and exact byte-size, SHA-256, and PK4 manifest
  verification.
- **For Players: Cheats, Party Editor & Widescreen**: Added **Never Lose Fishing Lure**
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

- **For Players: Performance & Platforms**: Startup-dispatched SIMD software rendering
  (AVX-512BW/AVX2/SSE4.1/SSE2/NEON/Scalar), specialized rasterizer loops, and a **Performance**
  preset with hardware auto-detection deliver up to 3.46x-4.32x faster low-end performance (plus 144
  Hz / mismatched-refresh VSync pacing and Gamescope/SteamOS modal safety). Added 32-bit Windows x86
  MSVC support alongside Linux x64 and Windows x64, plus on-screen touch controls from
  `TouchPadController`.
- **For Players: Visuals, Lighting & Resolution**: Monitor-native **Auto** defaults for Rendering
  Resolution, Window Resolution (enumerating monitor modes and standard aspect ratios), Aspect
  Ratio, Widescreen, and optional HD Opening playback (keeping `--vanilla` strictly 1x / 4:3). Added
  opt-in **Radiance Cascades GI**, soft shadows, and outdoor lighting (OFF by default on Original),
  compiled-in **Rewind** (runtime OFF by default) and **AMD FSR 1**, GPU upscalers (OmniScale,
  8x/16x texture scaling) with subpixel geometry precision (`video.precise_geometry`), automatic
  software fallback when Vulkan is unavailable, and auto-mounted local `pl_mpeg` 60 fps MPEG-1
  opening packs from `mods/`.
- **For Players: UI & Title Parity**: Native PSX two-pass `GFX_LAYER_UI` **Settings** title choice
  matching New Game and Continue across fade-in, focus, circular wrap-around, SFX, and fade-out.
  Unified explicit **Select-to-Edit** navigation across all tabs, subviews, Party Editor, and mod
  settings (Confirm enters edit mode, Back reverts, browse Left/Right never mutates values), with
  unclipped footer layout.
- **For Players: Gameplay & Quality of Life**: Per-ability escalating Examine learn pity, 4-attempt
  escalating Steal pity persisting across battles with per-slot reset, persistent **Always Sort**
  (`qol.always_sort`), per-character **Level Lock** (`cheats.level_lock`), **Free Skill Notes**
  (`cheats.free_skill_notes`), **Fish Multiplier** (`cheats.fish_multiplier`), Master Learn All and
  Master Ready alerts, Party Editor **Reset to Defaults** (preserving Skill Notes capacity and
  returning gear to the bag), Gameplay menu grouped into **Game Fixes**, **Quality of Life**, and
  **Cheats**, hold **L3** to fast-forward independently of **Tab**, 100x reward multiplier cap,
  fast-run toggle, and QoL info panel.
- **For Players: Save & Recovery**: **Play → Save to Card** (and its radial action) settles walking,
  transitions, and open field menus automatically, and during battles, cutscenes, shops, or on the
  world map writes an immediate suspend backup and queues the card save for the next safe field
  frame. Automatic crash backups recover cleanly after unexpected exits, and next-launch sanitized
  `<bundle>.share.zip` crash bundles exclude saves, memory cards, snapshots, and private paths.
- **For Modders: Mod API v1 & Luau Scripting**: Isolated Luau 0.750 v1 packs with named game
  records, multi-file scripts, live settings, custom menu buttons, HUD drawing, development reload,
  load-stage hook registration, callback snapshotting, SHA-256 consent keys, verified local
  texture/sound/text replacement packs (`--asset-pack`), unified `*.pk4` discovery, and 7 gameplay
  script packs ported to Mod API v1 in `bof3-mods`. See the [mod API](docs/mod-api.md).
- **For Developers: Architecture & Dependencies**: Retail game code loads as a separate shared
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
  hang watchdog ([docs/testing.md](docs/testing.md)).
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
[0.10.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.9.0...v0.10.0
[0.10.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.10.0...v0.10.1
[0.11.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.10.1...v0.11.0
[0.11.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.11.0...v0.11.1
[0.12.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.11.1...v0.12.0
[0.13.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.12.0...v0.13.0
[0.14.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.13.0...v0.14.0
[0.14.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.14.0...v0.14.1
[0.15.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.14.1...v0.15.0
[0.15.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.15.0...v0.15.1
[0.15.2]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.15.1...v0.15.2
[0.15.3]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.15.2...v0.15.3
[0.16.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.15.3...v0.16.0
[0.17.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.16.0...v0.17.0
[0.17.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.17.0...v0.17.1
[0.18.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.17.1...v0.18.0
[0.2.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.1.1...v0.2.0
[0.2.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.2.0...v0.2.1
[0.2.2]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.2.1...v0.2.2
[0.3.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.2.2...v0.3.0
[0.5.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.3.0...v0.5.0
[0.6.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.5.0...v0.6.0
[0.6.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.6.0...v0.6.1
[0.6.4]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.6.1...v0.6.4
[0.7.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.6.4...v0.7.0
[0.7.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.7.0...v0.7.1
[0.7.2]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.7.1...v0.7.2
[0.8.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.7.2...v0.8.0
[0.8.1]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.0...v0.8.1
[0.8.2]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.1...v0.8.2
[0.8.3]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.2...v0.8.3
[0.8.4]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.3...v0.8.4
[0.8.5]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.4...v0.8.5
[0.8.6]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.5...v0.8.6
[0.8.7]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.6...v0.8.7
[0.8.8]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.7...v0.8.8
[0.8.9]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.8...v0.8.9
[0.9.0]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.8.9...v0.9.0
[unreleased]: https://github.com/raulcorreia7/bof3-enhanced/compare/v0.18.0...HEAD
