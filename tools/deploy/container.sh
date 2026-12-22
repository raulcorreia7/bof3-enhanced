# shellcheck shell=bash
# Docker build environment helpers.

build_image() {
    local force=${1:-0} dockerfile
    dockerfile=$(dockerfile_path)
    local -a args=(build -t "$CONTAINER" -f "$dockerfile")
    if (( force )); then
        args+=(--pull --no-cache)
    else
        args+=(--pull)
    fi
    DOCKER_BUILDKIT=1 docker "${args[@]}" "$SCRIPT_DIR"
}

ensure_container() {
    [[ -n $CONTAINER ]] || return 0
    command -v docker >/dev/null 2>&1 ||
        die "docker is required for container builds (install it or pass --native)"
    docker version --format '{{.Server.Version}}' >/dev/null 2>&1 ||
        die "Docker daemon is not available (start it or pass --native)"
    if docker image inspect "$CONTAINER" >/dev/null 2>&1; then
        return 0
    fi
    [[ $CONTAINER == "$DEFAULT_CONTAINER" || $CONTAINER == "$DEFAULT_MSVC_CONTAINER" ]] ||
        die "Docker image not found: $CONTAINER"
    local dockerfile
    dockerfile=$(dockerfile_path)
    [[ -f $dockerfile ]] || die "missing container recipe: $dockerfile"
    printf 'Building Docker image %s from %s...\n' "$CONTAINER" "$(display_path "$dockerfile")"
    build_image 0
}

cmd_image() {
    [[ -n $CONTAINER ]] || die "container image builds are disabled by --native/none"
    command -v docker >/dev/null 2>&1 || die "docker is required to build the container image"
    docker version --format '{{.Server.Version}}' >/dev/null 2>&1 ||
        die "Docker daemon is not available"
    local dockerfile
    dockerfile=$(dockerfile_path)
    [[ -f $dockerfile ]] || die "missing container recipe: $dockerfile"
    printf 'Refreshing Docker image %s (latest base and packages)...\n' "$CONTAINER"
    build_image 1
}

container_exec() {
    ensure_container
    local epoch="${SOURCE_DATE_EPOCH:-}"
    if [[ -z $epoch ]] && git -C "$REPO_ROOT" rev-parse --verify HEAD >/dev/null 2>&1; then
        epoch="$(git -C "$REPO_ROOT" log -1 --format=%ct)"
    fi
    local -a args=(
        run --rm
        --user "$(id -u):$(id -g)"
        -e HOME=/tmp/home
        -e CCACHE_DIR=/ccache
        -e LANG=C.UTF-8
    )
    [[ -n $epoch ]] && args+=(-e "SOURCE_DATE_EPOCH=$epoch")
    args+=(-v bof3-ccache:/ccache -v "$REPO_ROOT:/src" -w /src "$CONTAINER")
    docker "${args[@]}" "$@"
}

run_docker() {
    local script=$1 full_script
    # shellcheck disable=SC2016
    printf -v full_script 'mkdir -p "$HOME"\n%s' "$script"
    container_exec bash -eu -o pipefail -c "$full_script"
}

run_docker_capture() {
    local script=$1 full_script
    # shellcheck disable=SC2016
    printf -v full_script 'mkdir -p "$HOME"\n%s' "$script"
    container_exec bash -eu -o pipefail -c "$full_script"
}
