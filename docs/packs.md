# Enhanced mods and PK4 packs

| I want to…                     | Start here                                          |
| ------------------------------ | --------------------------------------------------- |
| Install and play with a mod    | [Install and toggle mods](#install-and-toggle-mods) |
| Make a first mod               | [Build a display profile](#make-your-first-mod)     |
| Find the right pack type       | [Package format](#package-format)                   |
| Publish a pack                 | [Distribute a pack](#distribute-a-pack)             |
| Load an exact file for one run | [Direct file access](#direct-file-access)           |

## Install and toggle mods

Enhanced desktop releases do not bundle optional packs. Installed packs appear in **Gameplay →
Mods** and start disabled. To install, copy a trusted `.pk4` into `mods/` beside your settings file
or beside the Enhanced executable and launch the game. The
[public mod releases](https://github.com/raulcorreia7/bof3-mods/releases) provide script packs and
the language bundle. The game scans the first 256 regular `.pk4` files per folder in filename order
and skips duplicate IDs within a folder. A pack beside your settings takes precedence over one with
the same ID beside the executable. A changed payload requires enabling it again.

- You can combine scripts with one theme and one display profile. Selecting a new theme or profile
  replaces the active one of that kind. Menu languages are not mods: install the optional
  `languages.pk4` from the Mod Packs release in `languages/` beside the executable and choose it
  under **Gameplay → Language**. Its catalogs cover the older 397-string menu catalog, so new 0.6
  settings may fall back to English.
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
`bof3.toml`. Choose at most one theme or profile on the command line. Classic and Enhanced with
`--vanilla` skip these packs.

## Make your first mod

Create a directory with two files. Save this manifest as `mod.toml`.

```toml
api_version = 1
id = "first-look"
name = "First Look"
description = "Render at 2x with a sharp output filter."
profile = "profile.toml"
```

Save the display settings as `profile.toml` using the canonical capture schema (`schema_version = 2`
is required; only canonical `[display.*]`, `[audio.*]`, `[gameplay.*]`, `[cheats.*]` and
`[controls.*]` sections are accepted; other schemas and sections are rejected).

```toml
schema_version = 2
[display.resolution]
internal_res = 2

[display.filters]
output_filter = "sharp_bilinear"
```

Run these commands from that directory to create and check the archive.

```sh
python3 -m zipfile -c first-look.pk4 mod.toml profile.toml
python3 -m zipfile -t first-look.pk4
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

A PK4 is a ZIP archive using Store or Deflate compression. Put `mod.toml` at the archive root and
choose one payload. The `id` uses lowercase letters, digits and single internal hyphens. The
optional `description` appears in the overlay. IDs, names and descriptions each allow up to 128
bytes.

| Pack type       | `mod.toml` entry                                           | Use it to…                                                                                                                                                                                                                         |
| --------------- | ---------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Display profile | `profile = "profile.toml"`                                 | Apply immediate canonical `[display.*]`/`[audio.*]`/`[gameplay.*]`/`[cheats.*]`/`[controls.*]` settings and glow palettes.                                                                                                         |
| Overlay theme   | `theme = "theme.toml"`                                     | Set a modern overlay palette and an optional pixel emblem.                                                                                                                                                                         |
| Language bundle | `[[languages]]` entries in `languages.pk4`                 | Not a selectable mod. Optional pack in `languages/` beside the executable carries the menu catalogs (and, as they land, full-game text families); official desktop archives do not bundle it. See [Localization](localization.md). |
| Script mod      | `api = 1` and `scripts/control.luau`                       | Listen to events, filter values and override data rows through the [mod API](mod-api.md).                                                                                                                                          |
| Texture pack    | `textures = true` with optional `profile = "profile.toml"` | Replace 4x textures from `media/render/` while the pack is enabled.                                                                                                                                                                |

A texture pack stores 4x RGB or RGBA PNGs (or raw `.rgba`) under
`media/render/<width>x<height>-<fnv64>.png`, where the width and height are the original draw
rectangle and `<fnv64>` is the lowercase 16-digit FNV-1a 64 hash of its decoded RGBA pixels. Each
image must be exactly four times the original width and height. The renderer restores the original
transparent pixels and blend flags when it samples the image. `bof3-enhanced --dump-textures DIR`
writes the original `.bin` captures and matching `.json` metadata when run with 4x texture scaling.
A texture pack may include a profile to set `texture_scale = "4x"`, `texture_policy = "all"` and
`present_shader = "bicubic"` in one selection. Enabled texture packs are resolved immediately and do
not need launch flags.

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
palette and brightness rules. A mask counts as another file toward the archive limits.

A theme accepts `[ui]` with `style = "modern"` and 24-bit RGB integers for `backdrop`, `rail`,
`card`, `card_active`, `border`, `accent`, `text_primary`, `text_secondary`, `text_muted` and
`danger`. The optional `emblem` is a row-major 16×16 string. Digits 0 through 3 select transparency,
accent, primary text and danger colors. For an emblem in its own file, omit the inline field and add
`emblem = "assets/ui/emblem.txt"` to `mod.toml`. Store the 256 digits without a newline. The emblem
resolves inside its own pack.

Selectable packs allow up to 1,024 entries, a 64 MiB archive and 64 MiB total uncompressed. The
manifest allows 4 KiB for assets and 64 KiB for scripts. Profiles and themes allow 64 KiB. A script
pack allows 128 files under `scripts/`, 256 KiB per source and 2 MiB combined. Payload text must be
nonempty and contain no NUL bytes. A language bundle allows up to 32 catalogs, each at most 256 KiB,
with at most 256 KiB of bitmap glyphs per catalog.

## Distribute a pack

Ship the intact `.pk4` with a short guide, its license, tested Enhanced version and expected
changes. Keep the game disc separate. Before sharing, test in a clean `mods/` directory, enable and
disable the pack, and check its behavior alongside compatible packs. For scripts that change
rewards, use a copy of your saves.

For a store listing, host the final archive at an HTTPS release URL and add it to a version 1
catalog. The entry below describes the `battle-chain` pack from the v0.3.0 Mod Packs release. For
your own pack, replace the metadata, URL, SHA-256 and exact byte count with values for your archive.

```toml
version = 1

[[packs]]
id = "battle-chain"
name = "Battle Chain"
description = "Build a 1.0x-1.5x battle win chain (resets on flee/defeat/rest) with PRD pity ramps for drops, steals, and Examine."
url = "https://github.com/raulcorreia7/bof3-mods/releases/download/v0.3.0/battle-chain.pk4"
sha256 = "a1bb8f4782bfc9ca31d6cead8f49ea9a5ce34a953ab74a6c2828eabd0d850592"
bytes = 1753
```

Each catalog allows up to 128 packs and 128 KiB. Pack IDs must be unique within the catalog and
match the archive manifests. The merged store list holds up to 128 entries. On Linux, run
`sha256sum first-look.pk4` and `wc -c < first-look.pk4` for the listing. On macOS, use
`shasum -a 256 first-look.pk4` for the hash. Use 64 lowercase hexadecimal digits in `sha256`.

## Mixed disc folders

Selecting a folder uses extracted files first. A single verified CUE in that folder supplies missing
catalog files. A partial extraction without both boot files must match the original file hashes.
Invalid extracted files fail the load. Select a CUE or BIN file directly to use only that image. An
explicit asset pack takes priority over either source.

The image reader checks the sector layout and ISO 9660 directory. Raw 2352-byte tracks and 2336-byte
Mode 2 sectors retain XA data. Cooked 2048-byte ISO files lack XA subheaders and CD audio. Use a raw
image for movies and streamed sound. PSP UMD images use a different game build.

## Private asset packs

Use `--asset-pack PATH` at launch with one PK4 or unpacked folder. Omit the option to restore the
original. Vanilla skips it. Keep disc-derived files private. Enhanced accepts whole VRAM uploads
(type 3) and block-aligned VAB sample bodies (type 7) with a matching bank header in the same BIN
archive. Keep the original size, texture layout, sample boundaries and loop flags. Put each
converted file under `assets/` and repeat this table in `assets/entries.toml` for each zero-based
entry. The limits are 2,048 entries, 512 KiB per file and 128 MiB of replacement data.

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

## Direct file access

Use `--pack` to mount a PK4 for explicit `pack:` paths. A regular path still opens a local file.
Repeat `--pack` in order from lowest to highest priority. Mounting a pack by itself leaves code and
settings inactive. A missing, damaged or oversized entry fails launch.

```sh
./bof3-enhanced "/path/to/game.cue" --pack visuals.pk4 --config pack:profiles/bright.toml
./bof3-enhanced "/path/to/game.cue" --pack base.pk4 --pack patch.pk4 --config pack:settings.toml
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

You can mount up to 256 packs. Each supports up to 65,536 entries, 64 MiB per file, 1 GiB total
uncompressed and a maximum compression ratio of 1,000. The loader checks text sizes before reading
entries. Packed settings allow 1 MiB.

## Build and test

Desktop Enhanced enables `BOF3_PK4` by default. Selectable mods also need SDL. zlib, libzip 1.12.1,
and Luau 0.750 are vendored in `third_party/`; the build downloads none of them.
`-DFETCHCONTENT_SOURCE_DIR_LIBZIP=` and `-DFETCHCONTENT_SOURCE_DIR_LUAU=` build from another source
tree. With `-DBOF3_PREFER_SYSTEM_LIBS=ON`, the build can use a compatible installed libzip.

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

## Optional 60 fps opening

Use a private pack made from your US disc. Launch Enhanced with
`--pack bof3-intro-hd.pk4 --set qol.skip_logo=false`. Removing the flag or choosing vanilla restores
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
