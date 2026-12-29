# The container copies these three public entry points. Keep the linker library private.
bundle = esbuild --bundle --minify --format=esm --target=es2022 --banner:js='// Generated from web/*.ts by make -C web. Do not edit.'

.PHONY: build test
build:
	tsc -p tsconfig.json
	$(bundle) sources.ts archive_extractor.ts --outdir=.
	$(bundle) shell.ts --external:./sources.js --external:./archive_extractor.js --outfile=shell.js

test: build
	node --test ../tests/wasm/streaming.test.ts
