# High-refresh-rate motion smoothing architecture

Breath of Fire III Enhanced decouples its fixed 30 Hz field rendering cadence from display refresh
rates (60, 90, 120, 144, 240, 360+ Hz, and VRR) using fixed-timestep pre-projection 3D world-space
interpolation, $\\mathrm{SE}(3)$ camera SLERP, and explicit discontinuity epochs. Simulation timing,
ordering tables, canonical VRAM, and save states remain unchanged; only the host presentation
sideband interpolates between consecutive continuous 30 Hz poses.

This document explains why post-projection 2D interpolation fails beyond 60 Hz, compares the four
published frame-generation and interpolation families, and specifies the Enhanced pipeline,
determinism contract, verification commands, and current limitations. See
[PGXP spike](pgxp-spike.md) for subpixel geometry capture, [settings.md](settings.md) for
`[display.rendering]` options, [timing.md](timing.md) for VBlank cadence measurement, and
[packs.md](packs.md) for offline 60fps opening movie packs.

## Why naive post-projection 2D interpolation breaks beyond 60 Hz

Interpolating already-projected 2D screen coordinates (`SXY`) linearly across a 33.3 ms (30 Hz)
interval fails visually as refresh rates climb past 60 Hz, because small sampling errors that hide
at 60 Hz become smooth, obvious warping at 120 to 360+ Hz:

1. **Nonlinear perspective divide ($1/w$ error).** The PS1 GTE maps a view-space vertex $(X_v, Y_v,
   Z_v)$ to screen coordinates $x = c_x + f X_v / Z_v$ and $y = c_y + f Y_v / Z_v$. Linearly
   interpolating $x_0, x_1$ gives $\\frac{1}{2}(x_0 + x_1)$, which differs from the true perspective
   midpoint $c_x + f \\frac{X_0 + X_1}{Z_0 + Z_1}$ whenever $Z_0 \\neq Z_1$. For a linear depth
   change, the screen-space bias scales with $(Z_1 - Z_0) / (Z_0 + Z_1)$, causing floors and walls
   to breathe and slide relative to their texture perspective during forward or diagonal motion.
1. **2D quad chord shrinkage under camera rotation.** When a camera orbits by angle $\\Delta
   \\theta$ between frames, a point at radius $r$ moves along a circular arc. Linearly interpolating
   its 2D screen endpoints traces the straight chord instead of the arc, shrinking its instantaneous
   radius to $r \\cos(\\Delta \\theta / 2)$ at $\\alpha = 0.5$. Under 30 Hz camera turns, rigid
   terrain visibly pulses inward and outward on every tick. Interpolating the camera rotation as a
   quaternion SLERP on $\\mathrm{SO}(3)$ keeps the radius constant for every $\\alpha \\in [0, 1]$.
1. **Disocclusion cracks and parallax shear.** When the camera pans or rotates, `Camera_Update`
   refills tile ring edges (`Area_CellLoadColumnNext/Prev`, `Area_CellLoadRowsNext/Prev` in
   `third_party/bof3-decomp/src/engine/camera/camera_update.c`). Newly entering polygons have no
   previous-frame match. Holding them stationary opens cracks beside moving neighbors; backfilling
   them with a single 2D similarity fit ignores depth parallax and shears foreground walls against
   distant ground. Unprojecting the vertex into 3D world space using the frame-$t$ camera inverse
   and reprojecting through the interpolated camera $M(\\alpha)$ keeps every edge rigid under both
   rotation and parallax.
1. **Flipbook sprite pops and billboard foot-sliding.** Field actors play discrete cel animations
   (for example 2 to 6 frame walk cycles) and emit screen-offset `POLY_FT4` quads from a single
   projected `RTPS` anchor. Linearly blending two 2D screen anchors makes sprites drift off the
   curved path of a rotating 3D floor. Anchoring each billboard in 3D world space and applying a
   rigid 2D screen translation keeps pixel art unskewed and planted on the floor while leaving
   discrete cel flips intentionally crisp.
1. **1-frame presentation latency and phase noise.** Any two-pose interpolator renders between the
   previous committed pose ($t - 1$) and the latest committed pose ($t$), adding one simulation
   interval (33.3 ms at 30 Hz field updates) of display latency. If the host swaps between variable
   sub-VBlank `alpha` values and `0.0` at VBlank boundaries, or sleeps on drifted wall-clock
   deadlines, motion stutters visibly above 60 Hz. Monotonic rational accumulation in
   `core::FrameClock` (`src/base/clock.h`) supplies a continuous `alpha` in `[0, 1)` on every
   high-Hz present without mutating console tick timing.

## Comparison of published approaches

Four established approaches address low-framerate source content on high-refresh displays.
Pre-projection 3D transform and camera interpolation with discontinuity epochs is the best fit for
live 30 Hz Breath of Fire III gameplay because the port controls the GTE transform path and camera
state directly.

| Approach                                                                    | Refresh scaling                                 | Latency overhead                            | Disocclusion & parallax                                      | 2D HUD preservation                    | Live 30 Hz gameplay fit                      |
| --------------------------------------------------------------------------- | ----------------------------------------------- | ------------------------------------------- | ------------------------------------------------------------ | -------------------------------------- | -------------------------------------------- |
| Fixed-timestep pre-projection 3D + $\\mathrm{SE}(3)$ camera + epochs        | Arbitrary (60, 90, 120, 144, 240, 360+ Hz, VRR) | 1 sim frame (33.3 ms at 30 Hz)              | Exact for static world; rigid reprojection on new ring tiles | Exact (skip overlay layer)             | Gold standard for source ports               |
| Object-ID matrix-level SLERP (RT64-style)                                   | Arbitrary (60 to 360+ Hz, VRR)                  | 1 sim frame                                 | Exact per matched rigid matrix                               | Exact (matrix exclusion)               | Strong; requires per-draw matrix hooks       |
| Depth + motion-vector reprojection / optical flow (ASW 2.0, FSR 3, DLSS-FG) | Fixed 2x or variable extrapolation              | 1 to 2 frames plus GPU compute pass         | Halos and ghosting on thin sprites and rapid camera turns    | Requires reactive mask / UI pass split | Poor for crisp pixel-art 30 Hz RPGs          |
| Offline neural optical flow (RIFE, FILM, IFRNet)                            | Fixed offline multiplier (e.g. 2x FMV)          | Multi-frame offline batch (non-interactive) | Learned warping; melts text and small sprites                | Destroys crisp UI glyphs               | Unsuitable for live play; good for FMV packs |

### Fixed-timestep pre-projection 3D interpolation and epochs

Glenn Fiedler's [*Fix Your Timestep*](https://gafferongames.com/post/fix_your_timestep/) separates
deterministic fixed-rate simulation from variable-rate rendering using an accumulator remainder
$\\alpha \\in \[0, 1)$. Modern source ports and recompilations apply this model in 3D before
projection, adding explicit epoch or skip tags on teleports, camera cuts, and object respawns:

- [Ship of Harkinian](https://github.com/HarbourMasters/Shipwright) and
  [2Ship2Harkinian](https://github.com/HarbourMasters/2ship2harkinian) interpolate actor and camera
  matrices in world space between 20 Hz ticks for arbitrary display refresh rates.
- [Zelda64Recomp](https://github.com/Zelda64Recomp/Zelda64Recomp) and
  [RT64](https://github.com/rt64/rt64) interpolate projection and model transforms before
  rasterization while clearing interpolation history across tagged cuts (`FrameSkip` / epochs).
- [OpenMW](https://openmw.org/) decouples simulation steps from rendered frames while keeping UI
  layers anchored directly to the current frame.

**Costs:** Requires access to pre-projection view/world coordinates, camera pose, and scene-cut
signals. Discrete flipbook sprite cels remain stepped because frame blending creates ghosting.

### Object-ID matrix-level SLERP interpolation

RT64-style engines assign persistent IDs to rigid objects and interpolate their full $4 \\times 4$
transforms (quaternion SLERP for rotation, linear interpolation for translation) before drawing.
This generalizes well when every object exposes a clean model-to-world matrix. In Breath of Fire
III, field terrain cells are emitted into `g_AreaCellPrims` with `g_CameraMatrix` already baked into
view space rather than separate per-cell model matrices. Combining `FieldCameraSnapshot`
$\\mathrm{SE}(3)$ interpolation with per-vertex pre-projection coordinates gives the same rigid
invariance for world geometry without altering retail game draw code.

### Depth and motion-vector reprojection or GPU frame generation

Real-time reprojection methods such as
[Oculus Asynchronous Spacewarp 2.0](https://developers.oculus.com/blog/asynchronous-spacewarp-20/)
and frame generators such as [AMD FSR 3](https://gpuopen.com/fidelityfx-superresolution-3/) and
[NVIDIA DLSS 3 Frame Generation](https://www.nvidia.com/en-us/geforce/technologies/dlss/) estimate
or consume screen-space motion vectors and depth buffers to synthesize intermediate pixels. They
work without engine-level camera hooks, but they pay extra GPU compute and latency overhead, produce
disocclusion halos around narrow pixel-art limbs and camera-edge reveals, and require separate UI
composition or reactive masks so text and menus do not warp.

### Offline neural optical flow

Learned frame interpolators such as [RIFE](https://arxiv.org/abs/2011.06294) (Huang et al., ECCV
2022), [FILM](https://arxiv.org/abs/2202.04901) (Reda et al., ECCV 2022), and
[IFRNet](https://arxiv.org/abs/2205.14620) (Kong et al., CVPR 2022) excel at high-resolution video
when future frames are known offline and multi-frame compute budgets are acceptable. Breath of Fire
III Enhanced reserves this approach strictly for optional offline opening movie packs (such as
`opening-60fps.pk4`, documented in [packs.md](packs.md)). Neural optical flow is unsuitable for live
30 Hz gameplay because of interactive latency, GPU cost on mobile hardware, and artifacting on
pixel-art sprites and bitmap UI text.

## Breath of Fire III Enhanced pipeline

The Enhanced presentation sideband implements fixed-timestep pre-projection 3D interpolation across
four bounded layers matching `arch_rules.txt` (no upward dependencies):

```text
psyq/psx (precision sideband + FieldCameraSnapshot)
  -> game (CameraHistory epoch + actor world_x/y/z hooks)
    -> frontend/video (FieldMotion SE(3) SLERP + world reprojection + Overlay exclusion)
      -> frontend/window (PacedLoop high-Hz VRR pacing + continuous alpha)
```

1. **Pre-projection 3D sideband (`src/console/psyq/precision.h`, `src/console/gpu/precision.cpp`).**
   `PreciseVertex` carries view-space coordinates (`view_x`, `view_y`, `depth` as `view_z`) and GTE
   projection intrinsics (`focal`, `cx`, `cy`) captured directly inside `ProjectVec` alongside the
   integer `SXY` output.
1. **Camera pose and discontinuity epochs (`src/console/gpu/video.h`, `src/game/camera_history.h`,
   `src/game/hooks/hook_camera.cpp`).** `Port_OnFieldCamera` records a pure-value
   `psx::FieldCameraSnapshot` matching the exact `camera_update.c` `RotMatrix` ($R_x R_y R_z$) and
   view translation convention
   (`t = R * (x>>1, y>>1, height>>1) + (offset_x, offset_y, offset_z + 0x1194)`). `CameraHistory`
   increments a monotonic `epoch` counter on every reset, area change, scene change, non-consecutive
   frame, position jump larger than one `0x200` tile refill, or angle jump larger than a sixteenth
   turn (`4096 / 16`).
1. **Rigid billboard world anchors (`src/game/native_bindings.cpp`, `src/game/game.cpp`).**
   `Port_BeginFieldSprite` stores each actor's continuous 3D world coordinates (`world_x`,
   `world_y`, `world_z`) computed with the exact scale factors already used by
   `ProjectActorToScreen`. `SceneOwnerHooks::sprite_world_pos` exposes them to the renderer without
   exposing guest memory pointers.
1. **Pre-projection vertex evaluation (`src/platform/video/sdl/motion.cpp`,
   `src/platform/video/sdl/vram.cpp`).** When `prev_camera.epoch != cur_camera.epoch`,
   `BeginFieldPage` suppresses interpolation for that frame so camera cuts render cleanly with zero
   cross-cut blending. For continuous pairs, a single unified evaluator (`EvaluateMotionPoint`)
   drives both midpoint pre-rendering ($\\alpha = 0.5$) and arbitrary fractional replays ($\\alpha
   \\in [0, 1]$):
   - **Overlay HUD (`SceneLayer::Overlay`):** never interpolated or reprojected, keeping bitmap
     text, windows, and menus locked to crisp integer pixels.
   - **World-anchored billboards:** interpolate `(world_x, world_y, world_z)` linearly, project
     through $M(\\alpha)$ and $M_t$, and translate the sprite quad rigidly by the 2D screen delta so
     pixel art stays sharp and planted on the floor.
   - **Matched 3D world polygons:** unproject both endpoints from view space into world space using
     $M\_{t-1}^{-1}$ and $M_t^{-1}$, lerp in 3D world space, transform via quaternion-SLERPed
     $M(\\alpha)$, and apply perspective division once. Without a camera pair, interpolate linearly
     in 3D view space and project once.
   - **Newly visible outer-edge / ring-refill polygons (`Smooth` and `Fluid`):** unproject frame-$t$
     view space into world space via $M_t^{-1}$ and reproject through $M(\\alpha)$ instead of using
     a post-projection 2D similarity fit.
   - **2D fallback:** ordinary matched 2D surfaces interpolate linearly without altering depth.
1. **High-Hz VRR pacing (`src/platform/window/host.cpp`).** In `Off` and `Standard` modes,
   presentation locks to the console VBlank rate (60 Hz NTSC / 50 Hz PAL, `alpha = 0.0` outside
   midpoints). In `Smooth` and `Fluid` modes, when the display refresh rate or explicit frame limit
   exceeds the console rate, `PacedLoop` enables `idle_present` and supplies
   `core::FrameClock::Alpha()` continuously across both VBlank and idle presents, matching arbitrary
   90, 120, 144, 240, 360+ Hz and VRR cadences without VBlank-boundary snaps.

## Determinism and snapshot safety

- All pre-projection vertices, camera snapshots, epochs, and world anchors live in presentation-only
  sidebands.
- GTE integer registers (`SXY`, `SZ`, `OTZ`, `MAC`, `IR`, `FLAG`), ordering-table sorting, `NCLIP`,
  PS1 RAM, canonical VRAM, and simulation digests are identical whether motion smoothing is `off`,
  `standard`, `smooth`, or `fluid`.
- Discontinuity epochs reset across `Port_ResetFieldCamera` and save-state loads so stale history
  never leaks across timelines.

## Verification

Run the unit and GPU conformance suites without game data:

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --preset linux-x64 --output-on-failure \
  -R "game_test|hook_order_test|engine_test|gpu_conformance_test"
```

Capture offscreen Vulkan motion comparison PNGs from `gpu_conformance_test` by setting
`TEST_GPU_MOTION_SHOTS=/path/to/dir`. For full-route replay checks with a disc image, see
[timing.md](timing.md) and [pgxp-spike.md](pgxp-spike.md).

## Limitations

- Battle scenes, menus, and areas that do not invoke `Camera_Update` do not emit
  `FieldCameraSnapshot`; those frames fall back to view-space or 2D surface matching when tracked,
  or remain at native console poses.
- Flipbook sprite animations advance at retail cel timing; only spatial position interpolates.
- Adding one simulation interval of interpolation introduces 33.3 ms of visual latency during 30 Hz
  field motion compared to `motion_interpolation = "off"`.
- Display refresh rates above 360 Hz are capped at 360 Hz inside `PlanUnlimited` to prevent busy
  spinning when driver VSync is disabled.
