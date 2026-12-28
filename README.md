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

A native C++23 port of *Breath of Fire III* (`SLUS-00422`) with true widescreen and ultrawide,
60-240+ fps motion smoothing, PGXP geometry precision, quality-of-life and balance options, and
`.pk4` mod pack support.

Fan project, not affiliated with Capcom; bring your own USA PlayStation disc (`SLUS-00422`). No game
data is included.

[Quick start](#quick-start) · [Players](#players) · [Modders](#modders) · [Developers](#developers)
· [Credits](#credits)

## Video

[![Breath of Fire 3 - Enhanced video thumbnail](docs/assets/youtube-enhanced.jpg)](https://www.youtube.com/watch?v=ez_YCtzMjKQ)

Watch [Breath of Fire 3 - Enhanced](https://www.youtube.com/watch?v=ez_YCtzMjKQ) on YouTube
(thumbnail retrieved 2026-12-19).

## Quick start

1. Install with one command, or download an archive or APK (`linux-x64`, `windows-x64`,
   `macos-arm64`, Android `arm64-v8a`, or Web) from the
   [latest release](https://github.com/raulcorreia7/bof3-enhanced/releases/latest):

   ```sh
   # Linux x64, macOS arm64
   curl -fsSL https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.sh | bash
   ```

   ```powershell
   # Windows x64
   irm https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.ps1 | iex
   ```

1. Run `bof3-launcher` (`bof3-launcher.exe` on Windows) for automatic updates with rollback, then
   point the first-run window at your USA PlayStation disc (`SLUS-00422`: `.cue`, `.bin`, `.iso`, or
   extracted folder containing `SYSTEM.CNF` and `SLUS_004.22`).

1. Or launch `bof3-enhanced` directly with CLI flags:

   ```sh
   bof3-enhanced --disc "/path/to/Breath of Fire III (USA).cue" \
     --preset modern_hd --widescreen auto --fps 120 --fullscreen
   # Pass --vanilla for retail PS1 presentation and rules:
   bof3-enhanced --disc "/path/to/Breath of Fire III (USA).cue" --vanilla
   ```

See [Settings and controls](docs/settings.md) for the full CLI and `bof3.toml` reference. If a
launch crashes before showing a frame, a leftover `boot.lock` file recovers with safe defaults
without overwriting `bof3.toml` (pass `--safe-mode` to force recovery).

## Players

| If you want to...                                           | Read                                       |
| ----------------------------------------------------------- | ------------------------------------------ |
| Set up your disc, controls, saves, or fix startup issues    | [Player guide](docs/play.md)               |
| Look up CLI flags, hotkeys, display options, or `bof3.toml` | [Settings and controls](docs/settings.md)  |
| Understand QoL, difficulty presets, and `--vanilla`         | [Quality-of-life and balance](docs/qol.md) |
| Configure updates, rollback, or install mods                | [Updates and mods](docs/updates.md)        |
| Verify a download's checksum, provenance, and SBOM          | [Verifying downloads](docs/verifying.md)   |
| See what changed between releases                           | [Changelog](CHANGELOG.md)                  |

## Modders

| If you want to...                       | Read                                 |
| --------------------------------------- | ------------------------------------ |
| Make a PK4 theme, asset, or script pack | [PK4 packs](docs/packs.md)           |
| Use the Luau scripting API              | [Mod API](docs/mod-api.md)           |
| Build a locale catalog and supply fonts | [Localization](docs/localization.md) |

Optional packs are distributed through [mod releases](https://github.com/raulcorreia7/bof3-mods).

## Developers

| If you want to...                                   | Read                                                                                               |
| --------------------------------------------------- | -------------------------------------------------------------------------------------------------- |
| Build from source and run tests                     | [Building](docs/building.md) and [Testing](docs/testing.md)                                        |
| Explore layers, hook ABI, and rendering pipeline    | [Architecture](docs/architecture.md), [Hook ABI](docs/hook-abi.md), [Rendering](docs/rendering.md) |
| Inspect overlay tabs, routes, or local benchmarks   | [Overlay](docs/overlay.md), [Routes](docs/routes.md), [Benchmarking](docs/benchmarking.md)         |
| Check Classic parity, porting, or release workflows | [Classic contract](docs/classic.md), [Porting](docs/porting.md), [Releasing](docs/releasing.md)    |

Build from a clean clone (requires CMake 3.28+, Ninja, a C++23 compiler, Python with PyYAML, and
SDL3 headers on Linux; run `make doctor` to check):

```sh
make setup                                              # fetch pinned submodules
make build                                              # build dev binaries
make run DISC="/path/to/Breath of Fire III (USA).cue"   # launch dev build
make test                                               # run unit tests
make check                                              # full gate: format, build, lint, tests
```

See [docs/README.md](docs/README.md) for the complete documentation index.

## Credits

Thanks to the developers who contributed code, matching work, and reverse-engineering research
across [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp) and `bof3-enhanced`:

- **Kevin Kline** ([@kerokline](https://github.com/kerokline)): authored **Hide Painted Shadows** in
  `bof3-enhanced` (palette-index ground shadow removal and per-sprite exception rules), contributed
  123 matching and `Coord` frame-analysis commits to `bof3-decomp`, and authored
  [BreathOfFire3PCPort](https://github.com/kerokline/BreathOfFire3PCPort).
- **masentow** ([@masentow](https://github.com/masentow)): native port contributions and 22
  function-matching and naming commits in `bof3-decomp` across `SLUS`, battle, fishing, menus,
  shops, Fairy Village, scenarios, and areas.
- **Landon Hobbs** ([@landonhobbs9-bit](https://github.com/landonhobbs9-bit)): 14 commits and
  research in `bof3-decomp` reverse-engineering and naming battle mechanics, stat and resistance
  tables, dragon transforms, enemy skill learning, Influence and Examine flags, and party spawn
  routines.

Foundations and community research: **Xeeynamo** ([PsyZ](https://github.com/Xeeynamo/psyz)) for the
PS1 compatibility runtime, plus BOF3 research references from GlitchedDragon-dev
([BoF3-Data-Doc](https://github.com/GlitchedDragon-dev/BoF3-Data-Doc)), glitch-in-the-herring
([bof3-notes](https://github.com/glitch-in-the-herring/bof3-notes), save and script editors), and
abyssonym ([vast_violence](https://github.com/abyssonym/vast_violence)).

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

MITNC-1.0; see [LICENSE](LICENSE). [NOTICE](NOTICE) lists third-party code and licenses.
