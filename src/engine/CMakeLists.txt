cmake_minimum_required(VERSION 3.15)

project(whazabi_engine)
file(GLOB_RECURSE sources CONFIGURE_DEPENDS *.cpp *.h)

add_library(${PROJECT_NAME} ${sources})

target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../)
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_20)
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_STANDARD 20)

