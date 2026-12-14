# What the VBlank log can measure

Run `python3 tools/timing.py digests.tsv` on an existing seven-column `--digest-log` or
`tools/reference` digest. [Observing runs](observe.md) shows how to capture the log.
[Routes](routes.md) shows how to reproduce the same scene. The JSON summary counts adjacent VBlank
pairs with equal or changed whole-VRAM hashes while the display is enabled. For example, four
consecutive samples with hashes A, A, A, B give two equal intervals, a longest equal run of two
intervals and one changed interval.

**Use uninterrupted traces only.** The session loop logs the last step before an initial restore,
then resumes input sampling on the saved VBlank clock. A load or rewind can still join unrelated
frames even when their VBlank numbers happen to be consecutive.

The first sample establishes a baseline. A skipped, duplicate or decreasing VBlank starts a new
baseline. Display-off rows and zero VRAM hashes break runs and are excluded from both interval
counts. The port emits zero when readback fails. A display-off row can also have a failed readback.
Only discontinuities visible in the VBlank numbers can identify gaps or resets.

**A repeated display and a new submission can occur together.** Submitting identical drawing
commands can leave the same hash. Selecting a different VRAM page can change the picture without
changing that hash. Updating an offscreen texture can change the hash while the picture stays still.
The tool returns `null` for every count that the log cannot establish. Zero would claim that the
event never happened.

## Measure captured RGB cadence

Use Enhanced with a fresh output directory and keep the digest log, report and shots together. This
example samples one second of the Dauna mine route in VBlank time. The executable reads your own
disc from `BOF3_DISC`.

```sh
out=$(mktemp -d)
python3 -c 'from pathlib import Path; from tools.route import load; print(load(Path("tests/routes/dauna-exit.txt")).flat)' > "$out/route.txt"
shots=$(python3 -c 'print(",".join(map(str, range(2441, 2501))))')
build/linux-x64/bof3-enhanced --disc "$BOF3_DISC" --headless --fast-cd-load \
  --input "$out/route.txt" --frames 2500 --set video.aspect=display --set video.widescreen=21_9 \
  --out "$out" --shot "$shots" --digest-log "$out/trace.tsv"
python3 tools/timing.py "$out/trace.tsv" --shots "$out"
```

The analyzer reads `shot-N.png` for the actual VBlanks recorded in `report.json`. It compares
decoded RGB values. An uncaptured VBlank, disabled display or resolution change starts a new window.
Each window lists its first and last VBlank and counts of changed and repeated pairs. The histogram
counts only complete intervals between two observed changes. For example, A B B C has one interval
of two VBlanks. The two VRAM comparison counts exclude unavailable VRAM hashes. The analyzer rejects
a discontinuous trace, a missing enabled capture or mismatched end ticks. It cannot distinguish two
runs with identical VBlank numbers. Use only files from the same run.

For a control, repeat the same command with a separate output directory and omit `--shot`. Compare
both digest logs with `cmp`. Headless shots record the game image. Windowed captures can include the
overlay. Neither establishes the monitor refresh rate or whether a changed pixel came from a moving
character, a palette change or an effect.

## Evidence missing from the trace

- **Displayed content.** `PutDispEnv` in `src/console/gpu/gpu.cpp` selects a region. `GetFrameInfo`
  in `src/platform/video/gpu_sdl3_device.cpp` exposes its origin, dimensions and mode. Both
  `src/runtime/diagnostics/digest_log.cpp` and `tools/reference/src/bin/digest.rs` record the
  display-enable bit and a hash of all VRAM. Comparing displayed content requires the selected
  region and its pixels or content digest. Even a pixel change cannot establish an actor's pose
  without pose evidence.
- **Submissions.** `DrawOTag` in `src/console/gpu/gpu.cpp` walks an ordering table. Neither table
  submissions nor the boundaries grouping them into frames are logged. In `src/runtime/machine.cpp`,
  `Machine::RunVBlank` sets `presented` and increments `frame` on a successful coroutine resume.
  Pending VBlanks can advance without one.
- **Host presents.** `src/app/enhanced/session_loop.cpp` combines resume flags across a batch.
  `PacedLoop::EndTick` in `src/platform/window/host.cpp` calls `Present` even with flushing
  disabled. `PresentCount` counts calls before swapchain acquisition. The visible path in
  `src/platform/video/gpu_sdl3_present.cpp` can skip acquisition or get no texture. The trace lacks
  successful swapchain submissions linked to VBlanks and any evidence of physical scanout.
- **Stalls and pauses.** A paused overlay can call `PresentPausedFrame` without another VBlank row.
  A wall-clock stall can precede consecutive rows. The [run report](observe.md) aggregates
  nonzero-VBlank ticks and uses the resume flag for wall-time samples. It preserves neither event
  order nor pause and clock-reset boundaries. Measuring these intervals requires timestamps and
  explicit boundaries. Digest capture itself flushes and waits for readback in
  `src/platform/video/gpu_sdl3_vram.cpp`, which can affect host timing.

## Trace field camera samples

In an Enhanced build with widescreen support, set `BOF3_CAMERA_TRACE=1` for one uninterrupted field
run. The camera log records a copy of the position, angles and offsets before `RotMatrix`. For
consecutive game frames two VBlanks apart, `pair=true` permits a midpoint preview in `previous_tick`
(x, y, height and yaw). For one VBlank apart the preview is the earlier endpoint. A rejected pair
falls back to the latest pose. Scene and area changes, map initialization, the custom desert camera,
large jumps and timing gaps invalidate the pair. Avoid rewind and state loads while tracing because
an adjacent frame number alone cannot prove timeline continuity.

This diagnostic leaves game projection unchanged. Rendering the preview would require separate
geometry registers and draw packets for the field and its actors. Calling `Camera_Update` again
would also advance scroll, refill map cells and change the refresh counter.
