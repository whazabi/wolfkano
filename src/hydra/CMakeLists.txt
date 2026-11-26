project(hdWolfi LANGUAGES CXX)
find_package(Threads REQUIRED)

set(HYDRA_SOURCES
    Mesh.cpp
    Plugin.cpp
    PrimFactory.cpp
    Prims.cpp
    RenderBuffer.cpp
    RenderSettings.cpp
    Renderer.cpp
    SceneIndex.cpp
    Session.cpp
    SurfacePrims.cpp
    EngineAdapter.cpp
    SharedImage.cpp
)

set(HYDRA_HEADERS
    Mesh.h
    Plugin.h
    PrimBase.h
    PrimFactory.h
    Prims.h
    RenderBuffer.h
    RenderSettings.h
    Renderer.h
    SceneIndex.h
    Session.h
    SurfacePrims.h
    EngineAdapter.h
    SharedImage.h
)

add_library(${PROJECT_NAME} SHARED ${HYDRA_SOURCES} ${HYDRA_HEADERS})
target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_20)

target_include_directories(${PROJECT_NAME}
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
)

target_link_libraries(${PROJECT_NAME}
    PRIVATE
        hd
        hdx
        hdsi
        hgi
        hgiInterop
        garch
        whazabi_engine
        hio
        work
        Threads::Threads
        glm::glm
        usd
        usdLux
)

target_compile_definitions(${PROJECT_NAME}
    PRIVATE
        NOMINMAX
        _USE_MATH_DEFINES
        $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN>
        $<$<PLATFORM_ID:Windows>:UNICODE>
        $<$<PLATFORM_ID:Windows>:_UNICODE>
)

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /W3 /permissive-)
    set_property(TARGET ${PROJECT_NAME} PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

# Keep the build-tree plugin self-contained.  A per-configuration bundle keeps
# multi-config generators from overwriting another configuration's plugin.
set(_HD_WOLFI_BUILD_BUNDLE "${CMAKE_BINARY_DIR}/plugin/usd/$<CONFIG>/hdWolfi")
set_target_properties(${PROJECT_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${_HD_WOLFI_BUILD_BUNDLE}"
    LIBRARY_OUTPUT_DIRECTORY "${_HD_WOLFI_BUILD_BUNDLE}"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>"
)

file(GENERATE
    OUTPUT "${_HD_WOLFI_BUILD_BUNDLE}/resources/plugInfo.json"
    INPUT "${CMAKE_CURRENT_SOURCE_DIR}/plugInfo.json.in"
)

# Renderer plugins live under plugin/usd, matching OpenUSD's hdStorm layout.
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION plugin/usd/hdWolfi COMPONENT HdWolfiPlugin
    LIBRARY DESTINATION plugin/usd/hdWolfi COMPONENT HdWolfiPlugin
    ARCHIVE DESTINATION lib COMPONENT HdWolfiPlugin
)

set(HD_WOLFI_PLUGIN_LIBRARY "${CMAKE_SHARED_LIBRARY_PREFIX}hdWolfi${CMAKE_SHARED_LIBRARY_SUFFIX}")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/plugInfo.install.json.in"
    "${CMAKE_CURRENT_BINARY_DIR}/plugInfo.install.json"
    @ONLY
)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/plugInfo.install.json"
    DESTINATION plugin/usd/hdWolfi/resources
    RENAME plugInfo.json
    COMPONENT HdWolfiPlugin
)

if(UNIX AND NOT APPLE)
    set_target_properties(${PROJECT_NAME} PROPERTIES
        INSTALL_RPATH "$ORIGIN/../../../lib"
    )
endif()

add_custom_target(hdWolfiShaderResources
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${_HD_WOLFI_BUILD_BUNDLE}/resources/engine-shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/src/engine/shaders"
        "${_HD_WOLFI_BUILD_BUNDLE}/resources/engine-shaders")
install(CODE [[
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/culling.comp")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/cullingCompact.slang")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/frame.glsl")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/fullscreen.vert")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/geometry.frag")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/geometry.vert")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/lighting.frag")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/lines.frag")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/lines.vert")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/shadow.frag")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/shadow.vert")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/ssao.comp")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders/surface.glsl")
]] COMPONENT HdWolfiPlugin)
install(DIRECTORY "${_HD_WOLFI_BUILD_BUNDLE}/resources/engine-shaders/"
    DESTINATION plugin/usd/hdWolfi/resources/engine-shaders COMPONENT HdWolfiPlugin)

# Engine passes compile Slang at runtime, including SPIR-V optimization.
# Bundle the imported runtime so an installed plugin has no build-tree dependency.
install(IMPORTED_RUNTIME_ARTIFACTS slang::slang slang::slang-glslang
    LIBRARY DESTINATION lib COMPONENT HdWolfiPlugin
    RUNTIME DESTINATION bin COMPONENT HdWolfiPlugin)

add_dependencies(hdWolfi hdWolfiShaderResources)

if(UNIX AND NOT APPLE)
    # Do not export engine or third-party static-library implementations into a
    # host's symbol namespace (VMA, image codecs, glslang and Vulkan dispatch).
    target_link_options(hdWolfi PRIVATE "LINKER:--exclude-libs,ALL")
endif()
