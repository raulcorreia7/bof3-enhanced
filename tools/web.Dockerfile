# syntax=docker/dockerfile:1
# Multi-stage public WebAssembly browser shell image.
# Zero retail disc images, copyrighted media, or preconfigured sources.toml are bundled.

FROM --platform=$BUILDPLATFORM emscripten/emsdk:7.0.5 AS builder
WORKDIR /src

COPY tools/check_release_assets.py /src/tools/check_release_assets.py
COPY web/ /src/web/

RUN emcc --version \
    && mkdir -p /stage/public \
    && cp \
      /src/web/index.html \
      /src/web/styles.css \
      /src/web/shell.js \
      /src/web/sources.js \
      /src/web/archive_extractor.js \
      /src/web/sources.toml.example \
      /stage/public/ \
    && for f in /src/web/*.wasm /src/web/*.worker.js; do \
         if [ -f "$f" ]; then cp "$f" /stage/public/; fi; \
       done \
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
