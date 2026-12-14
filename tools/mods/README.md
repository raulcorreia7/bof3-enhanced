# Enhanced authoring check

Run `python3 tools/mods/check.py path/to/project` with Python 3.11 or newer. Pass each dependency
directory as an additional argument in any order. The checker reads loose projects offline and exits
with 0 for success or 1 for a project error. It writes no files.

This is a local draft of the layout in the v10 plan (§14.5). The field spellings, version numbers
and brightmap convention below are specific to this checker. They carry no runtime compatibility
guarantee. Existing Modkit presentation add-ons keep their separate `addon.json` and PK4 formats.

## Optional brightmap

Place your own nonempty PNG at `assets/glow.png` next to this root `mod.toml`.

```toml
id = "lamp-glow"
version = "1.0"
edition = "enhanced"
api = 1
schema = 1
dependencies = []
capabilities = ["brightmap"]

[[overrides]]
kind = "brightmap"
target = "lamp"
path = "assets/glow.png"
```

A brightmap is an optional mask for a texture target. It can stand alone or share a target with a
texture override. To omit it, remove the override and its capability. The checker never enables
lighting or changes the renderer.

## Scope

- Keep all seven header fields. Use a nonblank version string. IDs and targets start with a
  lowercase ASCII letter or digit and may also contain dots, underscores and hyphens. Dependencies
  are unique mod IDs. Supply the entire dependency graph without cycles or duplicate IDs.
- Declare each override kind in `capabilities`. Use `texture` or `brightmap` for PNG and `model` for
  glTF or GLB. Each kind can appear once per target in a project. Paths use forward slashes under
  `assets/`.
- For optional Luau references add `"luau"` to capabilities and put
  `scripts = ["scripts/main.luau"]` before any override tables. The checker only checks the first
  line for exactly `--!strict`. It never analyzes, imports or executes scripts.
- Use UTF-8 TOML up to 256 KiB. References must point to nonempty regular files. Keep paths unique
  ignoring case and avoid symlinks and traversal.
- Checks cover declarations and paths only. Asset bytes, texture dimensions, model internals, target
  existence, conflicts between projects, undeclared files, archives and actual engine support remain
  unchecked.
