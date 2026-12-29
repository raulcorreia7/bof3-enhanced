# Rendering: PGXP, widescreen, motion smoothing, and RGB24 video

Enhanced keeps subpixel projection, widescreen extension, scene lighting, focus blur, high-refresh
motion smoothing and RGB24 video processing on the presentation side. The PS1 simulation still uses
the original ordering tables and canonical VRAM.

See [Architecture](architecture.md) for renderer boundaries, [Settings](settings.md) for `[display]`
options, [Routes](routes.md#vblank-timing-and-cadence) for VBlank cadence measurement, and
[Packs](packs.md) for optional offline 60fps opening movie packs.

## PGXP: subpixel geometry precision and perspective-correct texturing

The PS1 GTE (`RTPS` / `RTPT`) projects 3D vertices into integer 16-bit screen coordinates
(`SXY0..2`) and 16-bit depth (`SZ0..3`), discarding fractional coordinates and reciprocal depth
(`1 / Z`) before the game writes GP0 polygon packets (`POLY_F3/4`, `POLY_G3/4`, `POLY_FT3/4`,
`POLY_GT3/4`). Above `1x` internal resolution, that causes vertex snapping on the `320x240` grid and
affine texture warping on oblique surfaces.

Non-Vanilla look presets enable `video.precise_geometry`, including the default Modern HD look.
`--vanilla` disables it.

- **Sideband capture:** The native GTE wrapper tracks projected position, floating-point depth, and
  input coordinates alongside `RTPS` and `RTPT`. The game adapter binds these results to the two
  buffers of terrain and wall packets.
- **Verification and draw:** The renderer verifies all four packed coordinates before drawing a
  scaled quad with perspective-correct UVs. Canonical VRAM, game-visible registers, and untracked
  packets retain their integer geometry.
- **Projection and draw order:** Signed 16-bit `VZ` inputs in GTE registers 1, 3, and 5 transform
  into unsigned `0..65535` depth in the `SZ` FIFO (`FLAG` bit 18 marks depth saturation; bit 17
  marks division overflow when `SZ3 <= H/2`). `AVSZ3` and `AVSZ4` scale `SZ` sums by `ZSF3`/`ZSF4`,
  shift right by 12, and saturate `OTZ`. In Decomp, `Area_DrawPartQuads` projects corners and
  appends to layers drawn from 7 down to 0, while `Area_DrawObjectSprite` offsets mirrored U
  coordinates by one texel (at higher resolutions the sampler excludes the trailing texel on the
  corresponding side of each unclipped cell).
- **Billboard sprites:** Field and battle character sprites are screen-offset `POLY_FT4` quads built
  from a single projected `RTPS` anchor, so they keep the shared sprite anchor path instead of
  perspective warping.

Run `ctest --preset linux-x64 -R geometry_route_test -V` with `BOF3_DISC` set to replay six scenes
at 1x and 4x with smoothing on and off and check shared edges.

## Scene depth and lighting

The [Diorama scene preset](settings.md#atmosphere-and-lighting) combines the following effects.

- **Depth.** The mask pass interpolates reciprocal camera depth across tracked world triangles and
  stores positive camera Z in a second color attachment. Zero means no tracked receiver. Flat
  sprites and the HUD cannot supply a focus plane. Each display page keeps its own projection focal
  length. Interpolated frames sample the corresponding intermediate page. This attachment never
  changes draw order or the PS1 depth registers.
- **Focus.** Depth of field requests depth even with lighting off. It samples the ground below the
  leader or battle target and probes eight logical pixels to either side. An unavailable anchor
  falls back near screen center. The blur rejects untracked pixels and taps across depth jumps
  greater than six percent. Unsupported devices and pages without valid depth skip the pass.
- **Light.** Radiance cascades sample visible emission and opacity. Medium uses a four-pixel base
  spacing and five levels. High halves the spacing and adds a level to preserve reach. Ultra refines
  more distant visibility. A bright source behind a thin wall can still leak if the wall covers no
  samples. Screen-space lighting cannot see geometry or sources outside its inputs.
- **Emitters.** Projection and viewport culling precede the sixteen-light selection. Up to eight
  particle lights can use free slots when lighting is enabled. Explicit spell suppression also
  applies with All Lighting enabled. Flash Reduction limits spell emphasis and disables shafts.
  [Material packs](packs.md#scene-lighting) can supply shade and key colors.
- **Motion.** Weather advances once per guest video tick at 50 or 60 Hz. Repeat presentations do not
  advance it. The renderer catches up at most six ticks and takes one step after a longer gap. The
  resulting particles are presentation effects and are excluded from machine digests.

### Diorama Details

The Diorama scene enables these refinements. Other scenes leave them off unless selected manually.

- **Light and depth.** The floor near the feet supplies a small amount of reflected color. Contact
  shadows fade above the soles. Depth fog compares camera depth with the ground near the focus
  point. Only more distant terrain receives haze. Light beams use visible light, blockers and depth
  where available. Dust follows game time and camera movement. Entries in a
  [material pack](packs.md#companion-pbr-maps-and-render-overrides) can define individual emitters.
- **Room lighting.** With Radiance Cascades on, light from a window, molten floor or crystal bed can
  reach nearby surfaces. Wall lamps and hearths can also cast shadows when the game supplies their
  positions. The renderer follows the wick across adjoining wall panels and treats the two halves as
  one lamp. Up to three nearby lights can cast local shadows at once. In battle, enable
  [Battle Highlights](settings.md#atmosphere-and-lighting) for light from arena floors.
- **Edges.** FXAA, SMAA and CMAA2 use the scene mask to exclude sprites and their immediate
  neighbors from the final blend. The 2x supersampling resolve keeps the center sample of protected
  pixels. The mask follows the current display page or interpolated frame. HUD and fade layers join
  the image after world effects.
- **Brightness.** On capable devices, lighting, fog and bloom share linear, 16-bit floating-point
  color. The renderer applies tone mapping to the scene before compositing the game interface.
  Opaque menu white stays at the selected paper white. Scaling and screen effects precede the final
  SDR, scRGB or HDR10 encoding. A display effect such as CRT can still change the whole picture.
  Without floating-point targets the renderer uses the standard color range.
- **Scaling.** Sharp Bilinear first enlarges by a whole number. Pixel Art AA blends across edges
  according to the final pixel size. FSR1 skips its enlargement stage for a native-size page, even
  inside a larger texture. At small sizes, LCD subpixels and TV scan lines fade separately. Combined
  NTSC and CRT modes apply scan lines once.

## Widescreen and ultrawide rendering

Enhanced extends horizontal world geometry directly rather than stretching the 4:3 frame
(`--widescreen auto|16:9|21:9|32:9|off`, or `[display.resolution] widescreen`).

- **Aspect coverage:** `Auto` measures the drawable safe area and computes the horizontal extension
  up to `kMaxWidescreenExtraCols = 368` columns per side, covering 16:10, 16:9, 21:9, 32:10, 32:9
  super-ultrawide, and up to 4:1 including Console PAR. Fixed ratios (`16_10`, `16_9`, `21_9`,
  `32_9`) hold their extent across displays, and `off` restores retail 4:3 bounds.
- **Overdraw guardband:** A 48-pixel horizontal render overdraw guardband per side
  (`kWidescreenRenderGuardCols`, `Port_RingInset` in `src/compat/psx/gpu/video.h` and
  `src/games/bof3/hooks/hook_camera.cpp`) prevents tile-ring pop-in during diagonal and vertical
  camera rotation.
- **Scene-phase gating:** Gameplay scenes (field, battle, world map) extend to the full widescreen
  viewport, while FMVs, title screens, and fixed-layout menus keep clean pillarboxed presentation
  with zero aspect flicker during fast-forward or scene transitions.

## 60 to 240+ fps motion smoothing

Breath of Fire III Enhanced decouples its fixed 30 Hz field rendering cadence from display refresh
rates (60, 90, 120, 144, 240, 360+ Hz, and VRR) using fixed-timestep pre-projection 3D world-space
interpolation, $\\mathrm{SE}(3)$ camera SLERP, and explicit discontinuity epochs.

### Why post-projection 2D interpolation fails beyond 60 Hz

1. **Nonlinear perspective divide ($1/w$ error):** Linearly interpolating 2D screen coordinates
   differs from the true perspective midpoint whenever $Z_0 \\neq Z_1$, causing floors and walls to
   breathe and slide during forward or diagonal motion.
1. **2D chord shrinkage under rotation:** Interpolating screen endpoints traces a straight chord
   instead of a circular arc, pulsing terrain radius by $\\cos(\\Delta\\theta / 2)$ on every tick.
   Quaternion SLERP on $\\mathrm{SO}(3)$ keeps radius constant for every $\\alpha \\in [0, 1]$.
1. **Disocclusion cracks and parallax shear:** When `Camera_Update` refills tile ring edges, newly
   entering polygons have no previous match. Unprojecting through $M_t^{-1}$ into 3D world space and
   reprojecting through $M(\\alpha)$ keeps edges rigid under rotation and parallax.
1. **Billboard foot-sliding:** Anchoring field sprites in 3D world space and applying a rigid 2D
   screen translation keeps pixel art sharp and planted on the floor while leaving discrete cel
   flips crisp.
1. **Phase noise:** Monotonic rational accumulation in `core::FrameClock`
   (`src/engine/core/clock.h`) supplies a continuous $\\alpha \\in \[0, 1)$ on every high-Hz present
   without mutating console tick timing.

### Approach comparison

| Approach                                                                    | Refresh scaling                                 | Latency overhead                            | Disocclusion & parallax                                      | 2D HUD preservation                    | Live 30 Hz gameplay fit                      |
| --------------------------------------------------------------------------- | ----------------------------------------------- | ------------------------------------------- | ------------------------------------------------------------ | -------------------------------------- | -------------------------------------------- |
| Fixed-timestep pre-projection 3D + $\\mathrm{SE}(3)$ camera + epochs        | Arbitrary (60, 90, 120, 144, 240, 360+ Hz, VRR) | 1 sim frame (33.3 ms at 30 Hz)              | Exact for static world; rigid reprojection on new ring tiles | Exact (skip overlay layer)             | Gold standard for source ports               |
| Object-ID matrix-level SLERP (RT64-style)                                   | Arbitrary (60 to 360+ Hz, VRR)                  | 1 sim frame                                 | Exact per matched rigid matrix                               | Exact (matrix exclusion)               | Strong; requires per-draw matrix hooks       |
| Depth + motion-vector reprojection / optical flow (ASW 2.0, FSR 3, DLSS-FG) | Fixed 2x or variable extrapolation              | 1 to 2 frames plus GPU compute pass         | Halos and ghosting on thin sprites and rapid camera turns    | Requires reactive mask / UI pass split | Poor for crisp pixel-art 30 Hz RPGs          |
| Offline neural optical flow (RIFE, FILM, IFRNet)                            | Fixed offline multiplier (e.g. 2x FMV)          | Multi-frame offline batch (non-interactive) | Learned warping; melts text and small sprites                | Destroys crisp UI glyphs               | Unsuitable for live play; good for FMV packs |

Offline neural optical flow is reserved strictly for optional offline opening movie packs (such as
`opening-60fps.zip` in [packs.md](packs.md)).

### Enhanced motion pipeline

```text
psyq/psx (precision sideband + FieldCameraSnapshot)
  -> game (CameraHistory epoch + actor world_x/y/z hooks)
    -> platform/video (FieldMotion SE(3) SLERP + world reprojection + Overlay exclusion)
      -> platform/window (PacedLoop high-Hz VRR pacing + Harmonic VSync Lock)
```

1. **Pre-projection 3D sideband (`src/compat/psx/psyq/precision.h`,
   `src/compat/psx/gpu/precision.cpp`):** `PreciseVertex` carries view-space coordinates (`view_x`,
   `view_y`, `depth`) and GTE projection intrinsics (`focal`, `cx`, `cy`) captured directly inside
   `ProjectVec`.
1. **Camera pose and discontinuity epochs (`src/compat/psx/gpu/video.h`,
   `src/games/bof3/field/camera_history.h`, `src/games/bof3/hooks/hook_camera.cpp`):**
   `Port_OnFieldCamera` records a pure-value `psx::FieldCameraSnapshot` matching `camera_update.c`
   `RotMatrix` ($R_x R_y R_z$) and view translation. Field, World Map and Battle all use this path.
   Both midpoint and fractional frames interpolate the origin and offsets separately, then rotate
   the origin with the interpolated orientation. This keeps the orbit target fixed even far from the
   world origin. Lighting and fog sample the same presentation phase. `CameraHistory` increments a
   monotonic `epoch` counter on every reset, area change, scene change, non-consecutive frame, jump
   larger than one `0x200` tile refill, or angle jump larger than a sixteenth turn (`4096 / 16`).
1. **Rigid billboard world anchors (`src/games/bof3/native_bindings.cpp`,
   `src/games/bof3/game.cpp`):** `Port_BeginFieldSprite` stores each actor's continuous 3D world
   coordinates (`world_x`, `world_y`, `world_z`), exposed via `SceneOwnerHooks::sprite_world_pos`
   without exposing guest memory pointers.
1. **Pre-projection vertex evaluation (`src/engine/platform/video/sdl/motion.cpp`,
   `src/engine/platform/video/sdl/vram.cpp`):** When `prev_camera.epoch != cur_camera.epoch`,
   `BeginFieldPage` suppresses interpolation so camera cuts render cleanly with zero cross-cut
   blending. For continuous pairs, `EvaluateMotionPoint` drives both midpoint pre-rendering
   ($\\alpha = 0.5$) and arbitrary fractional replays ($\\alpha \\in [0, 1]$):
   - **Overlay HUD (`SceneLayer::Overlay`):** never interpolated or reprojected, keeping bitmap
     text, windows, and menus locked to crisp integer pixels.
   - **World-anchored billboards:** interpolate `(world_x, world_y, world_z)`, project through
     $M(\\alpha)$ and $M_t$, and translate the sprite quad rigidly by the 2D screen delta.
   - **Matched 3D world polygons:** unproject both endpoints via $M\_{t-1}^{-1}$ and $M_t^{-1}$,
     lerp in 3D world space, transform via quaternion-SLERPed $M(\\alpha)$, and divide once.
   - **Newly visible ring-refill polygons:** unproject frame-$t$ view space via $M_t^{-1}$ and
     reproject through $M(\\alpha)$.
   - **2D fallback:** matched 2D surfaces interpolate linearly without altering depth.
1. **High-Hz VRR pacing and Harmonic VSync Lock (`src/engine/platform/window/frame_pacer.cpp`):** In
   `Off` and `Standard` modes, presentation locks to the console VBlank rate (60 Hz NTSC / 50 Hz
   PAL). In `Smooth` and `Fluid` modes with hardware VSync active in Follow VSync or Adaptive mode,
   `PacedLoop` engages Harmonic VSync Lock on exact half-integer multiples of the console refresh
   rate (`k` in `{2, 3, 4, 5, 6, 8}`, covering NTSC 60/90/120/150/180/240 Hz and PAL
   50/75/100/125/150/200 Hz within 0.45% skew). Each refresh advances the simulation clock by exact
   rational `(2 * vblank_ns) / k` with remainder carry, locking 90 Hz to `0.000, 0.333, 0.667` and
   120 Hz to `0.000, 0.250, 0.500, 0.750` phases without phase-walk stutter while
   `AudioRingResampler` absorbs the small clock nudge transparently.

## Clean RGB24 video transitions

PlayStation MDEC FMVs decode directly into 24-bit RGB24 VRAM regions (`PutDispEnv` `isrgb24 = 1`),
whereas retail 3D gameplay uses 15-bit RGB555. Enhanced handles mode switches between RGB24 video
and 15-bit/3D gameplay cleanly:

- **Direct RGB24 presentation and chroma smoothing:** `display.color.chroma_smooth` smooths 24-bit
  MDEC chroma blocks while preserving luminance sharpness. Optional 60fps opening movie packs
  (`display.opening_movie`) bypass MDEC decoding cleanly and fall back to the retail disc movie when
  absent.
- **Transition hygiene:** Switching between RGB24 FMV and RGB555 gameplay clears stale interpolation
  history (advancing the camera discontinuity epoch), resets viewport widescreen extension to clean
  4:3 letterboxing for FMV frames, and prevents one-frame format mismatch or garbage VRAM bleed when
  `DispEnv` flips `isrgb24` or display-enable state.

## Determinism and snapshot safety

- All PGXP vertices, camera snapshots, discontinuity epochs, and world anchors live in
  presentation-only sidebands.
- GTE integer outputs (`SXY`, `SZ`, `OTZ`, `MAC`, `IR`, `FLAG`), ordering-table sorting, `NCLIP`,
  PS1 RAM, canonical VRAM, save states, rewind, and machine digests are identical regardless of
  PGXP, widescreen, or motion smoothing settings.
- Discontinuity epochs reset across `Port_ResetFieldCamera`, RGB24 video switches, and save-state
  loads so stale history never leaks across timelines.

## Verification and limitations

Run the unit and GPU conformance suites without game data:

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --preset linux-x64 --output-on-failure \
  -R "game_test|hook_order_test|engine_test|gpu_conformance_(core|lighting|post)_test"
```

Set `TEST_GPU_MOTION_SHOTS=/path/to/dir` to capture offscreen Vulkan motion comparison PNGs from
`gpu_conformance_post_test`.

Known limitations:

- Menus and areas that do not invoke `Camera_Update` do not emit `FieldCameraSnapshot`; they fall
  back to view-space or 2D surface matching, or stay at native console poses.
- Flipbook sprite animations advance at retail cel timing; only spatial position interpolates.
- Two-pose interpolation adds one simulation interval (33.3 ms at 30 Hz field updates) of visual
  latency compared to `motion_interpolation = "off"`.
- Display refresh rates above 360 Hz are capped at 360 Hz inside `PlanUnlimited` to prevent busy
  spinning when driver VSync is disabled.
