# Overlay information architecture

The in-game overlay uses six top-level tabs and a maximum depth of two levels so every setting is
reachable within one tab switch and at most one submenu drill-down. All TOML configuration keys
(`video.*`, `cheats.*`, `qol.*`, `audio.*`, `gameplay.*`, `updates.*`) remain unchanged and
backward-compatible; only the menu grouping (`src/engine/settings/settings_meta.cpp`) and page
registry (`src/ui/screens/settings_pages.cpp`) organize them for players.

## Design principles

- **GDC UX Summit and console settings norms**: six scannable L1/R1 tabs keep top-level navigation
  predictable on both controllers and desktop pointers.
- **Progressive disclosure (NN/g)**: each root tab puts the 80/20 everyday settings upfront and
  moves specialized tuning, custom update URLs, and atmosphere overrides behind child pages or
  collapsible expanders.
- **Game Accessibility Guidelines**: `Accessibility` is the first entry under `System`, aggregating
  presets, flash reduction, and direct links to HUD, audio, and control comfort options.
- **Steam Deck Verified readability**: eliminating three-level `Cheats -> Subpage` nesting and
  single-item orphan pages cuts button presses and keeps rows short and readable on handheld
  screens.

## Six-tab navigation tree

| Tab        | Level 1 (root controls)                                                                                                          | Level 2 (child pages, max depth 2)                                                                                                             |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------- |
| `Play`     | Resume, Quick Save/Load, Rewind, Soft Reset, Exit                                                                                | `Save States` (2x5 grid), `Memory Cards`                                                                                                       |
| `Gameplay` | Mode Preset, Dragon Trial, Message Speed, Fast-Forward Speed, Battle Fast-Forward, Master Alert, Pause When Unfocused            | `Pacing & QoL`, `Saves & Rewind`, `Balance & Scaling`, `Rewards, Skills & World`, `Party Tools`                                                |
| `Display`  | Look Preset, Fullscreen, Window Resolution, VSync, Frame Limit, Rendering Resolution, Aspect Ratio, Widescreen, GPU Feature Tier | `Rendering & Anti-Aliasing`, `Atmosphere & Lighting`, `Color & HDR`, `HUD & Overlays`                                                          |
| `Audio`    | Volume, Output & Quality, Behavior, Reset Audio                                                                                  | None (single scannable page)                                                                                                                   |
| `Controls` | Button Prompt Style, Vibration strengths and toggles, Screen Shake, Turbo Confirm, Reset Controls                                | `Controller`, `Keyboard`, `Sticks & Triggers`, `Quick Wheel`, `Touch Controls`                                                                 |
| `System`   | Links grouped by Accessibility, Content, and System                                                                              | `Accessibility Presets` (first), `Mods`, `Mod Store`, `Language & Packs`, `Guides`, `RetroAchievements`, `Updates`, `Diagnostics`, `Developer` |

## Section resets and progressive disclosure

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
- `src/ui/screens/settings_pages.cpp`: registers the six tabs, root pages, and level-2 child pages.
- `src/ui/screens/setting_rows.cpp`: implements `ResetSettingsGroup` and `ResetSettingsSection`.
- `tests/ui/overlay_ui_test.cpp`: verifies page visibility, navigation, section resets, and the
  max-2-level tree invariant.
