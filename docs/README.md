# Documentation index

This index routes readers to the canonical page for each topic in `docs/` and names its owning
subsystem. Every fact lives in one owning document: when this index disagrees with a linked page or
its owning code, the source wins and this index should be updated.

## Getting started and playing

| Document                     | Purpose                                                                                                    | Owner subsystem                                                  |
| ---------------------------- | ---------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------- |
| [play.md](play.md)           | First-run setup, updates, pack installation, saves, and troubleshooting (packaged as archive `README.md`). | `src/launcher/`, `src/app/enhanced/`                             |
| [settings.md](settings.md)   | Controls, display and lighting options, saves, CLI flags, log paths, and TOML reference.                   | `src/engine/settings/`                                           |
| [updates.md](updates.md)     | Launcher auto-updates, CLI update tools, rollback, and mod catalog downloads.                              | `src/updater/`, `src/launcher/`, `src/features/mods/mod_store.h` |
| [verifying.md](verifying.md) | SHA-256 checksums, Sigstore build-provenance attestations, and SPDX SBOM verification.                     | `.github/workflows/release.yml`, `tools/check_release_assets.py` |
| [qol.md](qol.md)             | Quality-of-life feature design choices and their impact on faithful play.                                  | `src/game/qol/`, `src/engine/settings/`                          |

## Modding and localization

| Document                           | Purpose                                                                                           | Owner subsystem                                                   |
| ---------------------------------- | ------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------- |
| [packs.md](packs.md)               | Selectable `.pk4` packs: scripts, themes, profiles, textures, XA audio, and 60fps opening movies. | `src/features/mods/`, `tools/mods/validate_bundle.py`             |
| [mod-api.md](mod-api.md)           | Luau scripting API, manifest settings, capabilities, data tables, hooks, and SDK modules.         | `src/features/mods/script/`, `src/api/mod/mod_api.h`, `sdk/luau/` |
| [localization.md](localization.md) | Overlay menu languages, disc text export, catalog format, packaging, and bitmap glyphs.           | `src/features/mods/languages.cpp`, `src/game/text/`               |

## Architecture and APIs

| Document                                                             | Purpose                                                                                            | Owner subsystem                                                                |
| -------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------ |
| [architecture.md](architecture.md)                                   | Layer graph, public surface, directory layout, caching, and five runtime journeys.                 | `src/`, `arch_rules.txt`                                                       |
| [coding-style.md](coding-style.md)                                   | Coding standards: layer boundaries, naming, prefixes, minimal `#ifdef`, and file layout.           | `src/`, `.clang-format`                                                        |
| [hook-abi.md](hook-abi.md)                                           | Zero-dependency C11 Inversion-of-Control hook ABI and priority bands.                              | `src/api/hooks/bof3_hook_abi.h`                                                |
| [tiers.md](tiers.md)                                                 | Edition contract between Classic and Enhanced, feature modules, and `--vanilla` parity.            | `CMakeLists.txt`, `src/features/`                                              |
| [classic.md](classic.md)                                             | Classic contract, host policies, link graph, and `bof3-classic-headless` runner.                   | `src/app/classic/`, `src/platform/classic/`                                    |
| [overlay-components.md](overlay-components.md)                       | Where settings menu rows, pages, and overlay widgets live.                                         | `src/ui/screens/settings.cpp`, `src/ui/toolkit/`                               |
| [overlay-architecture.md](overlay-architecture.md)                   | Six-tab, max-2-level overlay information architecture and UX rationale.                            | `src/engine/settings/settings_meta.cpp`, `src/ui/screens/settings_pages.cpp`   |
| [virtual-disc.md](virtual-disc.md)                                   | Path-addressed disc adapter (`IDiscFileSystem`, `OpenFileDisc`) and EMI loads.                     | `src/console/cdrom/`                                                           |
| [pgxp-spike.md](pgxp-spike.md)                                       | Subpixel geometry precision and perspective-correct texturing (`video.precise_geometry`).          | `src/console/gpu/`, `src/platform/video/`                                      |
| [motion-smoothing-architecture.md](motion-smoothing-architecture.md) | Pre-projection 3D transform, camera SLERP, discontinuity epochs, and high-Hz VRR motion smoothing. | `src/console/gpu/`, `src/game/`, `src/platform/video/`, `src/platform/window/` |
| [retroachievements.md](retroachievements.md)                         | Optional offline RetroAchievements probe and integration boundaries.                               | `src/features/achievements/`                                                   |
| [scaling-balance.md](scaling-balance.md)                             | Scaling curves, Dragon Tier monotonicity, crit catch-up, turn regen, and 392k-perm simulator data. | `src/scaling/`, `tools/balance_sim/`                                           |

## Building, testing, and measurement

| Document                                         | Purpose                                                                                | Owner subsystem                                               |
| ------------------------------------------------ | -------------------------------------------------------------------------------------- | ------------------------------------------------------------- |
| [building.md](building.md)                       | Requirements, CMake presets, quick builds, Android cross-build, and check commands.    | `CMakeLists.txt`, `CMakePresets.json`, `Makefile`, `android/` |
| [porting.md](porting.md)                         | Adding a platform preset and running lockstep parity/divergence workflows.             | `src/platform/`, `tools/reference/`                           |
| [testing.md](testing.md)                         | Test layer selection, unit-test framework, gameplay checks, and checkpoint replay.     | `tests/`, `tools/checkpoints.py`                              |
| [ui-graphics-testing.md](ui-graphics-testing.md) | Graphics permutation matrix, visual FX checks, and overlay UI verification steps.      | `src/platform/video/`, `src/ui/`, `tests/console/`            |
| [routes.md](routes.md)                           | Scripted simulation route syntax, crash bundle replay, and retail test cases.          | `tests/routes/`, `tools/route.py`, `tools/simulate.py`        |
| [observe.md](observe.md)                         | Headless capture outputs (`report.json` schema 1), runtime tracing, and profiling.     | `tools/simulate.py`, `src/engine/diagnostics/`                |
| [timing.md](timing.md)                           | Interpreting seven-column VBlank digest logs and display cadence runs.                 | `tools/reference/`, `src/engine/diagnostics/`                 |
| [benchmarking.md](benchmarking.md)               | Local gameplay benchmarks, scenarios, metrics, and baseline comparison.                | `tools/bench.py`                                              |
| [dev-room.md](dev-room.md)                       | Developer-mode debugging workbench, world room layout, and registration API.           | `src/api/runtime/dev_room.h`, `src/ui/screens/dev_room.h`     |
| [developer-mode.md](developer-mode.md)           | `--dev-mode`, hotkeys, hot reload, console commands, Profiler HUD, and Inspector tabs. | `src/engine/dev/`, `src/ui/screens/{console,dev_hud}.*`       |

## Releases, CI, and deployment

| Document                     | Purpose                                                                          | Owner subsystem                                                               |
| ---------------------------- | -------------------------------------------------------------------------------- | ----------------------------------------------------------------------------- |
| [releasing.md](releasing.md) | Release cadence, editions, tools, checklist, and dry-run packaging.              | `.github/workflows/release.yml`, `tools/release_build.sh`, `tools/package.sh` |
| [ci.md](ci.md)               | Runner selection policy, repository variables, workflow jobs, and runner limits. | `.github/workflows/`                                                          |
| [deploy.md](deploy.md)       | Remote container build, package, deploy, debug, and profile workflow.            | `tools/deploy.sh`, `tools/deploy.Dockerfile`                                  |

## Companion repository docs

- [README.md](../README.md): project overview and quick links by reader role.
- [AGENTS.md](../AGENTS.md): contributor and coding-agent rules, gates, and breadcrumbs.
- [CONTRIBUTING.md](../CONTRIBUTING.md): engineering standards, branch rules, and changelog rules.
- [llms.txt](../llms.txt): concise inference-time discovery index for agents and LLMs.
- [CHANGELOG.md](../CHANGELOG.md): player-visible release history.
- [steam/README.md](../steam/README.md): Steam shortcut installers and artwork assets.
- [tools/mods/README.md](../tools/mods/README.md): pack bundle validator and Luau SDK checker.
