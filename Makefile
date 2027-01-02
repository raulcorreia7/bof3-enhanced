# Port build, check, and run targets driven by CMakePresets.json.
ifeq ($(OS),Windows_NT)
  HOST_PRESET := windows-x64-mingw
  HOST_RELEASE_PRESET := windows-x64-mingw
  EXE_EXT := .exe
else
  HOST_OS := $(shell uname -s 2>/dev/null || echo Linux)
  EXE_EXT :=
  ifeq ($(HOST_OS),Darwin)
    HOST_PRESET := macos-arm64
    HOST_RELEASE_PRESET := macos-arm64-release
  else
    HOST_PRESET := linux-dev
    HOST_RELEASE_PRESET := linux-x64-release
  endif
endif

PRESET ?= $(HOST_PRESET)
RELEASE_PRESET ?= $(HOST_RELEASE_PRESET)
ASAN_PRESET ?= linux-x64-asan
BENCH_PRESET ?= $(RELEASE_PRESET)
PKG_PRESET := $(if $(findstring command line,$(origin PRESET)),$(PRESET),$(RELEASE_PRESET))
BUILD_DIR := build/$(PRESET)
DEV_BUILD_DIR := build/linux-dev
GAME_BIN := $(BUILD_DIR)/bin/bof3-enhanced$(EXE_EXT)
BOF3_DECOMP_DIR ?= $(abspath third_party/bof3-decomp)
CMAKE_ARGS ?=
_HOST_CPUS := $(shell nproc 2>/dev/null || echo 4)
JOBS ?= $(if $(BOF3_MAX_JOBS),$(shell [ "$(BOF3_MAX_JOBS)" -lt "$(_HOST_CPUS)" ] 2>/dev/null && echo "$(BOF3_MAX_JOBS)" || echo "$(_HOST_CPUS)"),$(_HOST_CPUS))
LOAD_LIMIT ?= $(or $(BOF3_LOAD_LIMIT),$(JOBS))
NINJA_LOAD := $(if $(filter Windows_NT,$(OS)),,-- -l $(LOAD_LIMIT))
PYTHON ?= python3
DEV_TASKS := $(PYTHON) tools/dev_tasks.py

ANDROID_HOME ?= $(HOME)/Android/sdk
ANDROID_NDK_VERSION := 30.0.16248370
ANDROID_NDK_HOME ?= $(if $(wildcard $(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)/build/cmake/android.toolchain.cmake),$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION),$(if $(wildcard /opt/android-ndk/build/cmake/android.toolchain.cmake),/opt/android-ndk,$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)))
ANDROID_ABI ?= arm64-v8a
ANDROID_PRESET := $(if $(filter x86_64,$(ANDROID_ABI)),android-x86_64,android-arm64)
ANDROID_BUILD_DIR ?= build/$(ANDROID_PRESET)
ANDROID_KEYSTORE ?=
ANDROID_SIGN_ARGS := $(if $(ANDROID_KEYSTORE),--keystore "$(ANDROID_KEYSTORE)",--test-sign)

GIT_CLIFF ?= $(if $(shell command -v git-cliff 2>/dev/null),git-cliff,uvx --quiet git-cliff@2.10.1)
KACL ?= $(if $(shell command -v kacl-cli 2>/dev/null),kacl-cli,uvx --quiet --from python-kacl==0.6.7 kacl-cli)

.DEFAULT_GOAL := help

##@ Start
.PHONY: help doctor setup sync presets decomp-bump
help: ## Show available targets.
	@awk 'BEGIN{FS=":.*## "} /^##@/{printf "\n%s\n", substr($$0,5)} /^[a-z0-9-]+:.*## /{printf "  %-19s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
doctor: ## Report host tools, submodules, decomp, and disc status.
	@cmake -DBOF3_DECOMP_DIR="$(BOF3_DECOMP_DIR)" -P tools/doctor.cmake
setup: ## Initialize third-party submodules.
	git submodule update --init $(if $(filter true,$(CI)),--depth 1) third_party/psyz third_party/SDL third_party/bof3-decomp
sync: ## Align initialized submodules with recorded commits.
	git submodule sync -- third_party/psyz third_party/SDL third_party/bof3-decomp
	git submodule update --checkout -- third_party/psyz third_party/SDL third_party/bof3-decomp
presets: ## List CMake presets.
	@cmake --list-presets
decomp-bump: ## Advance third_party/bof3-decomp to its tracked remote branch.
	git submodule sync -- third_party/bof3-decomp
	git submodule update --init --remote third_party/bof3-decomp

##@ Build
.PHONY: dev build release debug headers tests package android android-test bof3-classic-psx docker-build
$(BUILD_DIR)/build.ninja:
	cmake --preset $(PRESET) -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)
dev: ## Configure and build the fast linux-dev inner-loop preset.
	cmake --preset linux-dev -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)
	cmake --build --preset linux-dev -j $(JOBS) $(NINJA_LOAD)
.PHONY: dev-hot watch
HOT_TARGETS := bof3_game_module ui_overlay_module tex_upscale_module hot_shaders
HOT_SHADER_DIR ?= $(DEV_BUILD_DIR)/hot-shaders
watch: dev-hot ## Alias for dev-hot.
dev-hot: ## Run linux-dev with incremental module builds and live shader overrides.
	@for tool in watchexec slangc spirv-val mold ccache; do command -v $$tool >/dev/null || { echo "Install $$tool for dev-hot"; exit 1; }; done
	cmake --preset linux-dev -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) -DCMAKE_LINKER_TYPE=MOLD $(CMAKE_ARGS)
	ninja -C $(DEV_BUILD_DIR) -j $(JOBS) bof3-enhanced $(HOT_TARGETS)
	@set -e; watchexec --postpone --debounce 75ms --on-busy-update queue \
		--watch src --exts cpp,h,hpp,c,inl,rml,rcss,slang,cmake,txt \
		ninja -C $(DEV_BUILD_DIR) -j $(JOBS) $(HOT_TARGETS) & \
	watcher=$$!; trap 'kill $$watcher 2>/dev/null || true; wait $$watcher || true' EXIT; \
	$(DEV_BUILD_DIR)/bin/bof3-enhanced --hot-reload --shader-dir "$(HOT_SHADER_DIR)" \
		$(if $(DISC),--disc "$(DISC)") $(if $(MODS_DIR),--mods-dir "$(MODS_DIR)") $(HOT_ARGS)
build: $(BUILD_DIR)/build.ninja ## Build the game binary and module for PRESET.
	cmake --build --preset $(PRESET) --target bof3-enhanced bof3_game_module $(if $(filter android-%,$(PRESET)),,bof3-launcher) -j $(JOBS) $(NINJA_LOAD)
release: ## Build the optimized game binary for RELEASE_PRESET.
	$(MAKE) build PRESET=$(RELEASE_PRESET)
debug: build ## Alias for build.
headers: $(BUILD_DIR)/build.ninja ## Verify interface header sets for PRESET.
	cmake --build --preset $(PRESET) --target all_verify_interface_header_sets -j $(JOBS) $(NINJA_LOAD)
tests: $(BUILD_DIR)/build.ninja ## Build all targets and tests for PRESET.
	cmake --build --preset $(PRESET) -j $(JOBS) $(NINJA_LOAD)
package: ## Package Enhanced release archive via CPack.
	$(MAKE) build PRESET=$(PKG_PRESET)
	tools/package.sh build/$(PKG_PRESET)
android: ## Build signed Enhanced APK (ANDROID_ABI=arm64-v8a|x86_64, optional ANDROID_KEYSTORE).
	ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" cmake --preset $(ANDROID_PRESET) -B "$(ANDROID_BUILD_DIR)" -DANDROID_ABI=$(ANDROID_ABI) -DBOF3_DECOMP_DIR="$(BOF3_DECOMP_DIR)" -DBOF3_GAME=ON -DBOF3_ANDROID_APP=ON -DBOF3_PK4=ON -DBOF3_SIM=OFF -DPython3_EXECUTABLE="$(shell command -v $(PYTHON))" $(CMAKE_ARGS)
	cmake --build "$(ANDROID_BUILD_DIR)" --target bof3-enhanced bof3_game_module -j $(JOBS) $(NINJA_LOAD)
	ANDROID_HOME="$(ANDROID_HOME)" ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" $(PYTHON) android/build.py "$(ANDROID_BUILD_DIR)" $(ANDROID_SIGN_ARGS) $(if $(ANDROID_LOCALES_DIR),--locales-dir "$(ANDROID_LOCALES_DIR)",)
android-test: ## Test Android packaging, Material XML resources, Java/DEX compile, and native disc import on host.
	$(PYTHON) -m unittest discover -s android/tests
	@if command -v javac >/dev/null 2>&1 && [ -d "$(ANDROID_HOME)/build-tools" ] && [ -d "$(ANDROID_HOME)/platforms" ]; then \
		ANDROID_HOME="$(ANDROID_HOME)" $(PYTHON) android/build.py --check-java; \
	fi
	@if [ -x $(DEV_BUILD_DIR)/tests/platform_suite ]; then ctest --test-dir $(DEV_BUILD_DIR) -R '^android_disc_import_test$$' --no-tests=error --output-on-failure; fi
bof3-classic-psx: ## Verify the byte-matching PS1 binary in third_party/bof3-decomp.
	$(MAKE) -C $(BOF3_DECOMP_DIR) check
TARGET ?= linux-gcc
docker-build: ## Cross-platform Docker build (TARGET=linux-gcc|linux-clang|windows-mingw|android|wasm).
	docker buildx build --target $(TARGET) --output type=local,dest=dist/$(TARGET) .

##@ WebAssembly
.PHONY: wasm-dev wasm-release test-wasm wasm-web-image
wasm-dev: ## Configure and build WebAssembly dev targets (Emscripten).
	$(DEV_TASKS) wasm --preset wasm-dev --cmake-args "$(CMAKE_ARGS)" --jobs $(JOBS)
wasm-release: ## Configure and build optimized WebAssembly targets (Emscripten -O3).
	$(DEV_TASKS) wasm --preset wasm-release --cmake-args "$(CMAKE_ARGS)" --jobs $(JOBS)
test-wasm: ## Build and run headless Node.js WebAssembly smoke tests.
	$(DEV_TASKS) wasm --preset wasm-dev --cmake-args "$(CMAKE_ARGS)" --jobs $(JOBS) --test
wasm-web-image: ## Build the public WebAssembly static web container image.
	$(DEV_TASKS) wasm-web-image --tag "$(or $(WASM_WEB_IMAGE),bof3-enhanced-web:local)"

##@ Release notes and tags
.PHONY: changelog release-check release-notes release-prepare
changelog: ## Draft CHANGELOG bullets since last tag (SINCE=ref).
	@$(GIT_CLIFF) --unreleased --strip all $(if $(SINCE),-- $(SINCE)..HEAD)
release-check: ## Validate CHANGELOG.md and optional TAG=vX.Y.Z readiness.
	$(DEV_TASKS) release-check --tag "$(TAG)"
release-notes: ## Print release notes for VERSION (default unreleased).
	@$(KACL) get "$(or $(VERSION),unreleased)" | tail -n +2
release-prepare: ## Cut [Unreleased] into VERSION=X.Y.Z and update CMakeLists.txt.
	$(DEV_TASKS) release-prepare --version "$(VERSION)"

##@ Run and test
.PHONY: run run-dev preview capture-spells review test test-dev test-ftlc test-asan slice sim soak bench
run: build ## Run the game for PRESET (DISC=<.cue or folder>).
	$(GAME_BIN) $(if $(DISC),--disc "$(DISC)")
run-dev: dev ## Run the fast linux-dev build (DISC=<.cue or folder>).
	$(DEV_BUILD_DIR)/bin/bof3-enhanced $(if $(DISC),--disc "$(DISC)")
REVIEW_DIR ?= $(HOME)/.local/share/bof3-enhanced/reviews
REVIEW_JOBS ?= 2
review: $(BUILD_DIR)/build.ninja ## Check field, battle and Dev Room replays. Use DISC=game.cue and optional CASES.
	cmake --build --preset $(PRESET) --target bof3-enhanced bof3_game_module -j $(JOBS) $(NINJA_LOAD)
	$(PYTHON) tools/checkpoints.py stages --binary "$(GAME_BIN)" --disc "$(or $(DISC),$(BOF3_DISC))" \
		--library "$(REVIEW_DIR)" --jobs "$(REVIEW_JOBS)" $(if $(filter 1,$(VERIFY)),--verify-only,--resume) \
		$(if $(CASES),--case $(foreach item,$(CASES),"$(item)"))
preview: $(BUILD_DIR)/build.ninja ## Open the local graphics dashboard. Add DISC=game.cue for scene replays.
	cmake --build --preset $(PRESET) --target bof3-preview $(if $(DISC),bof3-enhanced bof3_game_module) -j $(JOBS) $(NINJA_LOAD)
	$(PYTHON) tools/preview.py --binary "$(GAME_BIN)" $(if $(DISC),--disc "$(DISC)") $(if $(PREVIEW_HOST),,--open) $(PREVIEW_ARGS)
capture-spells: $(BUILD_DIR)/build.ninja ## Capture full-arc before/after MP4 + VP8L stills for spells/auras (DISC=game.cue OUT=dir [IDS=150,151]).
	cmake --build --preset $(PRESET) --target bof3-enhanced bof3_game_module -j $(JOBS) $(NINJA_LOAD)
	$(PYTHON) tools/preview.py --capture-spells --binary "$(GAME_BIN)" --disc "$(or $(DISC),$(BOF3_DISC))" \
		--out "$(or $(OUT),build/spells-capture)" $(if $(IDS),--ids "$(IDS)") $(if $(filter 1,$(AURAS)),--include-auras) $(PREVIEW_ARGS)
test: tests ## Build and run unit tests for PRESET.
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --preset $(PRESET) --output-on-failure -j $(JOBS) --test-load $(LOAD_LIMIT)
test-dev: dev ## Run unit tests for linux-dev.
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir $(DEV_BUILD_DIR) --output-on-failure -j $(JOBS) --test-load $(LOAD_LIMIT)
test-ftlc: ## Fast-iteration pure-source C++23 unit tests via FTLC (opt-in; production/debug stay on GCC/Clang/MSVC).
	@command -v ftlc >/dev/null 2>&1 || { echo "ftlc not found on PATH (install: https://github.com/rysana-os/ftlc/releases)"; exit 1; }
	@mkdir -p build/ftlc
	ftlc --cache -std=c++23 -DDOCTEST_CONFIG_IMPLEMENT_WITH_MAIN -Isrc -Isrc/sdk -Ithird_party/doctest -Ithird_party/unordered_dense/include -o build/ftlc/dev_room_layout_test src/games/bof3/dev/dev_room_layout.cpp src/games/bof3/dev/sanctuary_terrain.cpp tests/game/dev_room_layout_test.cpp
	build/ftlc/dev_room_layout_test
test-asan: ## Build and run ASan/UBSan tests.
	$(DEV_TASKS) test-asan --preset $(ASAN_PRESET) --decomp-dir "$(BOF3_DECOMP_DIR)" --cmake-args "$(CMAKE_ARGS)" --jobs $(JOBS)
slice: build ## Boot to the title screen on DISC.
	$(PYTHON) tools/simulate.py --suite slice --binary $(GAME_BIN) --out $(BUILD_DIR)/observe/slice
sim: build ## Run quick simulation cases.
	$(PYTHON) tools/simulate.py --suite all --tier quick --binary $(GAME_BIN) $(if $(DISC),--disc "$(DISC)") --out $(BUILD_DIR)/observe/sim
soak: build ## Run headless random-input soak test (DISC, SEED=1, FRAMES=6000).
	$(PYTHON) tools/simulate.py --soak-seeds $(or $(SEED),1)..$(or $(SEED),1) --soak-frames $(or $(FRAMES),6000) --binary $(GAME_BIN) $(if $(DISC),--disc "$(DISC)") --out $(BUILD_DIR)/observe/soak
bench: ## Run local gameplay benchmarks on BENCH_PRESET.
	$(MAKE) build PRESET=$(BENCH_PRESET)
	$(DEV_TASKS) bench --preset $(BENCH_PRESET) --disc "$(DISC)" --bench-args "$(BENCH_ARGS)"

##@ Check
.PHONY: format format-check check-boundaries check-luau lint check-fast preflight check
format: ## Format C++, Python, and Markdown; CHECK=1 only verifies.
	$(if $(CLANG_FORMAT),CLANG_FORMAT="$(CLANG_FORMAT)") $(DEV_TASKS) format $(if $(filter 1,$(CHECK)),--check) --jobs $(JOBS)
format-check: ## Verify formatting without modifying files.
	$(if $(CLANG_FORMAT),CLANG_FORMAT="$(CLANG_FORMAT)") $(DEV_TASKS) format --check --jobs $(JOBS)
check-boundaries: ## Enforce layer boundaries, namespaces, and generic prefixes.
	$(DEV_TASKS) check-boundaries --boundary-base "$(BOUNDARY_BASE)"
check-luau: ## Verify strict named-type Luau SDK, types, and formatting.
	$(PYTHON) tools/check_luau.py
lint: ## Run boundaries, Luau, shader check, ast-grep, ruff, and ripwire in parallel.
	$(DEV_TASKS) lint --boundary-base "$(BOUNDARY_BASE)" --jobs $(JOBS)
check-fast: ## Fast parallel local gate mirroring CI checks and Android Java/DEX compilation.
	$(DEV_TASKS) preflight --skip-build --boundary-base "$(BOUNDARY_BASE)" --jobs $(JOBS)
preflight: ## Fast local CI-parity check (parallel checks + linux-dev build/test; FULL=1 adds ASan/APK).
	$(DEV_TASKS) preflight --preset $(or $(PREFLIGHT_PRESET),linux-dev) --decomp-dir "$(BOF3_DECOMP_DIR)" --boundary-base "$(BOUNDARY_BASE)" --jobs $(JOBS) $(if $(TAG),--tag "$(TAG)") $(if $(filter 1,$(SKIP_BUILD)),--skip-build) $(if $(filter 1,$(FULL)),--full)
check: format-check build lint test ## Full gate: format, build, lint, tests, and optional slice.
	$(if $(DISC),$(MAKE) slice DISC="$(DISC)")

##@ Housekeeping
.PHONY: clean distclean distclean-all
clean: ## Remove the active PRESET build directory (build/<PRESET>).
	rm -rf "$(BUILD_DIR)"
distclean: ## Remove build/ contents while preserving build/.ccache.
	@if [ -d build ]; then find build -mindepth 1 -maxdepth 1 ! -name '.ccache' -exec rm -rf -- {} +; fi
distclean-all: ## Remove all of build/ including build/.ccache.
	rm -rf build
