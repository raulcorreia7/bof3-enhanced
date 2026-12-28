# Overlay architecture and boundaries

The in-game overlay uses six top-level tabs and a maximum depth of two levels so every setting is
reachable within one tab switch and at most one submenu drill-down. All TOML configuration keys
(`video.*`, `cheats.*`, `qol.*`, `audio.*`, `gameplay.*`, `updates.*`) remain backward-compatible;
only the menu grouping (`src/engine/settings/settings_meta.cpp`) and page registry
(`src/engine/ui/screens/settings_pages.cpp`) organize them for players.

## Component boundaries

Start in `src/engine/ui/screens/settings.cpp` to change a menu row or its action. Settings pages and
tabs come from the registry in `src/engine/ui/menu/ui_registry.*` and the page providers in
`src/engine/ui/screens/settings_pages.cpp`; `menu.cpp` lays out, updates, and draws the menu model.
Reusable widgets in `src/engine/ui/toolkit/components.*` use `Canvas`, which sends drawing commands
to `IDrawBackend`. SDL events and GPU resources belong in the adapter. UI navigation input lives in
`src/engine/ui/toolkit/nav_input.*`: `NavSampler` separates digital buttons/keys from the filtered
left stick, `NavInput` owns repeat timing, and `MenuInteractionOf` names the active menu interaction
state used by navigation dispatch.

```mermaid
flowchart TD
    host["SDL host"] --> bridge["Overlay bridge and controller"]
    bridge --> settings["Menu model and action callbacks"]
    settings --> menu["Menu navigation and drawing"]
    menu --> widgets["Widgets and Canvas"]
    widgets --> backend["IDrawBackend"]
    sdl["SDL GPU backend"] -. implements .-> backend
```

Save thumbnails use backend-owned texture handles. Refresh dirty resources before drawing and
release their handles before destroying the backend. The SDL backend can capture UI offscreen. Menu
tests can pass a layout probe to `Canvas` to inspect bounds and labels.

Page builders emit rows with stable IDs into the registry model at the frame boundary. Feature pages
opt out of generic settings persistence only through page metadata. Keep game actions in controller
callbacks and input translation at the boundary. Give reusable widgets the values and handles needed
to draw. The include restrictions in [`arch_rules.txt`](../arch_rules.txt) describe the boundary.

## Information architecture

- **Console settings norms**: six scannable L1/R1 tabs keep top-level navigation predictable on both
  controllers and desktop pointers.
- **Progressive disclosure**: each root tab puts everyday settings upfront and moves specialized
  tuning, custom update URLs, and atmosphere overrides behind child pages or collapsible expanders.
- **Accessibility first**: `Accessibility` is the first entry under `System`, aggregating presets,
  flash reduction, and direct links to HUD, audio, and control comfort options.
- **Handheld readability**: eliminating three-level nesting and single-item orphan pages cuts button
  presses and keeps rows short and readable on Steam Deck and handheld screens.

### Six-tab navigation tree

| Tab        | Level 1 (root controls)                                                                                                          | Level 2 (child pages, max depth 2)                                                                                                             |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------- |
| `Play`     | Resume, Quick Save/Load, Rewind, Soft Reset, Exit                                                                                | `Save States` (2x5 grid), `Memory Cards`                                                                                                       |
| `Gameplay` | Mode Preset, Dragon Trial, Message Speed, Fast-Forward Speed, Battle Fast-Forward, Master Alert, Pause When Unfocused            | `Pacing & QoL`, `Saves & Rewind`, `Balance & Scaling`, `Rewards, Skills & World`, `Party Tools`                                                |
| `Display`  | Look Preset, Fullscreen, Window Resolution, VSync, Frame Limit, Rendering Resolution, Aspect Ratio, Widescreen, GPU Feature Tier | `Rendering & Anti-Aliasing`, `Atmosphere & Lighting`, `Color & HDR`, `HUD & Overlays`                                                          |
| `Audio`    | Volume, Output & Quality, Behavior, Reset Audio                                                                                  | None (single scannable page)                                                                                                                   |
| `Controls` | Button Prompt Style, Vibration strengths and toggles, Screen Shake, Turbo Confirm, Reset Controls                                | `Controller`, `Keyboard`, `Sticks & Triggers`, `Quick Wheel`, `Touch Controls`                                                                 |
| `System`   | Links grouped by Accessibility, Content, and System                                                                              | `Accessibility Presets` (first), `Mods`, `Mod Store`, `Language & Packs`, `Guides`, `RetroAchievements`, `Updates`, `Diagnostics`, `Developer` |

### Section resets and progressive disclosure

- **Atmosphere & Lighting** (`display.atmosphere`): `Lighting & Shadows`, `Time & Weather`, and
  `Color & Surfaces` are collapsible sections, each with its own scoped reset button plus a page
  reset action.
- **Rendering & Anti-Aliasing** (`display.rendering`): unifies internal MSAA, post anti-aliasing
  (`CMAA2`, `SMAA`, `FXAA`), output filter, CAS sharpness, display effects, texture scaling,
  geometry precision, motion smoothing, and battle occlusion reveal.
- **Updates** (`system.updates`): shows everyday update toggles first and tucks channel, platform,
  and custom URL overrides inside the `Advanced Sources` expander.
- **Diagnostics** (`system.diagnostics`): surfaces build/module commits, logging controls, and the
  runtime **GPU Feature Tier** capability summary.

## Source ownership

- `src/engine/settings/settings_meta.cpp`: maps each setting ID to its `menu_group`, `menu_section`,
  and `menu_order`.
- `src/engine/ui/screens/settings_pages.cpp`: registers the six tabs, root pages, and level-2 child
  pages.
- `src/engine/ui/screens/setting_rows.cpp`: implements `ResetSettingsGroup` and
  `ResetSettingsSection`.
- `tests/ui/overlay_ui_test.cpp`: verifies page visibility, navigation, section resets, and the
  max-2-level tree invariant.
