#!/usr/bin/env bash
# Build, package, sync, run, debug, profile and benchmark Enhanced builds on a remote Linux host.
#
# Linux packages built in the Ubuntu 24.04 container match the release glibc baseline (Deck
# SteamOS glibc 2.41 included). Settings come from deploy/.env, deploy/.env.<name>,
# DEPLOY_* variables and command-line flags, in that order.
set -Eeuo pipefail

if (( BASH_VERSINFO[0] < 4 || (BASH_VERSINFO[0] == 4 && BASH_VERSINFO[1] < 4) )); then
    echo "deploy: bash 4.4 or newer is required (macOS: brew install bash)" >&2
    exit 2
fi

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
DEPLOY_LIB_DIR="$SCRIPT_DIR/deploy"

# shellcheck source=deploy/config.sh
source "$DEPLOY_LIB_DIR/config.sh"
# shellcheck source=deploy/container.sh
source "$DEPLOY_LIB_DIR/container.sh"
# shellcheck source=deploy/remote.sh
source "$DEPLOY_LIB_DIR/remote.sh"
# shellcheck source=deploy/build.sh
source "$DEPLOY_LIB_DIR/build.sh"
# shellcheck source=deploy/commands.sh
source "$DEPLOY_LIB_DIR/commands.sh"
# shellcheck source=deploy/observe.sh
source "$DEPLOY_LIB_DIR/observe.sh"

usage() {
    cat <<'EOF'
Usage: tools/deploy.sh COMMAND [OPTIONS] [-- GAME_ARGS...]

Build Enhanced in an Ubuntu 24.04 container (glibc baseline), package with CPack, verify the
archive, sync it over SSH, then run, debug, profile or benchmark on the remote machine.

Commands:
  config      Show resolved settings and local build/archive paths
  image       Rebuild the container image from the latest base and packages
  build       Build debug (default) or release binary and game module
  package     Build, package with CPack and verify the archive
  sync        Verify and copy the existing archive to the remote machine
  update      Build, package, verify and sync to the remote machine
  run         Run the remote binary
  debug       Run the remote binary under gdb
  profile     Record and summarise a remote perf profile
  benchmark   Run tools/bench.py on the remote machine (default: release variant)

Options:
  -m, --machine NAME       Machine config deploy/.env.<NAME> (default: DEFAULT_MACHINE or DEPLOY_MACHINE)
      --env FILE           Load settings directly from FILE (skips deploy/.env)
      --platform NAME      Build target: linux-x64, linux-arm64, windows-x64, windows-x64-msvc,
                           macos-x64 or macos-arm64 (default: linux-x64)
      --host USER@HOST     Remote SSH target
      --dir PATH           Remote install directory (absolute path)
      --disc PATH          Remote disc .cue/.bin/disc folder (absolute path)
      --variant debug|release
      --container IMAGE    Portable build image (default: bof3-deploy:ubuntu24.04)
      --native             Build and package on this host instead of the container
      --jobs N             Build job count (default: nproc)
      --remote-tmp PATH    Remote parent for temporary staging directories (default: /tmp)
      --ssh-option OPT     Extra ssh argument, repeatable
      --config-dir DIR     Config directory (default: deploy)
      --no-verify          Skip archive verification on sync
      --no-disc            Do not pass --disc (run, debug)
      --batch              Run gdb in batch mode (debug; default command: run)
      --gdb-cmd CMD        gdb -ex command, repeatable (debug)
      --mode headless|offscreen (profile; default: headless)
      --frames N           Frame limit (profile default: 2400; benchmark default: 2400)
      --scenario NAME      Benchmark scenario, repeatable
      --baseline FILE      Local summary.json to compare against (benchmark)
      --fail-regression %  Fail benchmark on p50 frame or CPU regression above PERCENT
      --out DIR            Local output directory (profile, benchmark)
  -h, --help               Show this help

Config files are sourced Bash (gitignored):
  deploy/.env
  deploy/.env.<machine>
Variables: DEFAULT_MACHINE, PLATFORM, HOST, REMOTE_DIR, DISC, VARIANT, CONTAINER, JOBS,
REMOTE_TMP, SSH_OPTIONS (array). DEPLOY_{ENV,MACHINE,PLATFORM,HOST,DIR,DISC,VARIANT,CONTAINER,
JOBS,REMOTE_TMP,SSH_OPTIONS,CONFIG_DIR} override the files; flags override the environment.
Linux x64/arm64 and Windows x64 (MinGW or MSVC via Wine) cross-build in containers; macOS targets
build on a Mac.
Android APKs use `make android` with the Android SDK/NDK.

Examples:
  tools/deploy.sh config
  tools/deploy.sh update -m steamdeck
  tools/deploy.sh update --env deploy/.env.steamdeck
  tools/deploy.sh run -- --headless --frames 120 --mute-audio
EOF
}

need_value() {
    (( $2 >= 2 )) || die "$1 requires a value"
}

parse_args() {
    while (( $# )); do
        case "$1" in
            -h | --help)
                usage
                exit 0
                ;;
            build | package | sync | update | config | image | run | debug | profile | benchmark)
                [[ -z $COMMAND ]] || die "multiple commands: $COMMAND and $1"
                COMMAND=$1
                shift
                ;;
            -m | --machine)
                need_value "$1" $#
                CLI_MACHINE=$2
                shift 2
                ;;
            --platform)
                need_value "$1" $#
                CLI_PLATFORM=$2
                shift 2
                ;;
            --host)
                need_value "$1" $#
                CLI_HOST=$2
                shift 2
                ;;
            --dir)
                need_value "$1" $#
                CLI_DIR=$2
                shift 2
                ;;
            --disc)
                need_value "$1" $#
                CLI_DISC=$2
                shift 2
                ;;
            --variant)
                need_value "$1" $#
                CLI_VARIANT=$2
                shift 2
                ;;
            --container)
                need_value "$1" $#
                CLI_CONTAINER=$2
                CLI_CONTAINER_SET=1
                shift 2
                ;;
            --native)
                CLI_NATIVE=1
                shift
                ;;
            --jobs)
                need_value "$1" $#
                CLI_JOBS=$2
                shift 2
                ;;
            --remote-tmp)
                need_value "$1" $#
                CLI_REMOTE_TMP=$2
                shift 2
                ;;
            --config-dir)
                need_value "$1" $#
                CLI_CONFIG_DIR=$2
                shift 2
                ;;
            --env)
                need_value "$1" $#
                CLI_ENV=$2
                shift 2
                ;;
            --ssh-option)
                need_value "$1" $#
                CLI_SSH_OPTIONS+=("$2")
                shift 2
                ;;
            --no-verify)
                CLI_NO_VERIFY=1
                shift
                ;;
            --no-lto)
                export BOF3_DEPLOY_NO_LTO=1
                shift
                ;;
            --symbols)
                export BOF3_DEPLOY_SYMBOLS=1
                shift
                ;;
            --no-disc)
                CLI_NO_DISC=1
                shift
                ;;
            --batch)
                CLI_BATCH=1
                shift
                ;;
            --gdb-cmd)
                need_value "$1" $#
                CLI_GDB_CMDS+=("$2")
                shift 2
                ;;
            --mode)
                need_value "$1" $#
                [[ $2 == headless || $2 == offscreen ]] || die "--mode must be headless or offscreen"
                CLI_MODE=$2
                shift 2
                ;;
            --frames)
                need_value "$1" $#
                CLI_FRAMES=$2
                shift 2
                ;;
            --scenario)
                need_value "$1" $#
                CLI_SCENARIOS+=("$2")
                shift 2
                ;;
            --baseline)
                need_value "$1" $#
                CLI_BASELINE=$2
                shift 2
                ;;
            --fail-regression)
                need_value "$1" $#
                CLI_FAIL_REGRESSION=$2
                shift 2
                ;;
            --out)
                need_value "$1" $#
                CLI_OUT=$2
                shift 2
                ;;
            --)
                shift
                GAME_ARGS=("$@")
                break
                ;;
            -*)
                die "unknown option: $1"
                ;;
            *)
                die "unexpected argument: $1 (put game arguments after --)"
                ;;
        esac
    done
    [[ -n $COMMAND ]] || {
        usage >&2
        exit 2
    }
}

run_command() {
    case "$COMMAND" in
        config) cmd_config ;;
        image) cmd_image ;;
        build) build_variant "$(effective_variant build)" ;;
        package) package_variant "$(effective_variant package)" ;;
        sync) sync_variant "$(effective_variant sync)" "" "$(( CLI_NO_VERIFY ? 0 : 1 ))" ;;
        update)
            require_linux_platform
            require_host
            require_remote_dir
            local variant
            variant=$(effective_variant update)
            package_variant "$variant"
            sync_variant "$variant" "$PACKAGED_ARCHIVE" 0
            ;;
        run) cmd_run ;;
        debug) cmd_debug ;;
        profile) cmd_profile ;;
        benchmark) cmd_benchmark ;;
    esac
}

main() {
    parse_args "$@"
    load_config
    trap cleanup EXIT
    run_command
}

main "$@"
