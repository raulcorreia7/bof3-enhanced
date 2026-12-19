# shellcheck shell=bash
# Settings, configuration files, and shared path/quoting helpers.

DEFAULT_CONTAINER="bof3-deploy:ubuntu24.04"
DEFAULT_MSVC_CONTAINER="bof3-deploy:msvc-wine"
SSH_BASE_OPTIONS=(
    -o BatchMode=yes
    -o ConnectTimeout=10
    -o ServerAliveInterval=10
    -o ServerAliveCountMax=3
)

# Resolved settings.
COMMAND=""
PLATFORM=""
MACHINE=""
HOST=""
REMOTE_DIR=""
REMOTE_BIN=""
DISC=""
VARIANT=""
CONTAINER=""
JOBS=""
REMOTE_TMP=""
SSH_OPTIONS=()
SSH_ARGS=()
SSH_RSYNC_CMD=""
CONFIG_DIR=""
CONFIG_DEFAULT_FILE=""
CONFIG_MACHINE_FILE=""
BUILD_DIR=""
PACKAGED_ARCHIVE=""
CLEANUP_REMOTE_TMP=""

# Command-line values applied after the config files and environment.
CLI_PLATFORM=""
CLI_MACHINE=""
CLI_HOST=""
CLI_DIR=""
CLI_DISC=""
CLI_VARIANT=""
CLI_CONTAINER=""
CLI_CONTAINER_SET=0
CLI_NATIVE=0
CLI_JOBS=""
CLI_REMOTE_TMP=""
CLI_CONFIG_DIR=""
CLI_ENV=""
CLI_SSH_OPTIONS=()
CLI_NO_VERIFY=0
CLI_NO_DISC=0
CLI_BATCH=0
CLI_GDB_CMDS=()
CLI_MODE="headless"
CLI_FRAMES=""
CLI_SCENARIOS=()
CLI_BASELINE=""
CLI_FAIL_REGRESSION=""
CLI_OUT=""
GAME_ARGS=()

die() {
    printf 'deploy: %s\n' "$*" >&2
    exit 2
}

shq() {
    local text=$1
    printf "'%s'" "${text//\'/\'\\\'\'}"
}

quote_command() {
    local arg out=""
    for arg in "$@"; do
        out+="${out:+ }$(shq "$arg")"
    done
    printf '%s' "$out"
}

display_path() {
    local path=$1
    if [[ $path == "$REPO_ROOT"/* ]]; then
        printf '%s' "${path#"$REPO_ROOT"/}"
    else
        printf '%s' "$path"
    fi
}

resolve_path() {
    local path=${1:-$2}
    [[ $path == /* ]] || path="$PWD/$path"
    printf '%s\n' "$path"
}

preset_for() {
    case "$1" in
        debug) printf 'linux-x64\n' ;;
        release) printf 'linux-x64-release\n' ;;
        *) die "unknown variant: $1" ;;
    esac
}

platform_archive_suffix() {
    case "$1" in
        linux-x64) printf 'linux-x64.tar.gz\n' ;;
        linux-arm64) printf 'linux-arm64.tar.gz\n' ;;
        windows-x64 | windows-x64-msvc) printf 'windows-x64.zip\n' ;;
        macos-x64) printf 'macos-x64.tar.gz\n' ;;
        macos-arm64) printf 'macos-arm64.tar.gz\n' ;;
        *) die "unknown platform: $1" ;;
    esac
}

platform_preset() {
    local variant=$1
    case "$PLATFORM" in
        linux-x64) preset_for "$variant" ;;
        linux-arm64) printf 'linux-arm64-release\n' ;;
        windows-x64) printf 'windows-x64-mingw\n' ;;
        windows-x64-msvc)
            if [[ $variant == release ]]; then
                printf 'windows-x64-msvc-release\n'
            else
                printf 'windows-x64-msvc\n'
            fi
            ;;
        macos-x64) printf 'macos-x64\n' ;;
        macos-arm64) printf 'macos-arm64\n' ;;
        *) die "unknown platform: $PLATFORM" ;;
    esac
}

platform_uses_container() {
    [[ -n $CONTAINER ]] || return 1
    case "$PLATFORM" in
        linux-x64) return 0 ;;
        linux-arm64)
            [[ $(uname -s) == Linux && ($(uname -m) == aarch64 || $(uname -m) == arm64) ]] &&
                return 1
            return 0
            ;;
        windows-x64 | windows-x64-msvc)
            [[ $(uname -s) == MINGW* || $(uname -s) == MSYS* || $(uname -s) == CYGWIN* ]] &&
                return 1
            return 0
            ;;
        macos-*) return 1 ;;
        *) return 1 ;;
    esac
}

dockerfile_path() {
    if [[ $PLATFORM == windows-x64-msvc ]]; then
        printf '%s/deploy.Msvc.Dockerfile\n' "$SCRIPT_DIR"
    else
        printf '%s/deploy.Dockerfile\n' "$SCRIPT_DIR"
    fi
}

platform_is_linux() {
    [[ $PLATFORM == linux-x64 || $PLATFORM == linux-arm64 ]]
}

effective_variant() {
    local command=$1
    if [[ -n $VARIANT ]]; then
        printf '%s\n' "$VARIANT"
    elif [[ $command == benchmark ]]; then
        printf 'release\n'
    else
        printf 'debug\n'
    fi
}

build_dir() {
    local variant=$1 name
    if [[ $PLATFORM == linux-x64 ]]; then
        name=$(preset_for "$variant")
    else
        name="$PLATFORM-$variant"
    fi
    if platform_uses_container; then
        name="container-$name"
    fi
    printf '%s/build/%s\n' "$REPO_ROOT" "$name"
}

git_commit() {
    if git -C "$REPO_ROOT" rev-parse --verify HEAD >/dev/null 2>&1; then
        git -C "$REPO_ROOT" rev-parse --verify HEAD
    fi
}

archive_in_build() {
    local dist="$1/dist" version suffix latest
    [[ -n ${PLATFORM:-} ]] || PLATFORM="linux-x64"
    suffix=$(platform_archive_suffix "$PLATFORM")
    version=$(sed -n 's/^project(bof3-port VERSION \([0-9.]*\).*/\1/p' "$REPO_ROOT/CMakeLists.txt")
    if [[ -n $version && -f "$dist/bof3-enhanced-$version-$suffix" ]]; then
        printf '%s\n' "$dist/bof3-enhanced-$version-$suffix"
        return 0
    fi
    latest=$(find "$dist" -maxdepth 1 -type f -name "bof3-enhanced-*-$suffix" \
        -printf '%T@ %p\n' 2>/dev/null | LC_ALL=C sort -nr | head -n 1 | cut -d' ' -f2- || true)
    [[ -n $latest ]] || return 1
    printf '%s\n' "$latest"
}

find_archive() {
    local archive
    archive=$(archive_in_build "$1") ||
        die "no packaged archive in $1/dist; run 'tools/deploy.sh package' first"
    printf '%s\n' "$archive"
}

normalize_ssh_options() {
    if ! declare -p SSH_OPTIONS >/dev/null 2>&1; then
        SSH_OPTIONS=()
    elif [[ $(declare -p SSH_OPTIONS) == "declare -- "* ]]; then
        local raw=$SSH_OPTIONS
        unset SSH_OPTIONS
        SSH_OPTIONS=()
        [[ -n $raw ]] && read -r -a SSH_OPTIONS <<<"$raw"
    fi
}

load_config() {
    [[ -n $CLI_ENV && -n $CLI_MACHINE ]] && die "cannot combine --env with --machine"
    CONFIG_DIR="${CLI_CONFIG_DIR:-${DEPLOY_CONFIG_DIR:-$REPO_ROOT/deploy}}"
    DEFAULT_MACHINE=""
    PLATFORM="linux-x64"
    HOST=""
    REMOTE_DIR=""
    DISC=""
    VARIANT=""
    CONTAINER="auto"
    JOBS=$(nproc 2>/dev/null || printf '4')
    REMOTE_TMP="/tmp"
    SSH_OPTIONS=()

    local env_file=""
    if [[ -n $CLI_ENV ]]; then
        env_file=$CLI_ENV
    elif [[ -z $CLI_MACHINE && -n ${DEPLOY_ENV:-} ]]; then
        env_file=$DEPLOY_ENV
    fi

    CONFIG_DEFAULT_FILE=""
    CONFIG_MACHINE_FILE=""
    if [[ -n $env_file ]]; then
        env_file=$(resolve_path "$env_file" "")
        [[ -r $env_file ]] || die "env config not found: $env_file"
        CONFIG_MACHINE_FILE=$env_file
        local base
        base=$(basename -- "$env_file")
        case "$base" in
            .env.*) MACHINE=${base#.env.} ;;
            *.env) MACHINE=${base%.env} ;;
            *) MACHINE=$base ;;
        esac
        unset SSH_OPTIONS
        # shellcheck source=/dev/null
        source "$CONFIG_MACHINE_FILE"
        normalize_ssh_options
    else
        local -a saved_ssh_options=()
        CONFIG_DEFAULT_FILE="$CONFIG_DIR/.env"
        if [[ -r $CONFIG_DEFAULT_FILE ]]; then
            unset SSH_OPTIONS
            # shellcheck source=/dev/null
            source "$CONFIG_DEFAULT_FILE"
            normalize_ssh_options
            saved_ssh_options=("${SSH_OPTIONS[@]}")
        fi

        MACHINE=${CLI_MACHINE:-${DEPLOY_MACHINE:-${DEFAULT_MACHINE:-}}}
        if [[ -n $MACHINE ]]; then
            CONFIG_MACHINE_FILE="$CONFIG_DIR/.env.$MACHINE"
            [[ -r $CONFIG_MACHINE_FILE ]] || die "machine config not found: $CONFIG_MACHINE_FILE"
            unset SSH_OPTIONS
            # shellcheck source=/dev/null
            source "$CONFIG_MACHINE_FILE"
            if declare -p SSH_OPTIONS >/dev/null 2>&1; then
                normalize_ssh_options
            else
                SSH_OPTIONS=("${saved_ssh_options[@]}")
            fi
        fi
    fi

    [[ -n ${DEPLOY_PLATFORM:-} ]] && PLATFORM=$DEPLOY_PLATFORM
    [[ -n ${DEPLOY_HOST:-} ]] && HOST=$DEPLOY_HOST
    [[ -n ${DEPLOY_DIR:-} ]] && REMOTE_DIR=$DEPLOY_DIR
    [[ -n ${DEPLOY_DISC:-} ]] && DISC=$DEPLOY_DISC
    [[ -n ${DEPLOY_VARIANT:-} ]] && VARIANT=$DEPLOY_VARIANT
    [[ -n ${DEPLOY_CONTAINER:-} ]] && CONTAINER=$DEPLOY_CONTAINER
    [[ -n ${DEPLOY_JOBS:-} ]] && JOBS=$DEPLOY_JOBS
    [[ -n ${DEPLOY_REMOTE_TMP:-} ]] && REMOTE_TMP=$DEPLOY_REMOTE_TMP
    if [[ -n ${DEPLOY_SSH_OPTIONS:-} ]]; then
        read -r -a SSH_OPTIONS <<<"$DEPLOY_SSH_OPTIONS"
    fi

    [[ -n $CLI_PLATFORM ]] && PLATFORM=$CLI_PLATFORM
    [[ -n $CLI_HOST ]] && HOST=$CLI_HOST
    [[ -n $CLI_DIR ]] && REMOTE_DIR=$CLI_DIR
    [[ -n $CLI_DISC ]] && DISC=$CLI_DISC
    [[ -n $CLI_VARIANT ]] && VARIANT=$CLI_VARIANT
    (( CLI_CONTAINER_SET )) && CONTAINER=$CLI_CONTAINER
    (( CLI_NATIVE )) && CONTAINER=""
    [[ -n $CLI_JOBS ]] && JOBS=$CLI_JOBS
    [[ -n $CLI_REMOTE_TMP ]] && REMOTE_TMP=$CLI_REMOTE_TMP
    (( ${#CLI_SSH_OPTIONS[@]} )) && SSH_OPTIONS+=("${CLI_SSH_OPTIONS[@]}")

    if [[ $CONTAINER == auto ]]; then
        if [[ $PLATFORM == windows-x64-msvc ]]; then
            CONTAINER=$DEFAULT_MSVC_CONTAINER
        else
            CONTAINER=$DEFAULT_CONTAINER
        fi
    fi
    case "${CONTAINER,,}" in
        "" | none | native) CONTAINER="" ;;
    esac
    [[ $JOBS =~ ^[1-9][0-9]*$ ]] || die "JOBS must be a positive integer, got '$JOBS'"
    [[ -z $VARIANT || $VARIANT == debug || $VARIANT == release ]] ||
        die "VARIANT must be debug or release, got '$VARIANT'"
    case "$PLATFORM" in
        linux-x64 | linux-arm64 | windows-x64 | windows-x64-msvc | macos-x64 | macos-arm64) ;;
        *) die "unknown platform '$PLATFORM' (want linux-x64, linux-arm64, windows-x64, windows-x64-msvc, macos-x64 or macos-arm64)" ;;
    esac
    [[ $REMOTE_TMP == /* ]] || die "REMOTE_TMP must be an absolute path, got '$REMOTE_TMP'"
    [[ -z $CLI_FRAMES || $CLI_FRAMES =~ ^[1-9][0-9]*$ ]] ||
        die "--frames must be a positive integer, got '$CLI_FRAMES'"
    [[ -z $CLI_FAIL_REGRESSION || $CLI_FAIL_REGRESSION =~ ^[0-9]+([.][0-9]+)?$ ]] ||
        die "--fail-regression must be a non-negative number, got '$CLI_FAIL_REGRESSION'"

    SSH_ARGS=("${SSH_BASE_OPTIONS[@]}" "${SSH_OPTIONS[@]}")
    SSH_RSYNC_CMD=$(quote_command ssh "${SSH_ARGS[@]}")
}
