# Releasing

Tag a tested revision to have the [release workflow](../.github/workflows/release.yml) build and
verify Linux x64, Windows x64, macOS arm64 archives, and Android arm64-v8a APKs through the reusable
[android workflow](../.github/workflows/android.yml). Android is a default release target: the job
uses `SELF_HOSTED_ANDROID_RUNNER` when configured and otherwise GitHub-hosted `ubuntu-26.04`, where
`setup-android` installs SDK 36 and the workflow resolves NDK r30. Desktop and Android releases
bundle `languages.pk4`. The workflow prefers self-hosted runners selected by repository variables
and falls back to GitHub-hosted runners when a variable is empty; see [CI runners](ci.md). It
attaches checksums, build provenance and an attested SPDX SBOM, then stages a draft in the
repository where it runs; published releases are immutable. Linux ARM64 and macOS x64 are not
released. The public download repository is the player-facing source for approved binaries.

## Release cadence

Accumulate user-visible changes and cut substantial releases when a meaningful batch is ready. Avoid
one-change minor or patch releases unless urgent (security, data loss, or a critical regression).
Keep versions, tags, changelogs, and release notes coherent per repository.

| Repository                                                  | What belongs there                                                                                                                  |
| ----------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------- |
| [Classic](https://github.com/raulcorreia7/bof3-classic)     | Public Classic desktop source and its CI builds.                                                                                    |
| [Decomp](https://github.com/raulcorreia7/bof3-decomp)       | Matching source and PS1 build tooling. Submit changes through a pull request, then refresh the pin in the port.                     |
| [Downloads](https://github.com/raulcorreia7/bof3-downloads) | Tested player archives, checksums, and release notes.                                                                               |
| [Mods](https://github.com/raulcorreia7/bof3-mods)           | Optional pack releases: updated `languages.pk4` overrides, nine script `.pk4` packs, `remaster.zip`, and Faithful 4× texture packs. |

Enhanced source and its staging workflow live in this repository. The maintainer pushes routine
changes directly to the owned repositories outside the Decomp review flow.

## Editions

| Edition  | Binary          | Archive                                 | What it is                                                          |
| -------- | --------------- | --------------------------------------- | ------------------------------------------------------------------- |
| Enhanced | `bof3-enhanced` | `bof3-enhanced-X.Y.Z-<os>-<arch>.<ext>` | The port with optional additions. `--vanilla` runs it without them. |

Classic (`bof3-classic`) is built and released separately from the `bof3-classic` repository.

Archives are `.tar.gz` on Linux and macOS and `.zip` on Windows; Android APKs (`arm64-v8a`) are
always built and attached to release drafts. Desktop and Android packages bundle `languages.pk4`,
and none contains game data; `tools/verify_release.sh` fails a package that does, or one whose
Windows binary needs MinGW DLLs. Each archive also carries the flat `steam/` directory (icons,
desktop entry and Steam artwork, see [steam/README.md](../steam/README.md)); Windows embeds
`steam/bof3.ico` and Linux installers use the bundled assets before falling back to the repository.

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
| `make package`                     | Builds and packages `bof3-enhanced` locally (CPack).                              |

Without `VERSION`, `release-prepare` takes git-cliff's suggestion: `feat` bumps the minor version,
`fix` the patch, and before 1.0 a breaking change also bumps the minor.

## Checklist

1. On a branch, curate `[Unreleased]` in `CHANGELOG.md`: run `make changelog`, then rewrite what a
   player would notice in the player's words. Build, test and documentation changes get no line.

1. Run `make release-prepare VERSION=X.Y.Z` (omit `VERSION` to take the suggested one) and
   `make check`. Commit as `chore(release): vX.Y.Z` and push the verified commit to `main`.

1. Tag the verified commit and push the tag to `origin`:

   ```sh
   git tag -a vX.Y.Z -m "bof3 X.Y.Z"
   git push origin vX.Y.Z
   ```

1. Watch the `release` workflow. Its `publish` job runs in the `release` environment, so add
   required reviewers there if a person must approve each release. Review all archive checks and the
   draft before copying approved player artifacts to Downloads.

A release candidate is a tag such as `vX.Y.Z-rc.1` on a tree whose CMake version is already `X.Y.Z`.
The workflow stages it as a draft pre-release, and its notes fall back to `[Unreleased]` until the
`[X.Y.Z]` section exists.

## Steam Deck

The Linux x64 Enhanced archive is the Steam Deck release target. Keep Linux release builds on the
Ubuntu 24.04 glibc 2.39 baseline and run `tools/verify_release.sh` before publishing; it enforces
baseline x86-64 ISA notes and rejects GLIBC symbols newer than 2.41. Ubuntu 26.04 (glibc 2.43) is
too new for SteamOS 3.8 (glibc 2.41), and rolling-distribution static runtimes can raise the x86-64
ISA floor. The CI release job installs GCC 14 on Ubuntu 24.04 and keeps the stripped release
contract. Development and check jobs may use newer compilers (GCC 16.2, Clang 22/23) when linked
against the baseline runtime.

## Desktop builds

The repository owner can run **Desktop builds** manually on `main`. Set the repository variables
`DESKTOP_LINUX_RUNNER` and `DESKTOP_WINDOWS_RUNNER` to the labels of the corresponding self-hosted
x64 runners. A job skips when its variable is empty. Pushes and tags never start this workflow.

The Linux job builds and verifies the Linux archives, then cross-compiles Windows x64 archives with
MinGW-w64 and checks them under Wine. It needs static Windows zlib and unzip. Select the optional
Windows job to test a native build. Neither job uploads or publishes archives.

Both desktop jobs and the release workflow use `tools/release_build.sh TARGET [enhanced]`. Classic
desktop archives are packaged from the standalone `bof3-classic` repository. To test a local archive
with a disc, set `BOF3_DISC` to the absolute path of the US cue.

## Dry runs

A manual run (`workflow_dispatch`, `publish_draft: false` by default) builds, packages, and verifies
every archive without publishing anything. Tagging `vX.Y.Z` stages a **draft** GitHub Release for
final review before publishing. The dry-run archives stay on the workflow run as artifacts for a
week.
