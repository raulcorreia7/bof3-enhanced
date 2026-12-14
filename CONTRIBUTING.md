# Contributing

Build and check with [docs/building.md](docs/building.md); `make check` must pass. The code layers
and the rules for game code are in [docs/architecture.md](docs/architecture.md).

- Leave the code, tests, build files and docs you touch clearer than you found them. Keep that
  cleanup in scope, commit it apart from fixes, and never weaken a check.
- Push verified Enhanced commits directly to `main`. Use `type(scope): subject` for the title and
  record what changed, why, and how you checked it. Include a route for gameplay changes or a
  screenshot for visual changes in the verification notes. Decomp uses pull requests.
- Add one line to `CHANGELOG.md` under `[Unreleased]` for each change a player can see, under Added,
  Changed, Fixed or Removed, in the player's words. Build, test and documentation changes get no
  line. `make changelog` drafts bullets from the commits since the last tag
  ([git-cliff](https://git-cliff.org)), and CI runs `make release-check`
  ([python-kacl](https://github.com/mschmieder/python-kacl)).
- Never commit game data. The port compiles the decomp's C unmodified; a change to the game itself
  goes to the decomp.
