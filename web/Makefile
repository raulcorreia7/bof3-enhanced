# Public WebAssembly shell build and unit tests. Compiled JS is never committed.
OUTDIR ?= dist
TSC := $(shell if [ -x ./node_modules/.bin/tsc ]; then echo ./node_modules/.bin/tsc; else command -v tsc; fi)
ESBUILD := $(shell if [ -x ./node_modules/.bin/esbuild ]; then echo ./node_modules/.bin/esbuild; else command -v esbuild; fi)
bundle = $(ESBUILD) --bundle --minify --format=esm --target=es2022 --banner:js='// Generated from web/*.ts by make -C web. Do not edit.'

.PHONY: typecheck build test clean

typecheck:
	$(TSC) --noEmit -p tsconfig.json
	$(TSC) --noEmit --strict --target es2022 --lib es2022,dom --skipLibCheck ../tools/preview.ts

build:
	$(TSC) -p tsconfig.json
	mkdir -p $(OUTDIR)
	$(bundle) sources.ts archive_extractor.ts --outdir=$(OUTDIR)
	$(bundle) shell.ts --external:./sources.js --external:./archive_extractor.js --outfile=$(OUTDIR)/shell.js
	test -e $(OUTDIR)/sources.toml || printf '# Optional remote sources manifest. Bind-mount or replace to configure remote disc/mods.\n' > $(OUTDIR)/sources.toml

test: build
	node --test ../tests/wasm/streaming.test.ts

clean:
	rm -rf dist
