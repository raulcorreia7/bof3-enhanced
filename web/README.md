# WebAssembly browser shell

This directory contains the static HTML/CSS/JS shell used when linking browser-targeted WebAssembly
builds with Emscripten (`bof3_configure_wasm_executable(<target> BROWSER)`).

## Design guarantees

- Zero bundled retail disc images, copyrighted assets, or opening movie videos.
- Users supply their own legal PlayStation disc image (`.cue` + `.bin` or `.iso`), staged locally
  into MEMFS under `/disc/` without network uploads.
- Saves persist locally in IndexedDB via Emscripten `IDBFS` under `/saves/`, with explicit
  import/export support for `.mcr`, `.mcd`, and `.srm` memory cards.

## Headless build and tests

Configure and verify the headless Node.js WebAssembly presets with:

```sh
make wasm-dev
make test-wasm
make wasm-release
```

`tools/check_release_assets.py` checks this directory for forbidden movie packs and retail disc
images as part of the release asset test suite.
