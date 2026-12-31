## What

Summarize the change in one or two short sentences.

## Why

State the problem, user impact, or architectural goal.

## Links

Link the preview workbench URL (`?project=...&track=...`), its GitHub Discussion in
[`bof3-previews`](https://github.com/raulcorreia7/bof3-previews/discussions), related public issues
or pull requests, and docs. Write N/A when no previewed feature changes.

## How to reproduce

Include concrete CLI commands, `bof3.toml` settings, API calls, or save/scene steps that reproduce
the change. For previewed features, copy the exact command and `[video]` snippet from **Run in
Game** in the workbench.

## How to contribute

Point reviewers and future contributors to the files, tests, docs, and discussion thread for
follow-up work.

## Visual evidence

For UI, rendering, video, shader, or motion PRs, attach screenshots, GIFs, short videos, or a
preview workbench comparison link.

## Checks

Paste empirical results for the checks you ran (test counts, sanitizer status, benchmark deltas,
binary or WASM sizes).

- [ ] `make check-fast`
- [ ] `make check` (or note targeted build/test commands run)
- [ ] No retail disc assets, opening movie videos, or private repository references added
