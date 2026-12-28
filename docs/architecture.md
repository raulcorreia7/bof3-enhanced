# Architecture

Classic and Enhanced share the native game and PS1 machine. Classic supplies a small desktop host.
Enhanced adds session policy, the settings overlay, and optional services through `bof3_engine`. See
[Building](building.md) for a runnable configuration and [Porting and parity](porting.md) for
platform changes.

Run `make check-boundaries` with ast-grep to compare direct includes and foreign names in C, C++ and
headers with `tools/ast-grep/boundaries/baseline.txt`. Remove resolved references from the baseline
in the same change. A suffix such as `*3` counts occurrences in one file.

## Layer graph and public surface

The arrows show downward build dependencies (read each arrow as "depends on"). `arch_rules.txt`
enforces directory-level layer contracts via `ripwire . --arch=arch_rules.txt` (`violations=0`), and
`make check-boundaries` enforces `tools/ast-grep/boundaries/baseline.txt`, the seven canonical
directory-owned namespaces, zero `<SDL3/*>` includes outside `src/engine/platform/` and
`src/hosts/enhanced/main.cpp`, and zero `using namespace` directives in `.h`/`.hpp` headers.

```mermaid
flowchart TD
    L9["Layer 9: Apps and Launcher (bof3-enhanced, bof3-launcher, headless)"]
    L8["Layer 8: Game DSO (src/games/bof3/, bof3-decomp)"]
    L7["Layer 7: UI Screens and Session (ui_screens, app_session)"]
    L6["Layer 6: Features, Rewind, and Modding (features, rewind, modding, achievements)"]
    L5["Layer 5: Engine Framework (settings, engine_core, ui_toolkit)"]
    L4["Layer 4: Runtime Host (machine, save store, overlay registry)"]
    L3["Layer 3: Platform HAL and Backends (platform_api, host_io, video_sdl)"]
    L2["Layer 2: Virtual Console (psx, psyq_compat)"]
    L1["Layer 1: Base and OS HAL (core, os_*, log_core.h, memory_view.h, snapshot_codec)"]
    L0["Layer 0: Public ABI Contracts (src/sdk/hooks, src/sdk/mod, src/sdk/runtime)"]

    L9 --> L7
    L9 --> L5
    L9 --> L3
    L9 --> L1
    L8 --> L4
    L8 --> L2
    L8 --> L1
    L8 --> L0
    L7 --> L6
    L7 --> L5
    L7 --> L4
    L7 --> L3
    L6 --> L5
    L6 --> L4
    L6 --> L3
    L6 --> L0
    L5 --> L4
    L5 --> L3
    L5 --> L2
    L5 --> L1
    L5 --> L0
    L4 --> L2
    L4 --> L1
    L4 --> L0
    L3 --> L2
    L3 --> L1
    L3 --> L0
    L2 --> L1
    L1 --> L0
```

| If you are changing...                    | Start here                                                                                                                                                                                                     |
| ----------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Boot, session policy, or `EngineServices` | [`src/hosts/enhanced`](../src/hosts/enhanced), starting at `runtime::GameMain`                                                                                                                                 |
| Platform HAL contracts (`platform_api`)   | [`src/engine/platform/api`](../src/engine/platform/api) (`IHostVideo`, `IUi2dRenderer`, `IWindowHost`, `ILauncherWindow`, `IHostOs`)                                                                           |
| Settings domains or `ISettingsRegistry`   | [`src/engine/settings`](../src/engine/settings) (`cli_options.h`, `video_settings.h`, `audio_settings.h`, `gameplay_settings.h`, `ui_settings.h`, `mod_settings.h`, `debug_settings.h`, `settings_registry.h`) |
| Menu contracts, navigation, or rendering  | [`src/engine/ui/menu/menu_contracts.h`](../src/engine/ui/menu/menu_contracts.h), [Overlay](overlay.md), then [`src/engine/ui`](../src/engine/ui)                                                               |
| Saves, snapshots, or loaded game images   | [`src/engine/runtime`](../src/engine/runtime), [`src/engine/core/snapshot_codec.h`](../src/engine/core/snapshot_codec.h), and [`src/compat/psx`](../src/compat/psx)                                            |
| Game callbacks and shared ABI types       | [`src/games/bof3`](../src/games/bof3) and [`src/sdk`](../src/sdk)                                                                                                                                              |
| Optional runtime data overrides           | [`data/`](../data) and [`src/engine/data/data_loaders.h`](../src/engine/data/data_loaders.h)                                                                                                                   |

### Key architectural contracts

- **`platform_api` (`src/engine/platform/api/`)**: pure zero-SDL3 `INTERFACE` target defining opaque
  handles, shared video enums/POD types (`video_types.h`), engine-owned `HostEvent`, `IHostVideo`,
  `IUi2dRenderer`, `IWindowHost`, `ILauncherWindow`, `IHostOs`, and backend factories
  (`CreateVideoBackend`, `CreateAudioBackend`, `CreateInputBackend`, `CreateWindowHost`,
  `CreateLauncherWindow`). Upper layers (`src/engine/`, `src/engine/`, `src/engine/ui/`,
  `src/hosts/launcher/`) have zero `<SDL3/*>` includes, and `src/engine/settings/video_settings.h`
  plus `src/engine/ui/screens/views.h` depend only on `platform/api/video_types.h` rather than
  concrete `platform/video/video.h`.
- **Deep-module private-header locks & shift-left size ratchet**: `arch_rules.txt` permanently
  forbids cross-module includes of private internal headers (`src/engine/ui/screens/internal.h`,
  `src/engine/modding/script/detail/*`, `src/engine/platform/video/sdl/internal.h`,
  `src/engine/settings/settings_detail.h`, `src/games/bof3/hooks/hook_internal.h`). In addition,
  `tools/ast-grep/check_boundaries.py` enforces a shrink-only LOC budget (`<= 800` LOC for headers,
  `<= 2,000` LOC for source TUs, with existing oversized files ratcheted in `FILE_SIZE_BASELINE`) on
  every `make check-boundaries` run.
- **Domain settings + `ISettingsRegistry` (`src/engine/settings/`)**: `options.h` composes seven
  focused domain headers (`cli_options.h`, `video_settings.h`, `audio_settings.h`,
  `gameplay_settings.h`, `ui_settings.h`, `mod_settings.h`, `debug_settings.h`) while keeping flat
  `Settings` field access and saved `bof3.toml` keys backward compatible. `ISettingsRegistry`
  (`settings_registry.h`) provides schema lookup, dynamic registration, and change subscription.
- **Memory view (`src/engine/core/memory/memory_view.h`)**: pure `core::IMemoryView` lets
  `achievements` read guest RAM without including `console/bus/` internals.
- **Menu contracts (`src/engine/ui/menu/menu_contracts.h`)**: pure `IMenuHost` and
  `IMenuContributor` interfaces keep contributors free of `options.h`, `settings_table.h`,
  `OverlayState`, and SDL3.
- **Subsystem composition (`src/hosts/enhanced/engine_services.h`)**: `EngineServices` and
  `ISubsystem` organize session initialization, settings notifications, and shutdown hooks.
- **Game/engine separation and hot-reloadable modules**: `src/games/bof3/CMakeLists.txt` owns
  `bof3_define_shared_game_module` (`game.so` / `game.dll`), keeping `src/hosts/enhanced/` free of
  game-archive sources. Generic shadow-copy loading lives in `src/sdk/runtime/module_abi.h` and
  `src/engine/runtime/dynamic_module.{h,cpp}` (`DynamicLibrary` and
  `DynamicModuleSlot<HostT, DescT>`), supporting both static fallback (`CreateStatic`) and live
  fail-safe reload (`LoadReloadCandidate` plus `SwapActive`). When `BOF3_HOT_RELOAD_MODULES=ON`
  (enabled by default in `linux-dev`), `ui_overlay.so` (`src/engine/ui/screens/ui_module_abi.h`) and
  `tex_upscale.so` (`src/engine/platform/video/upscaler_module_abi.h`) also build as hot-reloadable
  shared modules watched by `HotReloadManager`.
- **Virtual-Memory Arena (`VirtualArena` / `ScopedScratch`)**: `src/engine/core/memory/` provides a
  reserve-and-commit `VirtualArena` alongside RAII `ScopedScratch` (`scratch_arena.h`) for
  zero-fragmentation transient allocations across frame ticks, snapshots, and UI overlays.
- **Unified SIMD dispatch (`src/engine/core/math/simd_dispatch.h`)**: runtime CPU feature detection
  via `core::CpuFeatures()` and `core::CpuFeaturesGeneration()` (`src/engine/platform/os/cpu.h`)
  dispatches hot kernels (SPU reverb, VRAM RGB5551/RGBA8888 conversion, MPEG-1 YCbCr 4:2:0 decode,
  PSX texture decode) while keeping release objects free of `x86 ISA needed` notes above baseline
  `x86-64`.
- **Scene phase and HUD visibility (`ScenePhase` / `HudVisibilityContext`)**: an explicit
  `ScenePhase` state and `HudVisibilityContext` govern HUD and overlay visibility across boot,
  title, FMV, field, battle, and menu transitions so HUD elements, widescreen margins, and overlay
  layers stay synchronized without ad-hoc boolean flags.
- **External data tables (`data/data_*.toml`)**: static compiled-in data tables use a `data_`
  filename prefix (`src/games/bof3/dev/data_dev_room.inc`,
  `src/games/bof3/formulas/data_encounter_tiers.h`, `src/engine/ui/toolkit/data_fonts.cpp`). At
  startup, `runtime::LoadEncounterTierOverrides` and `runtime::LoadMechanicCatalogOverrides`
  (`src/engine/data/data_loaders.{h,cpp}`) read optional `data/data_encounter_tiers.toml`,
  `data/data_mechanic_catalog.toml`, and `data/data_scaling.toml` files via `toml++` and
  `scaling_toml`. If a file is missing or malformed, the loader falls back silently to the
  compiled-in defaults so single-binary, Android, WASM, and Classic builds need no external files.

**Game code and namespace rules:** `third_party/bof3-decomp` is read-only and compiles unmodified
with `-DTARGET_PSX=0` against `src/compat/psx/psyq/` (`psyq_compat`). Code uses hierarchical nested
namespaces of the form `<root>::<domain>[::<leaf>]` under the seven canonical root namespaces
(`core` with `core::memory`, `core::cache`, and `core::jobs`, `platform` with `memory`, `gfx`,
`audio`, `input`, `net`, and `media`, `psx`, `runtime` with `runtime::data`, `ui`, `modding`, and
`bof3`), enforced per directory by `check_boundaries.py`. Headers (`.h` and `.hpp`) must not contain
`using namespace` directives. Optional features register in one table (`src/engine/registry.*`)
backed by one settings table (`src/engine/settings/settings_table.cpp`), stay off by default and
under `--vanilla`, and remain dormant while disabled. See
[Feature modules](classic.md#feature-modules) for the configuration rules.

The enhanced app attaches optional services to `runtime::Game` before calling `runtime::GameMain`.
The `runtime::Gameplay` table in `runtime/gameplay.h` holds one callback per feature, a position
reader for scripted input and a reset callback. `game/cheats/gameplay.cpp` translates each cheat
update into native calls. Under `--vanilla`, the engine leaves the cheat and message speed callbacks
unbound. Position reads and reset remain available when linked.

## Directory layout (Classic + Enhanced)

Classic and Enhanced share the same `src/` skeleton (`src/hosts/classic/` lives only in
`bof3-classic`); Enhanced adds upper-layer engine services, features, UI, external data tables, and
game-module extensions:

| Directory                                                                                  | Layer       | Namespace                    | Owns                                                                                                                              |
| ------------------------------------------------------------------------------------------ | ----------- | ---------------------------- | --------------------------------------------------------------------------------------------------------------------------------- |
| `src/sdk/{hooks,mod,runtime}/`                                                             | Public ABI  | `runtime`                    | Versioned host-to-game, hook, and mod-v1 contracts                                                                                |
| `src/engine/core/{fs,jobs,json,log,math,memory,os,text}/`                                  | Base / OS   | `core`                       | `VirtualArena`/`ScopedScratch`, jobs, JSON, files, logging, `simd_dispatch.h`, math, snapshot codec, text, OS wrappers            |
| `src/compat/psx/{bus,cdrom,gpu,kernel,psyq,spu}/`                                          | PS1 Console | `psx`                        | PS1 hardware devices (including `cdrom/xa_decoder`), PsyQ compat headers, headless video sink                                     |
| `src/engine/platform/{android,api,audio,input,net,video,window}/`                          | Platform    | `platform`                   | SDL3 GPU/audio/input/touch/MPEG-1/window, HAL interfaces, networking, and shared-library loader                                   |
| `src/engine/scaling/{include/scaling,src}/`                                                | Scaling     | `scaling`                    | Standalone C++23 scaling formulas, config, director FSM, and TOML codec (`scaling_toml`)                                          |
| `src/engine/runtime/{diagnostics,saves}/`                                                  | Runtime     | `runtime`                    | Machine, overlay registry, game module loader, save store, and diagnostics                                                        |
| `src/engine/{assets,data,dev,diagnostics,feedback,input,media,saves,settings}/`            | Engine      | `runtime`                    | Asset VFS/cache/loading turbo, TOML data loaders, HUD layout (`ScenePhase`/`HudVisibilityContext`), localization, input, settings |
| `src/engine/{achievements,cheats,mods,rewind}/`                                            | Features    | `runtime`, `modding`, `core` | Optional Enhanced host services (`rewind` depends only on `core`/`platform`; `mods/script` is STL-only)                           |
| `src/engine/ui/{menu,screens,toolkit}/`                                                    | UI          | `ui`                         | 2D UI toolkit, fonts, menu contracts, and overlay screens                                                                         |
| `src/games/bof3/{cheats,dev,feedback,field,formulas,hooks,mods,party,qol,sim,text,title}/` | Game Module | `bof3`                       | All game-specific native code (`game.so` / `game.dll`), cohesive subsystems, and Decomp glue                                      |
| `src/hosts/enhanced/`, `src/hosts/launcher/`                                               | Apps        | `runtime`                    | `bof3-enhanced`, `bof3-launcher`, and `bof3-classic-headless` (`src/hosts/headless.cpp`)                                          |
| `data/`                                                                                    | Data        | n/a                          | Optional `data_*.toml` runtime overrides (`data_encounter_tiers.toml`, `data_mechanic_catalog.toml`, `data_scaling.toml`)         |
| `tests/<layer>/`                                                                           | Tests       | mirrors                      | Unit, conformance, ABI, and route tests (`src/` stays production-only)                                                            |

## Loading, caching, and async scratch

`src/engine/` accelerates non-realtime loading without altering VBlank, CD callback, or RNG order:
`LoadingTurboController` (`assets/perf_loading.h`) batches up to 16 VBlanks/tick during data-only
reads (`CdlModeRT` clear), `BoundedByteLruCache` (`assets/asset_cache.h`, 16 MiB / 256 entries)
caches EMI/LZ77 payloads with background `DiskWorker` prefetch, `TextureDecodeCache`
(`media/texture_decode_cache.h`, 32 MiB) decodes mod PNGs off-thread, `ui::Backend` uses a per-frame
64 KiB `HeapArena` plus flat generational texture storage, and `RewindBuffer` supports bounded async
LZ4 compression (2-slot drop-oldest queue, thread-private `HeapArena`, flushed before any
read/pop/clear). `PerfRuntimePolicy::Resolve` forces all four settings (`gameplay.loading_turbo`,
`gameplay.asset_cache`, `gameplay.async_texture_decode`, `gameplay.async_rewind`; only
`loading_turbo` defaults to `false`) to `false` under `--vanilla`, scripted input, soak, digest,
screenshot, or headless runs.

## Five journeys

### 1. Boot to first frame

```mermaid
sequenceDiagram
    participant App as app/enhanced/main.cpp
    participant Engine as app/enhanced/game_main.cpp + session_boot.cpp
    participant Mach as runtime::Machine
    participant Game as game/game.cpp
    participant Kernel as console/kernel/kernel.cpp
    App->>Engine: runtime::GameMain(argc, argv, runtime::Game)
    Engine->>Engine: ParseOptions -> OpenDisc(IDiscSource)
    Engine->>Mach: runtime::Machine::Create(disc, game, platform::Sdl3VideoBackend)
    Mach->>Game: game.on_boot(disc, overlays) -> InstallEmiLoader
    Mach->>Kernel: psx::AttachDisc + StartGame(RunGameTrampoline)
    Engine->>Engine: PrepareToRun -> InitHostPlatform + RegisterAndEnableFeatures
    Engine->>Mach: EngineApplication::Tick (session_loop.cpp) -> RunVBlank
```

- **Functions crossed:** `main` -> `bof3::EnhancedGame` -> `runtime::GameMain` -> `RunSession` ->
  `OpenDisc` (`psx::LocateDisc`, `psx::VerifyDisc`) -> `CreateOrResetMachine` ->
  `runtime::Machine::Create` -> `bof3::OnBoot` (`BindDefaultArenas`, `RegisterBssSlab`,
  `RegisterResidentRegion`, `InstallEmiLoader`) -> `psx::AttachDisc` ->
  `psx::StartGame(RunGameTrampoline)` -> `PrepareToRun` (`platform::InitHostPlatform`,
  `RegisterAndEnableFeatures`, `InstallWindowedServices`) -> `RunGameLoop` ->
  `EngineApplication::Run` (`bof3-classic` takes the shorter `bof3::RunApp` ->
  `runtime::Machine::Create` -> `RunPaced` path with no `engine` layer).
- **Interfaces crossed:** `psx::IDiscSource` (CUE image or `OpenExtractedTree`), `psx::IVideo`
  (`platform::Sdl3VideoBackend`), `runtime::ISaveSlotCodec`, `runtime::IUISkinProvider`,
  `runtime::ISimSetup`, `runtime::IFeature`.
- **Copies:** Disc boot sectors read into `std::vector<uint8_t>` during verification; `bof3::OnBoot`
  binds static PS1 arena and BSS slabs by raw pointer (zero copy).
- **Ownership:** `RunSession` owns `std::unique_ptr<psx::IDiscSource>` and `Session` (which owns
  `std::unique_ptr<runtime::Machine>`, `SessionObserver`, `SpuLogger`, and
  `platform::DigestLogger`); `runtime::Machine` owns `psx::Console`, `runtime::OverlayRegistry`, and
  the `minicoro` game coroutine, and binds itself as active `Console`/`IVideo` for its lifetime.

### 2. One VBlank (`input -> machine step -> audio -> present`)

```mermaid
flowchart TD
    Poll["Poll host input"] --> FeatIn["Apply feature input hooks"]
    FeatIn --> Step["RunVBlank: resume game to VSync"]
    Step --> Hw["Deliver CD sectors, run kernel events, mix audio"]
    Hw --> Audio["Push audio into the SDL ring buffer"]
    Audio --> Pres["Present the frame and overlay"]
```

- **Functions crossed:** `EngineApplication::Tick` -> `IHost::PlanTicks`
  (`platform::PollHostEvents`, `SdlInputController::PollRouter`, `platform::PacedLoop::BeginTick`)
  -> `EngineApplication::StepVBlanks` -> `IHost::PollInput` -> `features.OnInputAll` ->
  `features.OnVBlankAll(before)` -> `runtime::Machine::RunVBlank` (`SetPads`,
  `psx::RefreshPadBuffers`, `psx::ResumeGame` -> game C runs to `VSync` -> `psx::YieldAtVSync`,
  `psx::DeliverCdSectors`, `psx::RunKernelVBlank`, `psx::PumpAudioVBlank`, `psx::ConsumeOneVBlank`)
  -> `platform::AudioOut::PushVBlank` -> `ObserveVBlank` -> `features.OnVBlankAll(after)` ->
  `IHost::Present` (`platform::PacedLoop::EndTick` -> GPU submit,
  `platform::IOverlayHooks::OnPrepare`/`OnRender`, swapchain present) -> `IHost::AfterTick`
  (`OverlayController::AfterVBlank`).
- **Interfaces crossed:** `IHost` (`WindowHost`/`HeadlessHost`), `IInput`, `IFeature`, `IVideo`,
  `platform::IOverlayHooks`, `platform::IEventListener`.
- **Copies:** `PumpAudioVBlank` fills `Machine::m_audio` (`std::vector<int16_t>`, 735 stereo
  frames/VBlank); `AudioOut::PushVBlank` copies into `AudioRingResampler`'s lock-free ring, which
  the SDL audio pull thread resamples into the SDL3 audio stream.
- **Ownership:** `Machine` retains ownership of `m_audio` and exposes a non-owning `std::span` to
  `AudioOut` and `AudioRecorder`; `Sdl3VideoBackend` owns VRAM and swapchain textures on the main
  thread.

### 3. Overlay open and a setting change

- **Functions crossed:** Hotkey or `L3+R3` in `SdlInputController::PollRouter` ->
  `OverlayController::AfterVBlank` -> `overlay_detail::HandleHotkeys` -> `OpenMenuOnTab` ->
  `SetMode(OverlayMode::MainMenu)` (switches `IInput::SetLayer(InputLayer::Overlay)`, pauses game
  audio via `SyncEffectiveAudio`, pauses stepping via `OverlayController::IsPaused`) -> GPU frame
  invokes `OverlayBridge::OnFrame` -> `OnOverlayFrame` -> `DrawActiveOverlayLayers` ->
  `DrawMainMenuShell` -> edit mutates `Settings` via a `SettingSpec` setter in `settings_table.cpp`
  -> `ApplyMenuChanges` -> `ApplyOverlayRuntimeSettings` -> `ApplyRuntimeSettings` +
  `OverlayConfig::on_settings_changed` (`features.OnSettingsAll`, `SyncMemCardSelection`) +
  debounced `SaveSettings` (`bof3.toml`).
- **Interfaces crossed:** `IInput`, `IOverlayHooks`, `IEventListener`, `IFeature`, `IUISkinProvider`
  (lazy `FIRST.EMI` skin bake on first open).
- **Copies:** `SaveSettings` serializes `Settings` to a TOML string and writes atomically via
  `core::WriteFileAtomic`; `Canvas` batches 2D quads into `UI2dBatcher` vertex/index buffers
  uploaded each frame during `OnPrepare`.
- **Ownership:** `Session` owns the authoritative `Settings` struct; `OverlayState` holds a
  non-owning pointer (`cfg.settings`) and notifies `Session` through `on_settings_changed`.

### 4. Snapshot, restore, and rewind

Release builds compile this stack out (`BOF3_SAVE_STATES=OFF`); the flow below describes developer
builds configured with `-DBOF3_SAVE_STATES=ON`.

```mermaid
flowchart TD
    Machine["Capture machine and hardware state"] --> Writer["Serialize snapshot chunks"]
    Writer --> Save["Attach slot metadata and write atomically"]
    Writer --> Rewind["Compress into the rewind buffer"]
    Save --> Restore["Validate and restore the snapshot"]
    Rewind --> Restore
```

- **Functions crossed:** `Machine::Snapshot` / `Machine::SnapshotToArena` -> `CanSnapshot` ->
  `AddMachineSnapshotChunks` (`OverlayRegistry::SerializeImagesChunk`,
  `MemoryArenas::CaptureSnapshot`, `CaptureResidentStateInto` with guest-pointer packing,
  `AppendHardwareChunksTo`: `IVideo::CaptureSnapshot` GPU VRAM readback, `CaptureSpuSnapshot`,
  `CaptureSndSnapshot`, `CaptureCdSnapshot`, `Console::CaptureMemCardSnapshot`,
  `CaptureVSyncSnapshot`). For disk saves: `AttachSlotMeta` -> `WriteSnapshotBytes` -> an atomic
  write. The manual slot command drains the disk queue and reports the result of its synchronous
  write. Background captures can queue writes through `DiskWorker`. For rewind:
  `overlay_detail::MaybeCaptureRewindSnapshot` -> `core::RewindBuffer::Push` (`Lz4DeltaCodec`
  keyframe/delta). Restore reverses the path via `Machine::Restore` (`SnapshotReader::Open`, full
  validation before mutation, `RestoreResidentStateFrom`, `RestoreInstalledImages`,
  `RestoreHardwareChunks`, `m_overlays.NotifyChanged`).
- **Interfaces crossed:** `IVideo`, `core::Arena` (`SharedScratchArena` via `ScratchLease`).
- **Copies:** Each subsystem serializes into a reusable `scratch` vector then appends into the
  scratch arena (`SnapshotWriter` in-place); `DiskWorker` receives a moved `std::vector<uint8_t>`;
  `RewindBuffer` compresses into bounded GOP ring buffers (32 MiB cap).
- **Ownership:** `SharedScratchArena` owns transient capture storage for the `ArenaScope`;
  `WriteSnapshotBytes` consumes the serialized bytes and can hand ownership to `DiskWorker` for a
  queued atomic write; `RewindBuffer` owns all compressed GOPs.

### 5. Image (EMI) load

- **Functions crossed:** Game C calls PsyQ CD APIs -> `psx::CdDrive` (`src/compat/psx/cdrom/cd.cpp`)
  reads sectors from `IDiscSource` (CUE image or extracted tree) into PS1 arena RAM
  (`psx::MemoryArenas`) -> game's EMI loader notifies `HOOK_EMI_NEXT_ENTRY` with the TOC
  `(emi_slot, entry_slot)` and calls `Port_ActivateOverlay(load_arg, first_word, bytes_left)` ->
  `bof3::EmiLoader::OnLoadEntry` -> on step 0: `ForgetClamped`
  (`OverlayRegistry::ForgetOverlapping`), deterministic `(emi_slot, emi_entry)` lookup via
  `native_find_image_by_emi` (with fallback to `OverlayRegistry::Find`), and
  `SetPendingTransferImage` (blocks snapshots mid-transfer); on final sector (`bytes_left <= 2048`):
  `OverlayRegistry::Activate` (resets overlay mutable state, binds native function dispatch table)
  -> `OverlayRegistry::NotifyChanged` -> `OnSessionImagesChanged`
  (`SessionObserver::OnImagesChanged`, `battle_ff`, `auto_save_area`).
- **Interfaces crossed:** `psx::IDiscSource`, `psx::IEventSink` (CD interrupt to `EventKernel`),
  `OverlayRegistry::OnChangeFn` (with `void* user`).
- **Copies:** Disc sectors copy once from `IDiscSource::ReadSector` into the PS1 arena destination
  address; overlay code itself is already compiled natively into the binary (zero code copying) and
  only mutable data regions are copied from `OverlayRegistry::m_initial_mutable` on activation.
- **Ownership:** `bof3::generated::kProgramImages` owns static image descriptors; `OverlayRegistry`
  (owned by `Machine`) owns the installed-image list and initial mutable-data snapshots.
