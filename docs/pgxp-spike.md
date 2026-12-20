# PGXP Spike Report: Subpixel Geometry Precision & Perspective-Correct Texturing

**Current implementation.** The non-Vanilla look presets, including Enhanced, enable
`video.precise_geometry`; the base default config leaves it off, and Vanilla disables it. The native
GTE wrapper tracks projected position, depth and input coordinates alongside RTPS and RTPT. The game
adapter binds these results to the two buffers of terrain and wall packets. The renderer verifies
all four packed coordinates before drawing a scaled quad with perspective-correct UVs. Canonical
VRAM, game-visible registers and untracked packets retain their integer geometry. Motion smoothing
shares the previous position of a corner with newly visible neighbours even when precise geometry is
off. Sprites use the existing shared anchor. The ordering table still controls visibility.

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

## Why subpixel precision is needed

The PS1 GTE (`RTPS` / `RTPT`) projects 3D vertices into integer 16-bit screen coordinates
(`SXY0..2`) and 16-bit depth (`SZ0..3`), discarding fractional coordinates and reciprocal depth
(`1 / Z`) before the game writes GP0 polygon packets (`POLY_F3/4`, `POLY_G3/4`, `POLY_FT3/4`,
`POLY_GT3/4`). Above `1x` internal resolution, that causes:

- **Vertex snapping:** vertices still snap to the `320x240` grid, making floors and walls shimmer.
- **Affine texture warping:** without `1 / Z` per vertex, oblique textures interpolate linearly in
  screen space instead of perspectively.

## Determinism and boundaries

- **Presentation-only sideband:** GTE integer outputs (`SXY`, `SZ`, `OTZ`, `MAC`, `IR`, `FLAG`),
  ordering-table sort order, `NCLIP` culling, PS1 RAM, scratchpad, and canonical VRAM stay unchanged
  whether `video.precise_geometry` is enabled or disabled.
- **Snapshot safety:** the sideband is rebuilt each frame from GTE calls and never enters game
  logic, save states, rewind, or machine digests.
- **Billboard sprites:** field and battle character sprites are screen-offset `POLY_FT4` quads built
  from a single projected `RTPS` anchor rather than four independent 3D vertices, so they keep the
  shared sprite anchor path instead of perspective warping.

See [Architecture](architecture.md) for the current renderer boundaries and [Timing](timing.md) for
the capture and verification workflow.
