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
enforces every include edge via `ripwire . --arch=arch_rules.txt` (`violations=0`), and
`make check-boundaries` enforces `tools/ast-grep/boundaries/baseline.txt` (`7` genuine OS,
entrypoint, and Layer 2 shims, zero `<SDL3/*>` rows outside `src/app/enhanced/main.cpp` `SDL_main`).

```mermaid
flowchart TD
    L9["Layer 9: Apps and Launcher (bof3-enhanced, bof3-launcher, headless)"]
    L8["Layer 8: Game DSO (src/game/, bof3-decomp)"]
    L7["Layer 7: UI Screens and Session (ui_screens, app_session)"]
    L6["Layer 6: Features and Modding (features, modding, achievements)"]
    L5["Layer 5: Engine Framework (settings, engine_core, ui_toolkit)"]
    L4["Layer 4: Runtime Host (machine, save store, overlay registry)"]
    L3["Layer 3: Platform HAL and Backends (platform_api, host_io, video_sdl)"]
    L2["Layer 2: Virtual Console (psx, psyq_compat)"]
    L1["Layer 1: Base and OS HAL (core, os_*, log_core.h, memory_view.h)"]
    L0["Layer 0: Public ABI Contracts (src/api/hooks, src/api/mod, src/api/runtime)"]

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
| Boot, session policy, or `EngineServices` | [`src/app/enhanced`](../src/app/enhanced), starting at `runtime::GameMain`                                                                                                                                     |
| Platform HAL contracts (`platform_api`)   | [`src/platform/api`](../src/platform/api) (`IHostVideo`, `IUi2dRenderer`, `IWindowHost`, `ILauncherWindow`, `IHostOs`)                                                                                         |
| Settings domains or `ISettingsRegistry`   | [`src/engine/settings`](../src/engine/settings) (`cli_options.h`, `video_settings.h`, `audio_settings.h`, `gameplay_settings.h`, `ui_settings.h`, `mod_settings.h`, `debug_settings.h`, `settings_registry.h`) |
| Menu contracts, navigation, or rendering  | [`src/ui/menu/menu_contracts.h`](../src/ui/menu/menu_contracts.h), [Overlay boundaries](overlay-components.md), then [`src/ui`](../src/ui)                                                                     |
| Saves, snapshots, or loaded game images   | [`src/runtime`](../src/runtime) and [`src/console`](../src/console)                                                                                                                                            |
| Game callbacks and shared ABI types       | [`src/game`](../src/game) and [`src/api`](../src/api)                                                                                                                                                          |

### Key Wave 5 contracts

- **`platform_api` (`src/platform/api/`)**: pure zero-SDL3 `INTERFACE` target defining opaque
  handles, engine-owned `HostEvent`, `IHostVideo`, `IUi2dRenderer`, `IWindowHost`,
  `ILauncherWindow`, `IHostOs`, and backend factories (`CreateVideoBackend`, `CreateAudioBackend`,
  `CreateInputBackend`, `CreateWindowHost`, `CreateLauncherWindow`). Upper layers (`src/engine/`,
  `src/features/`, `src/ui/`, `src/launcher/`) have zero `<SDL3/*>` includes.
- **Domain settings + `ISettingsRegistry` (`src/engine/settings/`)**: `options.h` composes seven
  focused domain headers (`cli_options.h`, `video_settings.h`, `audio_settings.h`,
  `gameplay_settings.h`, `ui_settings.h`, `mod_settings.h`, `debug_settings.h`) while keeping flat
  `Settings` field access and saved `bof3.toml` keys backward compatible. `ISettingsRegistry`
  (`settings_registry.h`) provides schema lookup, dynamic registration, and change subscription.
- **Memory view (`src/base/memory_view.h`)**: pure `core::IMemoryView` lets `achievements` read
  guest RAM without including `console/bus/` internals.
- **Menu contracts (`src/ui/menu/menu_contracts.h`)**: pure `IMenuHost` and `IMenuContributor`
  interfaces keep contributors free of `options.h`, `settings_table.h`, `OverlayState`, and SDL3.
- **Subsystem composition (`src/app/enhanced/engine_services.h`)**: `EngineServices` and
  `ISubsystem` organize session initialization, settings notifications, and shutdown hooks.
- **Game/engine separation and hot-reloadable modules**: `src/game/CMakeLists.txt` owns
  `bof3_define_shared_game_module` (`game.so` / `game.dll`), keeping `src/app/enhanced/` free of
  game-archive sources. Generic shadow-copy loading lives in `src/api/runtime/module_abi.h` and
  `src/runtime/dynamic_module.{h,cpp}` (`DynamicLibrary` and `DynamicModuleSlot<HostT, DescT>`),
  supporting both static fallback (`CreateStatic`) and live fail-safe reload (`LoadReloadCandidate`
  plus `SwapActive`). When `BOF3_HOT_RELOAD_MODULES=ON` (enabled by default in `linux-dev`),
  `ui_overlay.so` (`src/ui/screens/ui_module_abi.h`) and `tex_upscale.so`
  (`src/platform/video/upscaler_module_abi.h`) also build as hot-reloadable shared modules watched
  by `HotReloadManager`.

**Game code and namespace rules:** `third_party/bof3-decomp` is read-only and compiles unmodified
with `-DTARGET_PSX=0` against `src/console/psyq/` (`psyq_compat`). Code uses the seven flat C++
layer namespaces (`core`, `platform`, `psx`, `runtime`, `ui`, `modding`, and `bof3`). Optional
features register in one table (`src/features/registry.*`) backed by one settings table
(`src/engine/settings/settings_table.cpp`), stay off by default and under `--vanilla`, and remain
dormant while disabled. See [Feature modules](tiers.md#feature-modules) for the configuration rules.

The enhanced app attaches optional services to `runtime::Game` before calling `runtime::GameMain`.
The `runtime::Gameplay` table in `runtime/gameplay.h` holds one callback per feature, a position
reader for scripted input and a reset callback. `game/cheats/gameplay.cpp` translates each cheat
update into native calls. Under `--vanilla`, the engine leaves the cheat and message speed callbacks
unbound. Position reads and reset remain available when linked.

## Directory layout (Classic + Enhanced)

Classic and Enhanced share the same `src/` skeleton (`130/134` Classic `src/` files sit at identical
paths here; `src/app/classic/` lives only in `bof3-classic`); Enhanced adds upper-layer engine
services, features, UI, and game-module extensions:

| Directory                                              | Layer       | Owns                                                                                          |
| ------------------------------------------------------ | ----------- | --------------------------------------------------------------------------------------------- |
| `src/api/{hooks,mod,runtime}/`                         | Public ABI  | Versioned host-to-game, hook, and mod-v1 contracts                                            |
| `src/base/`                                            | Base / OS   | Allocators, files, logging, math, geometry, and OS wrappers                                   |
| `src/console/{bus,cdrom,gpu,kernel,psyq,spu}/`         | PS1 Console | PS1 hardware devices (including `cdrom/xa_decoder`), PsyQ compat headers, headless video sink |
| `src/platform/{audio,input,net,video,window}/`         | Platform    | SDL3 GPU/audio/input/touch/MPEG-1/window, networking, and shared-library loader               |
| `src/runtime/{diagnostics,saves}/`                     | Runtime     | Machine, overlay registry, game module loader, saves, and diagnostics                         |
| `src/engine/{diagnostics,input,media,saves,settings}/` | Engine      | UTF-8, `DiskWorker`, asset mount/cache/loading turbo, localization, media, input, settings    |
| `src/features/{achievements,cheats,mods,rewind}/`      | Features    | Optional Enhanced host services (dormant under `--vanilla`)                                   |
| `src/ui/{toolkit,screens}/`                            | UI          | 2D UI toolkit, fonts, HUD, overlay screens                                                    |
| `src/game/{cheats,qol,text,title}/`                    | Game Module | All game-specific native code (`game.so` / `game.dll`) and Decomp glue                        |
| `src/app/enhanced/`                                    | Apps        | `bof3-enhanced` and `bof3-classic-headless` (`../headless.cpp`)                               |
| `tests/<layer>/`                                       | Tests       | Mirrored unit, conformance, ABI, and route tests (`src/` stays production-only)               |

## Loading, caching, and async scratch

`src/engine/` accelerates non-realtime loading without altering VBlank, CD callback, or RNG order:
`LoadingTurboController` (`perf_loading.h`) batches up to 16 VBlanks/tick during data-only reads
(`CdlModeRT` clear), `BoundedByteLruCache` (`asset_cache.h`, 16 MiB / 256 entries) caches EMI/LZ77
payloads with background `DiskWorker` prefetch, `TextureDecodeCache`
(`media/texture_decode_cache.h`, 32 MiB) decodes mod PNGs off-thread, `ui::Backend` uses a per-frame
64 KiB `HeapArena`, and `RewindBuffer` supports bounded async LZ4 compression (2-slot drop-oldest
queue, thread-private `HeapArena`, flushed before any read/pop/clear). `PerfRuntimePolicy::Resolve`
forces all four settings (`gameplay.loading_turbo`, `gameplay.asset_cache`,
`gameplay.async_texture_decode`, `gameplay.async_rewind`; only `loading_turbo` defaults to `false`)
to `false` under `--vanilla`, scripted input, soak, digest, screenshot, or headless runs.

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

- **Functions crossed:** Game C calls PsyQ CD APIs -> `psx::CdDrive` (`src/console/cdrom/cd.cpp`)
  reads sectors from `IDiscSource` (CUE image or extracted tree) into PS1 arena RAM
  (`psx::MemoryArenas`) -> game's EMI loader calls C hook
  `Port_ActivateOverlay(load_arg, first_word, bytes_left)` -> `bof3::EmiLoader::OnLoadEntry` -> on
  step 0: `ForgetClamped` (`OverlayRegistry::ForgetOverlapping`)
  - `OverlayRegistry::Find(load_arg, first_word)` + `SetPendingTransferImage` (blocks snapshots
    mid-transfer); on final sector (`bytes_left <= 2048`): `OverlayRegistry::Activate` (resets
    overlay mutable state, binds native function dispatch table) -> `OverlayRegistry::NotifyChanged`
    -> `OnSessionImagesChanged` (`SessionObserver::OnImagesChanged`, `battle_ff`, `auto_save_area`).
- **Interfaces crossed:** `psx::IDiscSource`, `psx::IEventSink` (CD interrupt to `EventKernel`),
  `OverlayRegistry::OnChangeFn` (with `void* user`).
- **Copies:** Disc sectors copy once from `IDiscSource::ReadSector` into the PS1 arena destination
  address; overlay code itself is already compiled natively into the binary (zero code copying) and
  only mutable data regions are copied from `OverlayRegistry::m_initial_mutable` on activation.
- **Ownership:** `bof3::generated::kProgramImages` owns static image descriptors; `OverlayRegistry`
  (owned by `Machine`) owns the installed-image list and initial mutable-data snapshots.
