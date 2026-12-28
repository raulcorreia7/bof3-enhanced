# Benchmarking

`tools/bench.py` drives a local build through repeatable scenarios and records the engine's JSON
report, a per-frame timing stream, and process wall/CPU/RSS metrics. Run it on the machine you are
tuning; benchmarks from a remote or shared host are not representative. No environment variables are
required.

Build a representative binary first; a Debug (`-Og`) binary is only useful for harness smoke tests,
and the runner warns when it detects one:

```sh
make release
python3 tools/bench.py --binary build/linux-x64-release/bin/bof3-enhanced \
  --disc "/path/to/Breath of Fire III (USA).cue" --out build/linux-x64-release/bench
```

`--disc` (or `DISC` with `make bench`) supplies your own US disc. Pass `--scenario NAME` one or more
times to choose cases, or `--suite core|matrix|all` (default `core`). `--list` prints every scenario
with its suite, frame limit and warm-up window.

## Scenarios and suites

The **core** suite contains the original micro scenarios (`headless-1x`, `offscreen-1x`,
`offscreen-turbo4`, `offscreen-turbo16`, `offscreen-unthrottled`), two route-driven scenarios on
`tests/routes/dauna-start-menu.txt` (`route-field-1x`, `route-field-unthrottled`), and
`pacing-visible`, which runs the same route on a real display with adaptive VSync. The visible
scenario requires `DISPLAY` or `WAYLAND_DISPLAY` on Linux and is skipped when no display is
available.

The **matrix** suite runs the field route uncapped once per optional shader effect: display effects
(`fx-crt`, `fx-crt-heavy`, `fx-ntsc`, `fx-ntsc-crt`, `fx-ntsc-crt-heavy`, `fx-lcd`,
`fx-selective-glow`, `fx-cool-shadows`), post AA (`fx-fxaa`, `fx-smaa`), output scaling (`fx-fsr1`),
internal AA (`fx-ssaa2x`), colour (`fx-chroma`, `fx-deband`), scene lighting (`fx-scene-crisp-hd`,
`fx-scene-hd2d`, `fx-scene-hd2d-plus`) and 4x texture scaling (`fx-upscale-mmpx`). Compare each
matrix scenario with `route-field-unthrottled` as the baseline.

Routes are flattened with `tools/route.py` into the output folder before launching; `--frames`
overrides every scenario's VBlank limit. Each scenario uses a warm-up window (2,400 VBlanks for the
field route) so boot and loading are excluded from frame-pacing metrics; the full run remains in the
raw stream.

## Output and metrics

Outputs land in `--out` (default `build/linux-x64-release/bench`):

| Path                                  | Contents                                                           |
| ------------------------------------- | ------------------------------------------------------------------ |
| `runs/<scenario>/run-<N>.report.json` | Engine report: timings, present cadence, stub hits, loaded images. |
| `runs/<scenario>/run-<N>.csv`         | Per-tick frame timing and draw counters.                           |
| `runs/<scenario>/run-<N>.json`        | Merged run record: command, exit code, wall/CPU/RSS and metrics.   |
| `runs/<scenario>/run-<N>.log`         | Captured stdout/stderr.                                            |
| `summary.json` / `summary.md`         | Aggregated median/min/max per scenario for all runs.               |

`--reps N` runs each scenario N times (default 3) and gates on the median. Frame percentiles and the
over-budget percentage come from the per-frame CSV, filtered to host presentations at or after the
scenario's warm-up VBlank. `frame_p999_ms` is the 99.9th percentile using nearest-rank order;
`over_110_count` and `over_110_pct` use a limit of 1.10 × the current video standard's VBlank
duration (18.39 ms at NTSC 59.826 Hz). That is the working definition of “110% frame time
stability”: steady-state frames should stay within 110% of the target interval. The metric is only
computed for the visible-display scenario (`pacing-visible`); offscreen, uncapped, headless and
fast-forward scenarios leave it blank because they do not present on the display cadence.

The CSV is opt-in through `--frametime-log FILE` (or `CORE_FRAMETIME_LOG=FILE`); see
[Observing runs](testing.md#observing-runs-and-tracing). If the stream is unavailable (for example,
an older binary), the runner falls back to the report's wall-time percentiles and clearly marks the
source in the run record.

## Offscreen rendering

To measure the complete SDR renderer without a visible window, set the output size and leave out
`--shot`. The renderer draws each presentation into a reusable texture. It applies the selected
aspect ratio and display filters without saving images or waiting for the monitor.

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy \
  build/linux-x64/bin/bof3-enhanced --disc GAME.cue --renderer vulkan \
  --offscreen --shot-present 1280x720 --frames 1200 --fast-cd-load \
  --input tests/routes/boot-to-title.txt --frametime-log build/display.csv
```

Look for `Continuous offscreen presentation at 1280x720` at startup. The resolution is independent
of the internal render scale. The [frame log](testing.md#runtime-tracing-and-profiling) includes
interpolated frames. Use `total_ms` on rows with `host_presented=1` for display timing. Use
`present_interval_ms` on rows with `presented=1` for game timing. To assess display sync and input
latency, repeat the route on the intended hardware with a visible window.

## Comparing against a baseline

```sh
cp -r build/linux-x64-release/bench build/linux-x64-release/bench-baseline
python3 tools/bench.py --binary build/linux-x64-release/bin/bof3-enhanced \
  --disc "/path/to/Breath of Fire III (USA).cue" --out build/linux-x64-release/bench
python3 tools/bench.py --binary build/linux-x64-release/bin/bof3-enhanced \
  --disc "/path/to/Breath of Fire III (USA).cue" --out build/linux-x64-release/bench \
  --baseline build/linux-x64-release/bench-baseline/summary.json --fail-regression 5
```

`--fail-regression PERCENT` fails when the median frame p50, frame p99.9, over-budget percentage or
CPU time regresses by more than the percentage (with an absolute zero-to-nonzero failure for
percentages). Keep same-machine, same-config, same-driver runs and inspect the per-run spread before
keeping a change. Build-time tuning follows the same rule: measure clean Debug, clean Release,
incremental rebuild and ccache hit rate locally before keeping a CMake change.

For deeper analysis, capture a frame with RenderDoc or Nsight Graphics to compare pass costs and
shader counters; captures stall the process, so use them to locate cost, not to judge pacing. Use
MangoHud on Linux or PresentMon on Windows to check presented cadence independently of the engine
stream.
