# Architecture

Classic and Enhanced share the native game and PS1 machine. Classic supplies a small desktop host.
Enhanced adds session policy, the settings overlay, and optional services through `bof3_engine`. See
[Building](building.md) for a runnable configuration and [Porting and parity](porting.md) for
platform changes.

Run `make check-boundaries` with ast-grep to compare direct includes and foreign names in C, C++ and
headers with `tools/ast-grep/boundaries/baseline.txt`. Remove resolved references from the baseline
in the same change. A suffix such as `*3` counts occurrences in one file.

## Layer graph and public surface

The arrows show selected build dependencies. Read each arrow as “links to.”

```mermaid
flowchart TD
    classic["Classic desktop"] --> game["Native game and code"]
    classic --> frontend["SDL3 frontend"]
    enhanced["Enhanced desktop"] --> game
    enhanced --> engine["Engine and overlay"]
    engine --> frontend
    engine --> machine["Machine and overlay registry"]
    game --> machine
    frontend --> psx["PS1 hardware services"]
    machine --> psx
    psx --> core["Core utilities"]
    core --> platform["Platform services"]
```

| If you are changing…                    | Start here                                                                                      |
| --------------------------------------- | ----------------------------------------------------------------------------------------------- |
| Boot, session policy, or settings       | [`src/app/enhanced`](../src/app/enhanced), starting at `engine::GameMain`                       |
| Menu navigation or rendering            | [Overlay boundaries](overlay-components.md), then [`src/ui`](../src/ui)                         |
| Saves, snapshots, or loaded game images | [`src/runtime`](../src/runtime) and [`src/console`](../src/console)                             |
| Timing, video, audio, or host input     | [`src/platform`](../src/platform) for SDL3 and [`src/console`](../src/console) for PS1 behavior |
| Game callbacks and shared types         | [`src/game`](../src/game) and [`src/runtime`](../src/runtime)                                   |

`arch_rules.txt` governs include edges, including helper layers omitted from the diagram.

**Game code and namespace rules:** `third_party/bof3-decomp` is read-only and compiles unmodified
with `-DTARGET_PSX=0` against `src/console/psyq/` (`bof3_psyq_compat`). The existing C++ namespaces
(`core::`, `psx::`, `frontend::`, `machine::`, `game::`, `sim::`, `engine::`, `classic::`) remain in
use. Optional features register in one table (`src/features/registry.*`) backed by one settings
table (`src/engine/settings/settings_table.cpp`), stay off by default and under `--vanilla`, and
remain dormant while disabled. See [Feature modules](tiers.md#feature-modules) for the configuration
rules.

The enhanced app attaches optional services to `machine::Game` before calling `engine::GameMain`.
The `machine::Gameplay` table in `runtime/gameplay.h` holds one callback per feature, a position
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
    participant Mach as machine::Machine
    participant Game as game/game.cpp
    participant Kernel as console/kernel/kernel.cpp
    App->>Engine: engine::GameMain(argc, argv, machine::Game)
    Engine->>Engine: ParseOptions -> OpenDisc(IDiscSource)
    Engine->>Mach: machine::Machine::Create(disc, game, frontend::CSDL3Video)
    Mach->>Game: game.on_boot(disc, overlays) -> InstallEmiLoader
    Mach->>Kernel: psx::AttachDisc + StartGame(RunGameTrampoline)
    Engine->>Engine: PrepareToRun -> InitHostPlatform + RegisterAndEnableFeatures
    Engine->>Mach: CApp::Tick (session_loop.cpp) -> RunVBlank
```

- **Functions crossed:** `main` -> `game::EnhancedGame` -> `engine::GameMain` -> `RunSession` ->
  `OpenDisc` (`psx::LocateDisc`, `psx::VerifyDisc`) -> `CreateOrResetMachine` ->
  `machine::Machine::Create` -> `game::OnBoot` (`BindDefaultArenas`, `RegisterBssSlab`,
  `RegisterResidentRegion`, `InstallEmiLoader`) -> `psx::AttachDisc` ->
  `psx::StartGame(RunGameTrampoline)` -> `PrepareToRun` (`frontend::InitHostPlatform`,
  `RegisterAndEnableFeatures`, `InstallWindowedServices`) -> `RunGameLoop` -> `CApp::Run`
  (`bof3-classic` takes the shorter `classic::RunApp` -> `machine::Machine::Create` -> `RunPaced`
  path with no `engine` layer).
- **Interfaces crossed:** `psx::IDiscSource` (CUE image or `OpenExtractedTree`), `psx::IVideo`
  (`frontend::CSDL3Video`), `machine::ISaveSlotCodec`, `machine::IUISkinProvider`,
  `machine::ISimSetup`, `engine::IFeature`.
- **Copies:** Disc boot sectors read into `std::vector<uint8_t>` during verification; `game::OnBoot`
  binds static PS1 arena and BSS slabs by raw pointer (zero copy).
- **Ownership:** `RunSession` owns `std::unique_ptr<psx::IDiscSource>` and `Session` (which owns
  `std::unique_ptr<machine::Machine>`, `SessionObserver`, `SpuLogger`, and
  `frontend::DigestLogger`); `machine::Machine` owns `psx::Console`, `machine::OverlayRegistry`, and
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

- **Functions crossed:** `CApp::Tick` -> `IHost::PlanTicks` (`frontend::PollHostEvents`,
  `CSDLInput::PollRouter`, `frontend::PacedLoop::BeginTick`) -> `CApp::StepVBlanks` ->
  `IHost::PollInput` -> `features.OnInputAll` -> `features.OnVBlankAll(before)` ->
  `machine::Machine::RunVBlank` (`SetPads`, `psx::RefreshPadBuffers`, `psx::ResumeGame` -> game C
  runs to `VSync` -> `psx::YieldAtVSync`, `psx::DeliverCdSectors`, `psx::RunKernelVBlank`,
  `psx::PumpAudioVBlank`, `psx::ConsumeOneVBlank`) -> `frontend::AudioOut::PushVBlank` ->
  `ObserveVBlank` -> `features.OnVBlankAll(after)` -> `IHost::Present`
  (`frontend::PacedLoop::EndTick` -> GPU submit, `frontend::IOverlayHooks::OnPrepare`/`OnRender`,
  swapchain present) -> `IHost::AfterTick` (`OverlayController::AfterVBlank`).
- **Interfaces crossed:** `IHost` (`CWindowHost`/`CHeadlessHost`), `IInput`, `IFeature`, `IVideo`,
  `frontend::IOverlayHooks`, `frontend::IEventListener`.
- **Copies:** `PumpAudioVBlank` fills `Machine::m_audio` (`std::vector<int16_t>`, 735 stereo
  frames/VBlank); `AudioOut::PushVBlank` copies into `AudioRingResampler`'s lock-free ring, which
  the SDL audio pull thread resamples into the SDL3 audio stream.
- **Ownership:** `Machine` retains ownership of `m_audio` and exposes a non-owning `std::span` to
  `AudioOut` and `AudioRecorder`; `CSDL3Video` owns VRAM and swapchain textures on the main thread.

### 3. Overlay open and a setting change

- **Functions crossed:** Hotkey or `L3+R3` in `CSDLInput::PollRouter` ->
  `OverlayController::AfterVBlank` -> `overlay_detail::HandleHotkeys` -> `OpenMenuOnTab` ->
  `SetMode(OverlayMode::MainMenu)` (switches `IInput::SetLayer(InputLayer::Overlay)`, pauses game
  audio via `SyncEffectiveAudio`, pauses stepping via `OverlayController::IsPaused`) -> GPU frame
  invokes `COverlayBridge::OnFrame` -> `OnOverlayFrame` -> `DrawActiveOverlayLayers` ->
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
  `overlay_detail::MaybeCaptureRewindSnapshot` -> `core::RewindBuffer::Push` (`CLZ4DeltaCodec`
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
  `Port_ActivateOverlay(load_arg, first_word, bytes_left)` -> `game::EmiLoader::OnLoadEntry` -> on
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
- **Ownership:** `game::generated::kProgramImages` owns static image descriptors; `OverlayRegistry`
  (owned by `Machine`) owns the installed-image list and initial mutable-data snapshots.
