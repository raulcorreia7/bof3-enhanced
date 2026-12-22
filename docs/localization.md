# Localization and game fonts

Enhanced supports translating overlay menus, master and area labels, dialogue, shared messages,
items, equipment, abilities, characters, enemies, and credits using TOML catalogs with live
hot-reload and a built-in Breath of Fire III pixel font.

## Choose a menu language

Open **Gameplay > Language**. **Auto** follows the system language and region and falls back to
English. Selecting a language switches the overlay and resident game text immediately. Enhanced
remembers the choice in `language.txt` beside your settings file.

Language packs ship in `languages.pk4` from the
[Mod Packs release](https://github.com/raulcorreia7/bof3-mods/releases). Place the archive in a
`languages/` folder beside the executable and restart. Pack sources live in
[bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks).

## Quick local override and hot-reload

To translate any overlay or in-game text locally, create either:

- `localization.toml` beside your Enhanced settings TOML, or
- a `localization/` subfolder beside your settings TOML containing any number of `*.toml` files
  (merged in sorted filename order).

Enhanced polls `localization.toml`, `localization.hex`, `localization/*.toml`, and active
`locales/<language-id>/*.toml` every 0.5 seconds (outside `--vanilla` mode). Saving a valid edit
reloads translations and glyphs immediately without restarting. If a saved file has a syntax or
validation error, Enhanced logs a warning and keeps the previous valid catalog active.

## Catalog format

Catalogs require `version = 1` (or `schema = 1` / `schema_version = 1`). Both flat `[strings]`
tables and nested `[strings]`, `[game]`, `[master]`, and `[area]` tables are accepted. Nested tables
flatten with `.` separators.

```toml
version = 1

[strings]
"title.settings" = "Configurações"
"setting.video.ui_font.label" = "Fonte da UI"

[game.item]
"1" = "Erva"
"2" = "Poção"

[game.ability]
"10" = "Sopro de Fogo"

[master]
"0" = "Bunyan"

[area]
"1" = "McNeil"
```

Catalog limits protect parser memory while leaving room for full-game scripts:

- 16 MiB per TOML file (`Localization::kMaxCatalogBytes`)
- 64 MiB total across merged table files (`Localization::kMaxTotalTableBytes`)
- 8,192 table files per directory or `.pk4` archive
- 256 bytes per flattened lowercase key (`a-z`, `0-9`, `.`, `_`, `-`)
- 8,192 bytes per UTF-8 translation value

Fixed `Name` tables (items, vital items, weapons, armor, accessories, abilities, characters, and
enemies) accept plain strings without trailing `{END}` padding when the original record contains
only trailing `{END}` markers. Dialogue, shared messages, credits, and records with inline control
codes must preserve the exact order and operands of `{...}` markers.

### Precedence order

For each key, Enhanced checks layers in this order:

1. Active mod script catalog (`text.patch`)
1. Active mod pack catalog
1. Local `localization.toml` and `localization/*.toml`
1. Selected language pack (`languages.pk4` and `locales/<language-id>/*.toml`)
1. Shipped English fallback

### Semantic game keys

In addition to canonical `slus-00422.<archive>.<entry>.<table>.<slot>` keys, game text tables
resolve short semantic aliases when no canonical override matches:

| Family      | Semantic prefix                                                        |
| ----------- | ---------------------------------------------------------------------- |
| Items       | `game.item.<slot>`                                                     |
| Vital items | `game.vital_item.<slot>`                                               |
| Weapons     | `game.weapon.<slot>`                                                   |
| Armor       | `game.armor.<slot>`                                                    |
| Accessories | `game.accessory.<slot>`                                                |
| Abilities   | `game.ability.<slot>`                                                  |
| Characters  | `game.character.<slot>`                                                |
| Enemies     | `game.enemy.<archive>.<slot>` or `game.enemy.<slot>`                   |
| Dialogue    | `game.dialogue.<archive>.<slot>`                                       |
| Shared      | `game.shared.<archive>.<group>.<slot>` or `game.shared.<group>.<slot>` |
| Credits     | `game.credits.<slot>`                                                  |
| Masters     | `master.<id>`                                                          |
| Areas       | `area.<id>`                                                            |

### Overlay catalog keys

Overlay strings use flat keys under `[strings]`:

| Key                                                                              | Where it appears                                                                                                      |
| -------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------- |
| `title.settings`                                                                 | Settings shortcut on the title screen.                                                                                |
| `tab.<tab>.label`, `tab.<tab>.help`                                              | Tab label and help (`play`, `game`, `display`, `audio`, `controls`, `system`).                                        |
| `setting.<id>.label`, `setting.<id>.help`                                        | Setting label and help matching IDs in [settings.md](settings.md).                                                    |
| `setting.<id>.choice.<value>`                                                    | Static setting choice label.                                                                                          |
| `submenu.<id>.label`, `submenu.<id>.help`                                        | Submenu titles and navigation rows.                                                                                   |
| `action.<id>.label`, `action.<id>.confirm`, `action.<id>.help`                   | Reset actions (`reset_all`, `reset_display`, `reset_sound`, `reset_controls`).                                        |
| `value.off`, `value.on`, `value.none`                                            | Common boolean and empty labels.                                                                                      |
| `search.title`, `search.help`, `search.browse_gamepad`, `search.browse_keyboard` | Search header and browse prompts.                                                                                     |
| `search.edit`, `search.edit_help`, `search.clear`, `search.all`, `search.empty`  | Search actions and empty state.                                                                                       |
| `menu.hint.<id>`                                                                 | Footer prompts (`select`, `back`, `move`, `tabs`, `change`, `open`, `done`, `adjust`, `browse`, `cancel`, `confirm`). |

## Built-in BOF3 pixel font and UI font mode

Enhanced includes an 8x12 RPG pixel font styled after Breath of Fire III
(`src/ui/toolkit/game_font.h`), rendered through a nearest-filtered RGBA atlas with a crisp
drop-shadow and BOF3's eight PS1 `UI_TEXT_*` palette colors (`0` normal ivory through `7` dim
slate).

Built-in coverage includes:

- Printable ASCII (`U+0020` to `U+007E`)
- Latin-1 Supplement and Latin Extended-A diacritics (Portuguese, Spanish, French, German, Italian,
  Polish, Czech, Slovak, Hungarian, Romanian, Turkish, Nordic, and Baltic)
- Cyrillic (`U+0401` to `U+045F`, Russian, Ukrainian, Belarusian, Bulgarian, and Serbian)
- Greek (`U+0391` to `U+03C9`)
- Common typographic and CJK punctuation

Choose the overlay font under **Display > Overlays > UI Font** (or `[display.hud] ui_font` in TOML):

| Value     | Behavior                                                                        |
| --------- | ------------------------------------------------------------------------------- |
| `game`    | Uses disc `SkinAtlas` ASCII when loaded, plus built-in BOF3 pixel fallback.     |
| `pixel`   | Uses the built-in BOF3 8x12 pixel font everywhere with drop-shadows.            |
| `modern`  | Uses the embedded Inter TrueType typeface (or a drop-in custom TTF/OTF).        |
| `game_hq` | Uses 2x Scale2x/EPX edge-smoothed BOF3 pixel glyphs with original drop-shadows. |

To override the `modern` typeface with a custom TTF or OTF font (up to 16 MiB per file), place:

- Local overrides: `localization/fonts/ui.ttf` (or `ui.otf`) and optional `ui_bold.ttf` (or
  `ui_bold.otf`). Changes hot-reload automatically through `Localization::FontRevision()`.
- Mod or language packs: `fonts/ui.ttf` (or `assets/fonts/ui.ttf` / `.otf`) and optional
  `ui_bold.ttf` (or `.otf`).

Priority order is active mod pack, then local `localization/fonts/`, then active language pack.
Every candidate font is validated with `stbtt_InitFont` before swapping; missing or invalid fonts
fall back cleanly to the built-in Inter typeface (and missing bold weights reuse the validated
custom regular font).

For CJK, Hangul, or scripts outside the built-in 8x12 set, supply an optional Unifont `.hex` bitmap
file (`localization.hex` locally, or `assets/localization.hex` / `assets/localizations/<code>.hex`
in packs). Glyphs render at nearest-neighbor sharpness alongside the built-in font. The `.hex`
loader accepts up to 8 MiB and 120,000 glyphs (4 to 6 hex scalar digits, followed by `:` and 16 rows
of 2 or 4 hex digits).

## Export disc text privately

To inspect and translate original US disc text, run:

```sh
bof3-enhanced --disc "$disc" --export-text "$HOME/bof3-translations"
```

Choose a new directory outside any git repository or mod pack with an existing parent directory. The
exporter writes one TOML per table with `# semantic alias prefix:` hints, alias comments for shared
byte slots, and a `coverage.tsv` report. Keep exported disc text private; never commit or distribute
original game text in a repository or language pack.

## Extract, validate, and pack with `tools/l10n_tool.py`

`tools/l10n_tool.py` uses only the Python standard library and mirrors Enhanced's validation rules:

```sh
python3 tools/l10n_tool.py extract-overlay --repo . --out /tmp/overlay-en.toml
python3 tools/l10n_tool.py validate /tmp/my-locale
python3 tools/l10n_tool.py validate /tmp/my-locale --source "$HOME/bof3-translations" --font /tmp/ja.hex
python3 tools/l10n_tool.py coverage --source "$HOME/bof3-translations" --translation /tmp/my-locale
python3 tools/l10n_tool.py pack --id locale-pt-br --name "Português (BR)" --input /tmp/my-locale --out /tmp/locale-pt-br.pk4
```

`pack` validates all catalogs (and optional `--source` marker parity and `--font` coverage) before
writing a deterministic `api_version = 1` `.pk4` archive containing `mod.toml`,
`assets/localization.toml`, any additional `assets/localizations/*.toml` tables, and optional
`assets/localization.hex`.

## Limitations

- Scripts requiring contextual shaping, combining-mark reordering, or right-to-left layout (such as
  Arabic or Devanagari) must supply text in visual order with matching `.hex` glyphs.
- Inline strings embedded directly inside executable code and text baked into artwork textures are
  not exported by `--export-text`.
- Ability and enemy fixed-name hooks use pre-selected load-time bindings because retail
  `UI_ListDrawAbilityRow` does not invoke `HOOK_TEXT_GET`.
- The built-in 8x12 font covers Latin, European diacritics, Cyrillic, Greek, and punctuation; full
  CJK and Hangul glyph sets require a `.hex` bitmap font file.
