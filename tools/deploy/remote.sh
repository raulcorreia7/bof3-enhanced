# shellcheck shell=bash
# SSH, rsync and remote temporary directory helpers.

cleanup_remote_tmp() {
    [[ -n $CLEANUP_REMOTE_TMP ]] || return 0
    local path=$CLEANUP_REMOTE_TMP
    CLEANUP_REMOTE_TMP=""
    if ! ssh "${SSH_ARGS[@]}" "$HOST" "rm -rf -- $(shq "$path")" >/dev/null 2>&1; then
        printf 'deploy: warning: could not remove remote temp %s\n' "$path" >&2
    fi
}

cleanup() {
    local rc=$?
    cleanup_remote_tmp || true
    exit "$rc"
}

ssh_exec() {
    local script=$1 tty=${2:-}
    local cmd
    cmd="bash -eu -o pipefail -c $(shq "$script")"
    if [[ $tty == tty ]]; then
        ssh -t "${SSH_ARGS[@]}" "$HOST" "$cmd"
    else
        ssh "${SSH_ARGS[@]}" "$HOST" "$cmd"
    fi
}

ssh_capture() {
    local script=$1 output
    local cmd
    cmd="bash -eu -o pipefail -c $(shq "$script")"
    if ! output=$(ssh "${SSH_ARGS[@]}" "$HOST" "$cmd" 2>&1); then
        [[ -n $output ]] && printf '%s\n' "$output" >&2
        return 1
    fi
    [[ -n $output ]] && printf '%s\n' "$output"
    return 0
}

require_linux_platform() {
    platform_is_linux || die "remote commands require a Linux platform (got '$PLATFORM')"
}

require_host() {
    [[ -n $HOST ]] || die "remote host is not configured (use --host, DEPLOY_HOST or HOST)"
}

require_remote_dir() {
    [[ -n $REMOTE_DIR ]] || die "remote directory is not configured (use --dir, DEPLOY_DIR or REMOTE_DIR)"
    [[ $REMOTE_DIR == /* ]] || die "remote directory must be absolute, got '$REMOTE_DIR'"
    REMOTE_BIN="${REMOTE_DIR%/}/bof3-enhanced"
}

require_disc() {
    [[ -n $DISC ]] || die "remote disc is not configured (use --disc, DEPLOY_DISC or DISC)"
    [[ $DISC == /* ]] || die "remote disc must be absolute, got '$DISC'"
}

remote_checks() {
    local disc=${1:-}
    printf 'if [[ ! -x %s ]]; then\n' "$(shq "$REMOTE_BIN")"
    printf '    echo %s >&2\n' "$(shq "deploy: remote binary not found: $REMOTE_BIN (run sync first)")"
    printf '    exit 2\n'
    printf 'fi\n'
    if [[ -n $disc ]]; then
        printf 'if [[ ! -e %s ]]; then\n' "$(shq "$disc")"
        printf '    echo %s >&2\n' "$(shq "deploy: remote disc not found: $disc")"
        printf '    exit 2\n'
        printf 'fi\n'
    fi
}

remote_mktemp() {
    local base=${REMOTE_TMP%/}
    [[ -n $base ]] || base="/"
    local template="$base/bof3-deploy.XXXXXX" output
    output=$(ssh_capture "$(quote_command mktemp -d -- "$template")") ||
        die "could not create remote temp directory on $HOST"
    output=$(printf '%s\n' "$output" | awk 'NF { line = $0 } END { print line }')
    [[ $output == /* ]] || die "unexpected remote temp path: ${output:-<empty>}"
    printf '%s\n' "$output"
}

rsync_upload() {
    local local_path=$1 remote_path=$2
    rsync -a --timeout=60 -s -e "$SSH_RSYNC_CMD" "$local_path" "$HOST:$remote_path"
}

rsync_download() {
    local remote_path=$1 local_path=$2
    rsync -a --timeout=60 -s -e "$SSH_RSYNC_CMD" "$HOST:$remote_path" "$local_path"
}
