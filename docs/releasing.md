# Releasing

Tag a tested revision to have the [release workflow](../.github/workflows/release.yml) build and
verify Linux and macOS x64 and arm64 archives and Windows x64 archives. The workflow attaches
checksums and build provenance, then stages a draft in the repository where it runs. The public
download repository is the player-facing source for approved binaries.

| Repository                                                  | What belongs there                                                                                              |
| ----------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------- |
| [Classic](https://github.com/raulcorreia7/bof3-classic)     | Public Classic desktop source and its CI builds.                                                                |
| [Decomp](https://github.com/raulcorreia7/bof3-decomp)       | Matching source and PS1 build tooling. Submit changes through a pull request, then refresh the pin in the port. |
| [Downloads](https://github.com/raulcorreia7/bof3-downloads) | Tested player archives, checksums, and release notes.                                                           |
| [Mods](https://github.com/raulcorreia7/bof3-mods)           | Optional PK4 data-pack releases (`languages.pk4`, `themes.pk4`).                                                |

Enhanced source and its staging workflow live in this repository. The maintainer pushes routine
changes directly to the owned repositories outside the Decomp review flow.

## Editions

| Edition  | Binary          | Archive                                 | What it is                                                                       |
| -------- | --------------- | --------------------------------------- | -------------------------------------------------------------------------------- |
| Enhanced | `bof3-enhanced` | `bof3-enhanced-X.Y.Z-<os>-<arch>.<ext>` | The port with optional additions. `--vanilla` runs it without them.              |
| Classic  | `bof3-classic`  | `bof3-classic-X.Y.Z-<os>-<arch>.<ext>`  | The faithful PS1 frontend with no optional behaviour ([classic.md](classic.md)). |

Archives are `.tar.gz` on Linux and macOS and `.zip` on Windows. None contains game data;
`tools/verify-release.sh` fails a package that does, or one whose Windows binary needs MinGW DLLs.

## Tools

The release targets wrap two pinned tools that `uvx` fetches on first use:
[git-cliff](https://git-cliff.org) reads conventional commits (`cliff.toml`), and
[python-kacl](https://github.com/mschmieder/python-kacl) checks and cuts the Keep a Changelog file
(`.kacl.yml`).

| Command                            | What it does                                                                      |
| ---------------------------------- | --------------------------------------------------------------------------------- |
| `make changelog [SINCE=ref]`       | Drafts bullets from conventional commits since the last tag (git-cliff).          |
| `make release-check [TAG=vX.Y.Z]`  | Validates `CHANGELOG.md`; with `TAG`, also the CMake version and the section.     |
| `make release-prepare [VERSION=…]` | Moves `[Unreleased]` under `[X.Y.Z] - date`, fixes links, sets the CMake version. |
| `make release-notes [VERSION=…]`   | Prints the changelog section for a version (default `unreleased`).                |
| `make package [FLAVOR=…]`          | Builds and packages `all`, `enhanced` or `classic` locally (CPack).               |

Without `VERSION`, `release-prepare` takes git-cliff's suggestion: `feat` bumps the minor version,
`fix` the patch, and before 1.0 a breaking change also bumps the minor.

## Checklist

1. On a branch, curate `[Unreleased]` in `CHANGELOG.md`: run `make changelog`, then rewrite what a
   player would notice in the player's words. Build, test and documentation changes get no line.

1. Run `make release-prepare VERSION=X.Y.Z` (omit `VERSION` to take the suggested one) and
   `make check`. Commit as `chore(release): vX.Y.Z` and push the verified commit to `main`.

1. Tag the verified commit and push the tag to the Enhanced remote (`private` in a workspace
   checkout):

   ```sh
   git tag -a vX.Y.Z -m "bof3 X.Y.Z"
   git push private vX.Y.Z
   ```

1. Watch the `release` workflow. Its `publish` job runs in the `release` environment, so add
   required reviewers there if a person must approve each release. Review all archive checks and the
   draft before copying approved player artifacts to Downloads.

A release candidate is a tag such as `vX.Y.Z-rc.1` on a tree whose CMake version is already `X.Y.Z`.
The workflow stages it as a draft pre-release, and its notes fall back to `[Unreleased]` until the
`[X.Y.Z]` section exists.

## Desktop builds

The repository owner can run **Desktop builds** manually on `main`. Set the repository variables
`DESKTOP_LINUX_RUNNER` and `DESKTOP_WINDOWS_RUNNER` to the labels of the corresponding self-hosted
x64 runners. A job skips when its variable is empty. Pushes and tags never start this workflow.

The Linux job builds and verifies the Linux archives, then cross-compiles Windows x64 archives with
MinGW-w64 and checks them under Wine. It needs static Windows zlib and unzip. Select the optional
Windows job to test a native build. Neither job uploads or publishes archives.

Both desktop jobs and the release workflow use
`tools/release_build.sh TARGET [all|enhanced|classic]`. To test a local archive with a disc, set
`BOF3_DISC` to the absolute path of the US cue.

## Dry runs

A manual run (`workflow_dispatch`, `publish_draft: false` by default) builds, packages, and verifies
every archive without publishing anything. Tagging `vX.Y.Z` stages a **draft** GitHub Release for
final review before publishing. The dry-run archives stay on the workflow run as artifacts for a
week.
