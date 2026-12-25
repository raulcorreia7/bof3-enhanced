# What the VBlank log can measure

A seven-column `--digest-log` or `tools/reference` digest records display-enable state and a
whole-VRAM hash on every VBlank. [Observing runs](observe.md) shows how to capture the log.
[Routes](routes.md) shows how to reproduce the same scene. Counting adjacent VBlank pairs with equal
or changed whole-VRAM hashes while the display is enabled summarizes display cadence. For example,
four consecutive samples with hashes A, A, A, B give two equal intervals, a longest equal run of two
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
The standalone `tools/timing.py` helper was removed when unreferenced; any cadence summary script
should emit `null` for counts that the log cannot establish rather than claiming the event never
happened.

## Harmonic VSync Lock (60 / 90 / 120 / 150 / 180 / 240 Hz)

When hardware VSync is active in Follow VSync or Adaptive mode with Smooth or Fluid motion
interpolation enabled, `PacedLoop` locks to exact half-integer multiples of the console refresh rate
(`k` in `{2, 3, 4, 5, 6, 8}`, covering NTSC 60/90/120/150/180/240 Hz and PAL 50/75/100/125/150/200
Hz within 0.45% skew). Each refresh advances the simulation clock by exact rational
`(2 * vblank_ns) / k` with remainder carry, locking 90 Hz displays to exact `0.000, 0.333, 0.667`
phases and 120 Hz displays to exact `0.000, 0.250, 0.500, 0.750` phases without periodic phase-walk
stutter, while `AudioRingResampler` absorbs the small clock nudge transparently.

## Measure captured RGB cadence

Use Enhanced with a fresh output directory and keep the digest log, report and shots together. This
example samples one second of the Dauna mine route in VBlank time. The executable reads your own
disc from `BOF3_DISC`.

```sh
out=$(mktemp -d)
python3 -c 'from pathlib import Path; from tools.route import load; print(load(Path("tests/routes/dauna-exit.txt")).flat)' > "$out/route.txt"
shots=$(python3 -c 'print(",".join(map(str, range(2441, 2501))))')
build/linux-x64/bin/bof3-enhanced --disc "$BOF3_DISC" --headless --fast-cd-load \
  --input "$out/route.txt" --frames 2500 --set video.aspect=fit --set video.widescreen=21_9 \
  --out "$out" --shot "$shots" --digest-log "$out/trace.tsv"
```

When comparing `shot-N.png` for the actual VBlanks recorded in `report.json`, compare decoded RGB
values and start a new window on any uncaptured VBlank, disabled display or resolution change.
Record each window's first and last VBlank and counts of changed and repeated pairs, counting only
complete intervals between two observed changes (for example, A B B C has one interval of two
VBlanks). Exclude unavailable VRAM hashes from VRAM comparison counts, and reject discontinuous
traces, missing enabled captures or mismatched end ticks. Use only files from the same run, because
timestamps alone cannot distinguish two runs with identical VBlank numbers.

For a control, repeat the same command with a separate output directory and omit `--shot`. Compare
both digest logs with `cmp`. Headless shots record the game image. Windowed captures can include the
overlay. Neither establishes the monitor refresh rate or whether a changed pixel came from a moving
character, a palette change or an effect.

## Evidence missing from the trace

- **Displayed content.** `PutDispEnv` in `src/console/gpu/gpu.cpp` selects a region. `GetFrameInfo`
  in `src/platform/video/sdl/device.cpp` exposes its origin, dimensions and mode. Both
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
  `src/platform/video/sdl/present.cpp` can skip acquisition or get no texture. The trace lacks
  successful swapchain submissions linked to VBlanks and any evidence of physical scanout.
- **Stalls and pauses.** A paused overlay can call `PresentPausedFrame` without another VBlank row.
  A wall-clock stall can precede consecutive rows. The [run report](observe.md) aggregates
  nonzero-VBlank ticks and uses the resume flag for wall-time samples. It preserves neither event
  order nor pause and clock-reset boundaries. Measuring these intervals requires timestamps and
  explicit boundaries. Digest capture itself flushes and waits for readback in
  `src/platform/video/sdl/vram.cpp`, which can affect host timing.
- **Decoupled render rate.** Enabling `[display] decoupled_render` (CLI `--decoupled-render`) lets
  `PacedLoop` present at Follow VSync refresh, an explicit frame limit, or uncapped rate even when
  Motion Smoothing is `off` or `standard`. The PS1 `FrameClock` continues advancing at 1x console
  VBlank cadence, and fractional motion alpha stays enabled only for `smooth` and `fluid` modes.

## Trace field camera samples

In an Enhanced build with widescreen support, set `ENHANCED_CAMERA_TRACE=1` for one uninterrupted
field run. The camera log records a copy of the position, angles and offsets before `RotMatrix`. For
consecutive game frames two VBlanks apart, `pair=true` permits a midpoint preview in `previous_tick`
(x, y, height and yaw). For one VBlank apart the preview is the earlier endpoint. A rejected pair
falls back to the latest pose. Scene and area changes, map initialization, the custom desert camera,
large jumps and timing gaps invalidate the pair. Avoid rewind and state loads while tracing because
an adjacent frame number alone cannot prove timeline continuity.

This diagnostic leaves game projection unchanged. Rendering the preview would require separate
geometry registers and draw packets for the field and its actors. Calling `Camera_Update` again
would also advance scroll, refill map cells and change the refresh counter.
