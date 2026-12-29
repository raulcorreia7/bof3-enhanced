# Testing, observation, and graphics verification

Pick a test at the boundary the change touches. Keep the disc, input, and settings fixed and record
which binaries you compare.

| Change                              | First check                                                                                      | Evidence                                         |
| ----------------------------------- | ------------------------------------------------------------------------------------------------ | ------------------------------------------------ |
| Pure C++ behavior                   | `ctest --preset linux-x64 -L small --output-on-failure`                                          | Unit test result                                 |
| Public headers or a dependency edge | `cmake --build --preset linux-x64 --target all_verify_interface_header_sets`                     | Independent header compilation                   |
| Input, overlay, or retail behavior  | Reproduce with a [route](routes.md) and inspect [offscreen capture](#observing-runs-and-tracing) | Report, shots, and log                           |
| PS1 hardware parity                 | Follow [lockstep](porting.md#lockstep-parity-and-divergence-workflow)                            | First differing VBlank and state domain          |
| An archive or toolchain change      | Use the [release checks](releasing.md)                                                           | Package contents and binary compatibility checks |
| Graphics, FX, or overlay UI         | Follow [UI and graphics testing](#ui-and-graphics-testing)                                       | Permutation matrix and conformance suites        |

Keep tests and test-only dependencies out of shipped game binaries and original PS1 builds. Prefer
concise, table-driven unit tests under `tests/` and keep retail routes, GPU conformance, allocation
measurements, emulator lockstep, and release checks independent of external test frameworks.

## Unit-test framework

Unit tests use the vendored [doctest](https://github.com/doctest/doctest) single header at
`third_party/doctest/doctest.h` (MIT, see `third_party/vendor.toml` and `NOTICE`). Do not wrap
doctest in custom assertion or runner macros. C++ tests include `<doctest.h>` and use
`TEST_CASE("suite: behavior")` with `CHECK`, `CHECK_FALSE`, and `CHECK_MESSAGE` directly. C++ is
built with exceptions and RTTI disabled, so `REQUIRE` and doctest's exception assertions are
unavailable; split a case or guard dependent work instead. Register a test with
`bof3_add_test(name source ... DOCTEST)`; `tests/doctest.cmake` provides the vendored include target
and the shared `bof3_doctest_main` runner.

C handler tests keep the handler implementation in C files compiled as C with the decomp ABI
prelude. Add a small C++ doctest translation unit that includes the C ABI header, registers
`TEST_CASE`s, and calls the C functions; link both sources into the test target.

Place unit tests under `tests/<layer>/` mirroring the source layout, named
`<layer>/<feature>_test.cpp` (or `.c` for C handlers), with fixtures beside their layer's tests (or
in a `fixtures/` folder). Routes stay under `tests/routes/` and simulation cases under `tests/sim/`.

## Gameplay checks

Run the small tests after building the native game. They call the compiled game handlers with
controlled inputs and need no disc.

```sh
ctest --preset linux-x64 -R '^c_handler_tests$' -V
```

`c_handler_tests` exercises character growth (Ryu at 59 and 60 EXP, learning Purify once, saved
Bunyan bonuses), data tables, dragon gene selections (AP prices, forms, control flags), retail
mechanics (catch records, lure depletion, fairy jobs, merchant progress), and damage/calc handlers.

To check a purchase on the US disc, set `BOF3_DISC` to its CUE and configure with
`-DBOF3_CONTENT_DIR=/path/to/content`. Build and run `shop_stock_test`. The test drives McNeil's Buy
menu, tries a 10-zenny herb with 9 zenny, cancels with 100, then buys one, reopens a temporary card,
and verifies the checksum, inventory, and balance. A skipped disc test provides no evidence.

## Replay a local checkpoint

Set `BOF3_DISC` to the original US CUE alongside its two tracks. Start with a new private directory
outside the checkout. Use the same binary and media for generation and verification.

```sh
python3 tools/checkpoints.py list
root=$(mktemp -d)
for action in generate verify; do
    python3 tools/checkpoints.py "$action" dauna-mine --root "$root" \
        --binary build/linux-x64/bin/bof3-enhanced --disc "$BOF3_DISC" || exit 1
done
```

Choose `title`, `dauna-mine`, `dauna-boss`, or `mcneil-shop`. Generation locates the overlay,
captures the state, and records a reference run. A new process must jump to the saved frame and
match each subsequent digest through the chosen input window. Keep snapshots, memory cards, and
recordings local, and recreate them after changing builds.

Run `make review` for the 200 area IDs, 55 scripted fights and 12 Dev Room visits. The Debug build
creates a separate test for each case. Pick cases by ID or glob to start small. Omit `CASES` to
cover them all.

```sh
python3 tools/checkpoints.py list --stages
make review PRESET=linux-x64 DISC="$BOF3_DISC" CASES='area-079 fight-1[89] fight-20 room-12'
make review PRESET=linux-x64 DISC="$BOF3_DISC" CASES='room-12' VERIFY=1
```

Open the printed `index.html` path to search by place, opponent or party. Each slider compares a
reference frame with the same moment after loading. A match in game state still needs a visual
check. The page and all recordings stay in `~/.local/share/bof3-enhanced/reviews`. Use `REVIEW_DIR`
to choose a different private directory outside the checkout. Set `REVIEW_JOBS` to change the number
of parallel replays. The default is two.

The first run records and checks each case. Repeating the command reuses checked files for matching
builds, media and inputs. `VERIFY=1` runs the selected replays again without changing them. For
custom tooling, `python3 tools/checkpoints.py stages --help` describes single folders, the review
library and per-process time limits.

Each case starts from a temporary camp save and uses a chapter preset with the required party, story
flags and abilities. Open slots use a representative lineup. Optional finds and player choices vary
in a real playthrough. The test checks the live roster, saves the scene and compares the next 80
game ticks with a separate run. A saved visit to area 190 tests the return to a normal field over
300 ticks because the Dev Room requires a menu entry. The room pages show the original visit and
both guarded returns. Cinematic stages can restrict movement.

## Observing runs and tracing

Capture a JSON report, PNGs, and logs in one output folder. For playable sequences, use a
[route](routes.md); for cadence or digest analysis, see
[VBlank timing](routes.md#vblank-timing-and-cadence). Run `bof3-enhanced --help-all` for all
headless and capture flags (`--headless`, `--out`, `--frames`, `--until`, `--seed`, `--input`,
`--shot`, `--vram-dump`, `--audio-out`, `--digest-log`, `--report`).

Every count is a VBlank since the game executable starts. `--shot` and `--dump-vram` also accept
anchors: `image:NAME+N` (N VBlanks after image `NAME` first installs) and `display:K+N` (N VBlanks
after the K-th display-on following two VBlanks off; `display:2` is the first after the logo movie).
`--vanilla` disables all port additions; switches after it still apply.

```sh
# Headless capture of the game image
bof3-enhanced --disc GAME.cue --vanilla --headless --seed 7 --frames 6000 \
  --out build/observe/seed-7 --shot 600,image:emi/etc/game/01+250
make soak DISC=GAME.cue

# Offscreen SDL capture including an overlay surface
bof3-enhanced --disc GAME.cue --offscreen --unthrottled --frames 930 \
  --ui-open menu --shot 920 --out build/observe/menu
```

Add `--shot-present 1600x900` (1 to 4,096 px per axis) with `--shot` to capture the full
presentation pass with aspect ratio, scaling, and post-processing. Omit it for internal frames. For
[continuous offscreen rendering](benchmarking.md#offscreen-rendering), use it with `--offscreen` and
omit `--shot`.

For clean headless captures independent of player preferences, pass `--replay-config-dir DIR` (an
empty directory for defaults, or one containing `bof3.toml` and `mods.settings`) and
`--save-dir DIR` for isolated memory cards. Windowed sessions ignore `--replay-config-dir`.

Headless exit codes: `0` stop condition reached, `2` timeout/hang (no frame for 20 s) or expired
input route deadline (`input route timed out`), `3` missing native body, `4` memory fault.

### `report.json` (schema 1)

| key          | value                                                                                                                                                                                                 |
| ------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `schema`     | 1                                                                                                                                                                                                     |
| `status`     | exit status                                                                                                                                                                                           |
| `reason`     | one line: `frames reached`, `hang: no frame for 20 s`, fault, or unserved call                                                                                                                        |
| `vblanks`    | VBlanks run                                                                                                                                                                                           |
| `seed`       | input seed, 0 for none                                                                                                                                                                                |
| `images`     | `{vblank, image}` for each program image installed, in order                                                                                                                                          |
| `display_on` | VBlanks where display turned on after two VBlanks off (`display:K` anchors)                                                                                                                           |
| `counts`     | `no_native`, `low_read_sites`                                                                                                                                                                         |
| `low_reads`  | `{function, host_pc, address, hits}` per null-pointer kernel RAM read                                                                                                                                 |
| `stubs`      | `{name, calls}` for each SDK stub hit                                                                                                                                                                 |
| `frametime`  | `wall_ms_per_presented_frame`, `sim_ms_per_vblank` (`p50`, `p99`, `max`), `host_present_interval_ms` (`p50`, `p99`, `max`), `host_presents`, `host_presents_per_second`, `vblanks_per_tick` histogram |
| `audio`      | ring fill/target min/max (ms), output rate, DRC ratio min/max, cumulative underruns/overflows, audio factor per tick, and `silent_ticks`                                                              |
| `stack`      | on a hang: game thread PC and code addresses on its stack (`addr2line -f -i -e build/linux-x64/bin/bof3-enhanced ADDR...`)                                                                            |
| `log_tail`   | last 20 lines of the log                                                                                                                                                                              |
| `artifacts`  | `log`, `vram`: paths; `shots`: `{at, vblank, path}`                                                                                                                                                   |

### Runtime tracing and profiling

- **Event trace (`--trace-file PATH`):** Writes a TSV event stream (monotonic nanoseconds, event
  kind, detail) covering tick planning, VBlank steps, audio ring fill/DRC/underruns, mode
  silence/resume, and applied settings. Off unless set; writes only from the main thread.
- **Per-tick frame CSV (`--frametime-log PATH`):** Records game updates and interpolated frames
  (`vblank`, `presented`, `vblanks`, `total_ms`, `present_interval_ms`, `sim_ms`, `input_step_ms`,
  `draw_ms`, `present_ms`, `pace_ms`, `audio_fill_ms`, `audio_underruns`, `audio_overflows`,
  `batches`, `triangles`, `hazards`, `host_presented`). With `host_presented=1`, `total_ms` is the
  interval between display submissions. An interpolated frame can have `vblanks=0`. The `presented`
  and `present_interval_ms` columns still track new game frames.
- **Tracy profiler:** Configure with `-DBOF3_TRACY=ON` to enable `CORE_ZONE_SCOPED_N` zones for deep
  capture.

## UI and graphics testing

Use this verification matrix whenever touching shaders, rendering, pacing, or overlay UI.

### Graphics preview

Run `make preview` from a configured desktop checkout. It builds the optional probe and opens a
browser. Combat effects need Vulkan. Add your own US disc to replay game scenes.

```sh
make preview DISC="/path/to/game.cue"
```

For a laptop on your trusted LAN or Tailscale network, use the same command with a listening
address.

```sh
make preview DISC="/path/to/game.cue" PREVIEW_HOST=0.0.0.0 PREVIEW_PORT=8766
```

Open the full printed link for the server's reachable address. By default the server listens on
`127.0.0.1` and picks a free port. To limit sharing to one interface, replace `0.0.0.0` with that
interface's IPv4 address. Links for shared sessions include a temporary access key. Anyone with the
link can run captures and enable the packs you supplied. Keep the link private. Use a trusted
network for HTTP and avoid forwarding the port to the internet. **Ctrl+C** stops the server and
expires the key.

![Fixed and animated particle shapes at the same time](assets/graphics-preview.webp)

- **Scenes** compares two runs at the same game time. Pick a study, adjust either side and choose
  **Render both**. Drag the divider or use **Difference** for a fourfold view of changed RGB values.
  Shift-click to center a detail and zoom. With the Debug build, search **Fields**, **Battles** and
  **Dev Room** by name or number to see [staged visits](#replay-a-local-checkpoint). Late battles
  can take a few minutes to simulate. These lists contain spoilers.
- **Motion** samples every other game tick through the chosen frame. A clip holds 12 frames at 1080p
  or up to 48 at smaller sizes. On short lift rides the frame controls and clip length stay within
  the visit. **Save video** records the visible crop at the selected speed. Wipe sweeps across a
  still pair. Keep the tab visible until the MP4 or WebM download starts.
- On a local server, **Export effects audio** includes game effects from B, or A in A only, when the
  browser supports recording. Music is muted. The preview never uses a microphone, records desktop
  sound or plays audio while exporting. Shared servers, Vanilla launches, older builds and isolated
  effect samples export silent video. Keep your captures private.
- **Settings** reads defaults, choices, ranges and presets from the current engine. Copy A to B to
  isolate a change. **Differences only** shows the resulting values before mods and hardware limits.
  Local comparison fields, including file paths and account details, stay in the browser. **Vanilla
  launch** skips mods and individual overrides.
- **Combat & FX** renders the particle pass on black. Compare casts, impacts, equipment uses,
  strikes, transformations and continuing auras. **Pin as A** holds the left action. Isolated shapes
  are enlarged. **Inspect** brightens the display only. Item examples use representative successful
  outcomes. Some cues produce no particles. The recorded routes skip live feedback polling.
- **Anchors** compares the previous horizontal limits with the engine's current placement at six
  widths. **Files** compares two local screenshots without uploading them. **Timings** includes
  recorded GPU samples and accepts two `summary.json` files from `tools/bench.py`.
- **Mods** accepts trusted local PK4 files and unpacked packs. Choose a pack and its options on
  either side, then render. Each run gets a temporary settings and save directory. Packs requiring
  game internals stay disabled. Reload the server after changing a manifest.

Pass optional inputs using `PREVIEW_ARGS`. **Versions** uses the earlier game binary for A. Each
build needs its matching game module. Repeat `--preset-file` for additional
[presets](settings.md#gameplay-and-presets).

```sh
make preview DISC=game.cue PREVIEW_ARGS="--before /path/to/old/bof3-enhanced --mods-dir ./mods --preset-file ./presets/evening.toml"
```

For an existing build, run `python3 tools/preview.py --binary build/linux-dev/bin/bof3-enhanced`
after building the `bof3-preview` target beside it. Use `--help` for `--bind`, `--port` and other
options. The browser shows SDR captures. Check HDR output, audio, haptics, input and live frame
pacing in the game. Use a fixed viewport when comparing earlier builds that default to 4:3 in
headless Auto mode.

### Core permutation matrix

| Axis                    | Values to test                  | Key checks                                                              |
| ----------------------- | ------------------------------- | ----------------------------------------------------------------------- |
| Internal scale          | `1x`, `2x`, `4x`                | Crisp edges, no half-texel seams, matching aspect ratio                 |
| Texture scaling         | Off, `2x`, `4x`                 | Clean sprite borders, no transparent fringe bleeding                    |
| Aspect / widescreen     | `4:3`, `16:9`, `21:9`           | Full margin fill in gameplay, clean black bars on menus/FMVs            |
| Anti-aliasing           | None, FXAA, SMAA, CMAA2         | No UI blur, no crawling edges on moving sprites                         |
| MSAA                    | Off, `2x`, `4x`                 | Correct resolve on translucent battle actors and Dragon forms           |
| Battle occlusion        | Opaque, Translucent             | Clear target visibility with no z-fighting or ghost silhouettes         |
| Motion smoothing        | Off, Standard (`60 fps`), Fluid | Smooth camera pans, clean reset on scene cuts and turbo toggle          |
| Decoupled renderer      | Off, On                         | Responsive overlay and stable frame pacing at `60`/`90`/`120 fps`       |
| Water & lighting FX     | Off, Balanced, Strong           | World-anchored ripples, soft shoreline foam, zero flickering blue rocks |
| Battle spell / regen FX | Off, Balanced, Strong           | Soft calm regen pulse, 3-phase spell anticipation/impact/afterglow      |
| Turbo / fast-forward    | `1x`, `2x`, `4x`, `8x`          | Zero black shimmer, zero widescreen toggle, zero black borders          |
| Mode parity             | Enhanced, `--vanilla`           | `--vanilla` disables all host shaders, widescreen, and FX cleanly       |

For both headless and windowed runs, compare the first rendered frame using two distinct shader
overrides. Check that `--shader-dir` wins over `BOF3_SHADER_DIR`, missing files use packaged
shaders, and Vanilla and Hardcore ignore both sources.

### High-priority combined permutations

1. **Default Modern (16:9, 1080p):** Auto/4x internal, 4x textures, CMAA2, 2x MSAA, translucent
   occlusion, Smooth motion smoothing, decoupled render on, Follow VSync / Auto VSync.
1. **Ultrawide (21:9, 2560x1080):** Modern defaults with widescreen auto-fill across field, battle,
   world map, FMV, and pause/settings overlay.
1. **Steam Deck (16:10, 1280x800):** 2x internal, 2x textures, CMAA2, 2x MSAA, 60 fps cap, overlay
   focus readability, and controller glyphs.
1. **Turbo stress:** Toggle 4x and 8x turbo repeatedly during field camera pan, water scenes, active
   battle animations, and area transitions. Confirm widescreen never drops to 4:3 and no black
   flickering appears.
1. **Regen and spell lifecycle:** Observe passive turn HP/AP regen (calm glow, no shimmer burst),
   single-target and AoE spell casts (caster anticipation, single impact burst, brief afterglow),
   and Dragon transformations (opaque actors, clean silhouettes).
1. **Vanilla parity:** `--vanilla` at 1x, 4:3, confirming all modern effects are off.

### Automated graphics and UI commands

```sh
cmake --build --preset linux-x64 --parallel --target platform_suite ui_suite engine_suite
ctest --preset linux-x64 -R "gpu_conformance_test|gpu_cpu_conformance_test|platform_test|overlay_ui_test|ui_components_markdown_test|engine_host_test" --output-on-failure

# Validate shader compilation and staleness after any Slang change
python3 tools/build_shaders.py --check
```

Capture headless comparison reports against a disc image:

```sh
./build/linux-x64/bin/bof3-enhanced --disc "<disc>" --headless --frames 120 --report /tmp/bof3-modern/report.json
./build/linux-x64/bin/bof3-enhanced --disc "<disc>" --headless --vanilla --frames 120 --report /tmp/bof3-vanilla/report.json
```

### Overlay UI and visual acceptance checklist

Verify overlay surfaces across `1280x720`, `1280x800`, `1920x1080`, and `2560x1080` (six settings
tabs, update toast/launcher card with zero SHA or raw path leaks, first-run setup, and mod browser
with readable contrast and focus outlines):

- [ ] No black borders, 4:3 snaps, or alternating-frame black shimmer during turbo (`2x` to `8x`).
- [ ] Water ripples and caustics stay world-anchored while panning; shoreline foam blends softly.
- [ ] Turn regen shows a calm rising glow; spells fire one crisp impact burst with no linger.
- [ ] Foreground buff/ward spells (`Shield`, `Speed`) stay opaque; translucent occlusion reads
  cleanly.
- [ ] Audio and spell cast feel match retail responsiveness with no added playback delay.
- [ ] `--vanilla` matches reference PS1 output with every enhancement disabled.
