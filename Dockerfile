# syntax=docker/dockerfile:1
# Multi-stage cross-platform build image for bof3-enhanced using minimal bases and latest compilers.
# Zero retail disc images or copyrighted game data are bundled.
#
# Usage:
#   docker buildx build --target linux-gcc --output type=local,dest=dist/linux-gcc .
#   docker buildx build --target linux-clang --output type=local,dest=dist/linux-clang .
#   docker buildx build --target windows-mingw --output type=local,dest=dist/windows-mingw .
#   docker buildx build --target android --output type=local,dest=dist/android .
#   docker buildx build --target wasm --output type=local,dest=dist/wasm .

ARG ARCH_IMAGE=archlinux:latest
ARG DEBIAN_IMAGE=debian:sid-slim
ARG EMSDK_IMAGE=emscripten/emsdk:7.0.5
ARG ANDROID_NDK_VERSION=r30
ARG BUILD_TARGETS="bof3-enhanced bof3-launcher bof3_game_module"

FROM ${ARCH_IMAGE} AS linux-common
WORKDIR /src
ENV CCACHE_DIR=/var/cache/ccache \
    CCACHE_COMPRESS=1 \
    CCACHE_COMPRESSLEVEL=1 \
    CCACHE_NOHASHDIR=1

RUN --mount=type=cache,id=bof3-pacman-pkg,target=/var/cache/pacman/pkg,sharing=locked \
    pacman -Syu --noconfirm --needed \
      ccache \
      cmake \
      libzip \
      lz4 \
      md4c \
      ninja \
      physfs \
      pkgconf \
      python \
      python-yaml \
      sdl3 \
      vulkan-headers \
    && rm -rf /var/lib/pacman/sync/* /usr/share/doc/* /usr/share/man/*

FROM linux-common AS linux-gcc-build
ARG BUILD_TARGETS
RUN --mount=type=cache,id=bof3-pacman-pkg,target=/var/cache/pacman/pkg,sharing=locked \
    pacman -Sy --noconfirm --needed gcc mold \
    && rm -rf /var/lib/pacman/sync/* /usr/share/doc/* /usr/share/man/*
COPY CMakeLists.txt CMakePresets.json Makefile NOTICE LICENSE README.md /src/
COPY cmake /src/cmake
COPY src /src/src
COPY tests /src/tests
COPY third_party /src/third_party
COPY tools /src/tools
COPY localization /src/localization
COPY steam /src/steam
RUN --mount=type=cache,id=bof3-ccache-linux-gcc,target=/var/cache/ccache \
    g++ --version \
    && cmake --version \
    && cmake --preset linux-x64-release -DBOF3_LINK_POLICY=SYSTEM -DBOF3_CCACHE=ON \
    && cmake --build --preset linux-x64-release --target ${BUILD_TARGETS} \
    && mkdir -p /out \
    && cp -a build/linux-x64-release/bin/. /out/

FROM scratch AS linux-gcc
COPY --from=linux-gcc-build /out/ /

FROM linux-common AS linux-clang-build
ARG BUILD_TARGETS
RUN --mount=type=cache,id=bof3-pacman-pkg,target=/var/cache/pacman/pkg,sharing=locked \
    pacman -Sy --noconfirm --needed clang lld \
    && rm -rf /var/lib/pacman/sync/* /usr/share/doc/* /usr/share/man/*
COPY CMakeLists.txt CMakePresets.json Makefile NOTICE LICENSE README.md /src/
COPY cmake /src/cmake
COPY src /src/src
COPY tests /src/tests
COPY third_party /src/third_party
COPY tools /src/tools
COPY localization /src/localization
COPY steam /src/steam
RUN --mount=type=cache,id=bof3-ccache-linux-clang,target=/var/cache/ccache \
    clang++ --version \
    && cmake --version \
    && cmake --preset linux-x64-clang -DBOF3_LINK_POLICY=SYSTEM -DBOF3_CCACHE=ON \
    && cmake --build --preset linux-x64-clang --target ${BUILD_TARGETS} \
    && mkdir -p /out \
    && cp -a build/linux-x64-clang/bin/. /out/

FROM scratch AS linux-clang
COPY --from=linux-clang-build /out/ /

FROM ${DEBIAN_IMAGE} AS debian-common
WORKDIR /src
ENV CCACHE_DIR=/var/cache/ccache \
    CCACHE_COMPRESS=1 \
    CCACHE_COMPRESSLEVEL=1 \
    CCACHE_NOHASHDIR=1 \
    DEBIAN_FRONTEND=noninteractive
RUN --mount=type=cache,id=bof3-debian-apt-cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,id=bof3-debian-apt-lists,target=/var/lib/apt/lists,sharing=locked \
    rm -f /etc/apt/apt.conf.d/docker-clean \
    && apt-get update \
    && apt-get install -y --no-install-recommends \
      ca-certificates \
      ccache \
      cmake \
      ninja-build \
      python3 \
      python3-yaml

FROM debian-common AS windows-mingw-build
ARG BUILD_TARGETS
RUN --mount=type=cache,id=bof3-mingw-apt-cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,id=bof3-mingw-apt-lists,target=/var/lib/apt/lists,sharing=locked \
    apt-get update \
    && apt-get install -y --no-install-recommends \
      g++-mingw-w64-x86-64 \
      libz-mingw-w64-dev
COPY CMakeLists.txt CMakePresets.json Makefile NOTICE LICENSE README.md /src/
COPY cmake /src/cmake
COPY src /src/src
COPY third_party /src/third_party
COPY tools /src/tools
COPY localization /src/localization
COPY steam /src/steam
RUN --mount=type=cache,id=bof3-ccache-windows-mingw,target=/var/cache/ccache \
    x86_64-w64-mingw32-g++ --version \
    && cmake -S . -B build/mingw -G Ninja \
      -DCMAKE_SYSTEM_NAME=Windows \
      -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
      -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc \
      -DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-g++ \
      -DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres \
      -DCMAKE_FIND_ROOT_PATH=/usr/x86_64-w64-mingw32 \
      -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER \
      -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY \
      -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
      -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY \
      -DBOF3_GAME=ON \
      -DBOF3_PK4=ON \
      -DCMAKE_BUILD_TYPE=Release \
      -DBOF3_CCACHE=ON \
    && cmake --build build/mingw --target ${BUILD_TARGETS} \
    && mkdir -p /out \
    && cp -a build/mingw/bin/. /out/

FROM scratch AS windows-mingw
COPY --from=windows-mingw-build /out/ /

FROM debian-common AS android-build
ARG ANDROID_NDK_VERSION
ENV ANDROID_NDK_HOME=/opt/android-ndk
RUN --mount=type=cache,id=bof3-android-apt-cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,id=bof3-android-apt-lists,target=/var/lib/apt/lists,sharing=locked \
    apt-get update \
    && apt-get install -y --no-install-recommends \
      curl \
      unzip \
    && curl -fsSL "https://dl.google.com/android/repository/android-ndk-${ANDROID_NDK_VERSION}-linux.zip" -o /tmp/ndk.zip \
    && unzip -q /tmp/ndk.zip -d /opt \
    && mv "/opt/android-ndk-${ANDROID_NDK_VERSION}" "${ANDROID_NDK_HOME}" \
    && rm -f /tmp/ndk.zip
COPY CMakeLists.txt CMakePresets.json Makefile NOTICE LICENSE README.md /src/
COPY android /src/android
COPY cmake /src/cmake
COPY src /src/src
COPY third_party /src/third_party
COPY tools /src/tools
COPY localization /src/localization
RUN --mount=type=cache,id=bof3-ccache-android,target=/var/cache/ccache \
    cmake --preset android-arm64 -DBOF3_CCACHE=ON \
    && cmake --build --preset android-arm64 \
    && mkdir -p /out \
    && cp -a build/android-arm64/bin/. /out/

FROM scratch AS android
COPY --from=android-build /out/ /

FROM ${EMSDK_IMAGE} AS wasm-build
WORKDIR /src
ENV EM_CACHE=/var/cache/emscripten \
    CCACHE_DIR=/var/cache/ccache \
    CCACHE_COMPRESS=1 \
    CCACHE_COMPRESSLEVEL=1 \
    CCACHE_NOHASHDIR=1
RUN --mount=type=cache,id=bof3-wasm-apt-cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,id=bof3-wasm-apt-lists,target=/var/lib/apt/lists,sharing=locked \
    rm -f /etc/apt/apt.conf.d/docker-clean \
    && apt-get update \
    && apt-get install -y --no-install-recommends ccache ninja-build python3-yaml
COPY CMakeLists.txt CMakePresets.json /src/
COPY cmake /src/cmake
COPY src /src/src
COPY third_party /src/third_party
COPY tools /src/tools
COPY web /src/web
RUN --mount=type=cache,id=bof3-emscripten-cache,target=/var/cache/emscripten \
    --mount=type=cache,id=bof3-wasm-ccache,target=/var/cache/ccache \
    emcmake cmake --preset wasm-release -DBOF3_CCACHE=ON \
    && cmake --build --preset wasm-release --target bof3-enhanced \
    && mkdir -p /out \
    && cp build/wasm-release/bin/bof3-enhanced.* /out/

FROM scratch AS wasm
COPY --from=wasm-build /out/ /
