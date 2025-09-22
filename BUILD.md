# Building the whazabi_renderer Repository

This document provides instructions for building the whazabi_renderer project using the provided Makefile.

## Prerequisites

Before building, ensure you have the following dependencies installed:

- CMake (version 3.11 or higher)
- Ninja build system
- C++20 compatible compiler (GCC or Clang)
- Vulkan SDK (version 1.4.x recommended), tested with version 1.4.321.1
- GLFW
- Git

For Ubuntu/Debian systems, install dependencies with:

```bash
sudo apt-get update
sudo apt-get install build-essential cmake ninja-build git
```

For the Vulkan SDK, download and install from [LunarG's website](https://vulkan.lunarg.com/sdk/home).

After installing the Vulkan SDK on Linux, set the environment variables by adding these lines to your `.bashrc` or `.zshrc` file:
```bash
export VULKAN_SDK=/path/to/vulkan/sdk
export PATH=$VULKAN_SDK/bin:$PATH
export LD_LIBRARY_PATH=$VULKAN_SDK/lib:$LD_LIBRARY_PATH
```
Replace `/path/to/vulkan/sdk` with the actual path where you installed the Vulkan SDK (e.g., `/home/$USER/vulkan/1.4.321.1/x86_64`).

## Basic Build Instructions

1. Clone the repository:
   ```bash
   git clone https://github.com/whazabi/whazabi_renderer.git
   cd whazabi_renderer
   ```

2. Build the project (debug configuration by default):
   ```bash
   make
   ```

3. Build with release configuration:
   ```bash
   make release
   ```

## Available Make Commands

The Makefile provides several convenient targets:

- `make` or `make all` - Configure and build the project
- `make configure` - Run the CMake configuration step only
- `make build` - Build the project with the current configuration
- `make clean` - Remove the build directory
- `make rebuild` - Clean and rebuild from scratch
- `make debug` - Build with Debug configuration
- `make release` - Build with Release configuration
- `make install` - Install the built project
- `make run-triangle` - Build and run the Triangle example

You can also set the configuration explicitly:
```bash
make CONFIG=Release build
```

## Running Examples

After building, you can run the Triangle example with:
```bash
make run-triangle
```

Or run it directly:
```bash
./build/src/examples/triangle/Triangle
```

## Troubleshooting

If you encounter build errors:

1. Ensure your Vulkan SDK is properly installed and in your PATH
2. Check that all dependencies are installed
3. Try cleaning and rebuilding:
   ```bash
   make rebuild
   ```

4. If you encounter issues with Google Test during the build process, you may need to disable it:
   ```bash
   # Add these options to your CMake configuration
   -DENABLE_UNIT_TESTS=OFF -DUSE_GOOGLE_TEST=OFF
   ```

5. For library linking errors related to Vulkan components, ensure that the Vulkan SDK path is correctly set in your environment:
   ```bash
   export VULKAN_SDK=/path/to/vulkan/sdk
   export PATH=$VULKAN_SDK/bin:$PATH
   export LD_LIBRARY_PATH=$VULKAN_SDK/lib:$LD_LIBRARY_PATH
   ```

For more detailed information about the project structure and features, refer to the README.md file.