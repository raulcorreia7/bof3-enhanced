# Profiles & Feature Modules

`bof3-enhanced` builds the Enhanced edition (plus `bof3-classic-headless` for parity tests); the
standalone `bof3-classic` desktop edition builds from the `bof3-classic` repository.
[Building](building.md) covers the compiled targets and [Architecture](architecture.md) shows which
libraries each target links.

- **Faithful baseline (`bof3-enhanced`):** With `--vanilla` (or all enhancements disabled), the port
  runs at 1x VRAM, nearest scaling, Console PAR `128/105`, 15-bit RGB555 with hardware dither,
  `59.826 Hz` NTSC pacing, modelled 1x/2x CD timing, no HUD, no rewind, no crash backup, no intro
  fade, and no cheats, matching `bof3-classic` state digests bit-for-bit. (The Enhanced and other
  non-Vanilla look presets enable `video.precise_geometry`; the base default config leaves it off.
  `--vanilla` turns off the loading/caching toggles in
  [Architecture](architecture.md#loading-caching-and-async-scratch).)
- **Opt-in at run time:** Players enable enhancements individually from the overlay menu,
  `bof3.toml`, or CLI switches. `--vanilla` forces every non-baseline feature and setting off for
  that run. Heavy optional dependencies keep explicit switches (such as `BOF3_PK4` and
  `BOF3_RETROACHIEVEMENTS`).
- **Standalone Classic (`bof3-classic`):** Classic is built and released separately from the
  `bof3-classic` repository.

## Edition and platform contract

The product names are **bof3-classic** and **bof3-enhanced**. The matching `bof3-decomp` repository
remains the independent preservation authority. Edition, platform, compiler and feature availability
are independent build dimensions.

| Edition       | Game implementation                               | PS1                                      | Native PC / other targets                                           |
| ------------- | ------------------------------------------------- | ---------------------------------------- | ------------------------------------------------------------------- |
| bof3-classic  | Matching C89 source, faithful behavior            | Existing matching build                  | Existing minimal host frontend                                      |
| bof3-enhanced | Same baseline with explicit portable enhancements | Planned adapted, non-matching MIPS build | Existing feature-selectable host application; more backends planned |

Current CMake build entry points in this repository: `bof3-enhanced`, `bof3-classic-headless`, and
`bof3-classic-psx`. The desktop `bof3-classic` binary lives in `bof3-classic`.

### Enhanced on constrained consoles

**Design proposal.** The current Enhanced host uses SDL and C++23. An adapted Enhanced build for
constrained consoles would have to work without SDL, a desktop OS, a C++23 compiler, threads,
dynamic loading, or a filesystem. Its portable game changes and hook contracts must be buildable
using the selected target compiler. The existing C++23 host runtime is one implementation, not a
required dependency for original hardware.

- Keep matching decomp flags, compiler, char signedness, and source unchanged.
- Create a separate non-matching PS1 configuration with its own link maps and overlay budgets. Do
  not alias Enhanced PS1 to the matching Classic target.
- Declare capabilities per backend (input, graphics, audio, storage, clock, networking, memory
  budget and scripting). Resolve requested features against those capabilities before compiling.
  Explicit unsupported requests fail with a useful configuration error; default optional features
  may be omitted.
- Place portable game extensions behind narrow C-compatible boundaries; platform adapters implement
  services. Use static hooks on constrained targets and optional runtime hooks on capable targets.
- Reuse the retail loader and PsyQ on PS1 unless a verified replacement is needed. Host-native code
  is not an executable PS1 EMI payload. Platform-compiled overlays must obey that target's ABI,
  relocation, memory and cache rules.
- Keep shared simulation, content identity and behavioral tests independent of renderer, host pacing
  and network services. No host dependency enters matching PS1 builds.

Implementation gates: (1) native edition targets and existing tests; (2) feature capability matrix
and unsupported-feature configure tests; (3) separate Enhanced PS1 toolchain/build with all
enhancements off and boot validation; (4) enable a small portable feature and verify overlay size,
memory, behavior and real hardware/emulator operation; (5) add other platforms individually. Do not
advertise a platform as supported before its build and runtime gates pass.

## Feature modules

<!-- BEGIN GENERATED:tiers -->

| feature             | default | vanilla    |
| ------------------- | ------- | ---------- |
| hud                 | Off     | Diagnostic |
| input_display       | Off     | Disabled   |
| screenshot          | Off     | Diagnostic |
| crash_recorder      | Off     | Diagnostic |
| rewind              | Off     | Disabled   |
| fast_forward        | Off     | Disabled   |
| battle_fast_forward | Off     | Disabled   |
| crash_backup        | Off     | Disabled   |
| auto_save_area      | Off     | Disabled   |
| widescreen          | Off     | Disabled   |
| video_filters       | Off     | Disabled   |
| texture_scale       | Off     | Disabled   |
| audio_filters       | Off     | Disabled   |
| skip_logo           | Off     | Disabled   |
| fast_cd_load        | Off     | Disabled   |
| fast_story          | Off     | Disabled   |
| cheats              | Off     | Disabled   |
| feedback            | Off     | Disabled   |

<!-- END GENERATED:tiers -->

SDL builds of Enhanced register the compiled modules with session callbacks. Fast CD loading uses
the PSX service directly, and the digest logger is an always-compiled diagnostic selected by
`--digest-log`. Cheats and fast story call the supplied gameplay hooks. Battle fast-forward and area
autosave use game image prefixes. Rewind, crash backup and screenshots depend on their respective
snapshot or host output services. The registry skips features marked as requiring a refactored game
when that capability is unavailable. Enhanced's current game supplies the matching gameplay
implementation.

Classic desktop uses its own frontend and host diagnostics. The `bof3-classic-headless` target
provides a console-emulation runner with file output and no SDL providers. Classic PS1 runs the
matching game. The Classic targets omit the Enhanced registry.

## Compatibility rule

All builds (`bof3-enhanced`, `bof3-classic-headless`, and `bof3-classic`) share standard 128 KB
`.mcr` memory cards and produce identical parity digests (`ram`, `scratchpad`, `vram`, `spu_ram`,
`audio_pcm`, `display_on`) with additions off. Config files written with all features load cleanly
in stripped builds with compiled-out keys ignored and preserved on save.
