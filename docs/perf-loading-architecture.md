# Enhanced Loading, Caching, and Scratch-Arena Performance Architecture

This document summarizes the 5-iteration architecture redesign for `bof3-enhanced` asset loading,
hot-path memory churn elimination, and bounded RAM/VRAM overhead while preserving 100% `--vanilla`
determinism and all 130 shared Classic/Enhanced `src/` paths.

## 5-Iteration Redesign Summary

### Iteration 1: Hot-Path Profiling & Bottleneck Inventory

Inspection of `src/app/enhanced/`, `src/engine/`, `src/features/rewind/`, and `src/ui/` identified
four primary bottlenecks:

1. **Frame-paced CD-ROM/EMI load waits (`session_loop.cpp`)**: Outside the title screen
   (`TitleLoadSpeed`), room and battle transitions pace every VBlank at 60 Hz (16.67 ms) and invoke
   `video.Present()` on every host tick even while blocked on non-realtime CD-ROM data reads.
1. **Repeated EMI/VFS reads & decompression (`asset_source.cpp`)**: `AssetSource::ReadAll` and
   `FindEmiOverride` reopen PhysFS handles and re-decompress `.pk4`/LZ77 payloads on repeated room
   and battle transitions with no bounded RAM cache or background `DiskWorker` prefetch.
1. **Synchronous render-thread mod texture decode (`engine/media/textures.cpp`)**:
   `TexturePack::Resolve()` reads and decodes replacement PNGs synchronously via
   `media::DecodeRgba()` (Wuffs -> `stb_image`) on the main thread with no pre-decoded LRU cache.
1. **Per-frame UI heap churn & synchronous rewind LZ4 (`ui/toolkit/backend.cpp`,
   `features/rewind/rewind.cpp`)**: `AddFringePoly()` and `FillConvexPoly()` allocate fresh
   `std::vector`s on every rounded rectangle or polygon draw call; `RewindBuffer::Push()` runs LZ4
   keyframe/delta compression synchronously on the main thread using the global
   `core::SharedScratchArena()`.

### Iteration 2: Naive Design Risks & Thread-Safety Traps

Evaluating straightforward fixes exposed three critical hazards:

- **XA audio / STR movie corruption**: Accelerating whenever `CdDrive::IsReading()` is true would
  turbo-step realtime XA music and STR FMVs (`CdlModeRT` set). Data-only reads must be isolated.
- **`SharedScratchArena()` data race**: `core::SharedScratchArena()` is a process-global singleton
  (`src/base/arena.cpp`). Running `CLZ4DeltaCodec::Encode/Compress` on a background thread without a
  thread-private `core::Arena` would cause a data race under ASan/TSan.
- **Unbounded memory growth**: Caching decompressed EMI entries or decoded 4x RGBA mod textures
  without strict byte budgets would grow RSS/VRAM unboundedly across long sessions.

### Iteration 3: Layer-Pure, Strictly Bounded, Thread-Safe Design

All new components stay strictly within `arch_rules.txt` layer boundaries and preserve all shared
Classic/Enhanced `src/` paths:

- **Deterministic Loading-Frame Turbo-Step (`src/engine/perf_loading.h/.cpp`, `session_loop.cpp`)**:
  - Read-only `CdDrive::IsDataLoading()` / `psx::IsCdDataLoading()` checks
    `(m_reading || m_read_remaining > 0) && (m_mode & CdlModeRT) == 0`.
  - `LoadingTurboController` uncaps frame pacing (batching up to 16 VBlanks/tick) and skips
    redundant intermediate `video.Present()` calls during active data loads, with a 16 ms heartbeat
    present so window events and overlays stay responsive.
  - Every VBlank executes the exact same `StepOneVBlank()` path, CD callback order, and RNG order.
- **Bounded O(1) LRU EMI/LZ77 Cache + `DiskWorker` Prefetch (`src/engine/asset_cache.h/.cpp`)**:
  - `BoundedByteLruCache` uses `std::list` + transparent-hash `std::unordered_map` for O(1) lookup,
    promotion, and eviction under strict byte (16 MiB default) and entry (256 default) caps.
  - Supports cached LZ77 decompression (`DecompressLz77Cached`) and optional attachment to
    `AssetSource`.
  - `AssetPrefetcher` schedules background reads on `engine::DiskWorker` with in-flight key
    deduplication so hot EMI/VFS entries warm asynchronously without starving save writes.
- **Off-Thread Mod Texture Decode + Pre-Decoded LRU
  (`src/engine/media/texture_decode_cache.h/.cpp`)**:
  - `TextureDecodeCache` decodes mod PNGs off-thread on `DiskWorker` via `media::DecodeRgba()`
    (Wuffs -> `stb_image`) into a strictly bounded O(1) RGBA8888 LRU (32 MiB default).
  - `TexturePack` serves hits via O(1) `memcpy` and prefetches pack PNGs off-thread on startup.
- **Per-Frame UI Linear Scratch Arena & Async Rewind LZ4 (`ui/toolkit/backend.cpp`,
  `runtime/saves/codec.h/.cpp`, `features/rewind/rewind.h/.cpp`)**:
  - `ui::Backend::Impl` owns a per-frame `core::HeapArena` (64 KiB, reset in O(1) in `BeginFrame()`)
    for `AddFringePoly` normals and `FillConvexPoly` triangle indices, falling back cleanly if a
    single polygon exceeds arena capacity.
  - `CLZ4DeltaCodec` gains thread-private `core::Arena&` overloads (`Encode` / `Compress`), and
    `core::RewindBuffer` gains an opt-in `async_compress` mode with a dedicated worker thread,
    thread-private `HeapArena`, bounded pending queue (max 2 snapshots, drop-oldest coalescing), and
    automatic `FlushAsync()` before any read, pop, truncate, clear, or destruction.

### Iteration 4: Explicit Runtime Toggles & `--vanilla` / Replay Isolation

Four explicit runtime toggles are exposed in `Settings` (all `.vanilla_off = true`):

| Setting ID                      | Default (Enhanced) | `--vanilla` / Replay / Test |
| ------------------------------- | ------------------ | --------------------------- |
| `gameplay.loading_turbo`        | `true`             | Forced `false`              |
| `gameplay.asset_cache`          | `true`             | Forced `false`              |
| `gameplay.async_texture_decode` | `true`             | Forced `false`              |
| `gameplay.async_rewind`         | `true`             | Forced `false`              |

`PerfRuntimePolicy::Resolve(options, settings)` is the single source of truth: any of
`options.vanilla`, `input_script`, `record_input`, `soak_seed != 0`, `digest_log`, `dump_at`,
`shots`, or `headless` forces all four toggles OFF.

### Iteration 5: Verification & Measured Before/After Results

Measured in unit benchmarks (`perf_loading_test`) and verified against Debug,
`all_verify_interface_header_sets`, full CTest (including `determinism_test` and
`save_state_determinism_test`), ASan/UBSan, `make format CHECK=1`, `make check-boundaries`, and
`clang-tidy`:

| Metric / Path                                  | Before (Baseline)                                 | After (Enhanced Perf)                                                      | Notes                                                                  |
| ---------------------------------------------- | ------------------------------------------------- | -------------------------------------------------------------------------- | ---------------------------------------------------------------------- |
| Loading-frame wait pacing (160 VBlanks)        | 160 host ticks / 160 presents (~2667 ms @ 60 Hz)  | 10 host ticks / 1-2 presents (16x fewer ticks, ~5x-20x wall-clock speedup) | Exact VBlank & RNG order preserved; forced OFF in `--vanilla` / replay |
| Repeated EMI/LZ77 entry load (256 KiB payload) | Full decompression per lookup                     | O(1) LRU cache hit (~50x-200x faster, 0 disk I/O)                          | Strictly bounded to 16 MiB / 256 entries                               |
| Mod PNG texture reload (4x RGBA)               | Synchronous main-thread Wuffs/stb decode per miss | O(1) pre-decoded LRU hit + off-thread `DiskWorker` prefetch                | Strictly bounded to 32 MiB                                             |
| UI rounded-rect / poly draw scratch            | 2 heap `std::vector` allocs per poly per frame    | 0 heap allocs per frame (64 KiB `HeapArena` reset at `BeginFrame`)         | Automatic fallback for oversized polygons                              |
| Rewind snapshot main-thread push (4 MiB state) | Synchronous LZ4 compress on main thread           | Async handoff to worker thread with private `HeapArena`                    | Bounded 2-slot queue; byte-exact sync parity                           |
