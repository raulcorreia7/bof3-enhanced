# WebAssembly browser shell

This directory contains the HTML, CSS and strict TypeScript shell used when linking browser-targeted
WebAssembly builds with Emscripten (`bof3_configure_wasm_executable(<target> BROWSER)`).

## Design guarantees

- Zero bundled retail disc images, copyrighted assets, copyrighted URLs, or opening movie videos.
- Users supply their own legal PlayStation disc image (`.cue` + `.bin` or `.iso`), mounted under
  `/disc/` without uploading local files.
- Saves persist locally in IndexedDB via Emscripten `IDBFS` under `/saves/`, with explicit
  import/export support for `.mcr`, `.mcd`, `.srm`, and `.bof3save` saves.

## Streaming build

Use TypeScript 7, esbuild 0.28 and Node 26 on PATH. From the repository root, run

```sh
make -C web test
emcmake cmake --preset wasm-web -DCMAKE_BUILD_TYPE=Debug -DBOF3_SIM=ON \
  "-DCMAKE_EXE_LINKER_FLAGS=-sASYNCIFY=1 -sASYNCIFY_STACK_SIZE=65536 --js-library=$PWD/web/dist/wasm_fs.js"
cmake --build --preset wasm-web --target bof3-enhanced
```

Edit only the TypeScript sources. The web build checks strict types and regenerates the three public
ES modules for the container allowlist. The private Emscripten library stays in `web/dist`. Serve
the linked HTML, engine JS and WASM alongside those three modules and `styles.css`. Use a
mod-capable engine (`BOF3_PK4=ON`) for mod and asset pack flags. Numeric scene setup requires a
non-Release engine with the simulation harness. A compatible snapshot can be used instead. The stock
container configuration lacks the Asyncify flags and uses full-file loading.

The wasm32 adapter suspends a complete WASI read while the browser fetches missing data. Local
tracks use File slices, including snapshots from OPFS. HTTP servers must expose byte ranges,
Content-Length, Content-Range and any ETag to the client. A changed ETag or malformed 206 aborts the
read. One 24 MiB LRU holds 256 KiB blocks across all inputs. Standalone archives, sources with a
whole-file digest, and hosts without range metadata retain the full MEMFS path.

## Studio iframe

Serve the selected engine with `?embed=studio`. The bridge trusts the direct same-origin parent. For
a separate trusted deployment, put its exact HTTP(S) origin in a `studio-origin` meta tag in the
engine HTML. The parent should verify the iframe window and origin on every reply.

1. After `bof3:ready`, send `bof3:mount-inputs` with `disc` and optional `mods`, `modIds`, `assets`
   and `saves`. A local disc has `kind: "local"` and a `files` array. Each entry supplies a relative
   name and a File, file handle, bytes, URL, or size and a shared transferred MessagePort. A remote
   disc supplies `kind: "url"`, `url` and optionally `totalBytes`. For the Studio server use
   `disc: {kind: "none"}` and optionally `serverUrl`.
1. Answer `bof3:read-range` on the port with `bof3:read-range-result`, echoing `requestId`, `offset`
   and `length`, plus `ok` and a transferred ArrayBuffer in `buffer`. Requests also identify the
   resource and name.
1. Stage `bof3:stage-scene` with a payload containing a numeric area, encounter or spell, then send
   `bof3:play-slice` with a payload containing `sliceId`. The server path uses a single ID component
   with slashes and colons replaced by hyphens. The client reads health, disc info, slice manifest
   and optional state from `/api/v1`. Disc ranges and declared assets from the VFS index are fetched
   on first read. `bof3:load-state` also accepts `state` bytes or `stateUrl`.
1. `bof3:apply-settings` takes `preset`, `aspect` and `video`. Changing settings during playback
   restarts the mounted slice. `bof3:set-compare` freezes a reference with `enabled` and a split
   fraction. `bof3:capture-frame` returns `bof3:frame` with a PNG Blob and the request ID.
   `bof3:telemetry` reports streamed bytes, logical bytes, requests and cache hit fraction.
1. Send `bof3:unload-state` with `reason: "switch"` to retain inputs across plays, or
   `reason: "stop"` to close the port and release them. Each play owns an isolated engine frame,
   transient saves, audio context, cache and cancellation signal. Watch for `bof3:state-loaded`,
   `bof3:state-unloaded` and `bof3:error`.

## Dynamic source loader (`sources.toml`)

Copy `web/sources.toml.example` to `web/sources.toml` (gitignored) when hosting your own web
deployment. At runtime, `web/shell.ts` calls `fetch("./sources.toml")` and validates strict
`schema = 1` via `web/sources.ts`:

- `[disc]`: optional `url`, JSON `manifest`, `format` (`auto`, `7z`, `zip`, `cue`, `iso`, `bfs`, or
  `manifest`), optional `entry_cue`, optional `extractor_wasm_url` (for pluggable `7z-wasm`
  extraction), optional 64-hex `sha256`, and `cache` (`indexeddb`, `opfs`, `cache-api`, or `none`)
  with streaming progress reporting.
- Archive extraction pipeline (`web/archive_extractor.ts`): verifies SHA-256 via Web Crypto, caches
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

When `./sources.toml` is absent (404) or contains only comments (the default placeholder shipped in
static builds so browsers log zero 404 console errors), the shell falls back cleanly to local
drag-and-drop and file picker loading.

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
stage runs `emscripten/emsdk:7.0.5`, installs pinned TypeScript and esbuild tooling via
`npm --prefix web ci`, configures and builds the real `bof3-enhanced` `wasm-web` preset with
Emscripten (`BOF3_GAME=ON`, `BOF3_SDL=ON`, `BOF3_ENHANCED=ON`, `BOF3_SIM=ON`, `BOF3_SAVE_STATES=ON`,
`BOF3_WASM_THREADS=OFF`, mandatory `--js-library=wasm_fs.js` for `bof3Streaming`) against
`--shell-file web/index.html` to produce `index.html`, `bof3-enhanced.js`, and `bof3-enhanced.wasm`,
compiles the strict TypeScript shell (`web/*.ts`) into `/stage/public`, stages `styles.css` and
`sources.toml.example`, writes a comment-only `sources.toml` placeholder (overridable via read-only
bind-mount with zero 404 console errors when absent), verifies `bof3Streaming` and `Browser` are
linked, and runs `tools/check_release_assets.py` against `/stage/public`. No compiled `.js` files,
retail disc images, or active remote disc URLs are checked in or bundled.

Server defaults in `web/static-web-server.toml`:

- Port `8080`, root `/public`, directory listing disabled, hidden files ignored.
- On-demand compression (`gzip`, `brotli`, `zstd`, `deflate`) and `application/wasm` MIME type.
- Isolation headers: `Cross-Origin-Opener-Policy: same-origin`,
  `Cross-Origin-Embedder-Policy: require-corp`, `Cross-Origin-Resource-Policy: cross-origin`, and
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
