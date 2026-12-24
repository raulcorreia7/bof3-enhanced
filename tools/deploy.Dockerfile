# syntax=docker/dockerfile:1
# Shell setup for the persistent build/package/verify container.
# Ubuntu 24.04 is the newest Ubuntu baseline that runs on SteamOS (glibc 2.41): 26.04 ships glibc 2.43 and 26.10 ships glibc 2.44.
# Packages stay at the latest 24.04 updates; `tools/deploy.sh image` pulls the latest base.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8 CC=gcc-14 CXX=g++-14 \
    CCACHE_DIR=/ccache \
    CCACHE_COMPRESS=1 \
    CCACHE_COMPRESSLEVEL=1 \
    CCACHE_NOHASHDIR=1 \
    CCACHE_SLOPPINESS=time_macros,include_file_mtime \
    CCACHE_MAXSIZE=10G \
    CMAKE_C_COMPILER_LAUNCHER=ccache \
    CMAKE_CXX_COMPILER_LAUNCHER=ccache
RUN dpkg --add-architecture arm64 \
    && rm -f /etc/apt/sources.list.d/ubuntu.sources \
    && printf '%s\n' \
      'Types: deb' \
      'URIs: http://archive.ubuntu.com/ubuntu' \
      'Suites: noble noble-updates noble-backports' \
      'Components: main restricted universe multiverse' \
      'Architectures: amd64' \
      '' \
      'Types: deb' \
      'URIs: http://security.ubuntu.com/ubuntu' \
      'Suites: noble-security' \
      'Components: main restricted universe multiverse' \
      'Architectures: amd64' \
      '' \
      'Types: deb' \
      'URIs: http://ports.ubuntu.com/ubuntu-ports' \
      'Suites: noble noble-updates noble-backports' \
      'Components: main restricted universe multiverse' \
      'Architectures: arm64' \
      '' \
      'Types: deb' \
      'URIs: http://ports.ubuntu.com/ubuntu-ports' \
      'Suites: noble-security' \
      'Components: main restricted universe multiverse' \
      'Architectures: arm64' \
      > /etc/apt/sources.list.d/ubuntu.sources
RUN --mount=type=cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,target=/var/lib/apt/lists,sharing=locked \
    rm -f /etc/apt/apt.conf.d/docker-clean \
    && printf 'Binary::apt::APT::Keep-Downloaded-Packages "true";\n' > /etc/apt/apt.conf.d/keep-cache \
    && apt-get update && apt-get install -y --no-install-recommends \
    build-essential gcc-14 g++-14 ca-certificates ccache cmake diffutils git lld mold ninja-build pkg-config \
    python3 python3-yaml unzip zlib1g-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev \
    libxss-dev libxtst-dev libasound2-dev libpipewire-0.3-dev libpulse-dev \
    libwayland-dev libxkbcommon-dev wayland-protocols \
    mesa-vulkan-drivers libvulkan1 \
    gcc-aarch64-linux-gnu g++-aarch64-linux-gnu \
    zlib1g-dev:arm64 libasound2-dev:arm64 libx11-dev:arm64 libxext-dev:arm64 \
    libxrandr-dev:arm64 libxcursor-dev:arm64 libxi-dev:arm64 libxfixes-dev:arm64 \
    libxss-dev:arm64 libxtst-dev:arm64 libxrender-dev:arm64 \
    gcc-mingw-w64-x86-64 g++-mingw-w64-x86-64 libz-mingw-w64-dev \
    wine64 \
    && mkdir -p /ccache \
    && chmod 1777 /ccache
