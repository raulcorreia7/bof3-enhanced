# shellcheck shell=bash
# Remote perf profiling and benchmark commands.

cmd_profile() {
    require_linux_platform
    local variant
    variant=$(effective_variant profile)
    warn_release_symbols "$variant"
    require_host
    require_remote_dir
    require_disc
    local frames=${CLI_FRAMES:-2400}
    local out
    out=$(resolve_path "$CLI_OUT" "$REPO_ROOT/build/remote/profile/${MACHINE:-default}/$variant")
    local mode_flag="--headless"
    [[ $CLI_MODE == offscreen ]] && mode_flag="--offscreen"
    local remote_tmp
    remote_tmp=$(remote_mktemp)
    CLEANUP_REMOTE_TMP=$remote_tmp
    local -a perf_cmd=(
        perf record
        -o "$remote_tmp/perf.data"
        -g --call-graph fp --
        "$REMOTE_BIN" --disc "$DISC" "$mode_flag"
        --frames "$frames" --fast-cd-load --mute-audio
        --report "$remote_tmp/engine-report.json"
        --out "$remote_tmp/run"
    )
    perf_cmd+=("${GAME_ARGS[@]}")
    local script
    script="cd $(shq "$remote_tmp")"$'\n'
    script+="$(remote_checks "$DISC")"$'\n'
    script+=$'if ! command -v perf >/dev/null 2>&1; then\n'
    script+=$'    echo "deploy: perf not found on remote host" >&2\n'
    script+=$'    exit 2\nfi\n'
    script+="mkdir -p $(shq "$remote_tmp/run")"$'\n'
    script+=$'rc=0\n'
    script+="$(quote_command "${perf_cmd[@]}") > $(shq "$remote_tmp/run.log") 2>&1 || rc=\$?"$'\n'
    script+=$'if (( rc != 0 )); then\n'
    script+=$'    echo "deploy: profile run failed (exit $rc)" >&2\n'
    script+="    tail -n 40 $(shq "$remote_tmp/run.log") >&2 || true"$'\n'
    script+=$'    exit "$rc"\nfi\n'
    script+=$'rc=0\n'
    script+="$(quote_command perf report --stdio --no-children -i "$remote_tmp/perf.data")"
    script+=" > $(shq "$remote_tmp/perf-report.txt") 2>> $(shq "$remote_tmp/run.log") || rc=\$?"$'\n'
    script+=$'if (( rc != 0 )); then\n'
    script+=$'    echo "deploy: perf report failed" >&2\n'
    script+="    tail -n 40 $(shq "$remote_tmp/run.log") >&2 || true"$'\n'
    script+=$'    exit "$rc"\nfi\n'
    printf 'Profiling %s on %s (%s)...\n' "$variant" "$HOST" "$CLI_MODE"
    ssh_exec "$script"
    mkdir -p "$out"
    rsync_download "$remote_tmp/" "$out/" || die "could not fetch profile results to $out"
    cleanup_remote_tmp
    printf 'Profile saved to %s\n' "$(display_path "$out")"
    local report="$out/perf-report.txt"
    if [[ -f $report ]]; then
        head -n 25 "$report" || true
        local extra
        extra=$(tail -n +26 "$report" | wc -l | tr -d ' ')
        if (( extra > 0 )); then
            printf '... (%s more lines in %s)\n' "$extra" "$(display_path "$report")"
        fi
    fi
}

cmd_benchmark() {
    require_linux_platform
    local variant
    variant=$(effective_variant benchmark)
    require_host
    require_remote_dir
    require_disc
    local baseline=""
    if [[ -n $CLI_BASELINE ]]; then
        baseline=$(resolve_path "$CLI_BASELINE" "")
        [[ -f $baseline ]] || die "baseline summary not found: $baseline"
    fi
    local out
    out=$(resolve_path "$CLI_OUT" "$REPO_ROOT/build/remote/bench/${MACHINE:-default}/$variant")
    local remote_tmp
    remote_tmp=$(remote_mktemp)
    CLEANUP_REMOTE_TMP=$remote_tmp
    rsync_upload "$SCRIPT_DIR/bench.py" "$remote_tmp/bench.py" ||
        die "could not upload tools/bench.py to $HOST"
    if [[ -n $baseline ]]; then
        rsync_upload "$baseline" "$remote_tmp/baseline.json" ||
            die "could not upload baseline to $HOST"
    fi
    local -a bench=(
        python3 "$remote_tmp/bench.py"
        --binary "$REMOTE_BIN"
        --disc "$DISC"
        --out "$remote_tmp/out"
    )
    [[ -n $CLI_FRAMES ]] && bench+=(--frames "$CLI_FRAMES")
    local scenario
    for scenario in "${CLI_SCENARIOS[@]}"; do
        bench+=(--scenario "$scenario")
    done
    [[ -n $baseline ]] && bench+=(--baseline "$remote_tmp/baseline.json")
    [[ -n $CLI_FAIL_REGRESSION ]] && bench+=(--fail-regression "$CLI_FAIL_REGRESSION")
    if (( ${#GAME_ARGS[@]} )); then
        bench+=(-- "${GAME_ARGS[@]}")
    fi
    local script
    script="$(remote_checks "$DISC")"$'\n'
    script+="$(quote_command "${bench[@]}")"
    printf 'Running benchmark on %s (%s)...\n' "$HOST" "$variant"
    local rc=0 fetch_rc=0
    ssh_exec "$script" || rc=$?
    mkdir -p "$(dirname -- "$out")"
    rsync_download "$remote_tmp/out/" "$out/" || fetch_rc=$?
    if (( rc == 0 && fetch_rc != 0 )); then
        die "could not fetch benchmark results to $out"
    fi
    if (( fetch_rc == 0 )); then
        printf 'Saved benchmark results to %s\n' "$(display_path "$out")"
    elif (( rc != 0 )); then
        printf 'deploy: benchmark failed before producing results\n' >&2
    fi
    cleanup_remote_tmp
    return "$rc"
}
