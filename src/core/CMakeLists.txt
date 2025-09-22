cmake_minimum_required(VERSION 3.12)

project(whazabi_core)
file(GLOB_RECURSE sources CMAKE_CONFIGURE_DEPENDS *.cpp *.h)

add_library(${PROJECT_NAME} ${sources})

message(STATUS "Vulkan DIR: " ${Vulkan_INCLUDE_DIR})
target_include_directories(${PROJECT_NAME} PRIVATE ${Vulkan_INCLUDE_DIR})
target_link_libraries(${PROJECT_NAME} INTERFACE volk)
if(LINUX)
target_link_libraries(${PROJECT_NAME} PRIVATE X11)
endif()
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_20)
set_property(TARGET ${PROJECT_NAME} PROPERTY CMAKE_CXX_STANDARD 20)

