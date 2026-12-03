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
    SkinningSceneIndex.cpp
    Session.cpp
    MaterialNetwork.cpp
    SurfacePrims.cpp
    EngineAdapter.cpp
    GLContext.cpp
    GLHost.cpp
    SharedImage.cpp
    HgiVulkanBridge.cpp
    VulkanHost.cpp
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
    MaterialNetwork.h
    SurfacePrims.h
    EngineAdapter.h
    GLContext.h
    GLHost.h
    SharedImage.h
    HgiVulkanBridge.h
    VulkanHost.h
    VulkanInterop.h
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
        hdMtlx
        hgi
        hgiInterop
        hgiVulkan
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
    find_package(OpenGL REQUIRED COMPONENTS OpenGL GLX)
    find_package(X11 REQUIRED)
    target_link_libraries(${PROJECT_NAME} PRIVATE OpenGL::GLX X11::X11)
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
    file(REMOVE_RECURSE
        "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/engine-shaders")
]] COMPONENT HdWolfiPlugin)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/src/engine/shaders/"
    DESTINATION plugin/usd/hdWolfi/resources/engine-shaders COMPONENT HdWolfiPlugin
    FILES_MATCHING PATTERN "*.slang")

# Engine passes compile Slang at runtime, including SPIR-V optimization.
# Bundle the imported runtime so an installed plugin has no build-tree dependency.
install(IMPORTED_RUNTIME_ARTIFACTS slang::slang slang::slang-glslang
    LIBRARY DESTINATION lib COMPONENT HdWolfiPlugin
    RUNTIME DESTINATION bin COMPONENT HdWolfiPlugin)

add_dependencies(hdWolfi hdWolfiShaderResources)

# Material shader generation links MaterialX dynamically (one registry shared
# with hdMtlx); bundle the libraries the engine uses.
install(IMPORTED_RUNTIME_ARTIFACTS
        MaterialXCore MaterialXFormat MaterialXGenShader MaterialXGenHw MaterialXGenSlang
    LIBRARY DESTINATION lib COMPONENT HdWolfiPlugin
    RUNTIME DESTINATION bin COMPONENT HdWolfiPlugin)

# MaterialX standard library and Wolfi's definitions (layout described in
# src/engine/material/CMakeLists.txt). Code generation reads them at runtime.
whazabi_material_library_target(hdWolfiMaterialXResources
    "${_HD_WOLFI_BUILD_BUNDLE}/resources/materialx")
add_dependencies(hdWolfi hdWolfiMaterialXResources)
install(CODE [[
    file(REMOVE_RECURSE
        "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/plugin/usd/hdWolfi/resources/materialx")
]] COMPONENT HdWolfiPlugin)
install(DIRECTORY "${WHAZABI_MATERIALX_STDLIB_DIR}/"
    DESTINATION plugin/usd/hdWolfi/resources/materialx/libraries
    COMPONENT HdWolfiPlugin)
install(DIRECTORY "${WHAZABI_MATERIAL_WOLFI_DIR}/"
    DESTINATION plugin/usd/hdWolfi/resources/materialx/wolfi
    COMPONENT HdWolfiPlugin)

if(UNIX AND NOT APPLE)
    # Do not export engine or third-party static-library implementations into a
    # host's symbol namespace (VMA, image codecs, glslang and Vulkan dispatch).
    target_link_options(hdWolfi PRIVATE "LINKER:--exclude-libs,ALL")
endif()
