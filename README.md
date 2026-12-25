# Breath of Fire III Enhanced

**BOF3 projects:** [Decompilation](https://github.com/raulcorreia7/bof3-decomp) ·
[Classic](https://github.com/raulcorreia7/bof3-classic) ·
[Enhanced](https://github.com/raulcorreia7/bof3-enhanced) ·
[Downloads](https://github.com/raulcorreia7/bof3-downloads) ·
[Tools](https://github.com/raulcorreia7/bof3-tools) ·
[Player](https://github.com/raulcorreia7/bof3-player) ·
[Mod packs](https://github.com/raulcorreia7/bof3-modpacks) ·
[Mod releases](https://github.com/raulcorreia7/bof3-mods) ·
[Wiki](https://github.com/raulcorreia7/bof3-wiki) ·
[Status](https://github.com/raulcorreia7/bof3-status)

A native port of *Breath of Fire III* (`SLUS-00422`) with widescreen, modern visuals,
quality-of-life options, and mod pack support.

Fan project, not affiliated with Capcom; no game data is included.

[Gamers](#gamers) · [Modders](#modders) · [Developers](#developers) · [Requirements](#requirements)
· [Docs](#docs)

## Video

[![Breath of Fire 3 - Enhanced video thumbnail](docs/assets/youtube-enhanced.jpg)](https://www.youtube.com/watch?v=ez_YCtzMjKQ)

Watch [Breath of Fire 3 - Enhanced](https://www.youtube.com/watch?v=ez_YCtzMjKQ) on YouTube: a
native PC port of *Breath of Fire III* built from the matching PlayStation decompilation, with
widescreen, filters, a settings overlay, and data packs. (Thumbnail from the YouTube video,
retrieved 2026-12-19.)

## Quick start

1. Download the Enhanced archive or APK for your platform (`linux-x64`, `windows-x64`,
   `macos-arm64`, or Android `arm64-v8a`) from the
   [latest release](https://github.com/raulcorreia7/bof3-enhanced/releases/latest) (a Web build is
   also published on release, and desktop/Android releases bundle `languages.pk4`), or install and
   update in one line:

   ```sh
   # Linux x64, macOS arm64
   curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
   ```

   ```powershell
   # Windows x64
   irm https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.ps1 | iex
   ```

1. Extract the archive and point the launcher at your own USA PlayStation disc (`SLUS-00422`): drop,
   browse for, or pass your `.cue`, `.bin`, `.iso`, or extracted disc folder containing `SYSTEM.CNF`
   and `SLUS_004.22`. The launcher remembers the path in `bof3.toml`.

1. Double-click `bof3-launcher` (`bof3-launcher.exe` on Windows) to launch and check for updates
   with safe rollback on failure, or run the binary directly:

   ```sh
   bof3-enhanced "/path/to/Breath of Fire III (USA).cue"
   ```

If a launch crashes before presenting a frame, a stale `boot.lock` sentinel triggers safe defaults
automatically without overwriting `bof3.toml`. Pass `--safe-mode` to force recovery explicitly.

## Modern defaults

Enhanced ships ready to play with tuned **Modern** defaults (use `--vanilla` or the **Vanilla**
preset for original presentation and rules):

- **Display and pacing**: borderless fullscreen, automatic window resolution, Follow VSync frame
  limit with Auto VSync (harmonic VSync lock on 60/90/120/150/180/240 Hz displays), decoupled
  renderer enabled, pause when unfocused.
- **Rendering**: Auto render resolution (matches display cleanly: 4x on 800p, 5x on 1080p, 6x on
  1440p, 8x on 4K), 4x texture scaling, CMAA2 post-AA, MSAA 2x, translucent battle occlusion, and
  Smooth high-refresh motion smoothing.
- **Safety and QoL**: rewind and save states disabled by default; Modern progression rates default
  to XP 125%, Zeny 2×, drops 3×, items 2×, bench XP 25%, and fish 3×.

## Gamers

| If you want to…                                                     | Read                                      |
| ------------------------------------------------------------------- | ----------------------------------------- |
| Start playing, install mods, or solve startup problems              | [Player guide](docs/play.md)              |
| Configure the update source, channel or custom release feed         | [Updates and mods](docs/updates.md)       |
| Find the default controls, change the picture, or locate your saves | [Settings and controls](docs/settings.md) |
| Verify a download's checksum, provenance and SBOM                   | [Verifying downloads](docs/verifying.md)  |
| Check for game updates, rollback or install mods                    | [Updates and mods](docs/updates.md)       |
| See what changed between releases                                   | [Changelog](CHANGELOG.md)                 |

## Modders

| If you want to…                         | Read                                 |
| --------------------------------------- | ------------------------------------ |
| Make a PK4 theme or profile pack        | [PK4 packs](docs/packs.md)           |
| Build a locale catalog and supply fonts | [Localization](docs/localization.md) |

Optional content is distributed through [mod releases](https://github.com/raulcorreia7/bof3-mods).

## Developers

| If you want to…                                                            | Read                                                                                                                          |
| -------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------- |
| Build from source and run the test suites                                  | [Building](docs/building.md) and [testing](docs/testing.md)                                                                   |
| Find engine interfaces, understand the port, or inspect a run              | [Architecture](docs/architecture.md), [hook ABI](docs/hook-abi.md), [mod API](docs/mod-api.md) and [observe](docs/observe.md) |
| Check the design decisions behind quality-of-life features or achievements | [Quality-of-life design](docs/qol.md) and [RetroAchievements probe](docs/retroachievements.md)                                |
| Measure frame pacing, CPU and memory locally                               | [Benchmarking](docs/benchmarking.md)                                                                                          |
| Deploy, debug, profile and benchmark on a remote Linux machine (Deck)      | [Remote deployment](docs/deploy.md)                                                                                           |
| Prepare and verify release artifacts                                       | [Releasing](docs/releasing.md)                                                                                                |
| Understand runner selection, profiles and cross-compile limits             | [CI runners](docs/ci.md)                                                                                                      |

Start from a clean clone:

```sh
make setup                                              # fetch the pinned submodules
make build                                              # build the dev preset binaries
make run DISC="/path/to/Breath of Fire III (USA).cue"   # run the dev preset binary
make test                                               # run the 7 consolidated domain suites + standalone tests
make check                                              # full gate: format, build, lint and tests
```

Key build and architecture details:

- **10-layer Wave 5 DAG**: see [Architecture](docs/architecture.md) for `platform_api`, domain
  settings headers, `ISettingsRegistry`, `menu_contracts.h`, and `EngineServices`.
- **Native emit cache**: generated decomp C files cache directly through `BOF3_DECOMP_NATIVE_CACHE`
  (default `build/.cache/native-emit`).
- **Target CPU tuning**: pass `CPU_ARCH` (`portable`, `x86-64-v2`, `x86-64-v3`, `steamdeck`, or
  `native`), or use the `linux-x64-steamdeck` and `linux-x64-native` release presets.
- **Test layout**: desktop unit tests are consolidated into 7 domain suites (12 total executables).
- **Balance simulator**: opt in with `-DBALANCE_SIM=ON` to build the standalone C++23 `balance-sim`
  tool (`balance-sim --self-test`).

Embedded Classic desktop targets and legacy build flags have been removed; build Classic from
[bof3-classic](https://github.com/raulcorreia7/bof3-classic).

## Requirements

To play, you need your USA disc and a release for `linux-x64`, `windows-x64`, `macos-arm64`, or
Android `arm64-v8a` (plus the Web build published on release). The [player guide](docs/play.md)
covers startup problems.

To build, you need CMake 3.28+, Ninja, a C++23 compiler (GCC, Clang or MinGW-w64), Python with
PyYAML and, on Linux, the SDL3 development headers. Run `make doctor` to check your host. PR checks
run on Ubuntu 26.04 with GCC 15 and Android SDK 36 (`ndk;30.0.16248370`), while portable `linux-x64`
release archives keep the Ubuntu 24.04 glibc 2.39 baseline for SteamOS and Steam Deck.
[Building](docs/building.md#requirements) lists every package and option.

## Docs

The tables above route each reader. These pages cover the rest of the port:

- [Profiles and feature modules](docs/tiers.md): what separates Classic from Enhanced?
- [Virtual disc files](docs/virtual-disc.md): how do EMI archives reach the native modules?
- [Overlay boundaries](docs/overlay-components.md): where does a menu row or widget live?
- [Porting and parity](docs/porting.md): how do I bring up a new host or chase a parity bug?
- [Routes](docs/routes.md) and [timing](docs/timing.md): how do I replay and measure a session?
- [Classic in this tree](docs/classic.md): how do the Classic targets here relate to the Classic
  source?
- [PGXP spike](docs/pgxp-spike.md): subpixel geometry and perspective-correct texturing
  (`video.precise_geometry`).

## Branches

This repository tracks [Classic](https://github.com/raulcorreia7/bof3-classic) as its upstream. The
Classic desktop product builds from that source tree; embedded Classic desktop targets have been
removed from this repository. Release workflows attach `linux-x64`, `windows-x64`, `macos-arm64`
archives, the Android `arm64-v8a` APK, and the Web build, with `languages.pk4` bundled on desktop
and Android. Keep the two development histories separate, bring reviewed Classic fixes into a topic
branch here, and publish tested artifacts to
[releases](https://github.com/raulcorreia7/bof3-enhanced/releases/latest) and the
[downloads repository](https://github.com/raulcorreia7/bof3-downloads).

## Provenance

This project and the underlying [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp)
decompilation started over from a clean slate and contain no code from `loopyd`. Earlier work by
`loopyd` prior to that restart was limited in scope, consisting mainly of an EMI extractor
(`emi-ex`) alongside early code that required continuous cleanup and removal rather than being
carried forward.

Separately, [loopyd/bof3-decompilation](https://github.com/loopyd/bof3-decompilation) is an
unauthorized external project published from a snapshot of private `rebof3-simple` work (its
earliest 324 commits from April to July 2026 are authored by `raulcorreia7`) without permission. A
pull request to remove that private infrastructure
([loopyd/bof3-decompilation#2](https://github.com/loopyd/bof3-decompilation/pull/2)) was closed
without being merged. That repository is unaffiliated with this project.

## License

MITNC-1.0; see [LICENSE](LICENSE). [NOTICE](NOTICE) lists the third-party code and its licenses.
