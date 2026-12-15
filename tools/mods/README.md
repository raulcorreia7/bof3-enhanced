# Enhanced mod tooling

- `validate_bundle.py` validates official `.pk4` bundle archives and manifests.
- `python3 tools/check_luau.py` (from the repository root) checks `--!strict`, named-type rules,
  `luau-lsp`, `luau-analyze --mode=strict`, `selene`, and `stylua --check` against
  `sdk/luau/bof3.d.luau`.

The unreferenced draft `check.py` script was removed; see `sdk/luau/bof3.d.luau` and `docs/` for the
current mod contract.
