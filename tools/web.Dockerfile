# syntax=docker/dockerfile:1
# Multi-stage public WebAssembly browser shell image.
# Zero retail disc images, copyrighted media, or preconfigured sources.toml are bundled.

FROM --platform=$BUILDPLATFORM emscripten/emsdk:7.0.5 AS builder
WORKDIR /src
ENV EM_CACHE=/var/cache/emscripten

# Copy only the C/HTML inputs first so CSS/JS edits never invalidate the emcc layer.
COPY web/shell_main.c web/index.html /src/web/

RUN --mount=type=cache,id=bof3-emscripten-cache,target=/var/cache/emscripten \
    emcc --version \
    && mkdir -p /stage/public \
    && emcc -O3 /src/web/shell_main.c \
      --shell-file /src/web/index.html \
      -sFORCE_FILESYSTEM=1 \
      -lidbfs.js \
      -sEXPORTED_RUNTIME_METHODS='["FS","IDBFS","ccall","cwrap"]' \
      -sALLOW_MEMORY_GROWTH=1 \
      -sNO_EXIT_RUNTIME=1 \
      -o /stage/public/bof3-enhanced.html \
    && mv /stage/public/bof3-enhanced.html /stage/public/index.html \
    && test -f /stage/public/index.html \
    && test -f /stage/public/bof3-enhanced.js \
    && test -f /stage/public/bof3-enhanced.wasm \
    && grep -q 'bof3-enhanced.js' /stage/public/index.html \
    && ! grep -q '{{{ SCRIPT }}}' /stage/public/index.html

COPY tools/check_release_assets.py /src/tools/check_release_assets.py
COPY web/styles.css web/shell.js web/sources.js web/archive_extractor.js web/sources.toml.example /src/web/

RUN cp \
      /src/web/styles.css \
      /src/web/shell.js \
      /src/web/sources.js \
      /src/web/archive_extractor.js \
      /src/web/sources.toml.example \
      /stage/public/ \
    && test ! -e /stage/public/sources.toml \
    && python3 /src/tools/check_release_assets.py /stage/public

FROM ghcr.io/static-web-server/static-web-server:2

LABEL org.opencontainers.image.title="bof3-enhanced-web" \
      org.opencontainers.image.description="Public static WebAssembly browser shell for bof3-enhanced (no disc images or game assets bundled)" \
      org.opencontainers.image.source="https://github.com/raulcorreia7/bof3-enhanced" \
      org.opencontainers.image.licenses="MIT"

COPY --from=builder /stage/public /public
COPY web/static-web-server.toml /etc/static-web-server/config.toml

ENV SERVER_CONFIG_FILE=/etc/static-web-server/config.toml
EXPOSE 8080

# The scratch runtime image contains no curl/wget; probe GET /health externally
# from your reverse proxy or orchestrator.
CMD ["--config-file", "/etc/static-web-server/config.toml"]
