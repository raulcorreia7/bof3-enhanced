# Port build, check and run targets driven by CMakePresets.json.
PRESET ?= linux-x64
RELEASE_PRESET ?= linux-x64-release
BENCH_PRESET ?= $(RELEASE_PRESET)
HW_PROFILE_PRESET ?= $(BENCH_PRESET)
HW_PROFILE_BIN := build/$(HW_PROFILE_PRESET)/bin/bof3-enhanced
PACKAGE_PRESET := $(if $(findstring command line,$(origin PRESET)),$(PRESET),$(RELEASE_PRESET))
PACKAGE_DIR := build/$(PACKAGE_PRESET)
PACKAGE_DIST_DIR := $(PACKAGE_DIR)/dist
BUILD_DIR := build/$(PRESET)
GAME_BIN := $(BUILD_DIR)/bin/bof3-enhanced
BOF3_DECOMP_DIR ?= $(abspath third_party/bof3-decomp)
CMAKE_ARGS ?=
JOBS ?= $(shell nproc 2>/dev/null || echo 4)
ANDROID_HOME ?= $(HOME)/Android/sdk
ANDROID_NDK_VERSION := 30.0.16248370
ANDROID_NDK_HOME ?= $(if $(wildcard $(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)/build/cmake/android.toolchain.cmake),$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION),$(if $(wildcard /opt/android-ndk/build/cmake/android.toolchain.cmake),/opt/android-ndk,$(ANDROID_HOME)/ndk/$(ANDROID_NDK_VERSION)))
ANDROID_ABI ?= arm64-v8a
ANDROID_BUILD_DIR ?= build/android-$(ANDROID_ABI)
ANDROID_TEST_DIR := build/android-tests
ANDROID_PYTHON ?= $(shell command -v python3)

PY_SOURCES = tools android/build.py android/tests
MD_SOURCES = AGENTS.md README.md CONTRIBUTING.md CHANGELOG.md docs/*.md
CLANG_FORMAT ?= $(if $(shell command -v clang-format 2>/dev/null),clang-format,uvx --quiet clang-format@23.1.8)
RUFF ?= $(if $(shell command -v ruff 2>/dev/null),ruff,uvx --quiet ruff@0.17.8)
MDFORMAT ?= $(if $(shell command -v mdformat 2>/dev/null),mdformat,uvx --quiet --with mdformat-gfm==0.4.1 mdformat@0.7.21)
GIT_CLIFF ?= $(if $(shell command -v git-cliff 2>/dev/null),git-cliff,uvx --quiet git-cliff@2.10.1)
KACL ?= $(if $(shell command -v kacl-cli 2>/dev/null),kacl-cli,uvx --quiet --from python-kacl==0.6.7 kacl-cli)
CMAKE_VERSION = $(shell sed -n 's/^project.bof3-port VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)

.DEFAULT_GOAL := help
.PHONY: help presets setup sync decomp-bump debug build release dev test-dev classic test-classic tests test pgo package deploy android android-test bof3-classic-psx changelog release-check release-notes release-prepare run format format-check check-luau lint check-boundaries check slice sim soak bench test-rpi3 test-steamdeck doctor clean distclean

##@ Start
help: ## Show this list.
	@echo "bof3-port: the native PC port (CMake presets)"
	@awk 'BEGIN{FS=":.*## "} /^##@/{printf "\n%s\n", substr($$0,5)} /^[a-z0-9-]+:.*## /{printf "  %-17s %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@echo
	@echo "Variables: PRESET=$(PRESET) (CMake preset), RELEASE_PRESET=$(RELEASE_PRESET), BENCH_PRESET=$(BENCH_PRESET), JOBS=<n>, CHECK=1 (format: verify only),"
	@echo "  CMAKE_ARGS=..., ANDROID_ABI, ANDROID_HOME and ANDROID_NDK_HOME (android), DISC=<.cue or folder> (run, pgo, sim, soak), SEED and FRAMES (soak), SINCE=<ref> (changelog), VERSION=X.Y.Z, TAG=vX.Y.Z (release)."
	@echo "  DEPLOY_ARGS=<deploy.sh args> (deploy)."

presets: ## List all OS/arch CMake presets (default PRESET=linux-x64).
	@cmake --list-presets
	@echo ""
	@echo "Default PRESET=$(PRESET)."

setup: ## Fetch the PsyZ, SDL3 and bof3-decomp submodules.
	git submodule update --init $(if $(filter true,$(CI)),--depth 1) third_party/psyz third_party/SDL third_party/bof3-decomp

sync: ## Align the initialized submodules with their recorded commits.
	git submodule sync -- third_party/psyz third_party/SDL third_party/bof3-decomp
	git submodule update --checkout -- third_party/psyz third_party/SDL third_party/bof3-decomp

decomp-bump: ## Advance third_party/bof3-decomp to the latest upstream branch.
	git submodule sync -- third_party/bof3-decomp
	git submodule update --init --remote third_party/bof3-decomp

##@ Build
$(BUILD_DIR)/build.ninja:
	cmake --preset $(PRESET) -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)

build: $(BUILD_DIR)/build.ninja ## Build the game binary and module for PRESET into build/<preset>/bin.
	cmake --build --preset $(PRESET) --target bof3-enhanced bof3_game_module $(if $(filter android-%,$(PRESET)),,bof3-launcher) $(if $(JOBS),-j $(JOBS))

debug: build ## Alias for build (debug preset).

release: ## Build the optimized game binary for RELEASE_PRESET into build/<release preset>/bin.
	$(MAKE) build PRESET=$(RELEASE_PRESET)

dev: ## Configure and build the fast linux-dev inner-loop preset.
	cmake --preset linux-dev -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)
	cmake --build --preset linux-dev $(if $(JOBS),-j $(JOBS))

test-dev: dev ## Run unit tests for the fast linux-dev preset.
	SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy SDL_AUDIO_DRIVER=dummy ctest --test-dir build/linux-dev --output-on-failure $(if $(JOBS),-j $(JOBS))

classic: ## Configure and build the minimal portable bof3-classic target.
	cmake --preset linux-classic -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) $(CMAKE_ARGS)
	cmake --build --preset linux-classic $(if $(JOBS),-j $(JOBS))

test-classic: classic ## Run bof3-classic tests including classic_symbol_check.
	SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy SDL_AUDIO_DRIVER=dummy ctest --test-dir build/linux-classic --output-on-failure $(if $(JOBS),-j $(JOBS))

headers: $(BUILD_DIR)/build.ninja ## Verify interface header sets for PRESET.
	cmake --build --preset $(PRESET) --target all_verify_interface_header_sets $(if $(JOBS),-j $(JOBS))

tests: $(BUILD_DIR)/build.ninja ## Build all test binaries for PRESET into build/<preset>/tests.
	cmake --build --preset $(PRESET) $(if $(JOBS),-j $(JOBS))

pgo: ## Train PGO on the suite routes and build the optimized Release binary.
	rm -rf build/pgo-gen build/pgo-use
	cmake --preset $(RELEASE_PRESET) -B build/pgo-gen -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) -DBOF3_PGO=GENERATE -DBOF3_PGO_DIR=$(abspath build/pgo-gen/pgo-data) $(CMAKE_ARGS)
	cmake --build build/pgo-gen --target bof3-enhanced bof3_game_module $(if $(JOBS),-j $(JOBS))
	python3 tools/simulate.py --suite frontier,slice --binary build/pgo-gen/bin/bof3-enhanced $(if $(DISC),--disc "$(DISC)") --out build/pgo-gen/observe/train
	cmake --preset $(RELEASE_PRESET) -B build/pgo-use -DBOF3_DECOMP_DIR=$(BOF3_DECOMP_DIR) -DBOF3_PGO=USE -DBOF3_PGO_DIR=$(abspath build/pgo-gen/pgo-data) $(CMAKE_ARGS)
	cmake --build build/pgo-use --target bof3-enhanced bof3_game_module $(if $(JOBS),-j $(JOBS))

package: ## Package Enhanced release archive via CPack.
	$(MAKE) build PRESET=$(PACKAGE_PRESET)
	tools/package.sh $(PACKAGE_DIR)

deploy: ## Build, package, verify and sync to the configured remote machine (DEPLOY_ARGS=...).
	tools/deploy.sh update $(DEPLOY_ARGS)

android: ## Build test-signed Enhanced APK: ANDROID_ABI=arm64-v8a|x86_64.
	ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" cmake --preset android-arm64 -B "$(ANDROID_BUILD_DIR)" \
		-DANDROID_ABI=$(ANDROID_ABI) -DBOF3_DECOMP_DIR="$(BOF3_DECOMP_DIR)" -DBOF3_GAME=ON \
		-DBOF3_ANDROID_APP=ON -DBOF3_SIM=OFF -DPython3_EXECUTABLE="$(ANDROID_PYTHON)" $(CMAKE_ARGS)
	cmake --build "$(ANDROID_BUILD_DIR)" --target bof3-enhanced bof3_game_module $(if $(JOBS),-j $(JOBS))
	ANDROID_HOME="$(ANDROID_HOME)" ANDROID_NDK_HOME="$(ANDROID_NDK_HOME)" \
		python3 android/build.py "$(ANDROID_BUILD_DIR)" --test-sign

android-test: ## Test Android disc import and SDK discovery on host.
	javac --release 11 -d $(ANDROID_TEST_DIR) android/Disc.java android/tests/DiscTest.java
	java -cp $(ANDROID_TEST_DIR) org.bof3.port.DiscTest
	python3 -m unittest discover -s android/tests

bof3-classic-psx: ## Build the byte-matching PS1 binary in the decomp (428-image check).
	$(MAKE) -C $(BOF3_DECOMP_DIR) check

##@ Release notes and tags
changelog: ## Draft CHANGELOG bullets from the commits since the last tag (SINCE=ref).
	@$(GIT_CLIFF) --unreleased --strip all $(if $(SINCE),-- $(SINCE)..HEAD)

release-check: ## Validate CHANGELOG.md, and TAG=vX.Y.Z readiness.
	$(KACL) verify
ifneq ($(TAG),)
	@v="$${TAG#v}"; base="$${v%%-*}"; \
	if [ "$(CMAKE_VERSION)" != "$$base" ]; then \
		echo "CMakeLists.txt VERSION is $(CMAKE_VERSION); $$TAG needs $$base (make release-prepare VERSION=$$base)" >&2; exit 1; \
	fi; \
	if [ "$$v" = "$$base" ] && ! $(KACL) get "$$base" >/dev/null 2>&1; then \
		echo "CHANGELOG.md has no [$$base] section (make release-prepare VERSION=$$base)" >&2; exit 1; \
	fi; \
	echo "$$TAG is ready to tag"
endif

release-notes: ## Print the release notes for VERSION (default Unreleased).
	@v="$${VERSION:-unreleased}"; $(KACL) get "$$v" | tail -n +2

release-prepare: ## Cut [Unreleased] into VERSION=X.Y.Z and set the CMake version.
	$(eval NEXT := $(or $(VERSION),$(patsubst v%,%,$(shell $(GIT_CLIFF) --bumped-version 2>/dev/null))))
	$(KACL) release $(NEXT) --modify --auto-link
	perl -pi -e 's/^(project\(bof3-port VERSION )[0-9.]+/$${1}$(NEXT)/' CMakeLists.txt
	$(MAKE) release-check TAG=v$(NEXT)

##@ Run and test
run: build ## Run the game: DISC=<.cue or extracted folder>.
	$(GAME_BIN) $(if $(DISC),--disc "$(DISC)")

test: tests ## Build and run the unit tests that need no game data.
	ctest --preset $(PRESET) --output-on-failure $(if $(JOBS),-j $(JOBS))

slice: build ## Boot to the title screen on your disc (DISC=.cue, BOF3_TREE=folder).
	python3 tools/simulate.py --suite slice --binary $(GAME_BIN) --out $(BUILD_DIR)/observe/slice

sim: build ## Run the quick simulation cases (tools/simulate.py --list shows all).
	python3 tools/simulate.py --suite all --tier quick --binary $(GAME_BIN) $(if $(DISC),--disc "$(DISC)") --out $(BUILD_DIR)/observe/sim

soak: build ## Run random input headless (DISC, SEED=1, FRAMES=6000).
	python3 tools/simulate.py --soak-seeds $(or $(SEED),1)..$(or $(SEED),1) --soak-frames $(or $(FRAMES),6000) --binary $(GAME_BIN) $(if $(DISC),--disc "$(DISC)") --out $(BUILD_DIR)/observe/soak

bench: ## Run local gameplay benchmarks on BENCH_PRESET (DISC=..., BENCH_ARGS=...).
	$(MAKE) build PRESET=$(BENCH_PRESET)
	python3 tools/bench.py --binary build/$(BENCH_PRESET)/bin/bof3-enhanced --out build/$(BENCH_PRESET)/bench $(if $(DISC),--disc "$(DISC)") $(BENCH_ARGS)

test-rpi3: ## Run Raspberry Pi 3B+ hardware profile check (DISC=..., HW_PROFILE_ARGS=...).
	$(MAKE) build PRESET=$(HW_PROFILE_PRESET)
	python3 tools/hw_profile.py --profile rpi3 --binary $(HW_PROFILE_BIN) --out build/$(HW_PROFILE_PRESET)/hw-profile/rpi3 $(if $(DISC),--disc "$(DISC)") $(HW_PROFILE_ARGS)

test-steamdeck: ## Run Steam Deck 1280x800 hardware profile check (DISC=..., HW_PROFILE_ARGS=...).
	$(MAKE) build PRESET=$(HW_PROFILE_PRESET)
	python3 tools/hw_profile.py --profile steamdeck --binary $(HW_PROFILE_BIN) --out build/$(HW_PROFILE_PRESET)/hw-profile/steamdeck $(if $(DISC),--disc "$(DISC)") $(HW_PROFILE_ARGS)

##@ Check
format-check:
	$(MAKE) format CHECK=1

format: ## Format C++, Python and Markdown; CHECK=1 only verifies.
ifeq ($(CHECK),1)
	@git ls-files -z 'src/*.c' 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h' | \
		xargs -0 -r -P $(JOBS) -n 32 $(CLANG_FORMAT) --dry-run --Werror
	$(RUFF) format --check $(PY_SOURCES)
	$(RUFF) check $(PY_SOURCES)
	$(MDFORMAT) --check --wrap 100 $(MD_SOURCES)
else
	@git ls-files -z 'src/*.c' 'src/*.cpp' 'src/*.h' 'tests/*.cpp' 'tests/*.h' | \
		xargs -0 -r -P $(JOBS) -n 32 $(CLANG_FORMAT) -i
	$(RUFF) format $(PY_SOURCES)
	$(RUFF) check --fix $(PY_SOURCES)
	$(MDFORMAT) --wrap 100 $(MD_SOURCES)
endif

check-boundaries: ## Compare layer includes and foreign names with the reviewed baseline.
	@python3 tools/ast-grep/check_boundaries.py --structure
	@if command -v ast-grep >/dev/null 2>&1; then \
		ast-grep test --config tools/ast-grep/boundaries/sgconfig.yml --skip-snapshot-tests && \
		python3 tools/ast-grep/check_boundaries.py $(BOUNDARY_BASE); \
	fi

check-luau: ## Verify strict named-type Luau SDK, types, and formatting.
	python3 tools/check_luau.py

lint: $(BUILD_DIR)/build.ninja check-boundaries check-luau ## Run clang-tidy, ruff, architecture rules and ast-grep.
	@if command -v glslangValidator >/dev/null 2>&1; then \
		python3 tools/build_shaders.py --check; \
	fi
	@if command -v ast-grep >/dev/null 2>&1; then \
		ast-grep test --config tools/ast-grep/sgconfig.yml --skip-snapshot-tests && \
		ast-grep scan --config tools/ast-grep/sgconfig.yml src/; \
	fi
	$(RUFF) check $(PY_SOURCES)
	@if command -v ripwire >/dev/null 2>&1; then ripwire . --arch=arch_rules.txt; fi
	python3 tools/lint.py --build $(BUILD_DIR) $(if $(JOBS),--jobs $(JOBS))

check: ## The full gate: format check, build, lint, tests, and slice when DISC is set.
	$(MAKE) format CHECK=1
	$(MAKE) build
	$(MAKE) headers
	$(MAKE) lint
	$(MAKE) test
	@if [ -n "$(DISC)" ] && [ -x $(GAME_BIN) ]; then $(MAKE) slice DISC="$(DISC)"; fi

##@ Housekeeping
doctor: ## Report host tools, submodules, decomp and disc status.
	@cmake -DBOF3_DECOMP_DIR="$(BOF3_DECOMP_DIR)" -P tools/doctor.cmake

clean: ## Remove the build folder.
	rm -rf build

distclean: clean ## Same as clean: build/ holds every generated file.
