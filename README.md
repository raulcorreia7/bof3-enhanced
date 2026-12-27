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

A native C++23 port of *Breath of Fire III* (`SLUS-00422`) with true widescreen/ultrawide, 60-240+
fps motion smoothing, PGXP geometry precision, quality-of-life options, and `.pk4` mod pack support.

Fan project, not affiliated with Capcom; no game data is included.

[Quick start](#quick-start) · [CLI flags](#common-cli-flags) · [Gamers](#gamers) ·
[Modders](#modders) · [Developers](#developers) · [Docs](#docs)

## Video

[![Breath of Fire 3 - Enhanced video thumbnail](docs/assets/youtube-enhanced.jpg)](https://www.youtube.com/watch?v=ez_YCtzMjKQ)

Watch [Breath of Fire 3 - Enhanced](https://www.youtube.com/watch?v=ez_YCtzMjKQ) on YouTube
(thumbnail retrieved 2026-12-19).

## Quick start

1. Download the archive or APK (`linux-x64`, `windows-x64`, `macos-arm64`, Android `arm64-v8a`, or
   Web) from the [latest release](https://github.com/raulcorreia7/bof3-enhanced/releases/latest)
   (desktop/Android releases bundle `languages.pk4`), or install in one line:

   ```sh
   # Linux x64, macOS arm64
   curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
   ```

   ```powershell
   # Windows x64
   irm https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.ps1 | iex
   ```

1. Extract and run `bof3-launcher` (`bof3-launcher.exe` on Windows) for automatic updates with safe
   rollback, then point the first-run setup at your USA PlayStation disc (`SLUS-00422`: `.cue`,
   `.bin`, `.iso`, or extracted folder containing `SYSTEM.CNF` and `SLUS_004.22`).

1. Or launch `bof3-enhanced` directly with friendly CLI flags:

   ```sh
   bof3-enhanced --disc "/path/to/Breath of Fire III (USA).cue" --preset modern_hd --widescreen auto --fps 120 --fullscreen
   ```

If a launch crashes before presenting a frame, a stale `boot.lock` sentinel triggers safe defaults
automatically without overwriting `bof3.toml`. Pass `--safe-mode` to force recovery explicitly.

## Common CLI flags

Every common option works directly from the command line without environment variables:

| Flag                | What it does                                                                    |
| ------------------- | ------------------------------------------------------------------------------- |
| `--disc PATH`       | Open a `.cue`, `.bin`, `.iso`, or extracted USA disc folder                     |
| `--save-dir DIR`    | Store memory cards (`card1.mcr`, `card2.mcr`) and screenshots in `DIR`          |
| `--preset NAME`     | Pick a look preset (`vanilla`, `enhanced`, `smooth`, `steam_deck`, `modern_hd`) |
| `--difficulty NAME` | Pick a gameplay preset (`off`, `balanced`, `dynamic`, `challenge`, `overdrive`) |
| `--dragon-tier N`   | Set Dragon Trial tier (`-5` to `16`, `0` = Standard)                            |
| `--widescreen MODE` | Set widescreen viewport (`auto`, `16_10`, `16_9`, `21_9`, `32_9`, `off`)        |
| `--fps MODE`        | Set frame limit (`vsync`, `adaptive`, `30`-`240`, `unlimited`)                  |
| `--vsync MODE`      | Set VSync (`auto`, `on`, `off`)                                                 |
| `--scale N`         | Set internal 3D render scale (`0`/auto or `1`-`8`)                              |
| `--mute`            | Silence audio output for this run                                               |
| `--renderer MODE`   | Choose backend (`auto`, `vulkan`, `software`; plus `opengles` on Android)       |
| `--fullscreen`      | Start in borderless fullscreen (`--windowed` for a window)                      |
| `--vanilla`         | Play with faithful PS1 console defaults and all mods/enhancements disabled      |

Run `bof3-enhanced --help-all` for developer and diagnostic flags (`--shader-dir`, `--update-dir`,
`--replay-config-dir`, `--trace-file`, `--frametime-log`, `--gpu-debug`).

## Modern defaults

Enhanced ships ready to play with tuned **Modern** defaults (use `--vanilla` or the **Vanilla**
preset for original presentation and rules):

- **Display and pacing:** borderless fullscreen, automatic window resolution, Follow VSync frame
  limit with Auto VSync (Harmonic VSync Lock on 60/90/120/150/180/240 Hz displays), decoupled
  renderer enabled, pause when unfocused.
- **Rendering:** Auto render resolution (4x on 800p, 5x on 1080p, 6x on 1440p, 8x on 4K), 4x texture
  scaling, CMAA2 post-AA, MSAA 2x, translucent battle occlusion, and Smooth high-refresh motion
  smoothing.
- **Safety and QoL:** rewind and save states disabled by default; Modern progression defaults to XP
  125%, Zeny 2x, drops 3x, items 2x, bench XP 25%, and fish 3x.

## Gamers

| If you want to...                                              | Read                                      |
| -------------------------------------------------------------- | ----------------------------------------- |
| Start playing, install mods, or solve startup problems         | [Player guide](docs/play.md)              |
| Find controls, CLI flags, display options, saves, or TOML keys | [Settings and controls](docs/settings.md) |
| Configure updates, rollback, or install mods                   | [Updates and mods](docs/updates.md)       |
| Verify a download's checksum, provenance, and SBOM             | [Verifying downloads](docs/verifying.md)  |
| See what changed between releases                              | [Changelog](CHANGELOG.md)                 |

## Modders

| If you want to...                       | Read                                 |
| --------------------------------------- | ------------------------------------ |
| Make a PK4 theme, asset, or script pack | [PK4 packs](docs/packs.md)           |
| Build a locale catalog and supply fonts | [Localization](docs/localization.md) |

Optional content is distributed through [mod releases](https://github.com/raulcorreia7/bof3-mods).

## Developers

| If you want to...                                                    | Read                                                                                               |
| -------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------- |
| Build from source and run tests, captures, or graphics checks        | [Building](docs/building.md) and [Testing](docs/testing.md)                                        |
| Find engine interfaces, hook ABI, or mod API                         | [Architecture](docs/architecture.md), [Hook ABI](docs/hook-abi.md), and [Mod API](docs/mod-api.md) |
| Understand PGXP, widescreen, 60-240fps smoothing, and RGB24 video    | [Rendering](docs/rendering.md)                                                                     |
| Inspect overlay tabs, boundaries, and navigation                     | [Overlay](docs/overlay.md)                                                                         |
| Replay routes, crash bundles, and VBlank timing traces               | [Routes and timing](docs/routes.md)                                                                |
| Measure frame pacing, CPU, and memory locally or on a remote machine | [Benchmarking](docs/benchmarking.md) and [Remote deployment](docs/deploy.md)                       |
| Prepare release artifacts or check CI runner policy                  | [Releasing](docs/releasing.md) and [CI runners](docs/ci.md)                                        |

Start from a clean clone:

```sh
make setup                                              # fetch the pinned submodules
make build                                              # build the dev preset binaries
make run DISC="/path/to/Breath of Fire III (USA).cue"   # run the dev preset binary
make test                                               # run the consolidated domain suites + standalone tests
make check                                              # full gate: format, build, lint, and tests
```

Embedded Classic desktop targets have been removed; build Classic from
[bof3-classic](https://github.com/raulcorreia7/bof3-classic).

## Requirements

To play, you need your USA disc (`SLUS-00422`) and a release for `linux-x64`, `windows-x64`,
`macos-arm64`, Android `arm64-v8a`, or Web. See the [player guide](docs/play.md) for
troubleshooting.

To build, you need CMake 3.28+, Ninja, a C++23 compiler (GCC, Clang, or MinGW-w64), Python with
PyYAML, and on Linux the SDL3 development headers. Run `make doctor` to check your host.
[Building](docs/building.md#requirements) lists every package and preset.

## Docs

See [docs/README.md](docs/README.md) for the full documentation index, including:

- [Classic and edition contract](docs/classic.md): Classic vs Enhanced, feature modules, and
  `--vanilla`.
- [Virtual disc files](docs/virtual-disc.md): how EMI archives reach native modules.
- [Porting and parity](docs/porting.md): bringing up a new host and lockstep divergence workflows.
- [Quality-of-life design](docs/qol.md) and [RetroAchievements](docs/retroachievements.md).

## Branches

This repository tracks [Classic](https://github.com/raulcorreia7/bof3-classic) as its upstream.
Release workflows attach `linux-x64`, `windows-x64`, `macos-arm64` archives, the Android `arm64-v8a`
APK, and the Web build, with `languages.pk4` bundled on desktop and Android.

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
