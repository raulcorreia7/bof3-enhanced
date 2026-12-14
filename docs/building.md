# Building

Use this tree to develop Enhanced or run cross-edition checks. For the public Classic desktop
source, start at [bof3-classic](https://github.com/raulcorreia7/bof3-classic). Players who want an
executable can use the [download releases](https://github.com/raulcorreia7/bof3-downloads/releases).

## Requirements

Build with CMake 3.28 or newer, Ninja, a C++23 compiler (GCC, Clang, or MinGW-w64), and Python with
PyYAML. Install `uv` to run the pinned formatters and linter. Run `make doctor` to see which build
tools are available on your host.

On Linux, install the host development headers used by SDL3 for desktop video and audio
(`libx11-dev`, `libxext-dev`, `libxrandr-dev`, `libxcursor-dev`, `libxi-dev`, `libxfixes-dev`,
`libxss-dev`, `libxtst-dev`, `libasound2-dev`).

For a localized desktop package, configure with `-DBOF3_LOCALES_DIR=/path/to/language-packs`. For
Android pass `--locales-dir /path/to/language-packs` to `android/build.py`. Only Enhanced receives
the single `languages.pk4` bundle. Language assets live in the separate pack project.

To include the optional mod catalog, also configure with `-DBOF3_MODS_DIR=/path/to/mod-packs`. Both
variables can point at the same release directory. The Enhanced desktop archive puts `languages.pk4`
beside the executable and validated `bof3-*.pk4` packs in `mods/` beside the executable. Play with a
bundled pack by enabling it in **Gameplay → Mods**. For Android, pass
`--mods-dir /path/to/mod-packs` to `android/build.py` alongside `--locales-dir`.

## Source layout

Sources are grouped by dependency layer under
`src/{api,base,formats,console,platform,runtime,features,ui,game,app}` with mirrored tests under
`tests/<layer>/` and pinned dependencies under `third_party/`. See
[Architecture](architecture.md#directory-layout-classic--enhanced) for the full one-page map.

## Quick build

From a clean clone, fetch the pinned sources, build, and run a test before choosing a package:

```sh
make setup                        # fetch the PsyZ, SDL3, and bof3-decomp submodules
make build                        # build build/linux-x64/bof3-enhanced (playable Debug, -Og -g3)
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --preset linux-x64 --output-on-failure
make build PRESET=linux-x64-release  # build Release (-O2 -DNDEBUG + LTO)
make package                      # package bof3-enhanced and bof3-classic under build/linux-x64-release/dist/
make package FLAVOR=classic       # package one edition: classic or enhanced
make package PRESET=classic-desktop FLAVOR=classic  # build only Classic
```

For local development, run `make setup` once to fetch pinned submodules. Then configure with
`cmake --preset linux-x64 -DBOF3_PREFER_SYSTEM_LIBS=ON`. CMake looks for SDL3 3.4.20 or newer and
toml++ 3.4 or newer and falls back to the pinned source for each missing package. The notices and
tests still use the pinned checkout. Keep this option off for distribution builds so the package
uses the dependencies recorded in the release inventory.

Desktop Enhanced builds include [PK4 packs](packs.md) by default. Install zlib development headers.
Set `-DBOF3_PK4=OFF` to omit PK4 pack support. See [Packs](packs.md) for installation and
[Overlay boundaries](overlay-components.md) for UI boundaries.

Release builds use `linux-x64-release`, `linux-arm64-release`, `windows-x64-mingw`, `macos-x64` and
`macos-arm64` on native runners with `CMAKE_BUILD_TYPE=Release`. Each
`bof3-<edition>-<version>-<os>-<arch>` archive includes the executable, `NOTICE` and either
`classic.md` or `README.md`. Windows uses ZIP. Linux and macOS use tar.gz. Packaging identical
inputs with the same CPack version uses a fixed UTC timestamp (1980-01-01 by default, or set
`SOURCE_DATE_EPOCH` in seconds).

For Linux x64 distribution, build on Ubuntu 24.04 with baseline system libraries. The release
workflow passes `-march=x86-64 -mtune=generic` for C and C++. Compiler flags cannot lower the
requirements of prebuilt system archives. `tools/verify-release.sh` rejects ELF notes requiring
x86-64-v2 or newer. Set `BOF3_CHECK_BASELINE_CPU=1` with `qemu-user` installed to smoke-test each
executable under an emulated x86-64 CPU. The normal graphics and driver checks still apply.

Run the game with your disc ([README](../README.md#quick-start)):

```sh
make run DISC="Breath of Fire III (USA).cue"
```

## CMake presets

Pass `PRESET=<name>` to `make` or invoke `cmake --preset <name>` directly. Run `make presets` (or
inspect `CMakePresets.json`) for the full list of OS/arch and sanitizer presets.

`linux-x64-native` is the Release build with `-march=native` on the port's own code, for playing on
the machine that built it. Never use it for a release or a package: the binary may not start on
another CPU.

Pass `-DBOF3_GAME=ON` when calling `cmake --preset` directly to include all game translation units
from `third_party/bof3-decomp` (the `Makefile` passes `BOF3_DECOMP_DIR` automatically).

## Android arm64 cross-build

The APKs run on Android 7 (API 24) and later on 64-bit devices with Vulkan. The package targets API
35\. The default preset builds command-line executables; `make android` builds the shared libraries
for the SDL activities. Bionic provides `backtrace` starting at API 33, so builds targeting older
APIs omit current-thread backtraces. SDL uses OpenSL ES when AAudio is unavailable.

On Linux x64, install the Android NDK (tested with r30), Android SDK Platform 35, SDK Build Tools
35.0.0 and a JDK with Java 11 support. Run `make setup` first. `make android` configures, builds and
packages both editions with test signatures.

```sh
make android ANDROID_HOME=~/Android/sdk ANDROID_NDK_HOME=/path/to/ndk
make android ANDROID_EDITION=classic ANDROID_ABI=x86_64
```

`ANDROID_EDITION` is `all`, `classic` or `enhanced`, and `ANDROID_ABI` is `arm64-v8a` or `x86_64`
(for an emulator). Each combination uses its own `build/android-<abi>[-<edition>]` directory.
Release builds package each edition from its own directory: Classic against the gated Decomp main
commit (`BOF3_DECOMP_DIR=/path/to/decomp`) and Enhanced against `third_party/bof3-decomp`. Each APK
records its edition, version and both source commits in `assets/SOURCE`.

The packager writes unsigned APKs for each edition. Test builds also create installable `*-test.apk`
files with a new disposable key per invocation. To sign a release, call
`python3 android/build.py <build-dir> --edition <edition> --keystore /path/to/key.p12` with the
password in `BOF3_ANDROID_KEYSTORE_PASS`. It writes `*-release.apk`. Keep using one key for
upgrades: uninstalling to switch keys deletes private saves and imported data. Verify launch, touch
controls, Vulkan, sound, suspension and save recovery on a device before distributing an Android
build.

Select a local folder containing the exact US Redump CUE and two BIN tracks listed in
`third_party/bof3-decomp/config/disc.toml`. Each edition verifies and copies about 480 MB once, then
uses its own private storage. The package contains no disc data.

Touch controls appear on touch-first devices and hide while a gamepad is connected. Slide across the
d-pad for diagonals; several buttons can be held at once. PAD shows or hides the buttons. Enhanced
adds MENU, which always opens the menu whatever the bindings, a holdable WHEEL, and a fast-forward
hold. In Enhanced, Back opens the menu and steps back inside it. In Classic, Back leaves the game.

Test the importer without game data with `make android-test`.

## Checks and tests

| Command                                              | What it runs                                                                         |
| ---------------------------------------------------- | ------------------------------------------------------------------------------------ |
| `make test`                                          | Unit tests that need no game data                                                    |
| `make format CHECK=1`                                | Verify `clang-format`, `ruff`, and `mdformat` formatting                             |
| `make lint`                                          | `clang-tidy`, `ruff`, `ripwire --arch=arch_rules.txt`, and `ast-grep`                |
| `make check`                                         | Format check, build, lint, tests, and `slice` when `BOF3_DISC` is set                |
| `BOF3_DISC=game.cue BOF3_TREE=extracted/ make slice` | Boot to the title screen on your disc and compare ([reference renderer](porting.md)) |

Clang-tidy checks at most two files at a time. Use `make lint JOBS=1` or
`python3 tools/lint.py --jobs 1` for one worker. The smallest of `JOBS`, `HEAVY_JOBS` and `--jobs`
sets the limit within that cap.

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
cmake --preset linux-x64 -B build/headless -DBOF3_SDL=OFF -DBOF3_GAME=ON \
    -DBOF3_FEATURES=none -DBOF3_SIM=OFF
cmake --build build/headless
BOF3_DISC="/path/to/disc.cue" ctest --test-dir build/headless --output-on-failure
```

The boot check verifies the disc and waits for the title overlay to become resident with display
enabled within 658 VBlanks. Missing media skips that check. An invalid path fails it. The video
provider handles VRAM transfers and consumes primitive packets. Raster output, video snapshots and
desktop input still require the hosted path.
