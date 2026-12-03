# Building whazabi_renderer

This document provides comprehensive instructions for building the whazabi_renderer project using vcpkg package management.

## Prerequisites

### Windows

1. **Visual Studio Build Tools** (with C++ workload including vcpkg) or Visual Studio Community (2022 or 2026)
2. **vcpkg** package manager (if not already installed in 1.)
3. **Git** (for cloning vcpkg)
4. **CMake** (version 3.20 or higher) 
5. **Ninja** build system (automatically installed by make.ps1 if missing)

### Linux

1. **Build tools and system libraries**:
   ```bash
   # Ubuntu/Debian
   sudo apt-get update
   sudo apt-get install -y build-essential cmake git curl zip unzip tar pkg-config ninja-build
   sudo apt-get install -y libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
   sudo apt-get install -y libgl1-mesa-dev libglu1-mesa-dev
   
   # Fedora/CentOS/RHEL  
   sudo dnf install -y gcc-c++ cmake git curl zip unzip tar pkgconfig ninja-build
   sudo dnf install -y libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel
   sudo dnf install -y mesa-libGL-devel mesa-libGLU-devel
   
   # Arch Linux
   sudo pacman -S --needed base-devel cmake git curl zip unzip tar pkgconf ninja
   sudo pacman -S --needed libx11 libxrandr libxinerama libxcursor libxi mesa glu
   ```

2. **Vulkan SDK** (required):
   ```bash
   # Ubuntu (add LunarG repository)
   wget -qO - https://packages.lunarg.com/lunarg-signing-key-pub.asc | sudo apt-key add -
   sudo wget -qO /etc/apt/sources.list.d/lunarg-vulkan-focal.list https://packages.lunarg.com/vulkan/lunarg-vulkan-focal.list
   sudo apt update
   sudo apt install vulkan-sdk
   
   # Fedora
   sudo dnf install vulkan-headers vulkan-loader-devel vulkan-tools vulkan-validation-layers-devel
   
   # Arch Linux  
   sudo pacman -S vulkan-devel vulkan-tools vulkan-validation-layers
   ```

3. **vcpkg** package manager
4. **Git** (for cloning vcpkg)

## vcpkg Setup

### Windows

1. **Install vcpkg**:
   ```powershell
   git clone https://github.com/Microsoft/vcpkg.git
   cd vcpkg
   .\bootstrap-vcpkg.bat
   .\vcpkg integrate install
   ```

2. **Set environment variable** (if vcpkg is not auto-detected):
   ```powershell
   # The build system will auto-detect vcpkg from Visual Studio Build Tools
   # If manual setup is needed, set permanently in Windows:
   [System.Environment]::SetEnvironmentVariable("VCPKG_ROOT", "C:\path\to\your\vcpkg", "User")
   ```

   **Note**: If you have Visual Studio Build Tools installed, vcpkg is typically located at:
   ```
   C:\Program Files (x86)\Microsoft Visual Studio\<Version>\BuildTools\VC\vcpkg
   ```
   The build system will automatically detect and use this installation.

### Linux

1. **Install vcpkg**:
   ```bash
   git clone https://github.com/Microsoft/vcpkg.git
   cd vcpkg
   ./bootstrap-vcpkg.sh
   ./vcpkg integrate install
   ```

2. **Set environment variable**:
   ```bash
   # Add to your ~/.bashrc, ~/.zshrc, or ~/.profile
   export VCPKG_ROOT="/path/to/your/vcpkg"
   
   # Make permanent:
   echo 'export VCPKG_ROOT="/path/to/your/vcpkg"' >> ~/.bashrc
   source ~/.bashrc
   ```

## Building the Project

### Windows (Using make.ps1 - Recommended)

```powershell
# Check and install system dependencies
.\make.ps1 check-deps

# Configure vcpkg and install packages (first time)
.\make.ps1 vcpkg-config

# Build the project (Release - default)
.\make.ps1 build

# Build Debug configuration
.\make.ps1 debug

# Build Release configuration  
.\make.ps1 release

# Run examples
.\make.ps1 run-mesh
.\make.ps1 run-triangle
.\make.ps1 run-deferred
.\make.ps1 run-gpu-culling

# Complete build from scratch
.\make.ps1
```

Available make.ps1 targets:
- `configure` - Configure CMake with vcpkg
- `build` - Build the project (default: Debug)
- `debug` - Build Debug configuration
- `release` - Build Release configuration
- `clean` - Clean build directory
- `rebuild` - Clean and rebuild from scratch
- `vcpkg-config` - Configure project with vcpkg (clean configure)
- `run-triangle` - Run the Triangle example
- `run-mesh` - Run the Mesh example
- `run-mesh-direct` - Run the MeshDirect example
- `run-gpu-culling` - Run the GPU Culling example
- `run-deferred` - Run the Deferred Shading example
- `help` - Show all available targets

### Linux (Using Makefile)

```bash
# Check system dependencies and setup vcpkg
make check-deps
make vcpkg-setup

# Install distribution-specific dependencies (if needed)
make install-deps-ubuntu  # or install-deps-fedora, install-deps-arch

# Configure and build
make configure
make build

# Run examples
make run-mesh
make run-triangle

# Complete build from scratch
make all
```

Available Makefile targets:
- `check-deps` - Check system dependencies
- `vcpkg-setup` - Setup vcpkg if not configured
- `install-deps-ubuntu/fedora/arch` - Install distribution packages
- `configure` - Configure CMake with vcpkg
- `build` - Build the project
- `clean` - Clean build directory
- `run-mesh`, `run-triangle` - Run examples
- `help` - Show all available targets

### Manual CMake (Advanced)

#### Windows
```powershell
cmake -B build -S . -G Ninja ^
  -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
  -DCMAKE_BUILD_TYPE=Release

cmake --build build -j %NUMBER_OF_PROCESSORS%
```

#### Linux
```bash
cmake -B build -S . -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DCMAKE_BUILD_TYPE=Release

cmake --build build -j$(nproc)
```

## Dependencies

The project uses **vcpkg** for dependency management. All dependencies are automatically installed during configuration:

- **vulkan** - Vulkan SDK headers and loader
- **volk** - Meta-loader for Vulkan
- **vulkan-memory-allocator** - AMD's Vulkan Memory Allocator
- **glm** - OpenGL Mathematics library
- **glfw3** - Cross-platform windowing library
- **stb** - Single-file public domain libraries
- **fastgltf** - Fast glTF 2.0 loader and writer
- **meshoptimizer** - Mesh optimization library
- **shader-slang** - Slang shading language compiler
- **imgui** - Immediate mode GUI library
- **bshoshany-thread-pool** - Fast C++ thread pool library
- **OpenUSD 26.08** - Hydra and Vulkan imaging support

All dependencies are managed through vcpkg for better version control and cross-platform consistency.

### Shader assets

The engine and examples compile Slang source to SPIR-V 1.3 at runtime. The
example executables load their modules from `resources/shaders/<example>` beside
the executable. Deferred and hdWolfi load the shared `resources/engine-shaders`
bundle. The original example shaders live in the
[deprecated GLSL archive](src/examples/deprecated-glsl/README.md) for reference.

Renderer installs include the Slang compiler and `slang-glslang`, which Slang
uses to optimize SPIR-V. The Slang GLSL frontend is excluded. The OpenUSD 26.08
Vulkan backend retains its own transitive `shaderc`, `glslang`, and `spirv-tools`
dependencies.

The mesh examples use `resources/models/Bistro.glb` by default. For an installed
copy, place or link the Git LFS asset at `bin/resources/models/Bistro.glb` under
the install prefix. Build-tree examples stage the local model automatically.

## Troubleshooting

### Common Issues

- **VCPKG_ROOT not set**: On Windows, the build system auto-detects vcpkg from Visual Studio Build Tools. On Linux, ensure the VCPKG_ROOT environment variable points to your vcpkg installation
- **Missing packages**: vcpkg automatically installs required packages during configuration  
- **Dependency build killed (out of memory)**: debug OpenUSD files need up to ~3.5 GB each to compile. On Linux the Makefile limits vcpkg to `min(JOBS, (RAM - 8 GB) / 4 GB)` jobs. Lower it with `VCPKG_MEM_PER_JOB_MB=6144 make configure` or set `VCPKG_MAX_CONCURRENCY` directly
- **Build errors**: Clean build directory: `make clean` (Linux) or `.\make.ps1 clean` (Windows)
- **Debug vs Release**: Use `.\make.ps1 debug` or `.\make.ps1 release` to build specific configurations
- **Linking errors**: If you encounter runtime library mismatches, ensure you're using the correct build configuration and clean the build directory

### Windows-Specific

- **Visual Studio not found**: Install Visual Studio Build Tools or Visual Studio with C++ workload
- **Ninja not found**: The build system will offer to install Ninja via winget if missing
- **VCPKG_ROOT not set**: The build system automatically detects vcpkg from Visual Studio Build Tools installation. If manual setup is needed, set the environment variable to your vcpkg path
- **Runtime library issues**: The build system automatically uses the correct runtime library:
  - Debug builds: `/MDd` (Multi-threaded Debug DLL)
  - Release builds: `/MD` (Multi-threaded Release DLL)

### Linux-Specific

- **Missing system dependencies**: Run `make install-deps-ubuntu` (or your distribution equivalent)
- **Vulkan loader not found**: Ensure Vulkan SDK is installed and `libvulkan.so` is in library path
- **Library path issues**: Build system automatically manages library paths during execution
- **Permission issues**: Ensure vcpkg directory has proper write permissions

### Library Path Management (Linux)

The Makefile automatically handles library path setup. If manual intervention is needed:

```bash
# Option 1: Set library path temporarily
export LD_LIBRARY_PATH="$VCPKG_ROOT/installed/x64-linux/lib:$LD_LIBRARY_PATH"

# Option 2: Copy libraries to executable directory (handled automatically by Makefile)
cd build/src/examples/mesh
cp ../../../vcpkg_installed/x64-linux/lib/*.so . 2>/dev/null || true
```

## Performance Notes

- **Release builds recommended**: Provides significantly better performance (3000+ FPS in mesh example)
- **Debug builds**: May have reduced performance due to validation layers
- **Multi-core building**: Automatically uses all available CPU cores
- **vcpkg integration**: Ensures consistent library versions across platforms

## Getting Started

1. **Clone the repository**:
   ```bash
   git clone https://github.com/whazabi/whazabi_renderer.git
   cd whazabi_renderer
   ```

2. **Setup vcpkg** (see vcpkg Setup section above)

3. **Build and run**:
   ```bash
   # Windows
   .\make.ps1
   
   # Linux  
   make all
   ```

For more detailed information about the project structure and features, refer to the README.md file.
