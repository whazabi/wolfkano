# Makefile for whazabi_renderer project

# Default configuration
CONFIG ?= Debug
BUILD_DIR = build/$(CONFIG)

.PHONY: all clean configure build rebuild

all: build

# Configure the build system
configure:
	cmake -B $(BUILD_DIR) -GNinja

# Build the project
build: configure
	cmake --build $(BUILD_DIR) --config $(CONFIG) -j$(shell nproc)

# Clean the build directory
clean:
	rm -rf $(BUILD_DIR)/..

# Rebuild from scratch
rebuild: clean build

# Build with debug configuration
debug:
	$(MAKE) CONFIG=Debug build

# Build with release configuration
release:
	$(MAKE) CONFIG=Release build

# Install the project
install:
	cmake --install $(BUILD_DIR) --config $(CONFIG)

# Run the triangle example
run-triangle: build
	./$(BUILD_DIR)/src/examples/triangle/Triangle

# Run the mesh example
run-mesh: build
	./$(BUILD_DIR)/src/examples/mesh/Mesh
run-mesh-direct: build
	./$(BUILD_DIR)/src/examples/mesh/MeshDirect
run-mesh-indirect: build
	./$(BUILD_DIR)/src/examples/mesh/MeshIndirect
run-gpu-culling: build
	./$(BUILD_DIR)/src/examples/mesh/MeshGPUCull
run-deferred: build
	./$(BUILD_DIR)/src/examples/mesh/MeshDeferred

help:
	@echo "Available targets:"
	@echo "  all (default) - Configure and build the project"
	@echo "  configure     - Configure the build system with CMake"
	@echo "  build         - Build the project"
	@echo "  clean         - Remove the build directory"
	@echo "  rebuild       - Clean and rebuild from scratch"
	@echo "  debug         - Build with Debug configuration"
	@echo "  release       - Build with Release configuration"
	@echo "  install       - Install the project"
	@echo "  run-triangle  - Run the Triangle example"
	@echo ""
	@echo "Configuration can be set with CONFIG=Debug or CONFIG=Release"