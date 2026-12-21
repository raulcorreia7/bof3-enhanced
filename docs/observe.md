# Observing a run

Capture a JSON report, PNGs, and the log in one output folder. For a playable sequence, use a
[route](routes.md). For cadence or digest analysis, see [Timing](timing.md). Run
`bof3-enhanced --help-all` for the full list of headless and capture flags (`--headless`, `--out`,
`--frames`, `--until`, `--seed`, `--input`, `--shot`, `--vram-dump`, `--audio-out`, `--digest-log`,
`--report`).

Every count is a VBlank since the game executable starts: `--frames`, `--shot`, `--dump-vram`, input
scripts, `--digest-log` rows and the report. `--shot` and `--dump-vram` also take anchors:
`image:NAME+N` is N VBlanks after the program image NAME first installs, and `display:K+N` is N
VBlanks after the K-th time the display turns on after two VBlanks off (`display:2` is the first
after the logo movie, on the port and on the PS1). `--vanilla` turns off everything the port adds to
the console (settings file, cheats, fast-forward, rewind, intro fade, suspend states, saved memory
cards); switches after it still apply. Kernel time follows the VBlank count, so two runs with the
same input give the same digests.

```sh
bof3-enhanced --disc GAME.cue --vanilla --headless --seed 7 --frames 6000 --out build/observe/seed-7 --shot 600,image:emi/etc/game/01+250
make soak DISC=GAME.cue            # output is under build/linux-x64/observe/soak for the default preset
```

Use `--headless` for captures of the game image. To inspect an overlay, run the SDL host with
`--offscreen` and choose a surface with `--ui-open`. This example captures the menu at VBlank 920
without pausing the game through an interactive menu action.

```sh
bof3-enhanced --disc GAME.cue --offscreen --unthrottled --frames 930 \
  --ui-open menu --shot 920 --out build/observe/menu
```

To compare filters at a fixed display size, add `--shot-present 1600x900` to a run with `--shot`.
Both dimensions must be between 1 and 4,096 pixels. Enhanced captures the presentation pass with the
selected aspect ratio, scaling and post-processing. Omit the option for internal frames. A native
reference uses the original 320 × 240 image and no replacement textures.

An input script (`--input FILE`) is a route: `press`, `hold`, `wait image NAME` and similar lines
(`#` starts a comment); see [routes.md](routes.md). Recordings use only `at N hold B... for N`
lines, which also drive the reference interpreter (`tools/reference`), whose VBlanks count from
power-on; `tools/reference/lockstep.py` aligns the two on `display:2`.

Headless runs report `0` when the requested stop condition is reached, `2` for a timeout or hang (no
frame for 20 seconds), `3` for a call without a native body, and `4` for a memory fault. An expired
input deadline stops the run with status `2` and reason `input route timed out`. The report's
`log_tail` identifies the route line and step.

Set `BOF3_REPLAY_CONFIG_DIR` to an empty directory for a headless capture independent of the
player’s preferences, including portable installs. To reproduce a particular setup, put `bof3.toml`
and `mods.settings` in that directory. An explicit `--config` still selects the settings file. Use
`BOF3_SAVE_DIR` separately for memory cards. Windowed sessions ignore the replay directory.

## report.json (schema 1)

| key          | value                                                                                                                                                                                                 |
| ------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `schema`     | 1                                                                                                                                                                                                     |
| `status`     | the exit status                                                                                                                                                                                       |
| `reason`     | one line: `frames reached`, `hang: no frame for 20 s`, the fault or unserved call                                                                                                                     |
| `vblanks`    | VBlanks run                                                                                                                                                                                           |
| `seed`       | the input seed, 0 for none                                                                                                                                                                            |
| `images`     | `{vblank, image}` for each program image installed, in order                                                                                                                                          |
| `display_on` | VBlanks where the display turned on after two VBlanks off (`display:K` anchors)                                                                                                                       |
| `counts`     | `no_native`, `low_read_sites`                                                                                                                                                                         |
| `low_reads`  | `{function, host_pc, address, hits}` per instruction that read kernel RAM through a null pointer                                                                                                      |
| `stubs`      | `{name, calls}` for each SDK stub hit                                                                                                                                                                 |
| `frametime`  | `wall_ms_per_presented_frame`, `sim_ms_per_vblank` (`p50`, `p99`, `max`), `host_present_interval_ms` (`p50`, `p99`, `max`), `host_presents`, `host_presents_per_second`, `vblanks_per_tick` histogram |
| `audio`      | ring fill/target min and max (ms), output rate, DRC ratio min and max, cumulative underruns/overflows, audio factor per tick, and `silent_ticks` for uncapped/loading runs                            |
| `stack`      | on a hang: the game thread's pc, then code addresses found on its stack                                                                                                                               |
| `log_tail`   | the last 20 lines of the log                                                                                                                                                                          |
| `artifacts`  | `log`, `vram`: paths; `shots`: `{at, vblank, path}`                                                                                                                                                   |

`addr2line -f -i -e build/linux-x64/bin/bof3-enhanced ADDR…` names the `stack` addresses.

## Runtime tracing and profiling

Set `CORE_TRACE=/path/to/trace.tsv` to write a TSV event stream for both Classic and Enhanced:
monotonic nanoseconds, event kind, and detail. Events cover tick planning (speed, VBlank count,
catch-up and sleep decisions), each VBlank step (simulation time, audio factor, ring fill, target
latency, DRC ratio, underruns/overruns, device rate), tick timings, mode silence/resume, and applied
audio/settings parameters. Tracing is off unless the variable is set and writes only from the main
thread.

Set `CORE_FRAMETIME_LOG=/path/to/frames.csv` to write one row per VBlank-carrying tick. The columns
are `vblank`, `presented`, `vblanks`, `total_ms`, `present_interval_ms`, `sim_ms`, `input_step_ms`,
`draw_ms`, `present_ms`, `pace_ms`, `audio_fill_ms`, `audio_underruns`, `audio_overflows`,
`batches`, `triangles` and `hazards`. This is the diagnostics hook used by `tools/bench.py` for
full-run percentiles and over-budget counts; it is independent of player settings and off unless the
variable is set.

Enhanced builds can also enable the Tracy profiler with `-DBOF3_TRACY=ON`; the same frame stages
have `CORE_ZONE_SCOPED_N` zones for deep capture. The `--report` JSON `audio` and `frametime`
sections remain useful for unattended benchmark comparisons through `tools/bench.py`.
