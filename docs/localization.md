# Localization and game fonts

Enhanced supports translating overlay menus, master and area labels, dialogue, shared messages,
items, equipment, abilities, characters, enemies, and credits using TOML catalogs with live
hot-reload, BCP-47 locale fallback chains, message formatting with CLDR plurals, and a built-in
Breath of Fire III pixel font.

## Choose a menu language

Open **System > Language & Packs > Language**. **Auto** follows the system language and region and
falls back to English. Use `--lang fr-FR` to select an installed locale for one session without
changing the saved preference. Selecting a language switches the overlay and resident game text
immediately without re-reading cached disc archives. Enhanced remembers the choice in `language.txt`
beside your settings file.

Language packs ship in `languages.zip` (legacy `languages.pk4` also supported) from the
[Mod Packs release](https://github.com/raulcorreia7/bof3-mods/releases). Place the archive in a
`languages/` folder beside the executable and restart. Pack sources live in
[bof3-modpacks](https://github.com/raulcorreia7/bof3-modpacks).

## Quick local override and hot-reload

To translate any overlay or in-game text locally, create either:

- `localization.toml` beside your Enhanced settings TOML, or
- a `localization/` subfolder beside your settings TOML containing any number of `*.toml` files
  (merged in sorted filename order).

When developer mode is enabled outside `--vanilla`, Enhanced polls `localization.toml`,
`localization.hex`, `localization/*.toml` (including nested subfolders such as
`localization/dialogue/*.toml`), and active `locales/<language-id>/*.toml` every 0.5 seconds. Saving
a valid edit reloads translations and glyphs immediately without restarting. If a saved file has a
syntax or validation error, Enhanced logs a warning and keeps the previous active snapshot and
revisions intact.

## Catalog format

Catalogs require `version = 1` (or `schema = 1` / `schema_version = 1`). Both flat `[strings]`
tables and nested domain tables (such as `[game]`, `[master]`, and `[area]`) are accepted. Nested
tables flatten with `.` separators.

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
- 8,192 table files per directory or `.zip` archive
- 256 bytes per flattened lowercase key (`a-z`, `0-9`, `.`, `_`, `-`)
- 8,192 bytes per UTF-8 translation value

Fixed `Name` tables (items, vital items, weapons, armor, accessories, abilities, characters, and
enemies) accept plain strings without trailing `{END}` padding when the original record contains
only trailing `{END}` markers. Dialogue, shared messages, credits, and records with inline control
codes must preserve the exact order and operands of `{...}` markers. Strings containing C `printf`
conversion specifiers (such as `%d`, `%2d`, `%3d/%3d`, `%-8s`, or `%04X`) must also preserve the
exact count, order, width, and conversion type; escaped `%%` and natural-language percents such as
`100% HP` are left untouched.

### Placeholders and CLDR plurals

The engine core formatter (`src/engine/core/i18n/format.h`) uses `${...}` syntax so placeholders
never collide with single-brace `{WAIT}`, `{NL}`, `{COLOR:xx}`, `{PAGE}`, or `{END}` game control
markers:

- Named interpolation: `${name}` substitutes a string or integer argument.
- CLDR plural blocks: `${count, plural, zero {...} one {...} few {...} many {...} other {...}}`
  (exact numeric selectors such as `=0` and `=1` are also supported; `other` is required).
- Count substitution: `#` inside a plural branch expands to the integer count.
- Escaping: `\${` emits literal `${`, and `\#` emits literal `#`.
- Single-brace `{...}` tokens inside or outside plural branches are copied verbatim.

Built-in CLDR cardinal integer rules cover `en`, `de`, `fr`, `pt`, `es`, `it`, `ru`, `pl`, `ja`,
`zh`, and `ko` with no external ICU dependency; other locales fall back to `one`/`other`.

### Precedence order and BCP-47 fallback chain

BCP-47 locale tags normalize to canonical casing (`pt_br` becomes `pt-BR`) and resolve through a
parent fallback chain before falling back to the configured default catalog:

- `pt-BR` -> `pt` -> configured fallback -> call-site fallback
- `zh-HK` and `zh-MO` -> `zh-TW` -> `zh` -> configured fallback -> call-site fallback
- `zh-Hant-HK` -> `zh-Hant-TW` -> `zh-Hant` -> `zh` -> configured fallback

For each key, Enhanced checks immutable snapshot layers in this order:

1. Active mod script catalog (`text.patch`)
1. Active mod pack catalog
1. Local `localization.toml` and `localization/*.toml`
1. Active BCP-47 locale chain (`languages.zip` and `locales/<language-id>/*.toml`)
1. Configured fallback catalog and shipped English fallback

### Separate content and font revisions

`LocalizationSnapshot` tracks two independent monotonic revisions:

- `content_revision` increments when string catalogs, locale chains, or fallback tables change. The
  BOF3 text service tracks `content_revision` to rebuild resident in-memory text tables from cached
  archive bytes without re-reading the disc.
- `font_revision` increments when `.hex` bitmap fonts or `.ttf`/`.otf` outline fonts change.

`ui::Localization::FontRevision()` remains as a compatibility alias combining both revisions for
legacy UI observers, while `ContentRevision()` and `GlyphFontRevision()` expose each counter
independently.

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
(`src/engine/ui/toolkit/game_font.h`), rendered through a nearest-filtered RGBA atlas with a crisp
drop-shadow and BOF3's eight PS1 `UI_TEXT_*` palette colors (`0` normal ivory through `7` dim
slate).

Built-in coverage includes:

- Printable ASCII (`U+0020` to `U+007E`)
- Complete Latin-1 Supplement (`U+00A0` to `U+00FF`, including `ª`, `º`, `¿`, `¡`, `ß`, `æ`, `ø`,
  `¢`, `£`, `¥`, `©`, `®`, `×`, `÷`, `°`, and fractions)
- Latin Extended-A and key Extended-B / Vietnamese glyphs (`Ăă`, `Đđ`, `Ơơ`, `Ưư`, Polish, Czech,
  Slovak, Hungarian, Romanian, Turkish, Nordic, Baltic, and Vietnamese tonal vowels)
- Cyrillic (`U+0401` to `U+045F` plus `Ґ`/`ґ`, covering Russian, Ukrainian `Є`/`І`/`Ї`/`Ґ`,
  Belarusian `ў`, Bulgarian, and Serbian/Macedonian)
- Complete Greek uppercase and lowercase (`Α` to `Ω`, `α` to `ω`)
- Smart quotes and guillemets (`«»`, `‹›`, `“”`, `‘’`, `„`, `‚`), ellipsis (`…`), arrows, currency
  (`€`), RPG symbols (`♥`, `♡`, `★`, `☆`, `♪`, `♫`, suits, geometric shapes), and CJK punctuation

Choose the overlay font under **Display > Overlays > UI Font** (or `[display.hud] ui_font` in TOML):

| Value     | Behavior                                                                        |
| --------- | ------------------------------------------------------------------------------- |
| `game`    | Classic is the Vanilla default. It uses disc ASCII with a BOF3 pixel fallback.  |
| `pixel`   | Uses the built-in BOF3 8x12 pixel font everywhere with drop-shadows.            |
| `modern`  | HD presets default to BOF3 Modern Regular and Bold.                             |
| `game_hq` | Uses 2x Scale2x/EPX edge-smoothed BOF3 pixel glyphs with original drop-shadows. |

To override the `modern` typeface with a custom TTF or OTF font (up to 16 MiB per file), place:

- Local overrides: `localization/fonts/ui.ttf` (or `ui.otf`) and optional `ui_bold.ttf` (or
  `ui_bold.otf`). Changes hot-reload automatically through `font_revision` (and the compatibility
  `Localization::FontRevision()` alias).
- Mod or language packs: `fonts/ui.ttf` (or `assets/fonts/ui.ttf` / `.otf`) and optional
  `ui_bold.ttf` (or `.otf`).

Priority order is active mod pack, then local `localization/fonts/`, then active language pack. The
atlas validates each override with `stbtt_InitFont`. A regular override also supplies bold when no
valid bold override exists. Missing glyphs use Inter in the matching weight, then the BOF3 pixel
fallback.

For CJK, Hangul, or scripts outside the built-in 8x12 set, supply an optional Unifont `.hex` bitmap
file (`localization.hex` locally, or `assets/localization.hex` / `assets/localizations/<code>.hex`
in packs). Glyphs render at nearest-neighbor sharpness alongside the built-in font. The `.hex`
loader accepts up to 8 MiB and 120,000 glyphs (4 to 6 hex scalar digits, followed by `:` and 16 rows
of 2 or 4 hex digits).

## Export disc text privately

To inspect and translate original US (`SLUS-00422`) disc text, run:

```sh
bof3-enhanced --disc "$disc" --export-text "$HOME/bof3-translations"
```

Choose a new directory outside any git repository or mod pack with an existing parent directory. The
exporter uses the verified `RegionTextLayout` descriptor for `SLUS-00422` and refuses unconfigured
regional serials rather than guessing offsets. It writes canonical `slus-00422.*.toml` files, a
`coverage.tsv` report, and a modular translator workspace ready for `localization/`:

- `ui.toml` (starter `[strings]` template for overlay UI keys)
- `items.toml` (`[game.item]` and `[game.vital_item]`)
- `equipment.toml` (`[game.weapon]`, `[game.armor]`, and `[game.accessory]`)
- `abilities.toml` (`[game.ability]`)
- `characters.toml` (`[game.character]`)
- `enemies.toml` (`[game.enemy.<area>]`)
- `masters.toml` (starter `[master]` template)
- `areas.toml` (starter `[area]` template listing discovered archive stems)
- `battle_messages.toml` (`[game.shared.<stem>.<group>]`)
- `dialogue/<area>.toml` (`[game.dialogue.<area>]`, one file per area archive)
- `credits.toml` (`[game.credits]`)
- `save_title.toml` (`[game.save_title]`)

Keep a clean reference and edit a copy. Entries identified by physical archive and slot override
semantic aliases. When the same logical table appears in more than one archive, the exporter writes
identical alias rows once. Each physical archive still has its own canonical catalog. The coverage
command uses `coverage.tsv` to count the modular keys once per logical table. Coverage measures key
presence, so a copy of the source counts as present even before translation.

Every modular entry includes `# source:` reference comments and `# controls:` hints whenever control
markers such as `{WAIT}`, `{PAUSE}`, `{NL}`, `{COLOR:xx}`, `{NAME}`, `{PAGE}`, or `{END}` appear.
Keep exported disc text private; never commit or distribute original game text in a repository or
language pack.

## Import user-extracted regional text or inspect disc metadata

`tools/l10n_tool.py import` uses only the Python standard library (zero Pillow dependency).

- **Extracted text directories or files** (TOML, JSON, TSV, TXT, CFG, INI from user-owned regional
  or 2001 PC-port copies in `US`, `UK`, `DE`, `FR`, `ES`, `IT`, `JP`, `ZH-CN`, `ZH-TW`): `import`
  validates `version = 1` rules, control-code parity, and `printf` `%`-specifier parity against an
  optional `--reference` export, then writes a deterministic `bof3-locale-<lang>.zip` archive.
- **Raw PS1/PSP disc images (`.bin`/`.iso`)**: `import` inspects ISO9660/Mode2 metadata only
  (serial, region, format, and `.EMI` count) when passed `--validate-only`. It does not unpack raw
  disc images directly; extract US text privately with `bof3-enhanced --disc <disc> --export-text`
  or supply user-extracted regional text before packing.

```sh
python3 tools/l10n_tool.py import --source "$HOME/bof3-de-text" --changes-only --region DE --lang de-DE --reference "$HOME/bof3-translations" --out "$HOME/bof3-locale-de-de.zip"
python3 tools/l10n_tool.py import --source "$HOME/bof3-pc-zhcn" --region ZH-CN --font "$HOME/zh-cn.hex" --out "$HOME/bof3-locale-zh-cn.zip"
python3 tools/l10n_tool.py import --source "$HOME/bof3-eu.bin" --validate-only
```

Do not commit retail disc scripts, extracted regional dumps, or PC-port text files to any
repository. Users extract and import text strictly from copies they supply locally.

## Extract, validate, and pack with `tools/l10n_tool.py`

`tools/l10n_tool.py` uses only the Python standard library and mirrors Enhanced's validation rules
(including `{...}` control-marker parity and `printf` `%`-specifier parity):

```sh
python3 tools/l10n_tool.py extract-overlay --repo . --out /tmp/overlay-en.toml
python3 tools/l10n_tool.py validate /tmp/my-locale
python3 tools/l10n_tool.py validate /tmp/my-locale --source "$HOME/bof3-translations" --font /tmp/ja.hex
python3 tools/l10n_tool.py coverage --source "$HOME/bof3-translations" --translation /tmp/my-locale
python3 tools/l10n_tool.py pack --id locale-pt-br --name "Português (BR)" --input /tmp/my-locale --out /tmp/locale-pt-br.zip
```

`pack` validates all catalogs (and optional `--source` control/printf parity and `--font` coverage)
before writing a deterministic `api_version = 1` `.zip` archive containing `mod.toml`,
`assets/localization.toml`, any additional `assets/localizations/*.toml` tables, and optional
`assets/localization.hex`.

Use `import --changes-only --reference <clean-export>` on a translated copy of the export. The
command checks control and format parity, skips the generated coverage report and excludes unchanged
records. This prevents unmodified physical records from hiding translated aliases. Changing a
canonical key targets one physical record. Changing an alias affects all matching records without a
canonical override. The archive groups per-area aliases into `assets/localizations/dialogue.toml`
for direct access through the OpenBOF pack reader. Keep the resulting archive private.

## Limitations

- Scripts requiring contextual shaping, combining-mark reordering, or right-to-left layout (such as
  Arabic or Devanagari) must supply text in visual order with matching `.hex` glyphs.
- Inline strings embedded directly inside executable code and text baked into artwork textures are
  not exported by `--export-text`.
- Ability and enemy fixed-name hooks use pre-selected load-time bindings because retail
  `UI_ListDrawAbilityRow` does not invoke `HOOK_TEXT_GET`.
- The built-in 8x12 font covers Latin, European diacritics, Cyrillic, Greek, and punctuation; full
  CJK and Hangul glyph sets require a `.hex` bitmap font file.
- Unconfigured regional disc serials return no active layout descriptor instead of guessing US table
  offsets.
