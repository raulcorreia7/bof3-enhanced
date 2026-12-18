# Classic (`bof3-classic`)

Classic runs the game natively with console defaults. Get the
[Classic source](https://github.com/raulcorreia7/bof3-classic) or the
[player downloads](https://github.com/raulcorreia7/bof3-downloads/releases). This tree builds
Classic for cross-edition tests and Android integration. Enhancements (`bof3_engine`, overlay UI,
cheats, rewind, save states, settings table, `toml++`, `stb`, `ui2d`, `lz4`) are never linked.

## Native preview differences

The opening, motion, audio and scene timing can differ from an original console. Use separate saves
when testing. The campaign has not been verified from start to finish on every platform. This
preview makes no hardware timing or competitive speedrun guarantee.

**Historical comparison.** In the 9,000-tick US opening comparison, Port `aedd5b5` and Player
`ba309ab` agreed on all 483 opening video memory hashes. The display mask differed at ticks 478 and
479\. The independent player produced silence for 438 movie audio blocks that Classic played. After
the logo, sound RAM, video RAM and PCM samples first diverged at ticks 502, 514 and 867
respectively. The scripted Enhanced `--vanilla` comparison passed 22 of 39 checkpoints and 84 of 117
regions. Player is an independent software reference. These measurements do not identify which
implementation is correct in every case.

A subsequent four-bit XA decoding fix in Player restored sound in those 438 blocks. The reference
starts at tick 37 and ends at 478. Classic starts at 40 and ends at 477. The waveforms still differ.

## One source, two targets

- **PlayStation 1 (`bof3-classic-psx`):** The authentic PS1 binary is built directly from the same
  game sources in `third_party/bof3-decomp` and verified against all 428 original images via
  `make bof3-classic-psx` (or `cmake --build --preset linux-x64 --target bof3-classic-psx`) when the
  MIPS toolchain and original disc are present. On PS1 hardware none of the host layer exists: the
  program runs directly on the console hardware and BIOS.
- **Native (`bof3-classic`):** The same decompiled game code runs over the shared PSX machine and a
  thin host layer.

Build the desktop `bof3-classic` binary from the standalone `bof3-classic` repository. This
repository retains `bof3-classic-headless` (verified by `classic_headless_symbol_check`) for
cross-edition parity tests.

## Strict media verification for speedruns

Classic can verify an original NTSC-U `SLUS-00422` disc before external timing. From a source
checkout, point the verifier at the directory containing the retail CUE and both raw BIN tracks. It
checks each file's name, size and SHA-1 and prints the verified hashes. An optional
`--timer /path/to/timer` starts a separate manual timer only after all three files match.

```sh
python3 tools/speedrun.py --disc-dir /path/to/retail-media
```

To verify a reconstruction, prepare a separate clean checkout of the
[approved Decomp commit](https://github.com/raulcorreia7/bof3-decomp/tree/626a49ec7e83ae8e90ca8115c3b9ad3be14ce544)
with its PS1 compiler, PsyQ tools and your own disc. Classic checks all 428 images, rebuilds the
disc and applies the same three file checks. Run either the Python command or the CMake target.

```sh
python3 tools/speedrun.py --decomp /path/to/matching-decomp
cmake --preset linux-x64 -DBOF3_SPEEDRUN_DECOMP_DIR=/path/to/matching-decomp
cmake --build --preset linux-x64 --target bof3-classic-verify
```

The previous `bof3-classic-speedrun` target calls the same verifier. The matching checkout is
independent of `BOF3_DECOMP_DIR` and the native game. A missing, dirty or different checkout fails
verification.

Verification covers the media at the time of the check. It cannot certify native gameplay, emulator
settings or leaderboard eligibility. Use original hardware or a permitted emulator and check the
[category rules](https://www.speedrun.com/bof3) before submitting a run.

## Tested faithfulness contract

Every default is fixed at hardware behaviour and guarded by an automated test or boundary check:

| Area                  | Hardware behaviour                                                                                                    | Source                                   | Guard                                        |
| --------------------- | --------------------------------------------------------------------------------------------------------------------- | ---------------------------------------- | -------------------------------------------- |
| Resolution & sampling | 1x VRAM (`internal_res = 1`), nearest output & texture sampling, no post filters                                      | PSX-SPX GPU                              | `classic_test`                               |
| Aspect ratio          | Exact PS1 visible area PAR (`128/105` for NTSC 320x240, `2560/2800 * 4/3`)                                            | PSX-SPX GPU Video Timings + ITU-R BT.601 | `classic_test`                               |
| Colour & dithering    | 15-bit RGB555 output; 4x4 Bayer dithering obeys GP0 `E1h` bit 9 (`PSYZ_DITHER_AUTO`)                                  | PSX-SPX GP0 `E1h`                        | `classic_test`, `gpu_conformance_test`       |
| Frame pacing          | Progressive NTSC `59.826 Hz` (`29913/500`) / PAL `50 Hz`, machine-time paced (`kVsyncOff`)                            | PSX-SPX GPU Video Timings                | `classic_test`, `engine_test`                |
| HBlank / `VSync(1)`   | Deterministic GPU-cycle HBlank model (`3413` NTSC / `3406` PAL cycles/line, reaches `>= 0xF1`)                        | PSX-SPX GPU Timings                      | `classic_test`, `audio_cd_vsync_test`        |
| Audio                 | 44.1 kHz stereo SPU (Gaussian interp, reverb, noise, PMON, sweep, capture), no host low-pass                          | PSX-SPX SPU                              | `classic_test`, `audio_test`                 |
| CD-ROM                | Modelled 1x/2x seek & sector cadence (`fast_cd_load = false`)                                                         | PSX-SPX CD-ROM                           | `classic_test`, `audio_cd_vsync_test`        |
| Memory cards          | Standard 128 KB raw images (`card1`/`card2`), hardware VBlank latency                                                 | PSX-SPX Memory Card                      | `classic_test`, `memcard_test`               |
| Input                 | Digital pad (`0x41`) on port 1, fixed keyboard + gamepad + mobile touch pad, no turbo                                 | PSX-SPX Controllers                      | `classic_test`                               |
| CLI & config          | Only `[DISC]`, `--fullscreen`, `--version`, `--build-info`, `--help`; only `disc`, `card1`, `card2`, `fullscreen`     | Scope contract                           | `classic_test`                               |
| Link & layer boundary | No `bof3_engine`/cheats/rewind/UI2D/ImGui; no `<SDL3/...>` above frontend (`src/app/classic` lives in `bof3-classic`) | `arch_rules.txt`                         | `classic_headless_symbol_check`, `make lint` |

## Host policies (where host hardware differs)

- **Display refresh != 59.826 Hz:** Pace strictly to deterministic machine time via
  `frontend::PacedLoop` (`kVsyncOff`), never to host display VSync.
- **Audio device rate != 44.1 kHz:** SPU renders natively at 44.1 kHz; resampling occurs only at the
  host audio device boundary (`frontend::AudioOut`).
- **Touch-only devices (iOS / Android):** A fixed minimal on-screen PS1 pad is active only on touch
  input when no physical controller is connected, and costs nothing otherwise.
- **Single GPU backend & shader set:** `src/platform/video/gpu_sdl3_device.cpp` requests SDL3's
  Vulkan driver everywhere with SPIR-V shaders only (Linux, Windows, Android natively; macOS and iOS
  via MoltenVK). The macOS archive requires a separately installed Vulkan loader and MoltenVK. If an
  Apple target cannot ship MoltenVK, the smallest fallback is SDL's Metal driver with shaders
  cross-compiled from the same SPIR-V at build time (`SDL_shadercross` / `spirv-cross`), with no
  second hand-written shader set.

## What a new platform must implement

`src/app/classic`, `src/runtime`, `src/game`, `src/console`, `src/base`, and `src/platform` never
include SDL headers (enforced by `arch_rules.txt`). Bringing `bof3-classic` to another OS or console
requires implementing only these narrow host interfaces (SDL3 is the first implementation):

- **Video (`psx::IVideo`, `src/console/gpu/video.h`; presentation controls in
  `src/platform/video/video.h`):** VRAM transfers, GP0 primitives, display mode/range, and 1x
  nearest presentation.
- **Audio (`frontend::AudioOut`, `src/platform/audio/audio_out.h`):** 44.1 kHz stereo PCM sink with
  device-boundary resampling.
- **Input (`frontend::DefaultPadHost`, `src/platform/input/pad_input.h`):** Port-1 digital button
  mask (`psx::PadBit`) plus quit and fullscreen triggers.
- **Window, events & time (`src/platform/window/host.h`, `src/base/os.h`):** Event pump, fullscreen
  toggle, monotonic clock / sleep (`frontend::PacedLoop`), and sandbox-safe executable/pref paths.
- **Storage (`psx::ICardStore`, `src/console/memcard.h`; `src/base/fs.h`):** Read-only disc access
  and atomic 128 KB memory card persistence.

On the PSX itself (`bof3-classic-psx`), none of these interfaces exist: the game runs directly on
hardware and BIOS.

## Link graph

```mermaid
flowchart LR
    classic[bof3-classic] --> game[bof3_game + bof3_code]
    classic --> machine[bof3_machine]
    classic --> frontend[bof3_frontend: host, pad_input, gpu_sdl3, audio_out]
    machine --> psx[bof3_psx + bof3_psx_backend] --> core[bof3_core] --> platform[bof3_platform]
```

## Build and run

These commands use this checkout after [setup](building.md#quick-build). For the Classic desktop
build, follow its own source README.

```sh
# Headless Classic parity runner in this repository
cmake --preset linux-x64 -DBOF3_GAME=ON && cmake --build --preset linux-x64 --target bof3-classic-headless -j
./build/linux-x64/bin/bof3-classic-headless /path/to/"Breath of Fire III (USA).cue"

# Authentic PlayStation 1 binary (requires MIPS toolchain + disc in third_party/bof3-decomp)
make bof3-classic-psx
```

Classic looks for `classic.cfg` next to the executable, then in the user config directory. In each
directory it also accepts the older `chocolate.cfg` when `classic.cfg` is absent. Either file next
to the executable selects portable storage. Classic reads the first file it finds and leaves both
files untouched. The supported keys are `disc`, `card1`, `card2`, and `fullscreen`.
