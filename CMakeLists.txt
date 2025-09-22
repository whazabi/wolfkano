cmake_minimum_required(VERSION 3.24)

project ("WHAZABI-Renderer" VERSION 0.0.1 LANGUAGES C CXX)

set (CMAKE_CXX_STANDARD 20)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Vulkan REQUIRED)

# Download dependencies automatically
include(FetchContent)

# not working correctly yet maybe in the future
#set(FETCHCONTENT_UPDATES_DISCONNECTED ON)


if (VulkanHeaderVersion2 GREATER_EQUAL 13275)
  FetchContent_Declare(glslang
      GIT_REPOSITORY https://github.com/KhronosGroup/glslang
      GIT_TAG vulkan-sdk-${Vulkan_VERSION}.0)
  if (NOT glslang_POPULATED)
    set(ENABLE_OPT OFF)
  endif()
  set(GLSLANG_LIB "glslang") 
else()
  find_package(Vulkan REQUIRED SPIRV-Tools glslang)
endif()
FetchContent_MakeAvailable(${GLSLANG_LIB})

include_directories(${Vulkan_INCLUDE_DIR})
message(STATUS "Vulkan_INCLUDE_DIR: ${Vulkan_INCLUDE_DIR}")
link_directories(${Vulkan_INCLUDE_DIR}/../lib)

FetchContent_Declare(spirvreflect
    GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Reflect.git
    GIT_TAG vulkan-sdk-1.4.321.0)

if(NOT spirvreflect_POPULATED)
  set(SPIRV_REFLECT_EXECUTABLE OFF CACHE BOOL "SPIRV_REFLECT_EXE" FORCE)
  set(SPIRV_REFLECT_EXAMPLES OFF CACHE BOOL "SPIRV_REFLECT_EXAMPLES" FORCE)
  set(SPIRV_REFLECT_STATIC_LIB ON CACHE BOOL "SPIRV_REFLECT_STATIC_LIB" FORCE)
  FetchContent_Populate(spirvreflect)
endif()
add_subdirectory(${spirvreflect_SOURCE_DIR})

FetchContent_MakeAvailable(spirvreflect)

FetchContent_Declare(
        volk
        GIT_REPOSITORY https://github.com/zeux/volk.git
        GIT_TAG vulkan-sdk-1.4.321.0
)
FetchContent_MakeAvailable(volk)

FetchContent_Declare(
        vma
        GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
        GIT_TAG v3.3.0
)
FetchContent_MakeAvailable(vma)

FetchContent_Declare(
    glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG 1.0.1
)
FetchContent_MakeAvailable(glm)

FetchContent_Declare(
  glfw
  GIT_REPOSITORY https://github.com/glfw/glfw.git
  GIT_TAG 3.4
)
if(NOT glfw_POPULATED)
  set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(glfw)
endif()

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG v1.92.3
    FIND_PACKAGE_ARGS 1.92.3
)
FetchContent_GetProperties(imgui)
if (NOT imgui_POPULATED)
    FetchContent_MakeAvailable(imgui)
    add_Library(imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_demo.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
    target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR})
    target_compile_definitions(imgui PUBLIC IMGUI_IMPL_VULKAN_NO_PROTOTYPES)
    target_compile_definitions(imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK)
endif ()
FetchContent_MakeAvailable(imgui)

FetchContent_Declare(
  stb
  GIT_REPOSITORY https://github.com/nothings/stb.git
)
FetchContent_MakeAvailable(stb)

FetchContent_Declare(
  fastgltf
  GIT_REPOSITORY https://github.com/spnda/fastgltf.git
  GIT_TAG v0.9.0
)
FetchContent_MakeAvailable(fastgltf)

if(WIN32)
  set(WIN_MANAGER "Win32")
elseif(UNIX AND NOT APPLE)
  # Check for Wayland first
  find_package(ECM QUIET NO_MODULE)
  if(ECM_FOUND)
    list(APPEND CMAKE_MODULE_PATH ${ECM_FIND_MODULE_DIR})
    include(ECMFindModuleHelpers)
    find_package(Wayland QUIET COMPONENTS Client)
  else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(Wayland QUIET wayland-client)
    endif()
  endif()
  
  # Set WIN_MANAGER based on what's available
  if(Wayland_FOUND OR WAYLAND_FOUND)
    set(WIN_MANAGER "Wayland")
    message(STATUS "Using Wayland window system")
  else()
    # Fall back to X11
    find_package(X11 QUIET)
    if(X11_FOUND)
      set(WIN_MANAGER "X11")
      message(STATUS "Using X11 window system")
    else()
      message(WARNING "Neither Wayland nor X11 found, please install the necessary packages")
      set(WIN_MANAGER "None")
    endif()
  endif()
endif()

#quickfix since porblems with libnvidia-egl-wayland1
set (WIN_MANAGER "X11")
include_directories(${volk_SOURCE_DIR})
include_directories(${glm_SOURCE_DIR})
include_directories(${vma_SOURCE_DIR}/include)
include_directories(${GLFW_SOURCE_DIR}/include)
include_directories(${imgui_SOURCE_DIR}/)
include_directories(${spirvcross_SOURCE_DIR})
include_directories(${spirvreflect_SOURCE_DIR})
include_directories(${stb_SOURCE_DIR})
include_directories(${fastgltf_SOURCE_DIR}/include/fastgltf)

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
    debug spirv-cross-reflect optimized spirv-cross-reflect)


add_subdirectory(src/core)
add_subdirectory(src/engine)
add_subdirectory(src/examples)