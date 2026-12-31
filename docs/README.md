# Documentation index

This index routes readers to the canonical page for each topic in `docs/` and names its owning
subsystem. Every fact lives in one owning document: when this index disagrees with a linked page or
its owning code, the source wins and this index should be updated.

## Getting started and playing

| Document                     | Purpose                                                                                                   | Owner subsystem                                                                |
| ---------------------------- | --------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------ |
| [play.md](play.md)           | First-run setup, controls overview, updates, packs, saves, and troubleshooting (archive `README.md`).     | `src/hosts/launcher/`, `src/hosts/enhanced/`                                   |
| [settings.md](settings.md)   | Canonical CLI flags, controls, display and lighting options, saves, log paths, and `bof3.toml` reference. | `src/engine/settings/`                                                         |
| [updates.md](updates.md)     | Launcher auto-updates, CLI update tools, rollback, and mod catalog downloads.                             | `src/engine/updater/`, `src/hosts/launcher/`, `src/engine/modding/mod_store.h` |
| [verifying.md](verifying.md) | SHA-256 checksums, Sigstore build-provenance attestations, and SPDX SBOM verification.                    | `.github/workflows/release.yml`, `tools/check_release_assets.py`               |
| [qol.md](qol.md)             | Player guide to QoL toggles, mode presets, scaling, Enemy Action Tickets, and `--vanilla`.                | `src/games/bof3/qol/`, `src/games/bof3/cheats/`, `src/engine/settings/`        |

## Modding and localization

| Document                           | Purpose                                                                                           | Owner subsystem                                                    |
| ---------------------------------- | ------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------ |
| [packs.md](packs.md)               | Selectable `.zip` packs: scripts, themes, profiles, textures, XA audio, and 60fps opening movies. | `src/engine/modding/`, `tools/mods/validate_bundle.py`             |
| [mod-api.md](mod-api.md)           | Luau scripting API, manifest settings, capabilities, data tables, hooks, and SDK modules.         | `src/engine/modding/script/`, `src/sdk/mod/mod_api.h`, `sdk/luau/` |
| [localization.md](localization.md) | Overlay menu languages, disc text export, `l10n_tool.py import`, catalog schema, and fonts.       | `src/engine/modding/languages.cpp`, `src/games/bof3/text/`         |

## Architecture and APIs

| Document                                     | Purpose                                                                                                 | Owner subsystem                                                                                       |
| -------------------------------------------- | ------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------- |
| [architecture.md](architecture.md)           | Layer graph, `VirtualArena`/`ScopedScratch`, `simd_dispatch.h`, `ScenePhase`, layout, and journeys.     | `src/`, `arch_rules.txt`                                                                              |
| [coding-style.md](coding-style.md)           | Coding standards: layer boundaries, naming, prefixes, minimal `#ifdef`, and file layout.                | `src/`, `.clang-format`                                                                               |
| [hook-abi.md](hook-abi.md)                   | Zero-dependency C11 Inversion-of-Control hook ABI and priority bands.                                   | `src/sdk/hooks/bof3_hook_abi.h`                                                                       |
| [classic.md](classic.md)                     | Classic vs Enhanced edition contract, feature modules, `--vanilla` parity, and `bof3-classic-headless`. | `CMakeLists.txt`, `src/engine/`, `src/hosts/headless.cpp`                                             |
| [overlay.md](overlay.md)                     | Six-tab overlay information architecture, component boundaries, `Canvas`/`IDrawBackend`, navigation.    | `src/engine/ui/screens/settings*.cpp`, `src/engine/ui/toolkit/`                                       |
| [rendering.md](rendering.md)                 | PGXP subpixel precision, widescreen/ultrawide, 60-240+ fps motion smoothing, and RGB24 transitions.     | `src/compat/psx/gpu/`, `src/games/bof3/`, `src/engine/platform/video/`, `src/engine/platform/window/` |
| [virtual-disc.md](virtual-disc.md)           | Path-addressed disc adapter (`IDiscFileSystem`, `OpenFileDisc`) and EMI loads.                          | `src/compat/psx/cdrom/`                                                                               |
| [retroachievements.md](retroachievements.md) | Optional offline RetroAchievements probe and integration boundaries.                                    | `src/engine/achievements/`                                                                            |
| [scaling-balance.md](scaling-balance.md)     | Scaling curves, Dragon Tier monotonicity, crit catch-up, turn regen, and balance bounds.                | `src/engine/scaling/`                                                                                 |

## Building, testing, and measurement

| Document                               | Purpose                                                                                            | Owner subsystem                                                  |
| -------------------------------------- | -------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------- |
| [building.md](building.md)             | Requirements, CMake presets, quick builds, Android cross-build, and check commands.                | `CMakeLists.txt`, `CMakePresets.json`, `Makefile`, `android/`    |
| [porting.md](porting.md)               | Adding a platform preset and running lockstep parity/divergence workflows.                         | `src/engine/platform/`, `tools/reference/`                       |
| [testing.md](testing.md)               | Test layers, doctest, checkpoints, headless `report.json`/tracing, and UI/graphics testing matrix. | `tests/`, `tools/checkpoints.py`, `src/engine/diagnostics/`      |
| [routes.md](routes.md)                 | Scripted simulation route syntax, crash bundle replay, retail cases, and VBlank digest timing.     | `tests/routes/`, `tools/route.py`, `tools/simulate.py`           |
| [benchmarking.md](benchmarking.md)     | Local gameplay benchmarks, scenarios, metrics, and baseline comparison.                            | `tools/bench.py`                                                 |
| [dev-room.md](dev-room.md)             | Developer-mode debugging workbench, world room layout, and registration API.                       | `src/sdk/runtime/dev_room.h`, `src/engine/ui/screens/dev_room.h` |
| [developer-mode.md](developer-mode.md) | `--dev-mode`, hotkeys, hot reload, console commands, Profiler HUD, and Inspector tabs.             | `src/engine/dev/`, `src/engine/ui/screens/{console,dev_hud}.*`   |

## Releases, CI, and deployment

| Document                     | Purpose                                                                          | Owner subsystem                                                               |
| ---------------------------- | -------------------------------------------------------------------------------- | ----------------------------------------------------------------------------- |
| [releasing.md](releasing.md) | Release cadence, editions, tools, checklist, and dry-run packaging.              | `.github/workflows/release.yml`, `tools/release_build.sh`, `tools/package.sh` |
| [ci.md](ci.md)               | Runner selection policy, repository variables, workflow jobs, and runner limits. | `.github/workflows/`                                                          |

## Companion repository docs

- [README.md](../README.md): project overview and quick links by reader role.
- [AGENTS.md](../AGENTS.md): contributor and coding-agent rules, gates, and breadcrumbs.
- [CONTRIBUTING.md](../CONTRIBUTING.md): engineering standards, branch rules, and changelog rules.
- [llms.txt](../llms.txt): concise inference-time discovery index for agents and LLMs.
- [CHANGELOG.md](../CHANGELOG.md): player-visible release history.
- [steam/README.md](../steam/README.md): Steam shortcut installers and artwork assets.
- [tools/mods/README.md](../tools/mods/README.md): pack bundle validator and Luau SDK checker.
