# Building

Use this tree to develop Enhanced or run cross-edition checks. For the public Classic desktop
source, start at [bof3-classic](https://github.com/raulcorreia7/bof3-classic). Players who want an
executable can use the [download releases](https://github.com/raulcorreia7/bof3-downloads/releases).

## Requirements

Build with CMake 3.28 or newer, Ninja, a C++23 compiler (GCC, Clang, or MinGW-w64), and Python with
PyYAML. Install `uv` to run the pinned formatters and linter. Run `make doctor` to see which build
tools are available on your host. The tree is tested with GCC 16.2.1 / Clang 23.1.7 and CMake 4.5
locally, GCC 15.3 / Clang 22.1 on Ubuntu 26.10, and GCC 14 / Clang 22 on the Ubuntu 24.04 release
baseline. Linux release archives stay on the Ubuntu 24.04 glibc 2.39 baseline for SteamOS and Steam
Deck compatibility; binaries built on Ubuntu 26.10 require glibc 2.44 and do not start on SteamOS
3.8.

On Linux, install the host development headers used by SDL3 for desktop video and audio
(`libx11-dev`, `libxext-dev`, `libxrandr-dev`, `libxcursor-dev`, `libxi-dev`, `libxfixes-dev`,
`libxss-dev`, `libxtst-dev`, `libasound2-dev`).

For a localized build, configure with `-DBOF3_LOCALES_DIR=/path/to/language-packs`; for Android pass
`--locales-dir /path/to/language-packs` to `android/build.py`. The directory must contain
`languages.pk4` (or `bof3-locale-*.pk4` packs). The package installs the language bundle under
`languages/` beside the executable. Language assets live in the separate pack project; official
Enhanced desktop releases do not currently bundle a language pack, and players can install
`languages.pk4` from the Mod Packs release.

To include selectable mod packs in a local package, configure with
`-DBOF3_MODS_DIR=/path/to/mod-packs`; for Android pass `--mods-dir /path/to/mod-packs` to
`android/build.py`. Both variables can point at the same release directory. The package installs
validated selectable `.pk4` packs under `mods/` beside the executable; enable them under **Gameplay
→ Mods**.

## Source layout

Sources are grouped by dependency layer under
`src/{api,base,console,platform,runtime,engine,features,ui,game,app}` with mirrored tests under
`tests/<layer>/` and pinned dependencies under `third_party/`. See
[Architecture](architecture.md#directory-layout-classic--enhanced) for the full one-page map.

## Quick build

From a clean clone, fetch the pinned sources, build, and run a test before choosing a package:

```sh
make setup                        # fetch the PsyZ, SDL3, and bof3-decomp submodules
make build                        # build build/linux-x64/bin/bof3-enhanced (playable Debug, -Og -g)
make test                         # build build/linux-x64/tests/* and run ctest
make release                      # build Release (-O2 -DNDEBUG + LTO) into build/linux-x64-release/bin/
make package                      # package bof3-enhanced under build/linux-x64-release/dist/
```

For local development, run `make setup` once to fetch pinned submodules. Then configure with
`cmake --preset linux-x64 -DBOF3_LINK_POLICY=SYSTEM` (or the compatibility alias
`-DBOF3_PREFER_SYSTEM_LIBS=ON`, or use `linux-dev`). Under `SYSTEM`, CMake looks for SDL3 3.4.20+,
ZLIB, libzip 1.12.1+, PhysFS 3.2+, lz4 1.10+, md4c 0.5.2+, toml++ 3.4+, and doctest 2.4+ and falls
back cleanly to the vendored source for each missing or older package. The default `PORTABLE` policy
uses static vendored libraries for release distribution builds (with dynamic system linking for
OS/ABI/driver libraries, shared `libSDL3.so` on Android, and the dynamic game module DSO). The
notices and tests still use the pinned checkout. Enhanced uses the shared `formats::memcard` leaf
from an installed `Formats` package, a sibling `formats/` source tree, or the pinned public
`bof3-core`, `bof3-sdk` and `bof3-formats` repositories. Set `BOF3_SHARED_ROOT`, `BOF3_FORMATS_DIR`,
or `CMAKE_PREFIX_PATH` to choose a local package.

Desktop Enhanced builds enable [PK4 pack](packs.md) support by default. Install zlib development
headers. Set `-DBOF3_PK4=OFF` to omit PK4 pack support. See [Packs](packs.md) for installation and
[Overlay boundaries](overlay-components.md) for UI boundaries.

Release builds use `linux-x64-release`, `linux-arm64-release`, `windows-x64-mingw`, `macos-x64` and
`macos-arm64` on native runners with `CMAKE_BUILD_TYPE=Release`. Each
`bof3-<edition>-<version>-<os>-<arch>` archive includes the executable, game module, `NOTICE`,
`CHANGELOG.md`, either `classic.md` or `README.md`, and a flat `steam/` directory with the OS icons,
desktop entry and Steam artwork from [steam/README.md](../steam/README.md). Release binaries are
linked without a symbol table (`-s` on Linux/MinGW); `tools/recompress_archive.py` rewrites
`.tar.gz` and `.zip` packages at the strongest level for each format (gzip 9 / Deflate 9)
reproducibly, independent of the CPack version. Windows uses ZIP. Linux and macOS use tar.gz.
Packaging identical inputs with the same CPack version uses the source commit timestamp as
`SOURCE_DATE_EPOCH` by default (or the current time outside Git); set `SOURCE_DATE_EPOCH` in seconds
to pin it.

`bof3-enhanced --version` prints the version, short Git commit and build type; `--build-info` adds
the full commit hash, compiler and build target. The commit is read from Git at build time, so a new
commit updates only the build metadata. When building without Git metadata, pass
`-DBOF3_BUILD_COMMIT=<full commit SHA>` to stamp the commit; otherwise it is shown as `unknown`.

To package and deploy to a remote Linux target (including profiling and benchmarking there), or to
cross-build Linux arm64 and Windows x64 (MinGW or MSVC via Wine) archives on a Linux host, use
`tools/deploy.sh`; see [Remote deployment](deploy.md).

For Linux x64 distribution, build on Ubuntu 24.04 with baseline system libraries. The release
workflow passes `-march=x86-64 -mtune=generic` for C and C++. Compiler flags cannot lower the
requirements of prebuilt system archives. `tools/verify_release.sh` rejects ELF notes requiring
x86-64-v2 or newer. Run verification natively on the target CPU; no emulation is used. The normal
graphics and driver checks still apply.

Run the game with your disc ([README](../README.md#quick-start)):

```sh
make run DISC="Breath of Fire III (USA).cue"
```

## Build layout and presets

Each preset has its own directory under `build/<preset>/`:

| Path                    | Contents                                                                         |
| ----------------------- | -------------------------------------------------------------------------------- |
| `bin/`                  | Runnable game artifacts only: `bof3-enhanced` and `game.so` (or `bof3-classic`). |
| `tests/`                | Test executables and `tests/modules/` fixtures.                                  |
| `lib/`                  | Link-time static/shared libraries.                                               |
| `dist/`                 | CPack archives.                                                                  |
| `observe/`              | Captures and run reports.                                                        |
| `bench/`                | Local benchmark output from `make bench`.                                        |
| `compile_commands.json` | Compilation database for clang-tidy and tooling.                                 |

`make build` builds only the game binary and game module; `make test` builds the test targets and
runs CTest. `PRESET=linux-x64` is the Debug development preset with tests; `PRESET=linux-dev` is the
fast iterative preset; `make release` uses `RELEASE_PRESET=linux-x64-release`. The same target names
and layout are used by Classic.

### Modular CMake helpers

Top-level build logic is split under `cmake/`:

| File                       | Responsibility                                                                    |
| -------------------------- | --------------------------------------------------------------------------------- |
| `cmake/BuildCommit.cmake`  | Refresh the generated commit header only when its content changes                 |
| `cmake/BuildInfo.cmake`    | Resolve compiler and target metadata for `--version` and `--build-info`           |
| `cmake/Decomp.cmake`       | `bof3-decomp` checkout discovery and `CMAKE_CONFIGURE_DEPENDS` wiring             |
| `cmake/Dependencies.cmake` | Third-party dependency resolution with interface header verification suspended    |
| `cmake/GameModule.cmake`   | Shared engine executable and loadable `game` module link/export rules             |
| `cmake/LinkRescan.cmake`   | Wrap mutually dependent static libraries in a linker rescan group when supported  |
| `cmake/Notice.cmake`       | Third-party license notice generation for the engine and loadable game module     |
| `cmake/Optimization.cmake` | Release IPO/LTO, link job pooling, stripping, hot-path tuning, and linker maps    |
| `cmake/Options.cmake`      | Build feature options and platform-derived defaults                               |
| `cmake/Packaging.cmake`    | Install rules and CPack packaging configuration                                   |
| `cmake/Toolchain.cmake`    | `ccache`/`sccache`, fast linker, split DWARF, PCH, unity build, and warning flags |
| `cmake/Version.cmake`      | Package version validation and display version resolution                         |

### Fast iterative preset (`linux-dev`)

Use `linux-dev` for fast local compile and link loops:

```sh
cmake --preset linux-dev
cmake --build --preset linux-dev -j
```

Key preset defaults:

- `BOF3_CLASSIC=OFF` (skips the Classic target when iterating on Enhanced)
- `BOF3_PCH=ON` (enables precompiled headers; pairs with `ccache` when
  `sloppiness=pch_defines,time_macros` is set)
- `BOF3_SPLIT_DWARF=ON` (passes `-gsplit-dwarf` and `-gz=zstd` when supported to shrink links)
- `BOF3_LTO=OFF` (disables interprocedural optimization for quick incremental links)
- `CMAKE_VERIFY_INTERFACE_HEADER_SETS=OFF` (skips header-set verification targets during day-to-day
  edits; keep `linux-x64` or `--target all_verify_interface_header_sets` for pre-PR checks)

`cmake/Toolchain.cmake` automatically uses `ccache` or `sccache` when installed on `PATH`, and
prefers `mold` then `ld.lld` on Linux when `BOF3_FAST_LINKER=ON`. Measured on Linux x64, `linux-dev`
drops the Ninja build graph from 5,506 to 3,071 commands (-44.2%) with 2.91 s single-file
incremental rebuilds for `bof3-enhanced`.

Save states, rewind, suspend and crash backup are compiled out by default
(`-DBOF3_SAVE_STATES=OFF`); configure with `-DBOF3_SAVE_STATES=ON` in a developer build to test
them. Memory-card saves and the `--save-snapshot`/`--load-snapshot` developer tools stay available.
No environment variables are needed: presets select build directories and flags, `DISC=` supplies a
disc for run/slice/bench targets, and `--offscreen`/`--headless` select windowless drivers.

## CMake presets

Pass `PRESET=<name>` to `make` or invoke `cmake --preset <name>` directly. Run `make presets` (or
inspect `CMakePresets.json`) for the full list of OS/arch and sanitizer presets.

`linux-x64-native` is the Release build with `-march=native` on the port's own code, for playing on
the machine that built it. Never use it for a release or a package: the binary may not start on
another CPU.

Pass `-DBOF3_GAME=ON` when calling `cmake --preset` directly to include all game translation units
from `third_party/bof3-decomp` (the `Makefile` passes `BOF3_DECOMP_DIR` automatically).

## Android cross-build

The APKs run on Android 7 (API 24) and later on 64-bit devices. Vulkan is marked optional in
`android/AndroidManifest.xml`. In `auto` mode, the renderer tries Vulkan (`SDL_GPU` SPIR-V) first
and falls back to the software rasterizer. The package targets API 35. The default preset builds
command-line executables; `make android` builds the shared libraries for the SDL activities. Bionic
provides `backtrace` starting at API 33, so builds targeting older APIs omit current-thread
backtraces. SDL uses OpenSL ES when AAudio is unavailable.

On Linux x64, install the Android NDK (tested with r30), Android SDK Platform 36, SDK Build Tools
36.0.0 and a JDK with Java 11 support. Run `make setup` first. `make android` configures, builds and
packages `bof3-enhanced` with test signatures. The standalone Classic source also has Android build
support, and Enhanced release drafts attach test-signed APKs for both ABIs.

```sh
make android ANDROID_HOME=~/Android/sdk ANDROID_NDK_HOME=/path/to/ndk
make android ANDROID_ABI=x86_64
```

`ANDROID_ABI` is `arm64-v8a` or `x86_64` (for an emulator). Each ABI uses its own
`build/android-<abi>` directory and builds against `third_party/bof3-decomp`. Each APK records its
edition, version and both source commits in `assets/SOURCE`.

The packager writes unsigned APKs. Test builds also create installable `*-test.apk` files with a new
disposable key per invocation. To sign a release, call
`python3 android/build.py <build-dir> --keystore /path/to/key.p12` with the password in
`BOF3_ANDROID_KEYSTORE_PASS`. It writes `*-release.apk`. Keep using one key for upgrades:
uninstalling to switch keys deletes private saves and imported data. Verify launch, touch controls,
Vulkan, sound and memory card saves on a device before distributing an Android build.

The launcher (`android/Launcher.java`) adapts to portrait, landscape, and handheld displays with
edge-to-edge display cutout insets, a branded launch splash screen (`res/values-v31/styles.xml` on
Android 12+ and `res/drawable/splash_screen.xml` on older releases), and D-pad focus rings. It uses
the dark window theme and adaptive icon in `android/res/` and reads only the pinned US Redump CUE
and two BIN tracks listed in `third_party/bof3-decomp/config/disc.toml`. Players can import a local
folder (scanned 1 level deep if a parent folder is chosen) or select the CUE and BIN files directly
via Android's Storage Access Framework, monitor real-time SHA-1 verification progress with cancel
support, re-verify or atomically replace an installed disc (about 480 MB in private app storage),
view local save and mod counts, inspect detected Vulkan capabilities, choose a persistent renderer
backend (`Vulkan`, `Auto`, or `Software` passed via `--renderer=<mode>`), and jump directly into
Settings, Mods, or Saves through `--open-menu settings|mods|saves`. The package contains no disc
data, and `android/build.py` excludes any 60fps, movie, or opening video assets from APKs
(`make android-test` verifies this rule).

Touch controls appear on touch-first devices, fade out smoothly when a physical USB or Bluetooth
controller connects (with active touch inputs released immediately), and restore immediately on
disconnect. Configure opacity, scale, layout preset (`compact`, `standard`, or `spread`), movement
style (`dpad` or `analog`), and touch button haptics under `[controls.touch]` in
[settings.md](settings.md). Slide across the D-pad or analog stick for diagonals and roll between
adjacent face buttons; several controls can be held at once. `Hide`/`Pad` toggles visibility, `Menu`
always opens the overlay menu regardless of bindings, `Wheel` opens the radial menu, and `FF` holds
fast-forward. Direct finger tap and vertical drag-to-scroll work in Settings, Mods, and the Pocket
Guide while suppressing duplicate `SDL_TOUCH_MOUSEID` mouse events. On Android 13+, the predictive
Back gesture opens the menu and steps back inside it (Classic leaves the game on Back).

Limitations:

- The Android `Vibrator` fallback provides single-channel haptics; dual-motor and trigger rumble
  require a connected physical controller.
- Pause/resume, orientation changes, and audio stream recovery are verified by desktop tests and
  ARM64 NDK builds; validate gameplay, Vulkan presentation, audio, and saves on a real Android
  device before publishing a release.

Test disc verification, atomic replacement rollback, SDK/NDK discovery, resource checks, and movie
asset exclusion without game data using `make android-test`.

## Checks and tests

| Command                    | What it runs                                                                         |
| -------------------------- | ------------------------------------------------------------------------------------ |
| `make test`                | Unit tests that need no game data                                                    |
| `make format CHECK=1`      | Verify `clang-format`, `ruff`, and `mdformat` formatting                             |
| `make lint`                | `clang-tidy`, `ruff`, `ripwire --arch=arch_rules.txt`, and `ast-grep`                |
| `make check`               | Format check, build, lint, tests, and `slice` when `DISC` is set                     |
| `make slice DISC=game.cue` | Boot to the title screen on your disc and compare ([reference renderer](porting.md)) |
| `make test-rpi3`           | Artificial Raspberry Pi 3B+ profile (4 cores, 1280x720 software, RSS \<= 256 MiB)    |
| `make test-steamdeck`      | Artificial Steam Deck profile (4 cores, 1280x800 Vulkan HD-2D, RSS \<= 512 MiB)      |

### Artificial hardware profiles

`tools/hw_profile.py` runs reproducible local smoke and benchmark checks for constrained targets,
reusing `tools/bench.py` for frame timing extraction (`p50`, `p95`, `p99`, `max`). Pass `DISC=` (or
set `BOF3_DISC`) for disc-backed frame benchmarks and steady-state RSS drift sampling; omit it for a
fast binary smoke and toolchain check. Use `HW_PROFILE_PRESET=<preset>` to pick a build preset and
`HW_PROFILE_ARGS=...` for flags such as `--frames`, `--renderer`, `--package`, or `--strict-abi`.

- `make test-rpi3`: constrains to 4 cores via `taskset -c 0-3` and
  `systemd-run --user --scope -p CPUQuota=200% -p MemoryMax=512M` when available, runs 1280x720 at
  1x with heavy post-FX off under software rendering, enforces peak RSS \<= 256 MiB and steady-state
  drift \<= 16 MiB, and reports optional `aarch64-linux-gnu-gcc` and `qemu-aarch64` availability.
- `make test-steamdeck`: constrains to 4 cores via `taskset -c 0-3` and `MemoryMax=1024M` when
  available, runs 1280x800 (16:10) Vulkan with `steam_deck`, `hd2d`, low Radiance Cascades, and 90Hz
  motion interpolation, enforces peak RSS \<= 512 MiB, and reports ELF baseline x86-64 ISA and glibc
  requirements against SteamOS 3.8 (glibc 2.41). Pass `--strict-abi` to fail on dev toolchain
  floors.

Clang-tidy defaults to `min(cpu_count, 8)` workers (pass `--shard INDEX/TOTAL` to split a run across
hosts). Use `make lint JOBS=1` or `python3 tools/lint.py --jobs 1` for one worker. The smallest of
`JOBS`, `HEAVY_JOBS` and `--jobs` sets the limit within that cap.

Use [Test architecture](testing.md) to choose a test level, [Routes](routes.md) to exercise a
retail-disc scenario, and [Releasing](releasing.md) for archive verification. `make help` lists the
remaining targets.

To run the host tests without a game build or SDL after `make setup`, use a separate build
directory. The PSX memory card and CD code use the event kernel and minicoro in this configuration.

```sh
cmake --preset linux-x64 -B build/host -DBOF3_GAME=OFF -DBOF3_SDL=OFF
cmake --build build/host
ctest --test-dir build/host --output-on-failure
```

## Boot Classic without SDL

With the pinned Decomp and PsyZ checkouts available, configure the Linux game with the SDL host
disabled. This builds the normal game and machine code. It does not need the SDL checkout, a display
or an audio device.

```sh
cmake --preset linux-x64 -B build/headless -DBOF3_SDL=OFF -DBOF3_GAME=ON -DBOF3_SIM=OFF
cmake --build build/headless
BOF3_DISC="/path/to/disc.cue" ctest --test-dir build/headless --output-on-failure
```

The boot check verifies the disc and waits for the title overlay to become resident with display
enabled within 658 VBlanks. Missing media skips that check. An invalid path fails it. The video
provider handles VRAM transfers and consumes primitive packets. Raster output, video snapshots and
desktop input still require the hosted path.
