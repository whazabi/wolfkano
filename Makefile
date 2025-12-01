# Makefile for whazabi_renderer project with vcpkg support

# Default configuration
CONFIG ?= Debug
BUILD_DIR = build
CORES := $(shell nproc)

# vcpkg configuration
ifndef VCPKG_ROOT
$(error VCPKG_ROOT is not set. Please set it to your vcpkg installation directory)
endif

TOOLCHAIN_FILE := $(VCPKG_ROOT)/scripts/buildsystems/vcpkg.cmake

.PHONY: all clean configure build rebuild vcpkg-setup check-deps setup-libs

all: build

# Check system dependencies
check-deps:
	@echo "Checking system dependencies..."
	@which cmake >/dev/null 2>&1 || (echo "Error: cmake not found. Please install cmake." && exit 1)
	@which ninja >/dev/null 2>&1 || (echo "Error: ninja not found. Please install ninja-build." && exit 1)
	@which pkg-config >/dev/null 2>&1 || (echo "Error: pkg-config not found. Please install pkgconfig." && exit 1)
	@test -d "$(VCPKG_ROOT)" || (echo "Error: VCPKG_ROOT directory does not exist: $(VCPKG_ROOT)" && exit 1)
	@test -f "$(TOOLCHAIN_FILE)" || (echo "Error: vcpkg toolchain file not found: $(TOOLCHAIN_FILE)" && exit 1)
	@echo "All dependencies found ✓"

# Setup vcpkg (run once after cloning)
vcpkg-setup:
	@echo "Setting up vcpkg dependencies..."
	@if [ ! -d "$(VCPKG_ROOT)" ]; then \
		echo "vcpkg not found. Please install vcpkg first:"; \
		echo "  git clone https://github.com/Microsoft/vcpkg.git"; \
		echo "  cd vcpkg && ./bootstrap-vcpkg.sh"; \
		echo "  export VCPKG_ROOT=\$$(pwd)"; \
		exit 1; \
	fi
	@echo "vcpkg found at $(VCPKG_ROOT) ✓"

# Configure the build system with vcpkg
configure: check-deps
	@echo "Configuring build system with vcpkg..."
	@echo "Using toolchain: $(TOOLCHAIN_FILE)"
	@echo "Build type: $(CONFIG)"
	cmake -B $(BUILD_DIR) \
		-G Ninja \
		-DCMAKE_TOOLCHAIN_FILE="$(TOOLCHAIN_FILE)" \
		-DCMAKE_BUILD_TYPE=$(CONFIG) \
		-DCMAKE_EXPORT_COMPILE_COMMANDS=ON

# Clean vcpkg configuration (force reconfigure)
vcpkg-config: 
	@echo "Clean vcpkg configuration..."
	rm -rf $(BUILD_DIR)
	$(MAKE) configure

# Build the project
build: configure setup-libs
	@echo "Building project with $(CORES) cores..."
	cmake --build $(BUILD_DIR) -j$(CORES)

# Setup shared libraries for examples
setup-libs: 
	@echo "Setting up shared libraries for examples..."
	@if [ -d "$(BUILD_DIR)/vcpkg_installed/x64-linux/lib" ]; then \
		mkdir -p $(BUILD_DIR)/src/examples/mesh $(BUILD_DIR)/src/examples/triangle; \
		cp $(BUILD_DIR)/vcpkg_installed/x64-linux/lib/*.so* $(BUILD_DIR)/src/examples/mesh/ 2>/dev/null || true; \
		cp $(BUILD_DIR)/vcpkg_installed/x64-linux/lib/*.so* $(BUILD_DIR)/src/examples/triangle/ 2>/dev/null || true; \
		echo "Shared libraries copied to example directories ✓"; \
	fi

# Clean the build directory
clean:
	@echo "Cleaning build directory..."
	rm -rf $(BUILD_DIR)

# Rebuild from scratch  
rebuild: clean build

# Build with debug configuration
debug:
	@$(MAKE) CONFIG=Debug build

# Build with release configuration (recommended)
release:
	@$(MAKE) CONFIG=Release build

# Install system dependencies (Ubuntu/Debian)
install-deps-ubuntu:
	@echo "Installing system dependencies for Ubuntu/Debian..."
	sudo apt-get update
	sudo apt-get install -y build-essential cmake git curl zip unzip tar pkg-config ninja-build
	sudo apt-get install -y libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
	sudo apt-get install -y libgl1-mesa-dev libglu1-mesa-dev
	@echo "Installing Vulkan SDK..."
	@echo "Please install Vulkan SDK manually from: https://vulkan.lunarg.com/sdk/home#linux"

# Install system dependencies (Fedora/CentOS/RHEL)
install-deps-fedora:
	@echo "Installing system dependencies for Fedora/CentOS/RHEL..."
	sudo dnf install -y gcc-c++ cmake git curl zip unzip tar pkgconfig ninja-build
	sudo dnf install -y libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel
	sudo dnf install -y mesa-libGL-devel mesa-libGLU-devel
	sudo dnf install -y vulkan-headers vulkan-loader-devel vulkan-tools vulkan-validation-layers-devel

# Install system dependencies (Arch Linux)
install-deps-arch:
	@echo "Installing system dependencies for Arch Linux..."
	sudo pacman -S --needed base-devel cmake git curl zip unzip tar pkgconf ninja
	sudo pacman -S --needed libx11 libxrandr libxinerama libxcursor libxi
	sudo pacman -S --needed mesa glu vulkan-devel vulkan-tools vulkan-validation-layers

# Install the project
install:
	cmake --install $(BUILD_DIR) --config $(CONFIG)

# Run examples with proper library path setup
run-triangle: build
	@echo "Running Triangle example..."
	@cd $(BUILD_DIR)/src/examples/triangle && \
	export LD_LIBRARY_PATH="../../../vcpkg_installed/x64-linux/lib:$$LD_LIBRARY_PATH" && \
	./Triangle

run-mesh: build
	@echo "Running Mesh example..."
	@cd $(BUILD_DIR)/src/examples/mesh && \
	export LD_LIBRARY_PATH="../../../vcpkg_installed/x64-linux/lib:$$LD_LIBRARY_PATH" && \
	./Mesh

run-mesh-direct: build
	@echo "Running MeshDirect example..."
	@cd $(BUILD_DIR)/src/examples/mesh && \
	export LD_LIBRARY_PATH="../../../vcpkg_installed/x64-linux/lib:$$LD_LIBRARY_PATH" && \
	./MeshDirect

run-mesh-indirect: build
	@echo "Running MeshIndirect example..."
	@cd $(BUILD_DIR)/src/examples/mesh && \
	export LD_LIBRARY_PATH="../../../vcpkg_installed/x64-linux/lib:$$LD_LIBRARY_PATH" && \
	./MeshIndirect

run-gpu-culling: build
	@echo "Running GPU Culling example..."
	@cd $(BUILD_DIR)/src/examples/mesh && \
	export LD_LIBRARY_PATH="../../../vcpkg_installed/x64-linux/lib:$$LD_LIBRARY_PATH" && \
	./MeshGPUCull

run-deferred: build
	@echo "Running Deferred Rendering example..."
	@cd $(BUILD_DIR)/src/examples/mesh && \
	export LD_LIBRARY_PATH="../../../vcpkg_installed/x64-linux/lib:$$LD_LIBRARY_PATH" && \
	./Deferred

# Development helpers
dev-setup: vcpkg-setup install-deps-ubuntu
	@echo "Development environment setup complete!"
	@echo "Next steps:"
	@echo "  1. Set VCPKG_ROOT environment variable"
	@echo "  2. Run 'make release' to build the project"

# Show system information
info:
	@echo "=== Build Configuration ==="
	@echo "Config: $(CONFIG)"
	@echo "Build Dir: $(BUILD_DIR)" 
	@echo "Cores: $(CORES)"
	@echo "VCPKG_ROOT: $(VCPKG_ROOT)"
	@echo "Toolchain: $(TOOLCHAIN_FILE)"
	@echo ""
	@echo "=== System Information ==="
	@uname -a
	@echo ""
	@echo "=== Available Tools ==="
	@which cmake ninja pkg-config gcc g++ || true

help:
	@echo "=== WHAZABI Renderer Build System (with vcpkg) ==="
	@echo ""
	@echo "Build Targets:"
	@echo "  all (default)     - Configure and build the project"
	@echo "  configure         - Configure build system with vcpkg"
	@echo "  vcpkg-config      - Clean vcpkg configuration (force reconfigure)"
	@echo "  build             - Build the project"
	@echo "  clean             - Remove the build directory"  
	@echo "  rebuild           - Clean and rebuild from scratch"
	@echo "  debug             - Build with Debug configuration"
	@echo "  release           - Build with Release configuration (recommended)"
	@echo "  install           - Install the project"
	@echo ""
	@echo "Setup Targets:"
	@echo "  check-deps        - Check system dependencies"
	@echo "  vcpkg-setup       - Setup vcpkg dependencies" 
	@echo "  dev-setup         - Complete development setup (Ubuntu)"
	@echo "  install-deps-ubuntu - Install Ubuntu/Debian dependencies"
	@echo "  install-deps-fedora - Install Fedora/CentOS/RHEL dependencies"
	@echo "  install-deps-arch   - Install Arch Linux dependencies"
	@echo ""
	@echo "Run Targets:"
	@echo "  run-mesh          - Run the Mesh example"
	@echo "  run-mesh-direct   - Run the MeshDirect example"
	@echo "  run-mesh-indirect - Run the MeshIndirect example"
	@echo "  run-gpu-culling   - Run the GPU Culling example"
	@echo "  run-deferred      - Run the Deferred Rendering example"
	@echo "  run-triangle      - Run the Triangle example"
	@echo ""
	@echo "Utility Targets:"
	@echo "  info              - Show build configuration and system info"
	@echo "  help              - Show this help message"
	@echo ""
	@echo "Configuration:"
	@echo "  CONFIG=Debug|Release  - Set build configuration (default: Release)"
	@echo "  VCPKG_ROOT=/path      - Set vcpkg installation path"
	@echo ""
	@echo "Examples:"
	@echo "  make release          - Build release version"
	@echo "  make CONFIG=Debug     - Build debug version"
	@echo "  make dev-setup        - Setup development environment"
	@echo "  make run-mesh         - Build and run mesh example"
