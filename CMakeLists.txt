cmake_minimum_required(VERSION 3.11)

project ("WHAZABI-Renderer" VERSION 0.0.1 LANGUAGES C CXX)

set (CMAKE_CXX_STANDARD 20)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Vulkan REQUIRED)

# Download dependencies automatically
include(FetchContent)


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


include_directories(${volk_SOURCE_DIR})
include_directories(${glm_SOURCE_DIR})
include_directories(${vma_SOURCE_DIR}/include)
include_directories(${GLFW_SOURCE_DIR}/include)
include_directories(${imgui_SOURCE_DIR}/)

set(RequiredVulkanSDKLIBS 
    debug OSDependentd optimized OSDependent
    debug MachineIndependentd optimized MachineIndependent
    debug GenericCodeGend optimized GenericCodeGen
    debug glslangd optimized glslang
    debug SPIRVd optimized SPIRV
    debug SPIRV-Toolsd optimized SPIRV-Tools
    debug SPIRV-Tools-optd optimized SPIRV-Tools-opt
    debug glslang-default-resource-limitsd optimized glslang-default-resource-limits
    debug spirv-cross-cored optimized spirv-cross-core
    debug spirv-cross-glsld optimized spirv-cross-glsl
    debug spirv-cross-reflectd optimized spirv-cross-reflect)
if (GLSLANG_LIB)
  set(RequiredVulkanSDKLIBS 
      debug OSDependentd optimized OSDependent
      debug MachineIndependentd optimized MachineIndependent
      debug GenericCodeGend optimized GenericCodeGen
      debug glslangd optimized glslang
      debug SPIRVd optimized SPIRV
      debug SPIRV-Toolsd optimized SPIRV-Tools
      debug SPIRV-Tools-optd optimized SPIRV-Tools-opt
      debug glslang-default-resource-limitsd optimized glslang-default-resource-limits
      debug spirv-cross-cored optimized spirv-cross-core
      debug spirv-cross-glsld optimized spirv-cross-glsl
      debug spirv-cross-reflectd optimized spirv-cross-reflect)
endif()

add_subdirectory(src/core)
add_subdirectory(src/examples)