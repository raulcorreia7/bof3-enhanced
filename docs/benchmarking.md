# Benchmarking

`tools/bench.py` drives a local build through repeatable scenarios and records both the engine's
JSON report and process wall/CPU/RSS metrics. Run it on the machine you are tuning; benchmarks from
a remote or shared host are not representative. No environment variables are required.

Supply your own US disc (the make variable `DISC` is forwarded as `--disc`):

```sh
make bench DISC="/path/to/Breath of Fire III (USA).cue"
```

Or call the tool directly:

```sh
python3 tools/bench.py --binary build/linux-x64/bin/bof3-enhanced \
  --disc "/path/to/Breath of Fire III (USA).cue" --out build/linux-x64/bench
```

## Scenarios and output

`--list` shows the built-in scenarios: `headless-1x`, `offscreen-1x`, `offscreen-turbo4`,
`offscreen-turbo16` and `offscreen-unthrottled`. Each runs `--frames N --fast-cd-load` with a
dedicated report path; `--scenario NAME` reruns selected cases and `--frames` changes the length.

Outputs land in `--out` (default `build/linux-x64/bench`):

| File                          | Contents                                                            |
| ----------------------------- | ------------------------------------------------------------------- |
| `<scenario>.report.json`      | Engine report: timings, present cadence, stub hits, loaded images.  |
| `<scenario>.json`             | Merged run record: command, exit code, wall/CPU/RSS and the report. |
| `<scenario>.log`              | Captured stdout/stderr.                                             |
| `summary.json` / `summary.md` | All runs of this invocation and the printed table.                  |

The engine report's `frametime` section includes `wall_ms_per_presented_frame`, `sim_ms_per_vblank`,
`host_present_interval_ms`, `host_presents`, `host_presents_per_second` and `vblanks_per_tick`. Use
`docs/observe.md` for the rest of the schema.

## Comparing against a baseline

```sh
cp -r build/linux-x64/bench build/linux-x64/bench-baseline
make bench DISC="/path/to/Breath of Fire III (USA).cue"
python3 tools/bench.py --baseline build/linux-x64/bench-baseline/summary.json \
  --binary build/linux-x64/bin/bof3-enhanced --disc "/path/to/Breath of Fire III (USA).cue" \
  --out build/linux-x64/bench --fail-regression 5
```

For remote targets, [deployment](deploy.md) runs `tools/bench.py` on the remote machine and copies
the results back.

`--fail-regression PERCENT` fails when a scenario's frame p50 or CPU time (user + sys) exceeds the
baseline by more than the percentage. Keep same-machine, same-config runs and use the median of
several runs for tuning decisions. Build-time tuning follows the same rule: measure clean Debug,
clean Release, incremental rebuild and ccache hit rate locally before keeping a CMake change.
