# Native CMake build targets for Linux and other Unix systems.

CONFIG ?= Debug
GENERATOR ?= auto

.PHONY: all configure build hydra clean rebuild debug release vcpkg-config install \
	test test-hydra update-hydra-golden \
	run-triangle run-mesh run-mesh-direct run-mesh-indirect run-gpu-culling run-deferred help

all: build

CMAKE ?= cmake
CTEST ?= ctest
BUILD_DIR ?= build
JOBS ?= $(shell getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
# vcpkg can build dependencies during CMake configuration.
export VCPKG_MAX_CONCURRENCY ?= $(JOBS)
CMAKE_ARGS ?=
CTEST_ARGS ?=

# With auto, let CMake select its default or reuse the cached generator.
ifeq ($(GENERATOR),auto)
GENERATOR_ARGS :=
else ifeq ($(GENERATOR),ninja)
GENERATOR_ARGS := -G "Ninja"
else ifeq ($(GENERATOR),make)
GENERATOR_ARGS := -G "Unix Makefiles"
else
GENERATOR_ARGS := -G "$(GENERATOR)"
endif

# Existing caches retain their toolchain; fresh builds can use VCPKG_ROOT.
ifneq ($(strip $(VCPKG_ROOT)),)
TOOLCHAIN_ARGS := -DCMAKE_TOOLCHAIN_FILE="$(VCPKG_ROOT)/scripts/buildsystems/vcpkg.cmake"
# Merely adding CMAKE_TOOLCHAIN_FILE to an already initialized cache does not
# load it. vcpkg records this marker when its toolchain actually runs.
FRESH_ARGS := $(shell if [ -f "$(BUILD_DIR)/CMakeCache.txt" ] && \
	! grep -q '^Z_VCPKG_ROOT_DIR:INTERNAL=' "$(BUILD_DIR)/CMakeCache.txt"; then \
	printf '%s' --fresh; fi)
endif

configure:
	@if [ -n "$(FRESH_ARGS)" ]; then \
		echo "Refreshing CMake cache: vcpkg was not initialized. Installed dependencies are retained; custom cache options must be supplied again through CMAKE_ARGS."; \
	fi
	$(CMAKE) $(FRESH_ARGS) -S . -B "$(BUILD_DIR)" $(GENERATOR_ARGS) $(TOOLCHAIN_ARGS) -DCMAKE_BUILD_TYPE="$(CONFIG)" $(CMAKE_ARGS)

build: configure
	$(CMAKE) --build "$(BUILD_DIR)" --config "$(CONFIG)" --parallel $(JOBS)

hydra: configure
	$(CMAKE) --build "$(BUILD_DIR)" --config "$(CONFIG)" --target hdWolfi --parallel $(JOBS)

# Clean compiled outputs without deleting the cache or installed dependencies.
# A failed configure can leave a cache/build.ninja without its companion files.
clean:
	@if [ -f "$(BUILD_DIR)/CMakeCache.txt" ] && \
		{ { [ -f "$(BUILD_DIR)/build.ninja" ] && [ -f "$(BUILD_DIR)/CMakeFiles/rules.ninja" ]; } || \
		  { [ -f "$(BUILD_DIR)/Makefile" ] && [ -f "$(BUILD_DIR)/CMakeFiles/Makefile2" ]; }; }; then \
		$(CMAKE) --build "$(BUILD_DIR)" --config "$(CONFIG)" --target clean; \
	else \
		echo "Skipping clean: no complete generated build system in $(BUILD_DIR). Run make configure to regenerate it."; \
	fi

rebuild:
	$(MAKE) clean
	$(MAKE) build

debug:
	$(MAKE) build CONFIG=Debug

release:
	$(MAKE) build CONFIG=Release

vcpkg-config:
	@test -n "$(VCPKG_ROOT)" || { echo "Set VCPKG_ROOT to your vcpkg installation." >&2; exit 1; }
	$(MAKE) configure CMAKE_ARGS="--fresh $(CMAKE_ARGS)"

install: build
	$(CMAKE) --install "$(BUILD_DIR)" --config "$(CONFIG)" $(INSTALL_ARGS)

test: build
	$(CTEST) --test-dir "$(BUILD_DIR)" -C "$(CONFIG)" --output-on-failure $(CTEST_ARGS)

test-hydra: build
	$(CTEST) --test-dir "$(BUILD_DIR)" -C "$(CONFIG)" --output-on-failure --no-tests=error -R '^HdWolfi' $(CTEST_ARGS)

update-hydra-golden:
	@echo "The current Hydra tests do not use golden images. Run make test-hydra." >&2
	@exit 1

run-triangle: EXAMPLE_DIR = triangle
run-triangle: EXAMPLE = Triangle
run-mesh: EXAMPLE = Mesh
run-mesh-direct: EXAMPLE = MeshDirect
run-mesh-indirect: EXAMPLE = MeshIndirect
run-gpu-culling: EXAMPLE = MeshGPUCull
run-deferred: EXAMPLE = Deferred

EXAMPLE_DIR = mesh
run-triangle run-mesh run-mesh-direct run-mesh-indirect run-gpu-culling run-deferred: build
	@cd "$(BUILD_DIR)/src/examples/$(EXAMPLE_DIR)" && \
		if [ -x "$(CONFIG)/$(EXAMPLE)" ]; then "./$(CONFIG)/$(EXAMPLE)"; else "./$(EXAMPLE)"; fi

help:
	@echo "WHAZABI Renderer build targets"
	@echo "  all/build, configure, clean, rebuild, debug, release, vcpkg-config"
	@echo "  hydra builds the hdWolfi plugin (e.g. make hydra CONFIG=Release)"
	@echo "  vcpkg-config resets the CMake cache and configures with vcpkg"
	@echo "  install, test, test-hydra"
	@echo "  run-triangle, run-mesh, run-mesh-direct, run-mesh-indirect"
	@echo "  run-gpu-culling, run-deferred"
	@echo ""
	@echo "Configuration: CONFIG=Debug|Release (default: Debug)"
	@echo "Unix: GENERATOR=auto|ninja|make (or a full CMake generator name)"
	@echo "Unix: BUILD_DIR=build, JOBS=<cores>, VCPKG_ROOT=<path>"
	@echo "Unix: VCPKG_MAX_CONCURRENCY defaults to JOBS for vcpkg dependencies"
	@echo "Unix: CMAKE_ARGS, CTEST_ARGS, INSTALL_ARGS pass extra tool arguments"
