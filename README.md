# Breath of Fire III Enhanced

**BOF3 projects:** [Workspace](https://github.com/raulcorreia7/bof3) ·
[Decompilation](https://github.com/raulcorreia7/bof3-decomp) ·
[Classic](https://github.com/raulcorreia7/bof3-classic) ·
[Enhanced](https://github.com/raulcorreia7/bof3-enhanced) ·
[Downloads](https://github.com/raulcorreia7/bof3-downloads)
[Tools](https://github.com/raulcorreia7/bof3-tools) ·
[Player](https://github.com/raulcorreia7/bof3-player) ·
[Studio](https://github.com/raulcorreia7/bof3-studio) ·
[Mod packs](https://github.com/raulcorreia7/bof3-modpacks) ·
[Mod releases](https://github.com/raulcorreia7/bof3-mods) ·
[OpenBOF](https://github.com/raulcorreia7/openbof3) ·
[Wiki](https://github.com/raulcorreia7/bof3-wiki) ·
[Status](https://github.com/raulcorreia7/bof3-status) ·
[Remaster toolkit](https://github.com/raulcorreia7/bof3/tree/main/remaster-assets)

A native port of *Breath of Fire III* for the USA release (`SLUS-00422`) with optional features:
widescreen, filters, a settings overlay, and data packs. Bring your own disc image or extracted disc
files. The download contains the port and its documentation.

**No game data is included.** This is a fan project, not affiliated with or endorsed by Capcom.
*Breath of Fire* is a Capcom trademark.

[Gamers](#gamers) · [Modders](#modders) · [Developers](#developers) · [Requirements](#requirements)
· [Docs](#docs)

## Video

[![Breath of Fire 3 - Enhanced video thumbnail](docs/assets/youtube-enhanced.jpg)](https://www.youtube.com/watch?v=ez_YCtzMjKQ)

Watch [Breath of Fire 3 - Enhanced](https://www.youtube.com/watch?v=ez_YCtzMjKQ) on YouTube: a
native PC port of *Breath of Fire III* built from the matching PlayStation decompilation, with
widescreen, filters, a settings overlay, and data packs. (Thumbnail from the YouTube video,
retrieved 2026-12-19.)

## Quick start

1. Get the **Enhanced** archive for your operating system and CPU from the
   [downloads repository](https://github.com/raulcorreia7/bof3-downloads/releases), or install and
   update it in one line (re-run the same line to update the binaries):

   ```sh
   # Linux x64, macOS arm64, Windows x86/x64
   curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
   ```

   ```powershell
   # Windows x64
   irm https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.ps1 | iex
   ```

1. Extract the archive and double-click `bof3-launcher` (`bof3-launcher.exe` on Windows) — no
   terminal is required. The launcher checks for a newer release before the startup movie, then
   opens `bof3-enhanced`. When no update is available or the network is offline it goes straight to
   the game. The first-run setup window can drop, browse for, or validate your USA `.cue`, `.bin`,
   `.iso`, extracted folder or BIN folder, then remembers it in `bof3.toml`.

1. When an update is offered, choose **Update now** to download, verify and install it with rollback
   on failure, preserving saves, mods, `bof3.toml`, guides and language files. Choose **Later** to
   play the current build. A previous install stays at `INSTALL_DIR.previous` for rollback, and
   **Try Again** appears if anything fails.

The installers above and command-line disc paths remain available for scripts:

```sh
bof3-enhanced "/path/to/Breath of Fire III (USA).cue"
```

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
make test                                               # run the unit tests that need no game data
make check                                              # the full gate: format, build, lint and tests
```

Enhanced workspace workflow: do not work directly on `main` or the `enhanced` branch; use a feature
branch or worktree and merge through review. Retail fixes belong in `bof3-decomp` via a pull request
to its `main` branch, then forward-merge into `bof3-decomp/enhanced` and sync into this port. Mod
changes prefer a feature branch on `bof3-mods` before release packaging. Never leak private
workspace repositories into public ports.

## Requirements

To play, you need your USA disc and an Enhanced archive for Linux, macOS or Windows. The
[player guide](docs/play.md) covers startup problems.

To build, you need CMake 3.28+, Ninja, a C++23 compiler (GCC, Clang or MinGW-w64), Python with
PyYAML and, on Linux, the SDL3 development headers. Run `make doctor` to check your host. Current
GCC 16.2 and Clang 23.1 toolchains and CMake 4.5 are tested; Linux release archives keep the Ubuntu
24.04 glibc 2.39 baseline for SteamOS and Steam Deck. [Building](docs/building.md#requirements)
lists every package and option.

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
Classic desktop product builds from that source tree. Only the `bof3-classic-headless` runner stays
here for cross-edition tests. Both source trees have Android build support, and the release
workflows attach test-signed Android APKs (arm64-v8a and x86_64) on self-hosted Android runners or
GitHub-hosted fallback runners. Keep the two development histories separate, bring reviewed Classic
fixes into a topic branch here, and publish only tested artifacts to the
[downloads repository](https://github.com/raulcorreia7/bof3-downloads).

## License

MITNC-1.0; see [LICENSE](LICENSE). [NOTICE](NOTICE) lists the third-party code and its licenses.
