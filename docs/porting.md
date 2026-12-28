# Porting and parity

For a new host, start with the [build presets](building.md#cmake-presets), then boot and test with
the same retail-disc route used on an existing host. For a parity bug, start from the first
diverging VBlank.

## Adding a platform preset

Because `bof3-port` compiles as portable 64-bit C++23 and C17 (the game code in C89) with no
fixed-address memory tricks or architecture-specific thunks, adding a platform is mostly build
configuration:

1. **CMake preset.** Add a configure, build, and test preset in `CMakePresets.json` (plus a
   toolchain file if cross-compiling). Check: `cmake --preset <name>` configures.
1. **OS helpers.** Verify `src/engine/platform/os/os.cpp` and `src/engine/core/fs/fs.cpp` for user
   config paths and filesystem conventions. Check: `make test PRESET=<name>` passes.
1. **SDL3 and shaders (`src/engine/platform/`).** Confirm SDL3 GPU (Vulkan, Direct3D 12, or Metal)
   and SDL3 audio initialize on the target. Run `BOF3_DISC=GAME.cue make slice PRESET=<name>` on the
   target to verify boot to the title.
1. **Packaging.** Verify `make package PRESET=<name>` produces the verified `bof3-enhanced` archive
   (`bof3-classic` is packaged from its standalone repository).

## Lockstep parity and divergence workflow

Look for the first divergence in a reproducible route.
[Observing runs](testing.md#observing-runs-and-tracing) explains the artifacts.
[VBlank timing](routes.md#vblank-timing-and-cadence) explains which events the digests can measure.

1. **Capture and compare digests.** Run `tools/reference/lockstep.py` across the scenario corpus
   (`boot`, `logo`, `title`, `attract`). `--mode self` runs
   `bof3-enhanced --vanilla --headless --digest-log ...` twice and compares five state domains
   (`ram`, `scratchpad`, `vram`, `spu_ram`, `audio_pcm`) on every VBlank. `--mode reference` aligns
   the port and the reference PS1 interpreter on `display:2` (the first display enable after the
   logo movie, which the port plays natively), compares `spu_ram` and `audio_pcm` from there, and
   compares VRAM at checkpoints by pixel share; RAM layouts differ by design. Both report the first
   VBlank and domain that diverge. Reference mode builds `tools/reference` with cargo; it runs when
   cargo already holds the bof3-player source, `BOF3_REFERENCE=1` lets cargo fetch it, and
   `BOF3_REFERENCE=0` turns it off.
1. **Reproduce with soak or input scripts.** `make soak DISC=GAME.cue` runs seeded random input
   headless and writes reports under `build/linux-x64/observe/soak` for the default preset
   ([Observing runs](testing.md#observing-runs-and-tracing)).
1. **Fix in the right layer.**
   - A decomp portability defect (`TARGET_PSX` or `BOF3_PORT` seam): submit a PR upstream in
     [Decomp](https://github.com/raulcorreia7/bof3-decomp).
   - A PS1 hardware or PsyQ behavior gap (GPU, SPU, CD, kernel events, memcard): fix in
     `src/compat/psx/` with a unit test.
   - An engine pacing, snapshot, or loader bug: fix in `src/engine/runtime/` or `src/games/bof3/`
     with a unit test.
1. **Prove it.** Re-run `lockstep.py` and `make check` to confirm the divergence is gone and no
   regression was introduced.
