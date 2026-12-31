# Runtime Data Overrides

Optional TOML data files installed under `data/` alongside the desktop release.
If a file is missing or cannot be parsed, the game falls back to the compiled-in defaults.

- `data_encounter_tiers.toml`: Encounter and enemy tier classification overrides (`normal`, `scripted_event`, `mini_boss`, `major_boss`, `super_boss`) loaded by `runtime::LoadEncounterTierOverrides`.
- `data_mechanic_catalog.toml`: Visual profile overrides for battle abilities, dragon genes, dragon forms, and sustained statuses loaded by `runtime::LoadMechanicCatalogOverrides`.
- `data_scaling.toml`: Difficulty, Dragon Tier, curve, director, combat bounds, and per-enemy scaling overrides loaded by `runtime::LoadScalingConfigOverrides`. See `docs/scaling-balance.md` for the schema and verify custom curves with `ctest -R scaling_test`.
