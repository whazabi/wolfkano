cmake_minimum_required(VERSION 3.12)

project(whazabi_core)
file(GLOB_RECURSE sources CMAKE_CONFIGURE_DEPENDS *.cpp *.h)

add_library(whazabi_core ${sources})

message(STATUS "Vulkan DIR: " ${Vulkan_INCLUDE_DIR})
target_include_directories(whazabi_core PRIVATE ${Vulkan_INCLUDE_DIR})
target_link_libraries(whazabi_core INTERFACE volk)
if(LINUX)
target_link_libraries(whazabi_core PRIVATE X11)
endif()
target_compile_features(whazabi_core PUBLIC cxx_std_20)
set_property(TARGET whazabi_core PROPERTY CMAKE_CXX_STANDARD 20)

