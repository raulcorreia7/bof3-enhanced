# WebAssembly browser shell

This directory contains the static HTML/CSS/JS shell used when linking browser-targeted WebAssembly
builds with Emscripten (`bof3_configure_wasm_executable(<target> BROWSER)`).

## Design guarantees

- Zero bundled retail disc images, copyrighted assets, copyrighted URLs, or opening movie videos.
- Users supply their own legal PlayStation disc image (`.cue` + `.bin` or `.iso`), staged locally
  into MEMFS under `/disc/` without network uploads.
- Saves persist locally in IndexedDB via Emscripten `IDBFS` under `/saves/`, with explicit
  import/export support for `.mcr`, `.mcd`, `.srm`, and `.bof3save` saves.

## Dynamic source loader (`sources.toml`)

Copy `web/sources.toml.example` to `web/sources.toml` (gitignored) when hosting your own web
deployment. At runtime, `web/shell.js` calls `fetch("./sources.toml")` and validates strict
`schema = 1` via `web/sources.js`:

- `[disc]`: optional `url`, JSON `manifest`, optional 64-hex `sha256`, and `cache` (`indexeddb`,
  `cache-api`, or `none`) with streaming progress reporting.
- `[[mods]]` and `[[catalogs]]`: optional `.pk4` and `catalog.toml` URLs with optional `sha256`
  verification, staged into `/mods/` and `/catalogs/`.
- `[saves]`: `backend` (`idbfs` or `memory`), `mount` (default `/saves`), `format` (`auto`,
  `classic`, or `modern`), and `default_card`.
- `[runtime]`: `renderer` (`auto`, `webgl2`, `webgpu`, or `software`), `threads`, `dev_mode`,
  `vanilla`, and `locale`.

When `./sources.toml` returns 404, the shell falls back cleanly to local drag-and-drop and file
picker loading.

## Headless build and tests

Configure and verify the headless Node.js WebAssembly presets with:

```sh
make wasm-dev
make test-wasm
make wasm-release
```

`tools/check_release_assets.py` checks this directory for forbidden movie packs and retail disc
images as part of the release asset test suite.
