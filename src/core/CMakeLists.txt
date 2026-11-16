cmake_minimum_required(VERSION 3.12)

project(whazabi_core)
file(GLOB_RECURSE sources CMAKE_CONFIGURE_DEPENDS *.cpp *.h)

add_library(${PROJECT_NAME} ${sources})

message(STATUS "Vulkan DIR: " ${Vulkan_INCLUDE_DIR})
message(STATUS "Using window manager: ${WIN_MANAGER}")

# Link vcpkg packages
target_link_libraries(${PROJECT_NAME} PUBLIC
    Vulkan::Vulkan
    volk::volk
    GPUOpen::VulkanMemoryAllocator
    glm::glm
    glslang::glslang
    glslang::glslang-default-resource-limits
    glslang::SPIRV
    unofficial::spirv-reflect
)

# Link shader-slang from vcpkg
target_link_libraries(${PROJECT_NAME} PUBLIC slang::slang)

if(WIN_MANAGER STREQUAL "Win32")
  target_compile_definitions(${PROJECT_NAME} PUBLIC USE_WIN32)
elseif(WIN_MANAGER STREQUAL "Wayland")
  target_compile_definitions(${PROJECT_NAME} PUBLIC USE_WAYLAND)
  target_link_libraries(${PROJECT_NAME} PRIVATE wayland-client)
elseif(WIN_MANAGER STREQUAL "X11")
  target_compile_definitions(${PROJECT_NAME} PUBLIC USE_X11)
  target_link_libraries(${PROJECT_NAME} PRIVATE X11)
endif()

target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_20)
set_property(TARGET ${PROJECT_NAME} PROPERTY CMAKE_CXX_STANDARD 20)


set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Keep VMA's C++ implementation private too: hosts may build it with different
# configuration macros even when their public API version matches ours.
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(vma.cpp PROPERTIES
        COMPILE_OPTIONS "-fvisibility=hidden;-fvisibility-inlines-hidden")
endif()
