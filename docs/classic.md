# Classic (`bof3-classic`) and edition contract

Classic runs *Breath of Fire III* natively with faithful console defaults. Get the
[Classic source](https://github.com/raulcorreia7/bof3-classic) or the
[player downloads](https://github.com/raulcorreia7/bof3-downloads/releases). This repository builds
`bof3-enhanced` plus `bof3-classic-headless` (for cross-edition parity tests) and `bof3-classic-psx`
(the matching PlayStation 1 binary). Enhancements (`bof3_engine`, overlay UI, cheats, rewind, save
states, settings table, `toml++`, `stb`, `ui2d`, `lz4`) are never linked into Classic targets.

## Edition contract

The product names are **bof3-classic** and **bof3-enhanced**. The matching `bof3-decomp` repository
remains the independent preservation authority.

| Edition       | Game implementation                               | PS1                                      | Native PC / other targets                                          |
| ------------- | ------------------------------------------------- | ---------------------------------------- | ------------------------------------------------------------------ |
| bof3-classic  | Matching C89 source, faithful behavior            | Existing matching build                  | Minimal standalone host frontend (`bof3-classic` repository)       |
| bof3-enhanced | Same baseline with explicit portable enhancements | Planned adapted, non-matching MIPS build | Feature-selectable host application (`bof3-enhanced` in this repo) |

- **Faithful baseline (`--vanilla`):** Running `bof3-enhanced --vanilla` (or disabling all
  enhancements) runs at 1x VRAM, nearest scaling, Console PAR `128/105`, 15-bit RGB555 with hardware
  dither, `59.826 Hz` NTSC pacing, modelled 1x/2x CD timing, no HUD, no rewind, no crash backup, no
  intro fade, and no cheats, matching `bof3-classic` state digests bit-for-bit. `--vanilla` also
  disables the loading/caching toggles in
  [Architecture](architecture.md#loading-caching-and-async-scratch).
- **Compatibility rule:** All builds (`bof3-enhanced`, `bof3-classic-headless`, and `bof3-classic`)
  share standard 128 KB `.mcr` memory cards and produce identical parity digests (`ram`,
  `scratchpad`, `vram`, `spu_ram`, `audio_pcm`, `display_on`) with additions off. Config files
  written with all features load cleanly in stripped builds with compiled-out keys ignored and
  preserved on save.

## Feature modules

<!-- BEGIN GENERATED:tiers -->

| feature             | default | vanilla    |
| ------------------- | ------- | ---------- |
| hud                 | Off     | Diagnostic |
| input_display       | Off     | Disabled   |
| screenshot          | Off     | Diagnostic |
| crash_recorder      | Off     | Diagnostic |
| rewind              | Off     | Disabled   |
| fast_forward        | Off     | Disabled   |
| battle_fast_forward | Off     | Disabled   |
| crash_backup        | Off     | Disabled   |
| auto_save_area      | Off     | Disabled   |
| widescreen          | Off     | Disabled   |
| video_filters       | Off     | Disabled   |
| texture_scale       | Off     | Disabled   |
| audio_filters       | Off     | Disabled   |
| skip_logo           | Off     | Disabled   |
| fast_cd_load        | Off     | Disabled   |
| fast_story          | Off     | Disabled   |
| cheats              | Off     | Disabled   |
| feedback            | Off     | Disabled   |

<!-- END GENERATED:tiers -->

SDL builds of Enhanced register compiled modules with session callbacks
(`src/engine/features/registry.*`). Heavy optional dependencies keep explicit switches (such as
`BOF3_PK4` and `BOF3_RETROACHIEVEMENTS`). The `bof3-classic-headless` target runs console emulation
with file output and no SDL providers; Classic PS1 runs the matching game on console hardware and
BIOS. Both Classic targets omit the Enhanced registry.

## One source, two targets

- **PlayStation 1 (`bof3-classic-psx`):** Built directly from `third_party/bof3-decomp` and verified
  against all 428 original images via `make bof3-classic-psx` when the MIPS toolchain and original
  disc are present. No host layer exists on PS1 hardware.
- **Native (`bof3-classic` / `bof3-classic-headless`):** The same decompiled game code runs over the
  shared PSX machine and a thin host layer. Build desktop `bof3-classic` from the standalone
  `bof3-classic` repository; this tree retains `bof3-classic-headless` (guarded by
  `classic_headless_symbol_check`) for cross-edition parity tests.

## Native preview notes

Opening, motion, audio, and scene timing can still differ from an original PlayStation console. Use
separate saves when testing. Native builds make no hardware timing or competitive speedrun
guarantee; use original hardware or a permitted emulator and check the
[category rules](https://www.speedrun.com/bof3) before submitting a speedrun.

## Tested faithfulness contract

Every Classic default is fixed at hardware behavior and guarded by an automated test or boundary
check:

| Area                  | Hardware behavior                                                                                                   | Source                                   | Guard                                         |
| --------------------- | ------------------------------------------------------------------------------------------------------------------- | ---------------------------------------- | --------------------------------------------- |
| Resolution & sampling | 1x VRAM (`internal_res = 1`), nearest output & texture sampling, no post filters                                    | PSX-SPX GPU                              | `classic_parity_test`                         |
| Aspect ratio          | Exact PS1 visible area PAR (`128/105` for NTSC 320x240, `2560/2800 * 4/3`)                                          | PSX-SPX GPU Video Timings + ITU-R BT.601 | `classic_parity_test`                         |
| Color & dithering     | 15-bit RGB555 output; 4x4 Bayer dithering obeys GP0 `E1h` bit 9 (`PSYZ_DITHER_AUTO`)                                | PSX-SPX GP0 `E1h`                        | `classic_parity_test`, `gpu_conformance_test` |
| Frame pacing          | Progressive NTSC `59.826 Hz` (`29913/500`) / PAL `50 Hz`, machine-time paced (`kVsyncOff`)                          | PSX-SPX GPU Video Timings                | `classic_parity_test`, `engine_test`          |
| HBlank / `VSync(1)`   | Deterministic GPU-cycle HBlank model (`3413` NTSC / `3406` PAL cycles/line, reaches `>= 0xF1`)                      | PSX-SPX GPU Timings                      | `classic_parity_test`, `audio_cd_vsync_test`  |
| Audio                 | 44.1 kHz stereo SPU (Gaussian interp, reverb, noise, PMON, sweep, capture), no host low-pass                        | PSX-SPX SPU                              | `classic_parity_test`, `audio_test`           |
| CD-ROM                | Modelled 1x/2x seek & sector cadence (`fast_cd_load = false`)                                                       | PSX-SPX CD-ROM                           | `classic_parity_test`, `audio_cd_vsync_test`  |
| Memory cards          | Standard 128 KB raw images (`card1`/`card2`), hardware VBlank latency                                               | PSX-SPX Memory Card                      | `classic_parity_test`, `memcard_test`         |
| Input                 | Digital pad (`0x41`) on port 1, fixed keyboard + gamepad + mobile touch pad, no turbo                               | PSX-SPX Controllers                      | `classic_parity_test`                         |
| CLI & config          | Only `[DISC]`, `--fullscreen`, `--version`, `--build-info`, `--help`; only `disc`, `card1`, `card2`, `fullscreen`   | Scope contract                           | `classic_parity_test`                         |
| Link & layer boundary | No `bof3_engine`/cheats/rewind/UI2D/ImGui; no `<SDL3/...>` above frontend (desktop Classic lives in `bof3-classic`) | `arch_rules.txt`                         | `classic_headless_symbol_check`, `make lint`  |

## Host policies and porting interfaces

- **Display refresh != 59.826 Hz:** Pace strictly to deterministic machine time via
  `platform::PacedLoop` (`kVsyncOff`), never to host display VSync.
- **Audio device rate != 44.1 kHz:** SPU renders natively at 44.1 kHz; resampling occurs only at the
  host audio device boundary (`platform::AudioOut`).
- **Touch-only devices (iOS / Android):** A fixed minimal on-screen PS1 pad activates only on touch
  input when no physical controller is connected.
- **Single GPU backend & shader set:** `src/engine/platform/video/sdl/device.cpp` requests SDL3's
  Vulkan driver with SPIR-V shaders everywhere (macOS/iOS via MoltenVK, or build-time SPIR-V
  cross-compile for Metal with no second hand-written shader set).

Because `src/engine/runtime`, `src/games/bof3`, `src/compat/psx`, `src/engine/core`, and
`src/engine/platform/api` never include SDL headers (enforced by `arch_rules.txt`), bringing Classic
to a new OS or console requires implementing only five narrow host interfaces:

- **Video:** `psx::IVideo` (`src/compat/psx/gpu/video.h`) and presentation controls
  (`src/engine/platform/video/video.h`).
- **Audio:** `platform::AudioOut` (`src/engine/platform/audio/audio_out.h`).
- **Input:** `platform::DefaultPadHost` (`src/engine/platform/input/pad_input.h`).
- **Window, events & time:** `src/engine/platform/window/host.h`, `src/engine/platform/os/os.h`.
- **Storage:** `psx::ICardStore` (`src/compat/psx/memcard/memcard.h`), `src/engine/core/fs/fs.h`.

```mermaid
flowchart LR
    classic[bof3-classic] --> game[bof3_game + bof3_code]
    classic --> machine[bof3_machine]
    classic --> frontend[bof3_frontend: host, pad_input, gpu_sdl3, audio_out]
    machine --> psx[bof3_psx + bof3_psx_backend] --> core[bof3_core] --> platform[bof3_platform]
```

## Build and run

These commands run in this checkout after [setup](building.md#quick-build). For the standalone
Classic desktop binary, follow the `bof3-classic` repository README.

```sh
# Headless Classic parity runner in this repository
cmake --preset linux-x64 -DBOF3_GAME=ON && cmake --build --preset linux-x64 --target bof3-classic-headless -j
./build/linux-x64/bin/bof3-classic-headless /path/to/"Breath of Fire III (USA).cue"

# Authentic PlayStation 1 binary (requires MIPS toolchain + disc in third_party/bof3-decomp)
make bof3-classic-psx
```

Classic looks for `classic.cfg` next to the executable, then in the user config directory (accepting
legacy `chocolate.cfg` when `classic.cfg` is absent). Either file next to the executable selects
portable storage. Supported keys: `disc`, `card1`, `card2`, and `fullscreen`.
