# Routes, simulation cases, and VBlank timing

A route is a text file in `tests/routes/` that plays a game session: it presses buttons, waits for
things the game does, and checks the result. A case in `tests/sim/suite.toml` says what the route
proves and how it runs. Route timestamps count VBlanks from the start of the game executable. Use
[Observing runs](testing.md#observing-runs-and-tracing) to interpret reports and screenshots, or
[Porting and parity](porting.md#lockstep-parity-and-divergence-workflow) to compare a run against
the reference.

The new-game route combines waits on program images with timed button input.

```text
# Title screen, then New Game, then confirm every prompt with cross. Vanilla settings.
include boot-to-title

step "Title screen"
wait vblanks 250
shot title
wait vblanks 718
hold start for 12
wait vblanks 288
shot title_menu
wait vblanks 100
hold cross for 12
wait vblanks 488
shot title_new_game
wait vblanks 100
hold start for 12

step "Name entry"
wait image emi/etc/start/09
wait vblanks 58
hold cross for 12
wait vblanks 188
press cross every 80 for 88
wait vblanks 12
shot name_entry
wait vblanks 60
press cross every 80 for 14808
expect no crash
```

## Statements

One per line. `#` starts a comment, blank lines are ignored, words are lower case.

| Statement                                         | Meaning                                                                                                                                                           |
| ------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `step "Name"`                                     | Heading. Failures name the step and the line.                                                                                                                     |
| `include ROUTE`                                   | Insert `tests/routes/ROUTE.txt` here (next to the including file).                                                                                                |
| `require fast-cd-load`                            | A non-vanilla switch the route needs. Other values: none yet.                                                                                                     |
| `wait vblanks N`                                  | Let N VBlanks pass.                                                                                                                                               |
| `wait image NAME [timeout N]`                     | Until program image NAME first installs. With `timeout` the route fails if later.                                                                                 |
| `wait display K [timeout N]`                      | Until the display turns on for the K-th time after two VBlanks off (2 follows the logo). `until` may follow `wait`.                                               |
| `press B...` / `release B...` / `release all`     | Hold buttons until released. Names: `cross circle square triangle l1 l2 r1 r2 l3 r3 start select up down left right`.                                             |
| `hold B... for N`                                 | Hold for N VBlanks, then release. Time passes.                                                                                                                    |
| `tap B...`                                        | `hold` for 8 VBlanks.                                                                                                                                             |
| `press B... every P for N`                        | A tap every P (8 or more) VBlanks for N VBlanks.                                                                                                                  |
| `press B... every P until image NAME [timeout N]` | Tap every P VBlanks until NAME installs.                                                                                                                          |
| `at T STATEMENT`                                  | Run STATEMENT at VBlank T. Recordings are only these lines.                                                                                                       |
| `shot NAME`                                       | Screenshot here, in the report under NAME. Must follow a `wait` that fixes the time.                                                                              |
| `expect image NAME loaded`                        | The image installed at some point in the run.                                                                                                                     |
| `expect no crash`                                 | No fault, hang or sanitizer report. Every case checks this; the line states it.                                                                                   |
| `compare display to reference NAME min R`         | The display area at this point matches the reference renderer in at least R of pixels. `textures` compares the texture pages. Needs `BOF3_REFERENCE=1` and cargo. |
| `digest audio`                                    | Record the sound and check it against the case's `audio` thresholds.                                                                                              |

In headless runs a missed deadline stops playback immediately with status `2`. A capture can still
finish at its frame limit while a later input deadline is pending. See
[Observing runs](testing.md#observing-runs-and-tracing) for the report fields.

Statements run in order and each starts where the last ended: a `wait` ends when its event happened,
a `hold` ends when it releases. Waits on an image start at the later of that moment and the image
install, so order waits as the game installs the images. A `shot` or `compare` after
`press ... until` has no fixed time: put a `wait` before it.

The game binary (`bof3-enhanced --input FILE`) reads the input statements. `tools/simulate.py`
strips `include`, `require`, `shot`, `expect`, `compare`, and `digest` and passes the rest, one line
per source line, so a failure reports the route file and line.

## Recordings and replaying a crash bundle

A crash bundle's `input.txt` and `--record-input` files use absolute VBlank times.
`at N hold B... for N` describes pad input. `at N card_save` opens the native card picker. Use
isolated copies of the original memory cards when replaying a route that confirms a save. The runner
also accepts legacy `MASK@FROM-UNTIL` recordings.

New recordings start with a `# bof3-replay-v1` line. The runner compares gameplay settings, initial
RNG mode, logo skip, script content, and seed before starting. Keep those fixed throughout the
recording. A mismatch prints both sets of rules. Older scripts still run without the header.
Absolute holds use indexed lookup even after seeking. Routes with image or display waits replay
their boot history before a snapshot restore so earlier event times remain available.

To **replay a crash bundle as a simulation** in one command (reads `input.txt`, applies
`fast_cd_load: true`, `vsync:`, and `rng_mode:` from `backtrace.txt`, and reports any fault, hang,
sanitizer hit, or snapshot-restore failure):

```sh
python3 tools/simulate.py route replay build/linux-x64/saves/crashes/crash-... \
    --disc GAME.cue
```

Pass `--snapshot` to start from the bundle's `snapshot.bin` instead of booting from frame 0; omit it
to replay from boot.

To **turn a crash bundle into a permanent readable route**, replay it and anchor each press to the
image installed before it:

```sh
python3 tools/simulate.py route explain build/linux-x64/saves/crashes/crash-... \
    --disc GAME.cue > tests/routes/my-bug.txt
```

Edit the output (add `step` headings, `shot` and `expect` lines), add a case in
`tests/sim/suite.toml`, and run `python3 tools/simulate.py --case my-bug`.

## Cases

```toml
[[cases]]
id = "frontier-new-game"
suite = "frontier"               # group for --suite
tier = "quick"                   # quick: every commit; long: minutes
description = "Title to name entry with real button presses: every screen draws and changes"
route = "new-game"               # tests/routes/new-game.txt
needs = ["disc"]                 # disc, tree (BOF3_TREE), snapshot, reference; absent data skips
frames = 3100                    # run limit in VBlanks
expect = { shots_not_black = true, shots_progress = true, audio = { min_peak = 500, min_rms = 50.0 } }
```

`until_image` stops the run when that image installs. `permute` multiplies a case over settings. A
case without `route` uses `input = { policy = "random", seed = N }` or no input.

```sh
python3 tools/simulate.py --list                 # table: name, tier, runs, last result, description
python3 tools/simulate.py --suite all --tier quick
python3 tools/simulate.py --case frontier-new-game --watch
```

A failure prints the step, the route line, what was expected and what was seen, then the screenshot
folder and log. Keep a case only when it guards a contract, a bug class that happened, or a
milestone; extend an existing route before adding a new one that fails for the same reason.

### Yraall Road story check

Run `python3 tools/simulate.py --suite h3 --tier long --case h3-ambush --disc GAME.cue` to generate
a Yraall Camp memory card, load it through Continue, and play through the ambush. The shared
`h3-story` route ends west of the gate after the road battle. Run `--case h3-bunyan-plate` to
continue past the gate, clear the return road, cross the ridge in Cedar Woods, pick the lock, and
select the Plate in Items.

Cases with `expect.story` save a fresh `checkpoint.bin` in the case directory on headless runs and
verify the resident save against the generated slot-one card header:

| Case                                               | Scenario 1 flags, first byte | Plate count (item 34) |
| -------------------------------------------------- | ---------------------------- | --------------------- |
| `h3-story`, `h3-cedar-woods`, `h3-bunyan-approach` | `0x07`                       | 0                     |
| `h3-ambush`                                        | `0x0f`                       | 0                     |
| `h3-bunyan-plate`                                  | `0x1f`                       | 1                     |

## VBlank timing and cadence

A seven-column `--digest-log` or `tools/reference` digest records display-enable state and a
whole-VRAM hash on every VBlank. Counting adjacent VBlank pairs with equal or changed whole-VRAM
hashes while the display is enabled summarizes display cadence.

- **Use uninterrupted traces only:** A load or rewind can join unrelated frames even when their
  VBlank numbers are consecutive. A skipped, duplicate, or decreasing VBlank starts a new baseline;
  display-off rows and zero VRAM hashes break runs and are excluded from interval counts.
- **Whole-VRAM hash caveats:** Identical drawing commands can leave the same hash, selecting a
  different VRAM page can change the picture without changing the hash, and offscreen texture
  updates can change the hash while the picture stays still.
- **Harmonic VSync Lock and decoupled render:** See
  [Rendering](rendering.md#60-to-240-fps-motion-smoothing) for Harmonic VSync Lock
  (`60/90/120/150/180/240 Hz`) and decoupled presentation cadence.

### Measure captured RGB cadence

Keep the digest log, report, and shots together in a fresh output directory:

```sh
out=$(mktemp -d)
python3 -c 'from pathlib import Path; from tools.route import load; print(load(Path("tests/routes/dauna-exit.txt")).flat)' > "$out/route.txt"
shots=$(python3 -c 'print(",".join(map(str, range(2441, 2501))))')
build/linux-x64/bin/bof3-enhanced --disc "$BOF3_DISC" --headless --fast-cd-load \
  --input "$out/route.txt" --frames 2500 --set video.aspect=fit --set video.widescreen=21_9 \
  --out "$out" --shot "$shots" --digest-log "$out/trace.tsv"
```

Compare decoded RGB values across `shot-N.png` for the VBlanks in `report.json`, starting a new
window on any uncaptured VBlank, disabled display, or resolution change. For a control, repeat
without `--shot` and compare digest logs with `cmp`.

### Evidence missing from the digest trace

- **Displayed content:** `digest_log.cpp` hashes all VRAM rather than the active `PutDispEnv`
  region; comparing displayed pixels requires shots or region digests.
- **Submissions and host presents:** Ordering-table submissions (`DrawOTag`), swapchain acquisition
  skips (`present.cpp`), and paused-overlay presents (`PresentPausedFrame`) are not encoded in the
  seven-column digest log. Digest capture also waits for VRAM readback, which can affect host
  timing.
- **Field camera trace:** Set `ENHANCED_CAMERA_TRACE=1` during an uninterrupted field run to log
  pre-`RotMatrix` camera pose samples and pair continuity (`pair=true/false`) without altering game
  projection.
