# shellcheck shell=bash
# Sync, run, debug and config commands.

warn_release_symbols() {
    if [[ $1 == release ]]; then
        printf 'deploy: warning: release packages are stripped; use --variant debug for symbols\n' >&2
    fi
}

sync_variant() {
    local variant=$1 archive=${2:-} verify=${3:-1}
    require_linux_platform
    require_host
    require_remote_dir
    if [[ -z $archive ]]; then
        archive=$(find_archive "$(build_dir "$variant")")
    fi
    [[ -f $archive ]] || die "package archive not found: $archive"
    (( verify )) && verify_archive "$archive"

    local remote_tmp upload stage dest output version size script
    remote_tmp=$(remote_mktemp)
    CLEANUP_REMOTE_TMP=$remote_tmp
    upload="$remote_tmp/package.tar.gz"
    stage="$remote_tmp/stage"
    dest="${REMOTE_DIR%/}/"
    size=$(du -h "$archive" | cut -f1)
    printf 'Uploading %s (%s) to %s...\n' "$(basename "$archive")" "$size" "$HOST"
    rsync_upload "$archive" "$upload" || die "upload to $HOST failed"
    script=$(printf '%s\n' \
        "mkdir -p -- $(shq "$REMOTE_DIR") $(shq "$stage")" \
        "tar --strip-components=1 -xzf $(shq "$upload") -C $(shq "$stage")" \
        "rsync -ac -- $(shq "$stage/") $(shq "$dest")" \
        "$(quote_command "$REMOTE_BIN" --version)")
    if ! output=$(ssh_capture "$script"); then
        die "remote sync failed on $HOST"
    fi
    version=$(printf '%s\n' "$output" | awk 'NF { line = $0 } END { print line }')
    printf 'Synced %s to %s:%s (%s)\n' "$variant" "$HOST" "$REMOTE_DIR" "$(basename "$archive")"
    printf 'Remote binary reports: %s\n' "${version:-no version output}"
    cleanup_remote_tmp
}

cmd_run() {
    require_linux_platform
    require_host
    require_remote_dir
    local disc=""
    if (( CLI_NO_DISC == 0 )); then
        require_disc
        disc=$DISC
    fi
    local remote_tmp
    remote_tmp=$(remote_mktemp)
    CLEANUP_REMOTE_TMP=$remote_tmp
    local -a run_cmd=("$REMOTE_BIN")
    [[ -n $disc ]] && run_cmd+=(--disc "$disc")
    run_cmd+=("${GAME_ARGS[@]}")
    local script
    script="cd $(shq "$remote_tmp")"$'\n'
    script+="$(remote_checks "$disc")"$'\n'
    script+="$(quote_command "${run_cmd[@]}")"
    local tty=""
    if [[ -t 0 && -t 1 ]]; then
        tty="tty"
    fi
    ssh_exec "$script" "$tty"
    cleanup_remote_tmp
}

cmd_debug() {
    require_linux_platform
    local variant
    variant=$(effective_variant debug)
    warn_release_symbols "$variant"
    require_host
    require_remote_dir
    local disc=""
    if (( CLI_NO_DISC == 0 )); then
        require_disc
        disc=$DISC
    fi
    local remote_tmp
    remote_tmp=$(remote_mktemp)
    CLEANUP_REMOTE_TMP=$remote_tmp
    local -a gdb=(gdb)
    (( CLI_BATCH )) && gdb+=(-batch)
    if (( CLI_BATCH )) && (( ${#CLI_GDB_CMDS[@]} == 0 )); then
        gdb+=(-ex run)
    fi
    local command
    for command in "${CLI_GDB_CMDS[@]}"; do
        gdb+=(-ex "$command")
    done
    gdb+=(--args "$REMOTE_BIN")
    [[ -n $disc ]] && gdb+=(--disc "$disc")
    gdb+=("${GAME_ARGS[@]}")
    local script
    script="cd $(shq "$remote_tmp")"$'\n'
    script+="$(remote_checks "$disc")"$'\n'
    script+="$(quote_command "${gdb[@]}")"
    local tty="" rc=0
    if (( CLI_BATCH == 0 )) && [[ -t 0 && -t 1 ]]; then
        tty="tty"
    fi
    ssh_exec "$script" "$tty" || rc=$?
    if (( rc != 0 )); then
        printf 'deploy: remote gdb exited with status %d\n' "$rc" >&2
    fi
    cleanup_remote_tmp
    return "$rc"
}

cmd_config() {
    local ssh_text="(none)"
    if (( ${#SSH_OPTIONS[@]} )); then
        ssh_text=$(quote_command "${SSH_OPTIONS[@]}")
    fi
    local machine_state=""
    if [[ -n $CONFIG_MACHINE_FILE ]]; then
        machine_state="($CONFIG_MACHINE_FILE)"
    fi
    local container_text="(native)"
    if platform_uses_container; then
        container_text=$CONTAINER
    fi
    local variant_text="debug (benchmark defaults to release)"
    [[ -n $VARIANT ]] && variant_text=$VARIANT
    printf 'config: %s\n' "$CONFIG_DIR"
    if [[ -n $CONFIG_DEFAULT_FILE ]]; then
        local defaults_state="not found"
        [[ -r $CONFIG_DEFAULT_FILE ]] && defaults_state="found"
        printf 'defaults: %s (%s)\n' "$CONFIG_DEFAULT_FILE" "$defaults_state"
    fi
    printf 'platform: %s\n' "$PLATFORM"
    printf 'machine: %s %s\n' "${MACHINE:-(default)}" "${machine_state:-}"
    printf 'host: %s\n' "${HOST:-(unset)}"
    printf 'dir: %s\n' "${REMOTE_DIR:-(unset)}"
    printf 'disc: %s\n' "${DISC:-(unset)}"
    printf 'variant: %s\n' "$variant_text"
    printf 'container: %s\n' "$container_text"
    printf 'jobs: %s\n' "$JOBS"
    printf 'remote_tmp: %s\n' "$REMOTE_TMP"
    printf 'ssh_options: %s\n' "$ssh_text"

    local variant build archive
    for variant in debug release; do
        build=$(build_dir "$variant")
        if archive=$(archive_in_build "$build"); then
            printf '%s: build=%s archive=%s\n' \
                "$variant" "$(display_path "$build")" "$(display_path "$archive")"
        else
            printf '%s: build=%s archive=(not packaged)\n' \
                "$variant" "$(display_path "$build")"
        fi
    done
}
