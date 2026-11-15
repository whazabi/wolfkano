cmake_minimum_required(VERSION 3.24)

project("WHAZABI-Renderer" VERSION 0.0.1 LANGUAGES C CXX)

include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find packages through vcpkg
find_package(Vulkan REQUIRED)
find_package(glslang REQUIRED)
find_package(unofficial-spirv-reflect REQUIRED)
find_package(volk REQUIRED)
find_package(VulkanMemoryAllocator REQUIRED)
find_package(glm REQUIRED)
find_package(glfw3 REQUIRED)
find_package(Stb REQUIRED)
find_package(fastgltf REQUIRED)
find_package(meshoptimizer REQUIRED)
find_package(slang REQUIRED)
find_package(imgui REQUIRED)
find_package(pxr REQUIRED)

if(NOT PXR_VERSION EQUAL 2608)
  message(FATAL_ERROR
    "The Hydra plugin requires OpenUSD 26.08 (PXR_VERSION=2608), but found ${PXR_VERSION}")
endif()

# bshoshany-thread-pool is header-only
find_path(BSHOSHANY_THREAD_POOL_INCLUDE_DIRS "BS_thread_pool.hpp")

# All dependencies now managed through vcpkg

# Slang is now available through vcpkg as shader-slang

if(WIN32)
  set(WIN_MANAGER "Win32")
elseif(UNIX AND NOT APPLE)
  # Check for Wayland first
  if(DEFINED ENV{XDG_SESSION_TYPE} AND $ENV{XDG_SESSION_TYPE} STREQUAL "wayland")
      set(WIN_MANAGER "Wayland")
      message(STATUS "Using Wayland window system")
  else()
    # Fall back to X11
    set(WIN_MANAGER "X11")
    message(STATUS "Using X11 window system")
  endif()
endif()

# Include directories (most are handled automatically by find_package)
include_directories(${slang_SOURCE_DIR}/include)

set(RequiredVulkanSDKLIBS 
    debug OSDependent optimized OSDependent
    debug MachineIndependent optimized MachineIndependent
    debug GenericCodeGen optimized GenericCodeGen
    debug glslang optimized glslang
    debug SPIRV optimized SPIRV
    debug SPIRV-Tools optimized SPIRV-Tools
    debug SPIRV-Tools-opt optimized SPIRV-Tools-opt
    debug glslang-default-resource-limits optimized glslang-default-resource-limits
    debug spirv-cross-core optimized spirv-cross-core
    debug spirv-cross-glsl optimized spirv-cross-glsl
    debug spirv-cross-reflect optimized spirv-cross-reflect
    debug msvcrtd optimized msvcrt)


add_subdirectory(src/core)
add_subdirectory(src/engine)
add_subdirectory(src/examples)
add_subdirectory(src/hydra)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
