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

- `[disc]`: optional `url`, JSON `manifest`, `format` (`auto`, `7z`, `zip`, `cue`, `iso`, `bfs`, or
  `manifest`), optional `entry_cue`, optional `extractor_wasm_url` (for pluggable `7z-wasm`
  extraction), optional 64-hex `sha256`, and `cache` (`indexeddb`, `opfs`, `cache-api`, or `none`)
  with streaming progress reporting.
- Archive extraction pipeline (`web/archive_extractor.js`): verifies SHA-256 via Web Crypto, caches
  extracted bundles once per SHA-256, supports built-in zero-dependency `.zip` Deflate
  (`DecompressionStream("deflate-raw")`) and pluggable Emscripten `7z-wasm` adapters, rejects path
  traversal entries, stages files into `/disc/`, resolves `.cue` tracks case-insensitively (or
  synthesizes `auto.cue` for raw `.bin`/`.iso`), and passes `.bfs` files directly through.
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

## Container image

`tools/web.Dockerfile` builds a scratch-based static image on
`ghcr.io/static-web-server/static-web-server:2` using `web/static-web-server.toml`. The builder
stage runs `emscripten/emsdk:7.0.5`, configures and builds the real `bof3-enhanced` `wasm-web`
preset with Emscripten (`BOF3_GAME=ON`, `BOF3_SDL=ON`, `BOF3_ENHANCED=ON`, `BOF3_WASM_THREADS=OFF`,
`FS`, `IDBFS`, `ccall`, `cwrap`, and `callMain` exported) against `--shell-file web/index.html` to
produce `index.html`, `bof3-enhanced.js`, and `bof3-enhanced.wasm`, stages only allowlisted shell
files (`styles.css`, `shell.js`, `sources.js`, `archive_extractor.js`, `sources.toml.example`), and
runs `tools/check_release_assets.py` against `/stage/public`. No retail disc images or
`sources.toml` are bundled.

Server defaults in `web/static-web-server.toml`:

- Port `8080`, root `/public`, directory listing disabled, hidden files ignored.
- On-demand compression (`gzip`, `brotli`, `zstd`, `deflate`) and `application/wasm` MIME type.
- Isolation headers for WebAssembly threads: `Cross-Origin-Opener-Policy: same-origin`,
  `Cross-Origin-Embedder-Policy: require-corp`, `Cross-Origin-Resource-Policy: same-origin`, and
  `X-Content-Type-Options: nosniff`.
- Unlogged `GET /health` endpoint returning HTTP 200.

Build locally:

```sh
make wasm-web-image
# or directly:
docker build -f tools/web.Dockerfile -t bof3-enhanced-web:local .
```

Run with hardened flags (optionally bind-mounting your own `sources.toml` read-only):

```sh
docker run --rm -d --name bof3-web \
  --read-only --cap-drop=ALL --security-opt=no-new-privileges:true \
  -p 127.0.0.1:8080:8080 \
  bof3-enhanced-web:local

# Optional deployment-specific sources.toml:
docker run --rm -d --name bof3-web \
  --read-only --cap-drop=ALL --security-opt=no-new-privileges:true \
  -v "$(pwd)/sources.toml:/public/sources.toml:ro" \
  -p 127.0.0.1:8080:8080 \
  bof3-enhanced-web:local
```

Because the runtime image is scratch-based and ships no `curl` or `wget`, configure your reverse
proxy or container orchestrator to probe `GET /health` externally instead of running an in-container
shell healthcheck.

Multi-arch images (`linux/amd64` and `linux/arm64`) are built by `.github/workflows/web-image.yml`
and published to `ghcr.io/raulcorreia7/bof3-enhanced-web:latest` (and version tags) on `v*` tag
pushes or manual dispatch.
