# Remote deployment and profiling

`tools/deploy.sh` builds Enhanced, packages it with CPack, verifies the archive, copies it to a
remote Linux machine over SSH, and runs the game, gdb, perf or `tools/bench.py` there. Use it to
tune for a Steam Deck or another target without installing a compiler on that machine.

## Why the build uses a container

A binary built on a newer host fails on SteamOS: SteamOS 3.8 provides glibc 2.41, while a host on
glibc 2.43 returns `GLIBC_2.43 not found`. Linux release archives target the Ubuntu 24.04 baseline
(glibc 2.39), so `deploy.sh` runs CMake, CPack and `tools/verify_release.sh` in an Ubuntu 24.04
Docker image by default. It builds a generic x86-64 Release (`-march=x86-64 -mtune=generic`) and
keeps ccache in `build/.ccache`. Debug builds use the same image and include symbols.

Ubuntu 24.04 is the newest LTS that a SteamOS 3.8 Steam Deck can run: Ubuntu 26.04 and Debian 13
ship glibc 2.43 and 2.41 respectively, while Ubuntu 24.04 ships glibc 2.39 with current security
updates. The image uses the latest `ubuntu:24.04` packages available when it is built. Run
`tools/deploy.sh image` periodically to rebuild it with `docker build --pull --no-cache`, which
pulls the freshest 24.04 base image and installs the latest package updates. Normal build, package
and update commands reuse the existing image and rebuild it only when missing.

`--native` builds with the host toolchain instead. Such binaries are suitable for a matching local
machine, not for deploying to a host with an older glibc.

## Configuration

Settings are gitignored sourced Bash files in `deploy/` (overridable with `DEPLOY_CONFIG_DIR` or
`--config-dir`). `.env` is read first, then `.env.<machine>`; environment variables override both,
and command-line flags override everything.

`deploy/.env`:

```sh
DEFAULT_MACHINE="steamdeck"
REMOTE_TMP="/tmp"
```

`deploy/.env.steamdeck`:

```sh
HOST="deck@192.0.2.10"
REMOTE_DIR="/home/deck/roms/bof3"
DISC="/home/deck/roms/bof3/Breath of Fire III (v1.1).cue"
# Optional:
# VARIANT="debug"             # debug or release
# CONTAINER="bof3-deploy:ubuntu24.04"  # "" or "native" builds on this host
# JOBS="8"
# REMOTE_TMP="/tmp"
# SSH_OPTIONS=(-o "StrictHostKeyChecking=accept-new")
```

| Setting           | Environment          | Flag                       |
| ----------------- | -------------------- | -------------------------- |
| env file          | `DEPLOY_ENV`         | `--env FILE`               |
| `DEFAULT_MACHINE` | `DEPLOY_MACHINE`     | `-m`, `--machine NAME`     |
| `PLATFORM`        | `DEPLOY_PLATFORM`    | `--platform NAME`          |
| `HOST`            | `DEPLOY_HOST`        | `--host USER@HOST`         |
| `REMOTE_DIR`      | `DEPLOY_DIR`         | `--dir PATH`               |
| `DISC`            | `DEPLOY_DISC`        | `--disc PATH`              |
| `VARIANT`         | `DEPLOY_VARIANT`     | `--variant debug\|release` |
| `CONTAINER`       | `DEPLOY_CONTAINER`   | `--container IMAGE`        |
| `JOBS`            | `DEPLOY_JOBS`        | `--jobs N`                 |
| `REMOTE_TMP`      | `DEPLOY_REMOTE_TMP`  | `--remote-tmp PATH`        |
| `SSH_OPTIONS`     | `DEPLOY_SSH_OPTIONS` | `--ssh-option OPT`         |
| config directory  | `DEPLOY_CONFIG_DIR`  | `--config-dir DIR`         |

`tools/deploy.sh config` prints the resolved settings and local build/archive paths. `deploy/.env`
and `deploy/.env.*` are gitignored so private host names and paths stay out of the repository.
`--env FILE` (or `DEPLOY_ENV`) loads a single env file directly and skips `deploy/.env`. The script
needs Bash 4.4 or newer (on macOS, `brew install bash` and run it with that shell).

## Platforms

`--platform` selects the target (default `linux-x64`). Debug and release variants are available for
every desktop target; the output archive is named `bof3-enhanced-<version>-<platform>.<zip|tar.gz>`.

| Platform           | Build host / toolchain                                                         | Verify                                 |
| ------------------ | ------------------------------------------------------------------------------ | -------------------------------------- |
| `linux-x64`        | Ubuntu 24.04 x64 container; `--native` uses a Linux x64 host                   | runs binary                            |
| `linux-arm64`      | Ubuntu 24.04 container with `aarch64-linux-gnu` cross toolchain and arm64 libs | static checks; runtime on native arm64 |
| `windows-x64`      | Ubuntu 24.04 container with MinGW-w64 cross toolchain; native on MSYS2         | Wine64 + PE checks                     |
| `windows-x64-msvc` | Ubuntu 24.04 `msvc-wine` container with MSVC and static x64 zlib               | Wine + PE checks                       |
| `macos-x64`        | Native macOS host only (requires macOS SDK and Apple frameworks)               | arm64/x64 arch check                   |
| `macos-arm64`      | Native macOS host only (requires macOS SDK and Apple frameworks)               | arm64/x64 arch check                   |

Example cross-platform builds:

```sh
tools/deploy.sh package --platform linux-arm64 --variant release
tools/deploy.sh package --platform windows-x64 --variant release
tools/deploy.sh package --platform windows-x64 --variant debug
tools/deploy.sh package --platform windows-x64-msvc --variant release
tools/deploy.sh package --platform windows-x64-msvc --variant debug
# On macOS:
tools/deploy.sh package --platform macos-arm64 --variant release
tools/deploy.sh package --platform macos-x64 --variant release
```

Build directories are `build/container-<platform>-<variant>` for container targets and
`build/<platform>-<variant>` for native targets; `linux-x64` keeps the familiar
`build/container-linux-x64{,-release}` names. The MSVC image is built on demand from
`tools/deploy.Msvc.Dockerfile` (MSVC downloaded via msvc-wine under Microsoft's license terms) and
uses a static x64 zlib under `/opt/zlib-msvc`; refresh it with
`tools/deploy.sh image --platform windows-x64-msvc`. Android APKs are built separately with
`make android ANDROID_HOME=... ANDROID_NDK_HOME=...`; see
[Building](building.md#android-arm64-cross-build).

## Commands

```sh
tools/deploy.sh image                      # rebuild image from latest 24.04 base and packages
tools/deploy.sh image --platform windows-x64-msvc  # rebuild the MSVC image
tools/deploy.sh package --variant debug    # build, CPack, verify -> build/container-linux-x64/
tools/deploy.sh package --variant release  # build, CPack, verify -> build/container-linux-x64-release/
tools/deploy.sh package --variant release --no-lto --symbols  # fast iteration build + separate *.debug files
tools/deploy.sh update --variant debug     # build, package, verify and sync to the remote machine
tools/deploy.sh sync --variant debug       # verify and sync the existing archive
tools/deploy.sh run -- --headless --vanilla --frames 120 --mute-audio
tools/deploy.sh debug --batch -- --headless --vanilla --frames 1 --mute-audio
tools/deploy.sh profile --variant debug --frames 1200 --out build/remote/profile-test
tools/deploy.sh benchmark --scenario headless-1x --frames 1200
```

`make deploy` runs `tools/deploy.sh update $(DEPLOY_ARGS)`; pass `DEPLOY_ARGS="--variant release"`
or other flags in `DEPLOY_ARGS`.

| Command     | Behaviour                                                                                      |
| ----------- | ---------------------------------------------------------------------------------------------- |
| `image`     | Rebuilds the container image from the latest 24.04 base and package updates.                   |
| `build`     | Builds `bof3-enhanced` and `game.so` for debug (default) or release.                           |
| `package`   | Runs `tools/package.sh`, then `tools/verify_release.sh` on the archive.                        |
| `sync`      | Verifies the archive, uploads it to a remote temp directory, extracts and copies it in place.  |
| `update`    | Runs `package` then `sync` without verifying twice.                                            |
| `run`       | Runs the remote binary in a temp working directory; pass game flags after `--`.                |
| `debug`     | Runs the binary under remote gdb. `--batch` defaults to `-ex run`; add `--gdb-cmd`.            |
| `profile`   | Records with remote `perf record -g --call-graph fp`, runs `perf report`, fetches artifacts.   |
| `benchmark` | Uploads `tools/bench.py`, runs scenarios remotely, fetches results and optional baseline diff. |

Sync copies package files over the existing `REMOTE_DIR` without `--delete`, so the disc image,
saves, settings, cache and packs stay in place. It then runs `<REMOTE_DIR>/bof3-enhanced --version`
to catch glibc or loader failures immediately. Remote runs execute from a temporary directory so the
game never creates `build/observe/run` inside the install directory; temporary directories are
removed on exit.

The variant selects the local build/package directory and the default output directory. The remote
binary is whichever variant was last synced, so sync release before benchmarking release. `sync`,
`update`, `run`, `debug`, `profile` and `benchmark` require a Linux platform (`linux-x64` or
`linux-arm64`); other platforms are build/package targets.

## Remote requirements

The remote Linux machine needs `ssh`, `bash`, `rsync` and `tar`. `benchmark` needs `python3`,
`profile` needs `perf` and `debug` needs `gdb`. SteamOS provides all of these except a compiler,
which the container build avoids. `profile` and `debug` are most useful with the debug variant
because release archives are stripped. On SteamOS, `perf_event_paranoid=2` allows unprivileged
`perf record` and `perf report`. The remote disc path must point to a `.cue`, extracted disc folder,
or other disc source accepted by the game.

Output defaults under `build/remote/<kind>/<machine>/<variant>` (or `--out`): `profile` keeps
`perf.data`, `perf-report.txt`, `engine-report.json` and the run log; `benchmark` keeps
`summary.json`, `summary.md`, per-scenario JSON/logs and reports. `profile` runs both `perf record`
and `perf report` on the remote machine where the debug binary is synced.
