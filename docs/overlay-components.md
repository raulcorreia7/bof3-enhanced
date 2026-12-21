# Overlay boundaries

Start in `src/ui/screens/settings.cpp` to change a menu row or its action. Settings pages and tabs
come from the registry in `src/ui/menu/ui_registry.*` and the page providers in
`src/ui/screens/settings_pages.cpp`; `menu.cpp` lays out, updates, and draws the menu model.
Reusable widgets in `src/ui/toolkit/components.*` use `Canvas`, which sends drawing commands to
`IDrawBackend`. SDL events and GPU resources belong in the adapter. UI navigation input lives in
`src/ui/toolkit/nav_input.*`: `NavSampler` separates digital buttons/keys from the filtered left
stick, `NavInput` owns repeat timing, and `MenuInteractionOf` names the active menu interaction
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
