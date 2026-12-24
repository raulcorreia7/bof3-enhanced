# UI and graphics permutation testing

This guide defines the verification matrix for rendering permutations, visual effects, fast-forward
behavior, and overlay layouts in Breath of Fire III Enhanced.

## Goals

- Confirm every graphics option renders cleanly without black borders, shimmer, stale frames, or
  unexpected mode switches.
- Verify overlay screens stay legible across resolutions, aspect ratios, and themes.
- Keep visual checks repeatable with headless capture and GPU conformance tests.

## Core permutation matrix

| Axis                    | Values to test                  | Key checks                                                              |
| ----------------------- | ------------------------------- | ----------------------------------------------------------------------- |
| Internal scale          | `1x`, `2x`, `4x`                | Crisp edges, no half-texel seams, matching aspect ratio                 |
| Texture scaling         | Off, `2x`, `4x`                 | Clean sprite borders, no transparent fringe bleeding                    |
| Aspect / widescreen     | `4:3`, `16:9`, `21:9`           | Full margin fill in gameplay, clean black bars on menus/FMVs            |
| Anti-aliasing           | None, FXAA, SMAA, CMAA2         | No UI blur, no crawling edges on moving sprites                         |
| MSAA                    | Off, `2x`, `4x`                 | Correct resolve on translucent battle actors and Dragon forms           |
| Battle occlusion        | Opaque, Translucent             | Clear target visibility with no z-fighting or ghost silhouettes         |
| Motion smoothing        | Off, Standard (`60 fps`), Fluid | Smooth camera pans, clean reset on scene cuts and turbo toggle          |
| Decoupled renderer      | Off, On                         | Responsive overlay and stable frame pacing at `60`/`90`/`120 fps`       |
| Water & lighting FX     | Off, Balanced, Strong           | World-anchored ripples, soft shoreline foam, zero flickering blue rocks |
| Battle spell / regen FX | Off, Balanced, Strong           | Soft calm regen pulse, 3-phase spell anticipation/impact/afterglow      |
| Turbo / fast-forward    | `1x`, `2x`, `4x`, `8x`          | Zero black shimmer, zero widescreen toggle, zero black borders          |
| Mode parity             | Enhanced, `--vanilla`           | `--vanilla` disables all host shaders, widescreen, and FX cleanly       |

## High-priority combined permutations

Run these end-to-end combinations whenever touching shaders, rendering, pacing, or UI:

1. **Default Modern (16:9, 1080p):** `4x` internal, `4x` textures, CMAA2, `2x` MSAA, translucent
   occlusion, Standard `60 fps` motion smoothing, decoupled render on, `90 fps` cap, VSync off.
1. **Ultrawide (21:9, 2560x1080):** Modern defaults with widescreen auto-fill across field, battle,
   world map, FMV, and pause/settings overlay.
1. **Steam Deck (16:10, 1280x800):** `2x` internal, `2x` textures, CMAA2, `2x` MSAA, `60 fps` cap,
   overlay focus readability and controller glyphs.
1. **Turbo stress:** Toggle `4x` and `8x` turbo repeatedly during field camera pan, water scenes,
   active battle animations, and area transitions. Confirm widescreen never drops to `4:3` and no
   black flickering appears.
1. **Regen and spell lifecycle:** Observe passive turn HP/AP regen (calm glow, no shimmer burst),
   single-target and AoE spell casts (caster anticipation, target impact, lingering afterglow), and
   Dragon transformations (opaque actors, clean silhouettes).
1. **Vanilla parity:** `--vanilla` at `1x`, `4:3`, VSync on, verifying all modern effects are off.

## Automated commands

Run the built-in GPU conformance, lighting, and UI test suites:

```bash
cmake --build --preset linux-x64 --parallel --target bof3_platform_suite bof3_ui_suite bof3_engine_suite
ctest --preset linux-x64 -R "gpu_conformance_test|gpu_cpu_conformance_test|platform_test|overlay_ui_test|ui_components_markdown_test|engine_host_test" --output-on-failure
```

Capture headless visual verification frames and reports (replace `<disc>` with your disc path):

```bash
./build/linux-x64/bin/bof3-enhanced --disc "<disc>" --headless --frames 120 --report /tmp/bof3-modern/report.json
./build/linux-x64/bin/bof3-enhanced --disc "<disc>" --headless --vanilla --frames 120 --report /tmp/bof3-vanilla/report.json
```

Validate shader compilation and check staleness after any GLSL change:

```bash
python3 tools/build_shaders.py --check
python3 -m unittest tools/tests/test_build_shaders.py
```

## Overlay UI matrix

Verify each overlay surface across `1280x720`, `1280x800`, `1920x1080`, and `2560x1080`:

- **Settings tabs:** Play, Display, Audio, Controls, Mods, System. Every row description states what
  the option does for the player in plain language.
- **Update toast and launcher card:** Confirm no commit SHAs, checksum strings, file paths, or raw
  technical errors appear in visible text, and release notes render as clean grouped highlights.
- **First-run setup and mod browser:** Confirm clean badges (`Verified`), keyboard/gamepad focus
  outlines, and readable contrast in both default and custom themes.

## Visual acceptance checklist

- [ ] No black borders or `4:3` snaps during gameplay turbo (`2x` to `8x`).
- [ ] No black shimmering on alternating frames during fast-forward.
- [ ] Water ripples and Voronoi caustics stay anchored to the world while panning.
- [ ] Shoreline foam blends softly with no popping on rocks or character sprites.
- [ ] Turn regen shows a calm rising glow with zero harsh shimmer or shockwave.
- [ ] Spells clearly animate before (caster glow), during (impact), and after (trailing fade).
- [ ] Update toast and launcher cards show plain player-facing notes with zero SHA/hash leaks.
- [ ] `--vanilla` matches reference PS1 output with every enhancement disabled.
