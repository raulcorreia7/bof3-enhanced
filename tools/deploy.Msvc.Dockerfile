# syntax=docker/dockerfile:1
# Ubuntu 24.04 image with MSVC (via msvc-wine) and a static x64 zlib for Windows builds.
FROM ubuntu:24.04
ARG MSVC_WINE_COMMIT=38ecd7f1e1d8a0d247e68e1c35499ae089b4fe02
ARG ZLIB_VERSION=1.3.1
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8
RUN --mount=type=cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,target=/var/lib/apt/lists,sharing=locked \
    rm -f /etc/apt/apt.conf.d/docker-clean \
    && printf 'Binary::apt::APT::Keep-Downloaded-Packages "true";\n' > /etc/apt/apt.conf.d/keep-cache \
    && apt-get update && apt-get install -y --no-install-recommends \
    binutils ca-certificates ccache cmake curl diffutils git msitools ninja-build procps \
    python3 python3-yaml unzip wine winbind
RUN mkdir -p /opt/msvc \
    && curl -fsSL "https://github.com/mstorsjo/msvc-wine/archive/${MSVC_WINE_COMMIT}.tar.gz" \
        | tar -xz --strip-components=1 -C /opt/msvc \
    && cd /opt/msvc \
    && PYTHONUNBUFFERED=1 ./vsdownload.py --accept-license --major 17 --architecture x64 --dest /opt/msvc \
    && ./install.sh /opt/msvc \
    && rm -rf lowercase fixinclude install.sh vsdownload.py msvctricks.cpp \
        msvcenv-native.sh wdk-download.sh LICENSE.txt README.md \
        Dockerfile Dockerfile.clang Dockerfile.hello patches test wrappers .github
RUN rm -rf /root/.wine \
    && wineboot --init >/dev/null 2>&1 \
    && wineserver -w \
    && curl -fsSL "https://github.com/madler/zlib/releases/download/v${ZLIB_VERSION}/zlib-${ZLIB_VERSION}.tar.gz" \
        | tar -xz -C /tmp \
    && export PATH="/opt/msvc/bin/x64:$PATH" WINEDEBUG=-all \
    && mkdir -p /opt/zlib-msvc/include /opt/zlib-msvc/lib \
    && cd "/tmp/zlib-${ZLIB_VERSION}" \
    && cp zlib.h zconf.h /opt/zlib-msvc/include/ \
    && cl /nologo /O2 /MT /c adler32.c compress.c crc32.c deflate.c gzclose.c gzlib.c \
        gzread.c gzwrite.c infback.c inffast.c inflate.c inftrees.c trees.c uncompr.c zutil.c \
    && lib /nologo /out:/opt/zlib-msvc/lib/zlib.lib ./*.obj \
    && wineserver -w \
    && rm -rf "/tmp/zlib-${ZLIB_VERSION}"
