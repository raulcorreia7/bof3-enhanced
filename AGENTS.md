# Agent guidance

- Keep the workspace checkout clean. Work in your own topic branch and worktree, never in a shared
  `main` or `enhanced` checkout. Decomp changes use a pull request in the Decomp repository. Never
  leak the private workspace repository into public repositories.
- Keep `third_party/bof3-decomp` read-only (refresh upstream via `make sync`).
- Retail game fixes go to `bof3-decomp` `main` as a pull request first, then sync through
  `bof3-decomp` `enhanced` into Enhanced. Mods target Enhanced and base hook/mod work on the
  `enhanced` branch or an Enhanced worktree; pack sources live in `bof3-modpacks` and releases in
  `bof3-mods`.
- Author commits and PRs as the repository owner only; omit `Co-authored-by` trailers.
- Run tests silently with `SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy`.
- Pass `make format CHECK=1`, `cmake --build --preset linux-x64 -j`,
  `cmake --build --preset linux-x64 --target all_verify_interface_header_sets -j`,
  `ctest --preset linux-x64 --output-on-failure`, and `make lint` before reporting done.
- When touching rendering, overlays, input, or boot/gameplay paths, capture and visually inspect
  offscreen Vulkan screenshots (`--headless --shot ...`) against a real disc image.
- Code comments and docstrings (C, C++, Luau, Python) must explain **what** a symbol or invariant
  does in domain terms (and **why** where non-obvious), never narrating **how** the code works
  step-by-step.
- Follow [CONTRIBUTING.md](CONTRIBUTING.md) for engineering rules and checks.

## Architecture and breadcrumbs

- **Unified base schema (`1`):** Mod manifests (`schema = 1` or `api_version = 1`; `scripts = true`
  or `api = 1`), settings (`schema_version = 1` or `schema = 1`), mod profiles, localization
  catalogs, mod store catalogs, and content registry/state documents all share base version `1`.
  Pack metadata (`version`, `author`, `category`, `min_engine_version`) is supported on all packs.
- **Single mod API boundary:** `tools/ast-grep/check_boundaries.py` enforces that all mod API
  surfaces live under `src/features/mods/v1` and `src/api/mod/mod_api_v1.h`. Do not introduce a
  second versioned mod API directory or `modding::v2` namespace.
- **Optional packs and validator:** `tools/mods/validate_bundle.py` validates selectable `.pk4`
  packs (including hybrid script+asset packs and standalone `movie = true` / `media = true`
  packs) up to 256 MiB and 1,024 entries. The legacy `themes.pk4` bundle is retired; custom user
  `theme = "theme.toml"` packs remain supported.
- **Updater and 60fps opening movie:** Self-updates and content updates preserve `mod-storage/`.
  `ModManager::Install` and `ModStore` perform atomic in-place replacements and remove stale
  `bof3-<id>.pk4` copies. `display.opening_movie` selects `auto`, `native`, `720`, `1080`, or
  `1440` when an optional 60fps movie pack is installed.
- **Public cross-project links:** Pack sources live in
  [bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks), published packs and
  `catalog.toml` live in [bof3-mods](https://github.com/raulcorreia7/bof3-mods), and retail fixes
  go through [bof3-decomp](https://github.com/raulcorreia7/bof3-decomp).
- **Limitations:** Release desktop and Android archives never bundle opening movie videos.
  `--vanilla` disables mods and scripts. `tools/ast-grep/check_boundaries.py` rejects files
  outside `src/features/mods/v1`. PR CI in `check.yml` is gated on `ci` or `full-ci` labels, so
  run the local gates listed above before opening or updating a PR.
