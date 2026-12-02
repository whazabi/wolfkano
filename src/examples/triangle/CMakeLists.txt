cmake_minimum_required(VERSION 3.15)

project(TriangleExample)
file(GLOB_RECURSE sources CONFIGURE_DEPENDS *.cpp *.h)

set(TARGET_NAME "Triangle")

add_executable(${TARGET_NAME} ${sources})

target_compile_features(${TARGET_NAME} PUBLIC cxx_std_20)
set_target_properties(${TARGET_NAME} PROPERTIES CMAKE_CXX_STANDARD 20)

target_include_directories(${TARGET_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/../..)
target_link_libraries(${TARGET_NAME} PUBLIC whazabi_core whazabi_engine glfw)
stage_example_shaders(${TARGET_NAME} "${CMAKE_CURRENT_SOURCE_DIR}/resources/shaders/triangle.slang")
set_example_slang_runtime(${TARGET_NAME})
if(WIN32)
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:slang::slang>" "$<TARGET_FILE:slang::slang-glslang>"
            "$<TARGET_FILE_DIR:${TARGET_NAME}>"
        VERBATIM)
endif()

install(TARGETS ${TARGET_NAME}
        RUNTIME DESTINATION bin)
