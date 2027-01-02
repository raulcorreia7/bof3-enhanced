# syntax=docker/dockerfile:1
# Multi-stage public WebAssembly browser shell image.
# Zero retail disc images, copyrighted media, or preconfigured sources.toml are bundled.

ARG EMSDK_IMAGE=emscripten/emsdk:7.0.5
ARG STATIC_SERVER_IMAGE=ghcr.io/static-web-server/static-web-server:2

FROM --platform=$BUILDPLATFORM ${EMSDK_IMAGE} AS builder
WORKDIR /src
ENV EM_CACHE=/var/cache/emscripten \
    CCACHE_DIR=/var/cache/ccache \
    CCACHE_COMPRESS=1 \
    CCACHE_COMPRESSLEVEL=1 \
    CCACHE_NOHASHDIR=1

RUN --mount=type=cache,target=/var/cache/apt,sharing=locked \
    --mount=type=cache,target=/var/lib/apt/lists,sharing=locked \
    rm -f /etc/apt/apt.conf.d/docker-clean \
    && printf 'Binary::apt::APT::Keep-Downloaded-Packages "true";\n' > /etc/apt/apt.conf.d/keep-cache \
    && apt-get update \
    && apt-get install -y --no-install-recommends ccache ninja-build python3-yaml

COPY web/package.json web/package-lock.json /src/web/
RUN --mount=type=cache,id=bof3-web-npm-cache,target=/root/.npm \
    npm --prefix /src/web ci --no-audit --no-fund

COPY CMakeLists.txt CMakePresets.json /src/
COPY cmake /src/cmake
COPY src /src/src
COPY third_party /src/third_party
COPY tools /src/tools
COPY web /src/web
COPY steam/icon-256.png steam/icon-512.png /src/steam/

RUN --mount=type=cache,id=bof3-emscripten-cache,target=/var/cache/emscripten \
    --mount=type=cache,id=bof3-wasm-ccache,target=/var/cache/ccache \
    emcc --version \
    && cmake --version \
    && emcmake cmake --preset wasm-web -DBOF3_CCACHE=ON \
    && cmake --build --preset wasm-web --target bof3-enhanced \
    && mkdir -p /stage/public \
    && make -C /src/web build OUTDIR=/stage/public \
    && cp /src/build/wasm-web/bin/bof3-enhanced.html /stage/public/index.html \
    && cp /src/build/wasm-web/bin/bof3-enhanced.js /stage/public/bof3-enhanced.js \
    && cp /src/build/wasm-web/bin/bof3-enhanced.wasm /stage/public/bof3-enhanced.wasm \
    && test -f /stage/public/index.html \
    && test -f /stage/public/bof3-enhanced.js \
    && test -f /stage/public/bof3-enhanced.wasm \
    && test -f /stage/public/shell.js \
    && test -f /stage/public/sources.js \
    && test -f /stage/public/archive_extractor.js \
    && test -f /stage/public/audio_worklet_processor.js \
    && test -f /stage/public/audio_worklet.js \
    && test -f /stage/public/manifest.webmanifest \
    && grep -q 'bof3-enhanced.js' /stage/public/index.html \
    && grep -q 'btn-bar-reveal' /stage/public/index.html \
    && grep -q 'speed-badge' /stage/public/index.html \
    && grep -q 'bof3Streaming' /stage/public/bof3-enhanced.js \
    && grep -q 'var Browser=' /stage/public/bof3-enhanced.js \
    && ! grep -q '{{{ SCRIPT }}}' /stage/public/index.html \
    && cp \
      /src/web/styles.css \
      /src/web/sources.toml.example \
      /src/steam/icon-256.png \
      /src/steam/icon-512.png \
      /stage/public/ \
    && test -s /stage/public/icon-256.png \
    && test -s /stage/public/icon-512.png \
    && printf '# Optional remote sources manifest. Bind-mount your own sources.toml over this file to override.\n' > /stage/public/sources.toml \
    && test -f /stage/public/sources.toml \
    && ! grep -qE '^[^#[:space:]]' /stage/public/sources.toml \
    && python3 /src/tools/check_release_assets.py /stage/public

FROM ${STATIC_SERVER_IMAGE}

LABEL org.opencontainers.image.title="bof3-enhanced-web" \
      org.opencontainers.image.description="Public static WebAssembly browser shell for bof3-enhanced (no disc images or game assets bundled)" \
      org.opencontainers.image.source="https://github.com/raulcorreia7/bof3-enhanced" \
      org.opencontainers.image.licenses="LicenseRef-MITNC-1.0"

COPY --from=builder /stage/public /public
COPY web/static-web-server.toml /etc/static-web-server/config.toml

ENV SERVER_CONFIG_FILE=/etc/static-web-server/config.toml
EXPOSE 8080

# The scratch runtime image contains no curl/wget; probe GET /health externally
# from your reverse proxy or orchestrator.
CMD ["--config-file", "/etc/static-web-server/config.toml"]
