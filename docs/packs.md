# Enhanced mods and ZIP packs

| I want to…                     | Start here                                          |
| ------------------------------ | --------------------------------------------------- |
| Install and play with a mod    | [Install and toggle mods](#install-and-toggle-mods) |
| Make a first mod               | [Build a display profile](#make-your-first-mod)     |
| Find the right pack type       | [Package format](#package-format)                   |
| Change a surface or a light    | [Layered materials](#layered-materials)             |
| Change a spell's presentation  | [Spell recipes](mod-api.md#spell-recipes)           |
| Publish a pack                 | [Distribute a pack](#distribute-a-pack)             |
| Load an exact file for one run | [Direct file access](#direct-file-access)           |

## Install and toggle mods

Enhanced desktop releases do not bundle optional packs. Installed packs appear in **Gameplay →
Mods** and start disabled. To install, copy a trusted `.zip` pack into `mods/` beside your settings
file or beside the Enhanced executable and launch the game. The
[public mod releases](https://github.com/raulcorreia7/bof3-mods/releases) provide script packs and
the language bundle. The game scans regular `.zip` (and legacy `.pk4`) files per folder in filename
order and skips duplicate IDs within a folder. A pack beside your settings takes precedence over one
with the same ID beside the executable. A changed payload requires enabling it again.

- Mods can combine scripts, themes, profiles and artwork. Overriding one file leaves the other files
  and scripts active. For menu languages, install the optional `languages.zip` from the Mod Packs
  release in `languages/` beside the executable and choose it under **Gameplay → Language**. Its
  catalogs cover the older 397-string menu catalog, so new 0.6 settings may fall back to English.
- Turning a profile off restores the prior settings and preserves manual changes. Disabling a script
  stops future callbacks. Rewards already granted stay in your save. Language choices are separate:
  use **Gameplay → Language**, not **Gameplay → Mods**.
- Developer builds with save states enabled record pack fingerprints and the seed in a sibling
  `.mods` file. Keep the two files together. A different selection shows a warning when you load the
  state. Enable packs separately in **Gameplay → Mods**.

For a one-run test, use a separate save folder. Replace the disc path and pack ID for your setup.

```sh
mkdir -p mod-test-saves
BOF3_SAVE_DIR="$PWD/mod-test-saves" ./bof3-enhanced "/path/to/game.cue" \
  --mods-dir ./mods --mod first-look
```

Repeat `--mod` to select more packs. Explicit choices take precedence over `mods.enabled` beside
`bof3.toml`. Classic and Enhanced with `--vanilla` skip these packs.

## Make your first mod

Create a directory with two files. Save this manifest as `mod.toml`.

```toml
schema = 1
id = "first-look"
name = "First Look"
version = "1.0.0"
category = "profile"
description = "Render at 2x with a sharp output filter."
profile = "profile.toml"
```

Save the display settings as `profile.toml` using the unified base schema (`schema_version = 1` or
`schema = 1` is required; only canonical `[display.*]`, `[audio.*]`, `[gameplay.*]`, `[cheats.*]`
and `[controls.*]` sections are accepted; other schemas and sections are rejected).

```toml
schema_version = 1
[display.resolution]
internal_res = 2

[display.filters]
output_filter = "sharp_bilinear"
```

Run these commands from that directory to create and check the archive.

```sh
python3 -m zipfile -c first-look.zip mod.toml profile.toml
python3 -m zipfile -t first-look.zip
```

Copy it to `mods/`, launch Enhanced and enable **First Look** under **Gameplay → Mods**. Check
**Display → Rendering Resolution** for **2x**. Disable the pack and check that your previous value
returns. Once the profile works, add other immediate settings from the canonical `[display.*]`,
`[audio.*]`, `[gameplay.*]`, `[cheats.*]` or `[controls.*]` sections in the
[settings reference](settings.md). Glow palettes use `[display.atmosphere] glow_colors`.

### Develop a script pack

Open **Gameplay → Mods → your pack** to edit its options. Press Confirm on a value, change it with
Left or Right, then press Confirm or Back to leave edit mode. Buttons run immediately. Reset asks
for confirmation. Changes persist in `mods.settings` beside the game settings. Declare `placement`,
`section` and `order` on a setting (or pass them to `ui.menu`) to contribute rows to allowed player
settings pages with deterministic ordering, conditions and mod-scoped IDs; see
[Placement, ordering and sections](mod-api.md#placement-ordering-and-sections).

For a working example, run the [workshop](../tests/features/mods/proofs/workshop) from a checkout.

```sh
build/linux-x64/bin/bof3-enhanced "/path/to/game.cue" --offscreen --frames 180 \
  --mods-dir tests/features/mods/proofs --mod workshop --shot 120 --out build/workshop
```

Omit `--offscreen`, `--frames`, `--shot` and `--out` for interactive play. Add `--watch-mods` during
development. The [v1 reference](mod-api.md) covers permissions, settings, callbacks, records and
reload. Point your Luau language server at [the declarations](../sdk/luau/bof3.d.luau).

### Package format

A mod pack is a standard ZIP archive using Store or Deflate compression (legacy `.pk4` files remain
readable). Put `mod.toml` at the archive root and supply assets, dependencies or both. The `id` uses
lowercase letters, digits and single internal hyphens. The optional `description` appears in the
overlay. IDs, names and descriptions each allow up to 128 bytes.

| Content         | `mod.toml` entry                                           | Use it to…                                                                                                                                                                                                                         |
| --------------- | ---------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Display profile | `profile = "profile.toml"`                                 | Apply immediate canonical `[display.*]`/`[audio.*]`/`[gameplay.*]`/`[cheats.*]`/`[controls.*]` settings and glow palettes.                                                                                                         |
| Overlay theme   | `theme = "theme.toml"`                                     | Set a modern overlay palette and an optional pixel emblem. (The legacy bundled `themes.pk4` pack is retired; custom user themes remain supported.)                                                                                 |
| Language bundle | `[[languages]]` entries in `languages.zip`                 | Not a selectable mod. Optional pack in `languages/` beside the executable carries the menu catalogs (and, as they land, full-game text families); official desktop archives do not bundle it. See [Localization](localization.md). |
| Script mod      | `scripts = true` (or `api = 1`) and `scripts/control.luau` | Listen to events, filter values and override data rows through the [mod API](mod-api.md).                                                                                                                                          |
| Texture pack    | `textures = true` with optional `profile = "profile.toml"` | Replace 4x textures from `media/render/` while the pack is enabled.                                                                                                                                                                |
| Opening movie   | `movie = true` (optional `media = true`)                   | Optional downloadable 60fps MPEG-1 opening video pack (`media/movies/opening-{720,1080,1440}.mpg`, up to 256 MiB). Never bundled in release binaries or APKs.                                                                      |
| Widescreen HUD  | `ui_layout = "hud_layout.toml"`                            | Supply `schema = 1` continuous Hor+ HUD, dialog, menu, title, and save framing profiles (`4:3`, `16:10`, `16:9`, `18:9`, `21:9`, `32:9`, or custom ratios).                                                                        |
| Brightmaps      | `brightmaps = "brightmaps.toml"`                           | Declare a pack-local brightmap metadata manifest for emission masks.                                                                                                                                                               |
| Texture mapping | `mapping = "mapping.toml"`                                 | Declare a pack-local texture mapping manifest.                                                                                                                                                                                     |

Pure asset packs (no scripts and no native plugin) may set `default_enabled = true` so Enhanced
activates them automatically on launch. Turning a default-enabled pack off records `!<id>` in
`mods.enabled` beside `bof3.toml`, persisting the opt-out across restarts. Script packs and native
plugins are never auto-enabled even if they set `default_enabled = true`, and `--vanilla` disables
all packs including default-enabled ones.

A texture pack stores 4x RGB or RGBA PNGs (or raw `.rgba`) under
`media/render/<width>x<height>-<fnv64>.png`, where the width and height are the original draw
rectangle and `<fnv64>` is the lowercase 16-digit FNV-1a 64 hash of its decoded RGBA pixels. Each
image must be exactly four times the original width and height. By default the renderer restores the
original transparent pixels and blend flags. `bof3-enhanced --dump-textures DIR` writes the original
`.bin` captures and matching `.json` metadata when run with 4x texture scaling. A texture pack may
include a profile to set `texture_scale = "4x"`, `texture_policy = "all"` and
`present_shader = "bicubic"` in one selection. Enabled texture packs are resolved immediately and do
not need launch flags.

For a sharper outline, include `media/coverage/<width>x<height>-<fnv64>.png` alongside the render
image in the same archive. Supply an 8-bit grayscale PNG with no alpha at **4×** resolution. A value
of 128 or higher reveals the replacement color. Lower values hide it. This lets a letter or sprite
change its silhouette within the existing draw rectangle. Blend flags still come from the game. Keep
the corresponding render image and any brightmap in the same archive when mixing packs.

To replace a shared inventory symbol for one item, use `media/items/<category>/<id>.png` in a
texture pack. Save a single 32 × 32, 8-bit RGBA image. Alpha below 128 is transparent. Use decimal
IDs without leading zeros. Missing icons fall back to the normal texture lookup.

| Category | ID range | Contents    |
| -------- | -------- | ----------- |
| 0        | 1-91     | Items       |
| 1        | 1-82     | Weapons     |
| 2        | 1-67     | Armor       |
| 3        | 1-51     | Accessories |
| 4        | 1-15     | Key items   |

A profile can include `[audio.output]` with `character = "warm"` (softer highs), `"clear"` (more
treble on quieter sounds) or `"off"`. The separate `low_pass = true` filter runs first. Both filters
affect playback only and leave the recorded mix untouched. Profiles apply only immediate settings;
launch/restart settings and save or file locations are rejected.

A profile can add `[display.atmosphere] glow_colors = [0xC073FF, 0xFFE593]` when using Selective
Glow. With radiance cascades enabled, matching original palette entries in the world layer also feed
the light mask. Shared colors can make unrelated texels emit light. Supply up to four RGB colors.
Empty `glow_colors` selects the usual brightness-based glow.

For precise control, add `media/brightmaps/<width>x<height>-<fnv64>.png` beside its matching render
texture in the same archive. The mask is a native-size 8-bit grayscale PNG with no alpha. A 16 × 40
sprite uses a 16 × 40 mask and a 64 × 160 replacement. Black suppresses automatic emission on that
sprite. White emits at full strength and gray scales the intensity. The GPU uses seven bits of
intensity and preserves the original transparency and PS1 blend flag.

Enable 4x replacements and select radiance cascades or Selective Glow to see the effect. Only world
draws contribute. Paint each animation frame separately. Draws without a mask retain the usual
palette and brightness rules.

#### Load order and meta-mods

All mods can declare dependencies. Enable a collection by selecting a ZIP with only a `mod.toml`,
for example:

```toml
schema = 1
id = "custom-ui"
name = "Custom UI"
dependencies = ["clear-type", "inventory-icons", "? extra-buttons", "! alternate-ui"]
```

Required mods must be installed locally. Selecting the collection also enables them. A `? `
dependency orders an already selected mod before this one. A `! ` dependency forbids the
combination. Cycles are rejected. Among mods ready to load, lower integer `priority` values load
first (default 0), then IDs in ascending order. Later mods override earlier files at the same path.
Script permissions still apply.

#### UI fonts and artwork

Use a ZIP archive or a loose directory under `--mods-dir`. Include only the files you want to
replace. For example, `clear-type.zip` can contain `fonts/ui.ttf` and this `mod.toml`:

```toml
schema = 1
id = "clear-type"
name = "Clear Type"
```

| File                                            | Logical size or role                                     |
| ----------------------------------------------- | -------------------------------------------------------- |
| `fonts/ui.ttf`, `fonts/ui_bold.ttf`             | Regular and bold faces. Both accept `.otf` instead.      |
| `ui/font_page.png`                              | 256 x 256 font page, including native glyphs and symbols |
| `ui/cursor_hand.png`                            | 24 x 12                                                  |
| `ui/icons/8x8/0.png` through `22.png`           | 8 x 8                                                    |
| `ui/icons/16x16/0.png` through `20.png`         | 16 x 16                                                  |
| `ui/buttons/{circle,cross,triangle,square}.png` | 8 x 12 per button                                        |

Supply artwork at 1x, 2x or 4x on both axes. The loader tries uncompressed RGBA8 KTX2, PNG, then
WebP for each stem. A 1024 x 1024 page keeps the same logical coordinates as the original.
Individual images take precedence over a page in the same pack. Later packs in the active load order
win on overlapping regions and font weights. Uncovered regions retain the original pixels. The same
selection drives the overlay and in-game draws. Outline faces cover ordinary text even without a
translation catalog. Native symbol and number sheets still use the artwork path. Vanilla mode
disables these overrides.

#### Sprite composition

Add `media/sprite_extensions/<name>/extensions.json` to a texture pack. Schema 1 keeps the original
`tiles` and wide framing behavior. Schema 2 applies `rules` to world actor cells in the listed
areas, including at 4:3. A later pack with the same directory name replaces the whole manifest.
Custom fields can hold editor data at any level. The renderer ignores them.

```json
{
  "schema": 2,
  "areas": [7],
  "rules": [
    {
      "id": "dial",
      "op": "replace",
      "parent_joint": {"u": 32, "v": 56, "size": 6},
      "w": 24, "h": 16,
      "file_1x": "media/sprite_extensions/clock/dial.png"
    },
    {
      "id": "hand",
      "op": "animate",
      "layer": "overlay",
      "when": {"action": 4, "pose": 19},
      "parent_joint": {"u": 32, "v": 56, "size": 6},
      "rel_x": 10, "rel_y": 6, "w": 4, "h": 4,
      "clock": "step", "ticks": 2,
      "frames": [
        {"file_1x": "media/sprite_extensions/clock/a.png"},
        {"file_1x": "media/sprite_extensions/clock/b.png"}
      ]
    }
  ]
}
```

Give each rule a unique ID. Match the top-left atlas coordinates and the original size code (0 to
15). Widths cycle through 8, 16, 24 and 32 pixels. Height starts at 8 and increases by 8 every four
codes. Offsets default to zero at the unflipped cell's top left. The engine mirrors the artwork and
its offset together. Layer order applies at the matched cell's position in the guest draw list.
Matching rules within a layer retain manifest order.

- `attach` adds art `behind` the cell, in `front` (default), or as the last `overlay`.
- `replace` hides the retail cell and draws the supplied art in its place.
- `suppress` hides the cell without supplying artwork or a layer.
- `animate` takes two or more frames of the same dimensions. Choose any attachment layer or
  `replace`. Frames loop every `ticks` guest updates per frame (default 1). The default `guest`
  clock follows the game frame counter. The `step` clock restarts on each timed actor script step.
  Presentation and interpolation frames never advance either clock.

Optional `when` conditions must all match. Use numeric `encounter` (zero outside battle), `section`
(sprite script section), `action` (script record), `pose` (frame cell offset) and `actor_state`
(actor mode). Use `present` or `absent` with another joint object to distinguish stances that share
an anchor. Optional `side` values `front` and `back` mark the corresponding wide framing extension
as covered.

Use archive-relative paths and RGBA PNGs. Each `file_1x` must match `w` and `h`. A missing or
invalid required image disables the entire manifest, including suppressions. Optional `file_4x`
images must be exactly four times as wide and tall. Transparent pixels have zero alpha. To follow
palette changes on indexed actors, set `"palette": "parent"` and store the CLUT index in red.
Otherwise the engine uses the supplied colors.

Local ZIP entries under `media/sprite_extensions/` have no fixed count, compression ratio or byte
budget. Use `category = "textures"` in the store catalog for larger downloads. The declared byte
count and hash must match. The engine still checks paths, duplicate names and archive integrity. It
reads entries in chunks and holds a complete manifest or decoded image in memory. Available memory,
JSON nesting depth, signed 16-bit vertex coordinates and device texture dimensions still apply.

#### Layered materials

Put `mod.toml` at the ZIP root. Enhanced discovers images, materials, [lighting](#scene-lighting)
and [spell recipes](mod-api.md#spell-recipes) under `assets/` without a script or a `textures` flag.
Keep `textures = true` for packs that also use `media/render/`. Select the ZIP in **Mods**. Use
texture scaling and enable **Diorama Details** to see surface lighting. `--vanilla` bypasses these
overrides.

For a single replacement, use `assets/sprites/<id>.png` or `assets/textures/<id>.png`. Use the `id`
or palette-independent `raw_id` from a texture dump. To change one aspect of a surface, add
`assets/materials/<id>.mat.toml`. This example gives the Plant stone a shallow relief. Each file in
`assets/textures/` is 64 × 32 or 256 × 128.

```toml
schema = 1
mode = "pbr"

[channels]
albedo = { ref = "textures/stone-albedo.png", space = "srgb" }
normal = { ref = "textures/stone-normal.png", format = "rgb_xyz", space = "linear", strength = 0.47 }
orm = { ref = "textures/stone-orm.png", space = "linear" }
height = { ref = "textures/stone-height.png", space = "linear", strength = 0.26 }
```

In a second pack, give the same document a higher [load priority](#load-order-and-meta-mods). The
following keeps the surface relief, restores the game's painted color and changes the roughness.
Both packs use `assets/materials/tex-64x32-f92327cf8b338734.mat.toml`.

```toml
schema = 1

[channels]
albedo = { clear = true }
orm = { ref = "textures/stone-satin.png", space = "linear" }
```

Omitted channels inherit earlier values. A reference sets one channel. `{ clear = true }` or
`"none"` removes it, exposing the game default. With `inherit = false` omitted channels are cleared
too. An area material such as `assets/materials/areas/049/ground.mat.toml` can target `ground`,
`raised`, `glass`, `lamp`, `actor` or `effect`. Within one pack a painted ID takes precedence over a
raw ID, then an area match. Across packs the last explicit value wins for each channel.

Use lowercase paths. A filename resolves beside the material. `textures/` and `sprites/` start at
that pack's `assets/` directory. A full `assets/...` reference searches the mounted packs from
highest priority down. To use the best available extension, write a reference such as
`"textures:stone-orm"`. The search order is uncompressed RGBA8 KTX2, PNG, WebP, then raw RGBA. Raw
maps use tightly packed RGBA8 at the original or 4x dimensions. A raw palette contains 16 or 256
RGBA8 entries. A missing reference or invalid document rejects a reload and the previous set remains
active.

- **Albedo** uses sRGB. With `mode = "indexed"`, the red byte identifies a color in the current game
  palette. An optional sRGB `palette_lut` image supplies 16 or 256 colors in row order. Supply just
  the palette to use the original indices.
- **Normal**, **height**, **orm** and **emissive** use linear values. A normal accepts `rgb_xyz` or
  `rg_xy` with reconstructed depth. Red carries height or emissive intensity. Normal and height
  accept `strength` from 0 to 1. The ORM channel order is listed below. Normal mips retain the
  averaged vector length so distant highlights stay stable.

#### Companion PBR maps and render overrides

With `textures = true`, a pack can supply just one lighting map, a scene settings file or a
combination. You can keep the original game art or use a replacement from another enabled pack. Each
channel uses its own file. Use the same `<id>` as the original texture, without the file extension.
Save maps at their original size or exactly four times as wide and tall, with 8 bits per channel.

| File                      | What to paint                                                                                                 |
| ------------------------- | ------------------------------------------------------------------------------------------------------------- |
| `media/normals/<id>.png`  | Surface direction in RGB or RGBA. Flat areas use RGB (128, 128, 255).                                         |
| `media/orm/<id>.png`      | Occlusion in red, roughness in green and metallic response in blue. White in red leaves the surface unshaded. |
| `media/emissive/<id>.png` | A grayscale mask. Black stays dark. RGB and RGBA files use the red channel.                                   |

Emission masks can also use `_e.png`, `_brightmap.png` or `_emissive.png` after the ID under
`media/render/` or `media/emissive/`. The older `media/brightmaps/` and `media/coverage/` files
still need a matching replacement in the same pack.

For palette-animated textures whose RGBA hash changes per frame, name any albedo or companion file
with the palette-independent key `tex-<width>x<height>-<raw_hash>`. Each new `--dump-textures` JSON
file lists this key as `raw_id` when available, alongside the usual `id`. Packs may also ship
`media/materials/render.toml` (with optional `schema = 1`) to supply declarative defaults under
`[atmosphere]`, `[area.<id>]`, `[[spell_rules]]`, `[[lights]]`, `[[vram_rules]]`, and
`[materials.<class>]`. Script calls from the
[`render.*` API](mod-api.md#render-lighting-and-material-hooks) layer above pack defaults and clear
independently.

With **Diorama Details** and local lighting enabled, the red channel of an ORM map controls how much
indirect light a surface receives. Paint open areas white and recesses darker. Missing maps and
white pixels preserve the usual response. For pixels with authored occlusion the renderer packs
occlusion, roughness and metallic values into the existing material buffer at about five bits per
channel. White occlusion keeps the original precision.

Normal and ORM maps keep the original lamps. An emission mask takes priority over automatic light
and texture rules. On a recognized lamp, the lit part of the mask sets the light's color and
strength. It keeps the lamp's position and can cast local shadows. A black mask turns the lamp off.
Other glowing surfaces contribute indirect light. Add a light to give a new prop its own cast
shadow.

With **Diorama Details** on, a `[[vram_rules]]` rectangle selects individual visible texture pixels.
Use a small rectangle for a lantern pane or a crystal vein. A partial rectangle or brightness
threshold changes those pixels and leaves the original lamp in place. A rule covering the whole cell
with a zero threshold replaces the lamp. With the option off, the original draw-level matching
remains in use.

The first matching rule wins. Live script rules take priority over pack defaults within the 16
available slots. Place specific rules before general ones in each list. Clearing the live rules
restores the pack defaults.

Limitations: canonical 1x VRAM stays unmodified, `--vanilla` disables all texture and render
overrides, and normal/ORM G-buffer passes allocate only when at least one draw binds authored
companion maps.

A theme accepts `[ui]` with `style = "modern"` and 24-bit RGB integers for `backdrop`, `rail`,
`card`, `card_active`, `border`, `accent`, `text_primary`, `text_secondary`, `text_muted` and
`danger`. The optional `emblem` is a row-major 16×16 string. Digits 0 through 3 select transparency,
accent, primary text and danger colors. For an emblem in its own file, omit the inline field and add
`emblem = "assets/ui/emblem.txt"` to `mod.toml`. Store the 256 digits without a newline. The emblem
resolves inside its own pack.

Payload text must be nonempty and contain no NUL bytes. Custom data files may contain arbitrary
bytes. Put them alongside your scripts, for example in `data/`. See the [mod API](mod-api.md) for
whole-file and range reads from Luau and native plugins.

Optional self-describing pack metadata fields are accepted on all packs: `version`, `author`,
`category`, and `min_engine_version`.

### Scene lighting

Use `assets/lighting/global.toml` for defaults and `assets/lighting/049.toml` for the Plant.
`area_049.toml` addresses the same area. Each file accepts `[atmosphere]`, `[[lights]]` and
`[[vram_rules]]`. This warm light stays with the Plant prism as the field camera turns.

```toml
schema = 1

[[lights]]
id = "prism-return"
space = "world"
position = [-10376, -13053, -552]
radius = 72.0
intensity = 0.72
color = 0xffede2
```

The three coordinates use signed field units. The renderer projects them with the current field
camera and skips the light if the camera is absent or the point falls behind the near plane. For a
fixed screen light, use `space = "screen"` with `x` and `y` in logical pixels. Reuse a light ID to
override just its color or intensity. Use `enabled = false` to turn it off in one area. An area
inherits global properties it leaves open. Set `inherit = false` to discard earlier edits at the
same scope.

In `media/materials/render.toml`, use `ambient_color` for shaded terrain and `key_color` for sunlit
surfaces. Both take RGB integers. Bright tagged emitters, sprites and the HUD keep their own colors.
An omitted channel uses white. The following example uses a cool shade and warm key. Choose an area
ID from your scene, or use `[atmosphere]` for pack-wide defaults.

```toml
[area.7]
ambient_color = 0x8293BB
key_color = 0xFFE2AC
shaft_strength = 0.45
```

These colors filter the painted surface according to its brightness. They cannot place a lamp or
cast a shadow. Use an emitter or brightmap for a local light. `shaft_strength` scales enabled
shafts. Flash Reduction disables them.

## Distribute a pack

Ship the intact `.zip` pack with a short guide, its license, tested Enhanced version and expected
changes. Keep the game disc separate. Before sharing, test in a clean `mods/` directory, enable and
disable the pack, and check its behavior alongside compatible packs. For scripts that change
rewards, use a copy of your saves.

For a store listing, host the final archive at an HTTPS release URL, an SFTP path (no embedded
password), a loopback HTTP server (for local testing), or a local folder/`file://` URI, and add it
to a unified base version `1` catalog (`schema = 1` or `version = 1`). Pack `url` entries may be
full URIs or paths relative to the catalog URI (for example `packs/battle-chain.zip`). Enhanced
checks every downloaded archive's exact byte size and SHA-256 before staging.

```toml
schema = 1
version = 1

[[packs]]
id = "battle-chain"
name = "Battle Chain"
description = "Build a 1.0x-1.5x battle win chain (resets on flee/defeat/rest) with PRD pity ramps for drops, steals, and Examine."
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.3.0/battle-chain.zip"
sha256 = "a1bb8f4782bfc9ca31d6cead8f49ea9a5ce34a953ab74a6c2828eabd0d850592"
bytes = 1753
```

Pass extra catalog sources with `--mod-source URI` or `[system.mods] catalog_urls`. The default
official catalog is provided through the thin `GitHubReleasesProvider` adapter; `ModStore` and
`ModStoreWorker` depend only on `CatalogProvider` and `platform::net::ITransport`.

Pack IDs must be unique within the catalog and match the archive manifests. On Linux, run
`sha256sum first-look.zip` and `wc -c < first-look.zip` for the listing. On macOS, use
`shasum -a 256 first-look.zip` for the hash. Use 64 lowercase hexadecimal digits in `sha256`.

## Mixed disc folders

Selecting a folder uses extracted files first. A single verified CUE in that folder supplies missing
catalog files. A partial extraction without both boot files must match the original file hashes.
Invalid extracted files fail the load. Select a CUE or BIN file directly to use only that image. An
explicit asset pack takes priority over either source.

The image reader checks the sector layout and ISO 9660 directory. Raw 2352-byte tracks and 2336-byte
Mode 2 sectors retain XA data. Cooked 2048-byte ISO files lack XA subheaders and CD audio. Use a raw
image for movies and streamed sound. PSP UMD images use a different game build.

## Private asset packs

Use `--asset-pack PATH` at launch with one ZIP pack or unpacked folder. Omit the option to restore
the original. Vanilla skips it. Keep disc-derived files private. Enhanced accepts whole VRAM uploads
(type 3), block-aligned VAB sample bodies (type 7), initial tempo changes to SEP packages (type 10)
and the field data below (type 0). Both audio formats require a matching bank header in the same BIN
archive. Keep the original size, texture layout, sample boundaries and loop flags. Put each
converted file under `assets/` and repeat this table in `assets/entries.toml` for each zero-based
entry.

```toml
[[entries]]
archive = "BIN/ETC/FIRST.EMI"
entry = 3
sha256 = "<lowercase SHA-256 of the original entry payload>"
file = "assets/font.img"
```

A bad digest, unsupported target, wrong size or duplicate stops launch. The replacement affects disc
reads in memory only. Use the same pack for input recordings. Its content fingerprint is part of the
replay rules.

An accepted SEP package starts with `pQES` and contains four ordered sequence slots. Only the three
initial tempo bytes in each slot may change. Store microseconds per quarter note as an unsigned
big-endian value from 250,000 to 1,500,000 (240 to 40 BPM). Preserve the timing division, events,
loops, program numbers, slot lengths and all other bytes. Keep MIDI edits for authoring and
auditioning until you have a compatible runtime target.

### Editing a field

Use the same manifest for `BIN/WORLD00/AREA024.EMI` and the other 199 area archives. Find the
zero-based entry by its load address in that particular archive. Entry numbers vary between areas.
Only the source-checked `--asset-pack` route accepts these field edits.

| Load address | Editable data                                                                                            | Constraints                                                                                                                                                   |
| ------------ | -------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `0x80104000` | Four signed corner heights, cell trigger codes, tile grid, tile descriptors and stored cell height bytes | Use known trigger codes and valid tile and UV references. Keep table lengths, dimensions, offsets, object lists and padding unchanged.                        |
| `0x80032000` | Movement clearance grid                                                                                  | Each cell uses four bits, starting with the high nibble. Preserve all unused cells.                                                                           |
| `0x800E4000` | Eight encounter formations and pick weights                                                              | Each formation has eight slots (enemy indices 0-7 or 255 for empty) then a byte for the weight. Enemy records stay fixed.                                     |
| `0x800D3800` | Area animation delays and poses                                                                          | Keep each step in its original clip. Use a delay of 1-127 ticks or 0 for 256. Select a pose defined in that clip.                                             |
| `0x800E3800` | Scene palette, texture page, vertical offset and texture mode                                            | Choose a palette used by this area, page 7, 9, 11 or 13, an offset divisible by 8 and mode 1-4. Keep IDs and script sections fixed.                           |
| `0x801F2C00` | Actor positions, facing, scene references and direct exit destinations                                   | Place whole or half cells fully on the map. Use facing 0-7 and a scene from the same script section. Reuse an existing destination from the same source area. |

For a random encounter, the game rolls from 1 to 16. It selects the first formation whose cumulative
weight reaches the roll and falls back to formation 0 if no row matches. Use weights totaling 16 for
a predictable split. Each enemy slot then has its own spawn check.

Area animation data occupies at most 64 KiB. One tick is 1/30 of a second. Normal steps store a
delay followed by a zero-based pose index. Shared slots play the same edited clip. Keep section and
slot tables, aliases, jumps, empty external poses, frame offsets, sprite cells and padding
unchanged. For example, in area 090, scene 2, clip 0, changing step 5 from pose 4 to pose 0 changes
one byte in entry 4. Replay the same save and compare the actor at the same game tick.

Actor and exit edits require `SLUS_004.22` to locate the area's original records. Enhanced makes a
private copy of the native area record and connects only the checked setup stream and exit rows to
its `area_loads` table hook. Code, pointers from the disc, conditions and callbacks stay fixed.
Avoid combining these edits with a native plug-in that replaces that table. Reduced disc folders
without the executable can still load other field data.

A cell trigger code selects existing game behavior. To change where a door leads, copy the complete
destination (area, half-cell X and Y, facing and entry flags) from a different direct exit in the
original source area. Keep the door's position, span and orientation. Conditional destinations
remain read-only. For example, in area 007, copying destination 14 to exit 0 (zero-based) changes
the door at (27, 21) from a local transition to area 033. Use an extra save when testing changes.
Structural checks cannot guarantee a reachable route or a particular story outcome.

## Direct file access

Use `--pack` to mount a ZIP or directory for explicit `pack:` paths. A regular path still opens a
local file. Repeat `--pack` in order from lowest to highest priority. Mounting a pack by itself
leaves code and settings inactive. A missing, damaged or oversized entry fails launch.

```sh
./bof3-enhanced "/path/to/game.cue" --pack visuals.zip --config pack:profiles/bright.toml
./bof3-enhanced "/path/to/game.cue" --pack base.zip --pack patch.zip --config pack:settings.toml
```

A packed config supplies in-memory settings for this session. Enhanced skips its `[disc]` and
`[saves]` sections, and `--set` still takes precedence. Script mods load through `--mod` or the mod
manager (see the [mod API](mod-api.md)). Scripts that generate profiles are build tools. Supply
their generated TOML through `--config`.

### Paths and limits

The read-only pack reader normalizes ASCII case, slash direction and ISO version suffixes such as
`;1`. Paths are relative. It rejects absolute paths, drive names, parent traversal and conflicting
names in one archive. Later packs override earlier ones, including across differences in case.
Enhanced reads entries in place. The original game continues to load assets from the disc.

The loader imposes no fixed pack count, ZIP entry count, compression ratio or payload size budget by
default. Available memory and file format constraints still apply. Range reads stream ZIP data.
Whole-file reads, parsed settings and replacement batches must fit in memory.

At session startup an enabled mod archive carrying XA, opening media or EMI entries can supply those
files from its original directory. Profiles, scripts and ordinary texture packs load through their
own readers. Explicit `--pack` mounts have priority over enabled mod media. Use `--asset-pack` for
validated replacements of disc entries.

## Build and test

Desktop Enhanced enables `BOF3_PK4` by default. Selectable mods also need SDL. zlib, libzip 1.12.1,
and Luau 0.750 are vendored in `third_party/`; the build downloads none of them.
`-DFETCHCONTENT_SOURCE_DIR_LIBZIP=` and `-DFETCHCONTENT_SOURCE_DIR_LUAU=` build from another source
tree. With `-DBOF3_LINK_POLICY=SYSTEM`, the build can use a compatible installed libzip.

The archive tests generate temporary packs with Python and run without a disc or graphics device.
For example, configure an archive-only test build as follows.

```sh
cmake -S . -B build/packs -DBOF3_GAME=OFF -DBOF3_SDL=OFF -DBOF3_PK4=ON
cmake --build build/packs --target packs_test
ctest --test-dir build/packs -R '^packs_test$' --output-on-failure
```

In an Enhanced desktop build with selectable mods, run the focused integration tests.

```sh
SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy \
  ctest --test-dir build/linux-x64 -R '^(mod_.*_test|packs_test|localization_test)$' --output-on-failure
```

## Optional hero motion

Mount a character project's `--pack motion/offsets.zip` separately from its texture mods. On the
Enhanced GPU renderer the pack moves every cell of a matching party sprite together. Positive X
points right before mirroring, positive Y down. Offsets are signed whole pixels at the original
resolution, limited to 32 pixels per axis. The exporter interpolates them over the source clip,
using the edited durations as relative weights. Pose changes, scripted events, attack timing and
collision stay on the original game clock. Enemy scripts and offscreen transfers are excluded.

Only explicit `--pack` mounts supply motion offsets. The last one providing
`media/motion/offsets.v1` supplies the whole table. Each ten-byte record contains a little-endian
64-bit key and two signed bytes for X and Y. The key is FNV-1a 64 over the party section from byte
zero up to the dispatch table (exclusive), followed by the two-byte little-endian script offset
within the script table, zero-based step byte and remaining delay byte. Use at most 65,536 distinct
nonzero keys. A malformed table disables the offsets. An unmatched sprite, absent pack or vanilla
session uses original coordinates.

## Optional XA audio

Mount private sound packs independently, for example with
`--pack xa-movie-01.zip --pack xa-voice-01.zip`. The opening picture pack works alongside them.
Remove a flag to restore that group's original sound. Vanilla bypasses all replacements.

Include a `media/xa/pcm16-v1` marker file containing `1` and one headerless PCM entry per replaced
audio sector. For example, `media/xa/logo/capcom30.str/00000008-de550d46af2efdba.s16le` identifies
sector 8 of `LOGO/CAPCOM30.STR`. Use the lowercase disc path, an eight-digit zero-based sector
offset in that file and the sixteen-digit FNV-1a 64 hash of the final 2,336 bytes of the raw
2,352-byte sector, including the XA subheader and trailer. Format both numbers in lowercase hex.

Store signed little-endian 16-bit samples at the disc rate (37,800 or 18,900 Hz), with left and
right interleaved for stereo. Supply exactly 8,064 bytes per 4-bit ADPCM sector or 4,032 bytes per
8-bit sector. The original sectors still drive the clock, channel selection, predictor history,
resampling and mix. Missing, mismatched and incorrectly sized entries fall back to disc audio.

## Optional 60 fps opening

Use a private pack made from your US disc. Launch Enhanced with
`--pack bof3-intro-hd.zip --set qol.skip_logo=false`. Removing the flag or choosing vanilla restores
the original movie. The game keeps the original movie clock, skip handling and XA audio. The pack
contains a picture stream only. Keep the pack private.

The standard entry is `media/movies/opening.mpg` at 1080p. An optional 720p version uses
`media/movies/opening-720.mpg`. The larger version uses `opening-1440.mpg` in the same directory.
The last mounted pack wins for each path.

Use `--opening-tier auto` to try the largest tier that fits the display and meets a 72 fps decode
trial after a six-frame pre-roll. Use `--opening-tier 720`, `1080` or `1440` to select a tier, or
`--opening-tier native` to bypass the replacement. Interactive playback repeats the last picture on
a late frame without delaying sound. Windowless and unthrottled captures decode synchronously.
Missing or invalid streams fall back to the original.

Build Enhanced with `BOF3_PK4=ON`. The built-in pl_mpeg decoder reads video-only MPEG-1 elementary
streams with 462 pictures at 60 fps, square pixels, 4:3 framing, limited-range BT.601 and I/P
pictures only. Each stream has a sequence end code and a 64 MiB limit. The kit converts editor
exports and supplies the pack layout.
