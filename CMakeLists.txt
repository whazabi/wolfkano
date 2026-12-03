cmake_minimum_required(VERSION 3.24)

project("WHAZABI-Renderer" VERSION 0.0.1 LANGUAGES C CXX)

include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Find packages through vcpkg
find_package(Vulkan REQUIRED)
find_package(volk REQUIRED)
find_package(VulkanMemoryAllocator REQUIRED)
find_package(glm REQUIRED)
find_package(glfw3 REQUIRED)
find_package(Stb REQUIRED)
find_package(fastgltf REQUIRED)
find_package(meshoptimizer REQUIRED)
find_package(slang REQUIRED)
# vcpkg's shader-slang installs identical prebuilt binaries in lib/ and
# debug/lib/ but exports only a Release configuration. Debug targets then
# need lib/ (Slang) and debug/lib/ (USD) in their run path with no safe
# order; hdWolfi got lib/ first and loaded release and debug USD libraries
# into one process. Give the Slang libraries their debug/lib/ location.
foreach(_slang_target slang::slang slang::gfx slang::slang-glslang
        slang::slang-glsl-module slang::slang-llvm)
  if(NOT TARGET ${_slang_target})
    continue()
  endif()
  get_target_property(_slang_release ${_slang_target} IMPORTED_LOCATION_RELEASE)
  string(REGEX REPLACE "/lib/([^/]+)$" "/debug/lib/\\1" _slang_debug "${_slang_release}")
  if(_slang_release AND NOT _slang_debug STREQUAL _slang_release AND EXISTS "${_slang_debug}")
    set_property(TARGET ${_slang_target} APPEND PROPERTY IMPORTED_CONFIGURATIONS DEBUG)
    set_target_properties(${_slang_target} PROPERTIES IMPORTED_LOCATION_DEBUG "${_slang_debug}")
    get_target_property(_slang_soname ${_slang_target} IMPORTED_SONAME_RELEASE)
    if(_slang_soname)
      set_target_properties(${_slang_target} PROPERTIES IMPORTED_SONAME_DEBUG "${_slang_soname}")
    endif()
  endif()
endforeach()
find_package(imgui REQUIRED)
find_package(pxr REQUIRED)
find_package(MaterialX CONFIG REQUIRED)

if(NOT PXR_VERSION EQUAL 2608)
  message(FATAL_ERROR
    "The Hydra plugin requires OpenUSD 26.08 (PXR_VERSION=2608), but found ${PXR_VERSION}")
endif()
if(NOT TARGET hdMtlx)
  message(FATAL_ERROR
    "OpenUSD was built without MaterialX support (no hdMtlx target). "
    "vcpkg.json requests usd[materialx]; reconfigure so vcpkg rebuilds usd.")
endif()
if(NOT TARGET MaterialXGenSlang)
  message(FATAL_ERROR
    "MaterialX was built without the Slang generator. vcpkg.json requests "
    "materialx[slang-generator] from vcpkg-overlays/ports/materialx.")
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

add_subdirectory(src/core)
add_subdirectory(src/engine)
add_subdirectory(src/examples)
add_subdirectory(src/hydra)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
