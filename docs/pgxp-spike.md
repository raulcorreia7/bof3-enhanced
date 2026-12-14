# PGXP Spike Report: Subpixel Geometry Precision & Perspective-Correct Texturing

**Current implementation.** Enhanced enables `video.precise_geometry` by default. Vanilla and the
Faithful preset disable it. The native GTE wrapper tracks projected position, depth and input
coordinates alongside RTPS and RTPT. The game adapter binds these results to the two buffers of
terrain and wall packets. The renderer verifies all four packed coordinates before drawing a scaled
quad with perspective-correct UVs. Canonical VRAM, game-visible registers and untracked packets
retain their integer geometry. Motion smoothing shares the previous position of a corner with newly
visible neighbours even when precise geometry is off. Sprites use the existing shared anchor. The
ordering table still controls visibility.

Run `ctest --preset linux-x64 -R geometry_route_test -V` with `BOF3_DISC` set. The test replays six
scenes at 1× and 4× with smoothing on and off, compares the original packet coordinates, and counts
projected pixel centres between shared edges, including offscreen geometry. The GPU conformance
suite checks rasterized slope and sprite pixels separately.

### Projection and draw order

The
[PSX-SPX GTE register map and commands](https://psx-spx.consoledev.net/geometrytransformationenginegte/)
distinguish signed vertex inputs from unsigned depth results. Registers 1, 3 and 5 hold signed
16-bit `VZ`. The upper half of the source word has no part in the transform. `RTPS` and `RTPT`
saturate transformed depth to 0 through 65535 in the `SZ` FIFO. `FLAG` bit 18 marks depth
saturation. Bit 17 marks division overflow when `SZ3 <= H/2`. The renderer keeps a separate
floating-point depth for interpolation.

`AVSZ3` scales the sum of `SZ1..3` by `ZSF3`. `AVSZ4` scales `SZ0..3` by `ZSF4`. Both shift the
product right by 12 and saturate `OTZ` to the same unsigned range with the same bit 18. Decomp's
`BMagic_LeechPowerShellDraw` in `overlays/bmagic/magic078/03/leech_power.c` passes quad depths to
`Battle_CellAddPrims` in `overlays/battle/battle/15/battle_range.c`, which links larger values
first. `Actor_ProjectVisible` in `engine/actor/task/actor_project_visible.c` reads `SZ3 >> 2` for
sprite scale.

The [PSX-SPX GPU reference](https://psx-spx.consoledev.net/graphicsprocessingunitgpu/) describes
linked packet lists and the excluded lower-right polygon edge. In Decomp's
`engine/area/map/area_cell_tiles.c`, `Area_DrawPartQuads` projects one corner and then three,
selects a layer from the part flags and calls `GFX_AddPrim`. That function in
`engine/gfx/prim/gfx_prim_add.c` appends to the layer. In `engine/sys/boot/boot.c`, `SYS_LinkOT`
attaches the chains and `SYS_Main` draws from layer 7 down to 0. For sprite quads,
`Area_DrawObjectSprite` in `engine/area/map/area_sprite_draw.c` offsets mirrored U coordinates by
one texel. At higher resolutions the sampler excludes the trailing texel on the corresponding side
of each unclipped cell.

**Historical design spike.** The following proposal predates the implementation. See
[Architecture](architecture.md) for the current renderer boundaries and [Timing](timing.md) for
evidence from the existing capture tools.

## 1. Problem Statement on PlayStation 1

The PS1 GTE (`RTPS` / `RTPT`) projects 3D vertices into integer 16-bit screen coordinates
(`SXY0..2`) and a 16-bit depth value (`SZ0..3`), discarding fractional subpixel coordinates and
reciprocal depth (`1 / Z`) before the game writes GP0 polygon packets (`POLY_F3/4`, `POLY_G3/4`,
`POLY_FT3/4`, `POLY_GT3/4`). As a result:

1. **Vertex snapping / polygon wobble:** at internal resolutions above `1x`, vertices still snap to
   the `1x` integer grid (`320x240`), causing floors, walls, and characters to shimmer and jitter.
1. **Affine texture warping:** without `1 / W` (`Z`) per vertex, the GPU interpolates `U/V` linearly
   in screen space rather than perspectively, warping oblique floor and wall textures.

## 2. What the Machine Boundary Must Expose

Because `bof3-port` compiles the decomp's C directly against `src/console/psyq/libgte.h` and
`third_party/psyz` (no MIPS interpreter), PGXP does **not** need MIPS register-file shadowing as in
DuckStation or Beetle PSX. Instead, the machine only needs a narrow, presentation-only sideband
captured at the GTE-to-GP0 seam:

1. **GTE high-precision sideband (`src/console/` GTE wrapper):**
   - Intercept `RotTransPers`, `RotTransPers3`, `RotTransPers4`, `RotAverageNclip3/4`, and GTE
     inline macros (`gte_rtps`, `gte_rtpt`, `gte_stsxy*`) to compute parallel `float` `(sx, sy, z)`
     alongside the exact integer PS1 result.
   - Store the floating-point triple in a small ring/hash table keyed by `(packed_sxy, guest_ptr)`
     (or a parallel shadow array indexed by packet address in the ordering-table slab) whenever the
     game writes `SXY` into a `POLY_*` packet.
1. **Optional sideband on `IVideo::PushPrim` (`src/console/gpu/video.h`):**
   - Pass an optional `const PgxpVertexHint*` (four `{float x, y, z; bool valid;}` entries per
     primitive) or query a presentation-only lookup callback bound by the frontend.
   - When PGXP is off (default, `--vanilla`, and `bof3-classic`), the sideband pointer is `nullptr`
     and zero GTE float math or table writes execute.
1. **Renderer consumption (`src/platform/video/gpu_sdl3_draw.cpp` + `psx.vert.glsl`):**
   - `GpuVertex` gains optional float `(px, py, pz)` (or a separate vertex stream bound only on the
     PGXP pipeline) used **only** when drawing to `display_nx` / `wide_target`, never `vram_1x`.
   - `psx.vert.glsl` emits `gl_Position = vec4(ndc * pz, 0.0, pz)` so hardware rasterization
     automatically performs perspective-correct `rawUV` and `vertexColor` interpolation using
     `w = pz` while keeping `rawUV` affine on 2D `SPRT`/`TILE` and unvalidated vertices.
   - Depth/Z validation rejects stale or mismatched `SXY` matches (`|floor(px) - vx| > 1`) and falls
     back cleanly to integer coordinates, preventing explosions on UI overlays or transformed
     copies.

## 3. Effect on Determinism & Machine Digests

PGXP **must remain strictly presentation-only state**:

- **Zero change to guest state:** GTE integer outputs (`SXY`, `SZ`, `OTZ`, `MAC`, `IR`, `FLAG`),
  ordering-table Z-sorting, culling decisions (`NCLIP` sign), PS1 RAM, scratchpad, and `vram_1x`
  remain 100% bit-identical whether PGXP is on or off.
- **Canonical `vram_1x` isolation:** `DispatchFlushTargets` already renders `vram_1x` canonically
  while rendering enhancements to `display_nx`. PGXP vertices feed only `display_nx` /
  `wide_target`.
- **Snapshot & rewind safety:** Because the sideband is regenerated every frame from GTE calls and
  never read by game logic, it does not enter `Machine::Snapshot()` / `Restore()` or `DigestLogger`.
  Rewind and save states remain byte-identical across PGXP toggles.
- **BoF3-specific caveat:** Breath of Fire III draws 2D character sprites in field and battle scenes
  as camera-facing `POLY_FT4` quads whose corners are offset in screen space after a single `RTPS`
  center projection. A vertex-cache matcher must distinguish true 3D multi-vertex `RTPT` quads from
  post-`RTPS` 2D billboard quads (where all 4 corners share one depth `z` and only screen offsets
  differ), applying uniform subpixel translation + common `z` to billboards rather than breaking
  them.

## 4. Size & Effort Estimate

| Component                                        | Files touched                                                                       | Estimated size                        | Risk                                                                                              |
| ------------------------------------------------ | ----------------------------------------------------------------------------------- | ------------------------------------- | ------------------------------------------------------------------------------------------------- |
| GTE float sideband & cache (off-by-default hook) | `src/console/psyq/libgte.h`, `src/console/kernel/psyq_ext.cpp`                      | ~250–350 lines                        | Medium (must cover both PsyQ functions and `inline_c.h` macros without touching integer rounding) |
| Packet-address correlation & billboard heuristic | `src/console/gpu/gpu_primitives.cpp`, `src/console/gpu/video.h`                     | ~150–200 lines                        | Medium (BoF3 packet reuse and screen-space sprite offsets)                                        |
| Renderer PGXP vertex path & perspective shader   | `src/platform/video/gpu_sdl3_draw.cpp`, `psx.vert.glsl`                             | ~120–180 lines                        | Low (presentation target only; `vram_1x` untouched)                                               |
| Settings, feature module & conformance tests     | `src/runtime/settings/settings_table.cpp`, `features.*`, `gpu_conformance_test.cpp` | ~100–150 lines                        | Low                                                                                               |
| **Total**                                        | **~8 files**                                                                        | **~650–900 lines (2–3 focused days)** | **Medium**                                                                                        |

The original spike expected the native decomp switch before implementation. Any new work should
audit the current GTE call sites and establish a parity test for both guest state and canonical VRAM
before changing presentation.
