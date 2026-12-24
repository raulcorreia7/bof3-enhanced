# Port build, check, and run targets driven by CMakePresets.json.
PRESET ?= linux-x64
RELEASE_PRESET ?= linux-x64-release
ASAN_PRESET ?= linux-x64-asan
BENCH_PRESET ?= $(RELEASE_PRESET)
HW_PROFILE_PRESET ?= $(BENCH_PRESET)
HW_PROFILE_BIN := build/$(HW_PROFILE_PRESET)/bin/bof3-enhanced
PACKAGE_PRESET := $(if $(findstring command line,$(origin PRESET)),$(PRESET),$(RELEASE_PRESET))
PACKAGE_DIR := build/$(PACKAGE_PRESET)
BUILD_DIR := build/$(PRESET)
GAME_BIN := $(BUILD_DIR)/bin/bof3-enhanced
BOF3_DECOMP_DIR ?= $(abspath third_party/bof3-decomp)
CMAKE_ARGS ?=
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
PYTHON ?= python3
DEV_TASKS := $(PYTHON) tools/dev_tasks.py
ANDROID_HOME ?= $(HOME)/Android/sdk
ANDROID_NDK_VERSION := 30.0.16248370
ANDROID_NDK_HOME ?= $(if $(wildcard $(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)/build/cmake/android.toolchain.cmake),$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION),$(if $(wildcard /opt/android-ndk/build/cmake/android.toolchain.cmake),/opt/android-ndk,$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)))
ANDROID_ABI ?= arm64-v8a
ANDROID_PRESET := $(if $(filter x86_64,$(ANDROID_ABI)),android-x86_64,android-arm64)
ANDROID_BUILD_DIR ?= build/$(ANDROID_PRESET)
ANDROID_TEST_DIR := build/android-tests
GIT_CLIFF ?= $(if $(shell command -v git-cliff 2>/dev/null),git-cliff,uvx --quiet git-cliff@2.10.1)
KACL ?= $(if $(shell command -v kacl-cli 2>/dev/null),kacl-cli,uvx --quiet --from python-kacl==0.6.7 kacl-cli)
WASM_WEB_IMAGE ?= bof3-enhanced-web:local

.DEFAULT_GOAL := help
.PHONY: help doctor setup sync presets decomp-bump dev build release debug test-dev classic test-classic headers tests pgo package deploy android android-test bof3-classic-psx wasm-dev wasm-release test-wasm wasm-web-image changelog release-check release-notes release-prepare run run-dev test test-asan test-rpi3 test-steamdeck slice sim balance-sim balance-sim-report soak bench format format-check check-luau check-boundaries lint check-fast check clean distclean distclean-all

##@ Start
help: ## Show available targets.
	@awk 'BEGIN{FS=":.*## "} /^##@/{printf "\n%s\n", substr($$0,5)} /^[a-z0-9-]+:.*## /{printf "  %-17s %s\n", $$1, $$2}' $(MAKEFILE_LIST)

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
$(BUILD_DIR)/build.ninja:
	cmake --preset $(PRESET) -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)

dev: ## Configure and build the fast linux-dev inner-loop preset.
	cmake --preset linux-dev -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)
	cmake --build --preset linux-dev -j $(JOBS)

build: $(BUILD_DIR)/build.ninja ## Build the game binary and module for PRESET.
	cmake --build --preset $(PRESET) --target bof3-enhanced bof3_game_module $(if $(filter android-%,$(PRESET)),,bof3-launcher) -j $(JOBS)

release: ## Build the optimized game binary for RELEASE_PRESET.
	$(MAKE) build PRESET=$(RELEASE_PRESET)

debug: build ## Alias for build.

classic: ## Configure and build the minimal portable bof3-classic target.
	cmake --preset linux-classic -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)
	cmake --build --preset linux-classic -j $(JOBS)

headers: $(BUILD_DIR)/build.ninja ## Verify interface header sets for PRESET.
	cmake --build --preset $(PRESET) --target all_verify_interface_header_sets -j $(JOBS)

tests: $(BUILD_DIR)/build.ninja ## Build all targets and tests for PRESET.
	cmake --build --preset $(PRESET) -j $(JOBS)

pgo: ## Train PGO and build the optimized Release binary.
	cmake --preset $(RELEASE_PRESET) -B build/pgo-gen -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) -DBOF3_PGO=GENERATE -DBOF3_PGO_DIR=$(abspath build/pgo-gen/pgo-data) $(CMAKE_ARGS)
	cmake --build build/pgo-gen --target bof3-enhanced bof3_game_module -j $(JOBS)
	$(PYTHON) tools/simulate.py --suite frontier,slice --binary build/pgo-gen/bin/bof3-enhanced $(if $(DISC),--disc "$(DISC)") --out build/pgo-gen/observe/train
	cmake --preset $(RELEASE_PRESET) -B build/pgo-use -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) -DBOF3_PGO=USE -DBOF3_PGO_DIR=$(abspath build/pgo-gen/pgo-data) $(CMAKE_ARGS)
	cmake --build build/pgo-use --target bof3-enhanced bof3_game_module -j $(JOBS)

package: ## Package Enhanced release archive via CPack.
	$(MAKE) build PRESET=$(PACKAGE_PRESET)
	tools/package.sh $(PACKAGE_DIR)

deploy: ## Build, package, verify, and sync to remote target.
	tools/deploy.sh update $(DEPLOY_ARGS)

android: ## Build test-signed Enhanced APK (ANDROID_ABI=arm64-v8a|x86_64).
	ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" cmake --preset $(ANDROID_PRESET) -B "$(ANDROID_BUILD_DIR)" -DANDROID_ABI=$(ANDROID_ABI) -DBOF3_DECOMP_DIR="$(BOF3_DECOMP_DIR)" -DBOF3_GAME=ON -DBOF3_ANDROID_APP=ON -DBOF3_PK4=ON -DBOF3_SIM=OFF -DPython3_EXECUTABLE="$(shell command -v $(PYTHON))" $(CMAKE_ARGS)
	cmake --build "$(ANDROID_BUILD_DIR)" --target bof3-enhanced bof3_game_module -j $(JOBS)
	ANDROID_HOME="$(ANDROID_HOME)" ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" $(PYTHON) android/build.py "$(ANDROID_BUILD_DIR)" --test-sign $(if $(ANDROID_LOCALES_DIR),--locales-dir "$(ANDROID_LOCALES_DIR)",)

android-test: ## Test Android packaging, Material XML resources, and native disc import on host.
	$(PYTHON) -m unittest discover -s android/tests
	@if [ -x build/linux-dev/tests/android_disc_import_test ]; then build/linux-dev/tests/android_disc_import_test; fi

bof3-classic-psx: ## Verify the byte-matching PS1 binary in third_party/bof3-decomp.
	$(MAKE) -C $(BOF3_DECOMP_DIR) check

##@ WebAssembly
wasm-dev: ## Configure and build WebAssembly dev targets (Emscripten).
	$(DEV_TASKS) wasm --preset wasm-dev --cmake-args "$(CMAKE_ARGS)" --jobs $(JOBS)

wasm-release: ## Configure and build optimized WebAssembly targets (Emscripten -O3).
	$(DEV_TASKS) wasm --preset wasm-release --cmake-args "$(CMAKE_ARGS)" --jobs $(JOBS)

test-wasm: ## Build and run headless Node.js WebAssembly smoke tests.
	$(DEV_TASKS) wasm --preset wasm-dev --cmake-args "$(CMAKE_ARGS)" --jobs $(JOBS) --test

wasm-web-image: ## Build the public WebAssembly static web container image.
	$(DEV_TASKS) wasm-web-image --tag "$(WASM_WEB_IMAGE)"

##@ Release notes and tags
changelog: ## Draft CHANGELOG bullets since last tag (SINCE=ref).
	@$(GIT_CLIFF) --unreleased --strip all $(if $(SINCE),-- $(SINCE)..HEAD)

release-check: ## Validate CHANGELOG.md and optional TAG=vX.Y.Z readiness.
	$(DEV_TASKS) release-check --tag "$(TAG)"

release-notes: ## Print release notes for VERSION (default unreleased).
	@$(KACL) get "$(or $(VERSION),unreleased)" | tail -n +2

release-prepare: ## Cut [Unreleased] into VERSION=X.Y.Z and update CMakeLists.txt.
	$(DEV_TASKS) release-prepare --version "$(VERSION)"

##@ Run and test
run: build ## Run the game for PRESET (DISC=<.cue or folder>).
	$(GAME_BIN) $(if $(DISC),--disc "$(DISC)")

run-dev: dev ## Run the fast linux-dev build (DISC=<.cue or folder>).
	build/linux-dev/bin/bof3-enhanced $(if $(DISC),--disc "$(DISC)")

test: tests ## Build and run unit tests for PRESET.
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --preset $(PRESET) --output-on-failure -j $(JOBS)

test-dev: dev ## Run unit tests for linux-dev.
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir build/linux-dev --output-on-failure -j $(JOBS)

test-classic: classic ## Run bof3-classic tests including symbol check.
	SDL_VIDEO_DRIVER=offscreen SDL_AUDIO_DRIVER=dummy ctest --test-dir build/linux-classic --output-on-failure -j $(JOBS)

test-asan: ## Build and run ASan/UBSan tests.
	$(DEV_TASKS) test-asan --preset $(ASAN_PRESET) --decomp-dir "$(BOF3_DECOMP_DIR)" --cmake-args "$(CMAKE_ARGS)" --jobs $(JOBS)

test-rpi3: ## Run Raspberry Pi 3B+ hardware profile check.
	$(MAKE) build PRESET=$(HW_PROFILE_PRESET)
	$(PYTHON) tools/hw_profile.py --profile rpi3 --binary $(HW_PROFILE_BIN) --out build/$(HW_PROFILE_PRESET)/hw-profile/rpi3 $(if $(DISC),--disc "$(DISC)") $(HW_PROFILE_ARGS)

test-steamdeck: ## Run Steam Deck 1280x800 hardware profile check.
	$(MAKE) build PRESET=$(HW_PROFILE_PRESET)
	$(PYTHON) tools/hw_profile.py --profile steamdeck --binary $(HW_PROFILE_BIN) --out build/$(HW_PROFILE_PRESET)/hw-profile/steamdeck $(if $(DISC),--disc "$(DISC)") $(HW_PROFILE_ARGS)

slice: build ## Boot to the title screen on DISC.
	$(PYTHON) tools/simulate.py --suite slice --binary $(GAME_BIN) --out $(BUILD_DIR)/observe/slice

sim: build ## Run quick simulation cases.
	$(PYTHON) tools/simulate.py --suite all --tier quick --binary $(GAME_BIN) $(if $(DISC),--disc "$(DISC)") --out $(BUILD_DIR)/observe/sim

balance-sim: ## Build and run the opt-in C++23 data-driven balance simulator.
	cmake --preset $(PRESET) -B build/balance-sim-build -DBOF3_GAME=OFF -DBOF3_BALANCE_SIM=ON $(CMAKE_ARGS)
	cmake --build build/balance-sim-build --target bof3-balance-sim -j $(JOBS)
	build/balance-sim-build/bin/bof3-balance-sim --config tools/balance_sim/config.toml --out build/balance-sim $(BALANCE_SIM_ARGS)

balance-sim-report: balance-sim ## Run balance-sim and generate interactive Plotly dashboard and SVGs.
	uv run tools/balance_sim/analyze.py --in build/balance-sim --out build/balance-sim

soak: build ## Run headless random-input soak test (DISC, SEED=1, FRAMES=6000).
	$(PYTHON) tools/simulate.py --soak-seeds $(or $(SEED),1)..$(or $(SEED),1) --soak-frames $(or $(FRAMES),6000) --binary $(GAME_BIN) $(if $(DISC),--disc "$(DISC)") --out $(BUILD_DIR)/observe/soak

bench: ## Run local gameplay benchmarks on BENCH_PRESET.
	$(MAKE) build PRESET=$(BENCH_PRESET)
	$(DEV_TASKS) bench --preset $(BENCH_PRESET) --disc "$(DISC)" --bench-args "$(BENCH_ARGS)"

##@ Check
format: ## Format C++, Python, and Markdown; CHECK=1 only verifies.
	$(if $(CLANG_FORMAT),CLANG_FORMAT="$(CLANG_FORMAT)") $(DEV_TASKS) format $(if $(filter 1,$(CHECK)),--check) --jobs $(JOBS)

format-check: ## Verify formatting without modifying files.
	$(if $(CLANG_FORMAT),CLANG_FORMAT="$(CLANG_FORMAT)") $(DEV_TASKS) format --check --jobs $(JOBS)

check-boundaries: ## Enforce layer boundaries, namespaces, and generic prefixes.
	$(DEV_TASKS) check-boundaries --boundary-base "$(BOUNDARY_BASE)"

check-luau: ## Verify strict named-type Luau SDK, types, and formatting.
	$(PYTHON) tools/check_luau.py

lint: $(BUILD_DIR)/build.ninja check-boundaries check-luau ## Run shader check, ast-grep, ruff, ripwire, and clang-tidy.
	$(DEV_TASKS) lint --build $(BUILD_DIR) --jobs $(JOBS)

check-fast: format-check check-boundaries check-luau ## Fast local gate: format, boundaries, Luau SDK, and release asset guard.
	$(PYTHON) -m unittest tools/tests/test_check_boundaries.py tools/tests/test_release_assets.py tools/tests/test_wasm_shell.py tools/tests/test_single_schema.py

check: format-check build headers lint test ## Full gate: format, build, headers, lint, tests, and optional slice.
	$(if $(DISC),$(MAKE) slice DISC="$(DISC)")

##@ Housekeeping
clean: ## Remove the active PRESET build directory (build/<PRESET>).
	rm -rf "$(BUILD_DIR)"

distclean: ## Remove build/ contents while preserving build/.ccache.
	@if [ -d build ]; then find build -mindepth 1 -maxdepth 1 ! -name '.ccache' -exec rm -rf -- {} +; fi

distclean-all: ## Remove all of build/ including build/.ccache.
	rm -rf build
