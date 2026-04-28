cmake_minimum_required(VERSION 3.15)

project(HdWolfiRenderedImageTest)

set(TARGET_NAME "HdWolfiRenderedImageTest")

add_executable(${TARGET_NAME}
    RenderedImageTest.cpp
)

target_compile_features(${TARGET_NAME} PUBLIC cxx_std_20)
set_target_properties(${TARGET_NAME} PROPERTIES CMAKE_CXX_STANDARD 20)

target_include_directories(${TARGET_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${Stb_INCLUDE_DIR}
)

target_compile_definitions(${TARGET_NAME} PRIVATE
    HD_WOLFI_TEST_ASSET_DIR="${CMAKE_CURRENT_SOURCE_DIR}/resources"
)

target_link_libraries(${TARGET_NAME} PRIVATE
    hdWolfi
    whazabi_core
    hd
    hdsi
    usd
)

add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:hdWolfi>
        $<TARGET_FILE_DIR:${TARGET_NAME}>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_RUNTIME_DLLS:${TARGET_NAME}>
        $<TARGET_FILE_DIR:${TARGET_NAME}>
    COMMAND_EXPAND_LISTS
)

add_test(NAME ${TARGET_NAME} COMMAND ${TARGET_NAME})

set(AOV_TARGET_NAME "HdWolfiAovRenderPassStateTest")

add_executable(${AOV_TARGET_NAME}
    AovRenderPassStateTest.cpp
)

target_compile_features(${AOV_TARGET_NAME} PUBLIC cxx_std_20)
set_target_properties(${AOV_TARGET_NAME} PROPERTIES CMAKE_CXX_STANDARD 20)

target_include_directories(${AOV_TARGET_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${Stb_INCLUDE_DIR}
)

target_link_libraries(${AOV_TARGET_NAME} PRIVATE
    hdWolfi
    whazabi_core
    hd
    hdx
    hdsi
    usd
)

add_custom_command(TARGET ${AOV_TARGET_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:hdWolfi>
        $<TARGET_FILE_DIR:${AOV_TARGET_NAME}>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_RUNTIME_DLLS:${AOV_TARGET_NAME}>
        $<TARGET_FILE_DIR:${AOV_TARGET_NAME}>
    COMMAND_EXPAND_LISTS
)

add_test(NAME ${AOV_TARGET_NAME} COMMAND ${AOV_TARGET_NAME})
