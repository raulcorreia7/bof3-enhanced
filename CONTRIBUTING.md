# Contributing

Build and check with [docs/building.md](docs/building.md); `make check` must pass. The code layers
and the rules for game code are in [docs/architecture.md](docs/architecture.md).

- Leave the code, tests, build files and docs you touch clearer than you found them. Keep that
  cleanup in scope, commit it apart from fixes, and never weaken a check.
- Work in your own topic branch and Git worktree; never edit a shared `main` or `enhanced` checkout
  as a workspace. Use `type(scope): subject` for the title and record what changed, why, and how you
  checked it. Include a route for gameplay changes or a screenshot for visual changes in the
  verification notes. For a previewed feature, link the workbench comparison URL and its GitHub
  Discussion from [`bof3-previews`](https://github.com/raulcorreia7/bof3-previews/discussions) and
  note how to reproduce it; see the
  [preview guide](https://github.com/raulcorreia7/bof3-previews/blob/main/docs/previews.md). Decomp
  uses pull requests.
- Mods target Enhanced and base hook/mod work on the `enhanced` branch or an Enhanced worktree; pack
  sources live in `bof3-modpacks` and public releases in `bof3-mods`.
- Retail game fixes go to `bof3-decomp` `main` as a pull request first; after matching lands, sync
  through `bof3-decomp` `enhanced` into Enhanced. Never keep a retail-only fix here.
- Keep boundaries explicit, interfaces shallow, modules small and cohesive, and subsystems
  composable and replaceable at named seams. Use explicit state machines/data tables, validate
  extension points, use simple domain names without unnecessary `Bof3`/`BOF3_` prefixes, and test
  observable behavior deterministically.
- Add one line to `CHANGELOG.md` under `[Unreleased]` for each change a player can see, under Added,
  Changed, Fixed or Removed, in the player's words. Build, test and documentation changes get no
  line. `make changelog` drafts bullets from the commits since the last tag
  ([git-cliff](https://git-cliff.org)), and CI runs `make release-check`
  ([python-kacl](https://github.com/mschmieder/python-kacl)).
- Never commit game data. The port compiles the decomp's C unmodified; a change to the game itself
  goes to the decomp.
