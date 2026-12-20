# Enhanced overlay localization

## Choose a menu language

Open **Gameplay → Language**. **Auto** follows your system language and region and falls back to
English. Choose a language to switch immediately. Enhanced remembers the choice in `language.txt`
beside your settings. You can return to Auto at any time.

Enhanced desktop releases do not bundle a language pack. Download `languages.pk4` from the
[Mod Packs release](https://github.com/raulcorreia7/bof3-mods/releases), put it in a `languages/`
folder beside the executable, and restart. The pack includes English, Brazilian and European
Portuguese, French, German, Italian, Spanish, Japanese, Korean, Polish, Russian, and Simplified and
Traditional Chinese. Its catalogs cover the older 397-string menu catalog, so new 0.6 settings may
fall back to English. The catalogs translate the title shortcut, settings, search and navigation;
some actions, diagnostic messages and mod descriptions remain in English. Dialogue, names and story
text still come from your disc.

The language bundle works offline; as full-game text families land (dialogue, shop, battle), they
join the same bundle per language instead of becoming separate files. Your own `localization.toml`
beside your settings still overrides the selected language entry by entry.

## Export disc text for translation

Use a US disc and a new directory outside any repository or mod pack. Its parent must exist.

```sh
bof3-enhanced --disc "$disc" --export-text "$HOME/bof3-translations"
```

The command reads the disc without starting the game. Keep the output private. It contains original
text from your disc. Never commit the export or distribute it with a language pack.

Each TOML file covers one table. Its keys identify the disc, archive, entry, table and original
slot. An alias comment identifies another slot that uses the same bytes. Preserve the order and
contents of markers in braces, including zero operands and unknown bytes marked `RAW`. The
`coverage.tsv` report lists record counts, aliases, empty slots and records with unknown bytes.

The exporter covers dialogue, shared messages and descriptions, fixed names, credits and the memory
card title. It does not scan arbitrary code for inline strings or extract labels from artwork.
Editing the exported files does not change the running game.

## Write a catalog

To preview a translation locally, place `localization.toml` beside your Enhanced settings TOML and
restart the game. Use quoted flat keys and single-line, nonempty UTF-8 strings. The same catalog
format works for language packs.

```toml
version = 1

[strings]
"title.settings" = "設定"
"tab.game.label" = "ゲーム"
"tab.display.label" = "画面"
"submenu.display_filters.label" = "画面フィルター"
"search.title" = "設定を検索"
"setting.qol.intro_fade.label" = "イントロのフェード"
"value.off" = "オフ"
"value.on" = "オン"
"menu.hint.back" = "戻る"
```

Enhanced checks your local catalog first, then the selected language in the bundle, then the shipped
English text. It skips invalid bundle entries and logs a warning for an invalid local catalog. Each
catalog supports up to 256 KiB, 128 bytes per key and 1,024 bytes per translation.

### Catalog keys

| Key                                                                              | Where it appears                                                                                                           |
| -------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------- |
| `title.settings`                                                                 | Enhanced settings shortcut on the title screen.                                                                            |
| `tab.<tab>.label`, `tab.<tab>.help`                                              | Tab label and help. Use `play`, `game`, `display`, `audio`, `controls` or `system`; `sound` remains an Audio fallback.     |
| `setting.<id>.label`, `setting.<id>.help`                                        | Setting label and help. The ID is the setting ID from the [settings reference](settings.md), such as `video.internal_res`. |
| `setting.<id>.choice.<value>`                                                    | Static setting choice. Use the config value, such as `setting.video.present_shader.choice.sharp_bilinear`.                 |
| `value.off`, `value.on`                                                          | Boolean values.                                                                                                            |
| `search.title`, `search.help`, `search.browse_gamepad`, `search.browse_keyboard` | Search screen title, help and browse prompts.                                                                              |
| `search.edit`, `search.edit_help`, `search.clear`, `search.all`, `search.empty`  | Search actions, scope and empty state.                                                                                     |

Submenu titles and navigation rows use `submenu.<id>.label` and `submenu.<id>.help`. The IDs are
`save_states`, `boosters`, `gamepad_bindings`, `keyboard_bindings`, `memory_cards`, `radial_slots`,
`recovery`, `game_fixes`, `qol`, `party_editor`, `cheats_rewards`, `cheats_battle`, `cheats_skills`,
`cheats_exploration`, `cheats_minigames`, `cheats_level_lock`, `cheats_party_actions`,
`display_filters`, `textures`, `display_color`, `display_hud`, `display_atmosphere`, `stick_tuning`,
`mods`, and `mod_store`. The Search page uses the `search.*` keys above.

Reset actions use `action.<id>.label` and `action.<id>.confirm`, with IDs `reset_all`,
`reset_display`, `reset_sound` and `reset_controls`. The `reset_all` and `reset_controls` actions
also have `.help` text.

Footer and button hints use `menu.hint.<id>`. The IDs are `select`, `back`, `move`, `tabs`,
`change`, `open`, `done`, `adjust`, `browse`, `cancel`, `confirm`, `load`, `save`, `delete`,
`action` and `load_save`.

These catalog keys translate Enhanced overlay text. The game loads its original text from the disc.

## Package and verify a translation

Translations ship inside the one `languages.pk4` bundle. Its `mod.toml` lists each language as a
`[[languages]]` entry; catalogs live at `assets/localizations/<code>.toml`, where `<code>` is the
entry ID without its `locale-` prefix. Add `font = true` when the language also ships
`assets/localizations/<code>.hex`.

```toml
api_version = 1
id = "languages"
name = "Languages"

[[languages]]
id = "locale-pt-pt"
name = "PT Portugal"
```

```text
languages.pk4
├── mod.toml
└── assets/
    └── localizations/
        └── pt-pt.toml
```

Check the title shortcut, the settings tabs, translated choices and search after selecting the
language under **Gameplay → Language**. Test with keyboard and gamepad at your smallest supported
window size. Confirm that missing entries fall back to your local catalog or English. Ship original
translations and list the language, coverage and tested Enhanced version in your release notes.

## Bitmap glyphs

For a bundle entry, add `font = true` and include only the glyphs its catalog needs, up to 256 KiB,
at `assets/localizations/<code>.hex`, with the font attribution beside it. Enhanced changes the font
with the language. An entry whose bitmap data is invalid is skipped.

For a local override, place an optional `localization.hex` beside the settings file to supply
additional glyphs. It uses the Unifont HEX format, with one Unicode scalar per line followed by a
colon and 16 bitmap rows in hexadecimal. Use two hex digits per row for an 8-pixel-wide glyph or
four for a 16-pixel-wide glyph. Rows run from top to bottom and bits run from left to right, most
significant bit first. Blank lines and lines beginning with `#` are accepted. Duplicate scalars and
invalid rows invalidate the file. The loader accepts up to 8 MiB and 120,000 glyphs.

The renderer uses disc glyphs where available and preserves controller prompt icons. For additional
characters it looks in the local bitmap font, then the built-in typeface, then uses a replacement
character. Bundle entries can provide their own glyphs. A bitmap file can cover characters from any
Unicode plane. The renderer draws strings in code-point order. Scripts that depend on contextual
shaping, combining-mark placement or right-to-left layout require text prepared in visual order with
the matching glyphs.
