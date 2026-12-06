add_executable(HdWolfiRendererIntegrationTest AovRenderPassStateTest.cpp)
target_compile_features(HdWolfiRendererIntegrationTest PRIVATE cxx_std_20)
target_include_directories(HdWolfiRendererIntegrationTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    # The OpenUSD Vulkan build uses Xlib presentation entry points. Link the
    # host loader before vcpkg's optional WSI-specific loader, as wolfi_editor
    # does, so those entry points are available in Wayland sessions as well.
    find_library(HD_WOLFI_HOST_VULKAN vulkan
        PATHS "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}" /usr/lib
        NO_DEFAULT_PATH REQUIRED)
    find_package(X11 REQUIRED)
endif()
target_link_libraries(HdWolfiRendererIntegrationTest PRIVATE
    ${HD_WOLFI_HOST_VULKAN} hdWolfi hd hdx hdsi hgi usd)
add_test(NAME HdWolfiRendererIntegrationTest COMMAND HdWolfiRendererIntegrationTest)
add_test(NAME HdWolfiHeadlessTest COMMAND HdWolfiRendererIntegrationTest --without-hgi)
set_tests_properties(HdWolfiHeadlessTest PROPERTIES LABELS "hydra;gpu")

# This target deliberately does not link hdWolfi: discovery must load the
# generated USD plugin bundle rather than seeing a statically registered type.
add_executable(HdWolfiPluginDiscoveryTest PluginDiscoveryTest.cpp)
target_compile_features(HdWolfiPluginDiscoveryTest PRIVATE cxx_std_20)
target_compile_definitions(HdWolfiPluginDiscoveryTest PRIVATE
    HD_WOLFI_TEST_PLUGIN_ROOT="${CMAKE_BINARY_DIR}/plugin/usd/$<CONFIG>/hdWolfi/resources")
target_link_libraries(HdWolfiPluginDiscoveryTest PRIVATE
    ${HD_WOLFI_HOST_VULKAN} hd hgi usd
    $<$<PLATFORM_ID:Linux>:-Wl,--no-as-needed>
    $<$<PLATFORM_ID:Linux>:X11::X11>
    $<$<PLATFORM_ID:Linux>:-Wl,--as-needed>)
add_dependencies(HdWolfiPluginDiscoveryTest hdWolfi)
add_test(NAME HdWolfiPluginDiscoveryTest COMMAND HdWolfiPluginDiscoveryTest)
add_test(NAME HdWolfiHeadlessDiscoveryTest COMMAND HdWolfiPluginDiscoveryTest --without-hgi)
add_test(NAME HdWolfiPluginSupportTest
    COMMAND HdWolfiPluginDiscoveryTest --support-only)
set_tests_properties(HdWolfiRendererIntegrationTest HdWolfiPluginDiscoveryTest
    PROPERTIES SKIP_RETURN_CODE 77 LABELS "hydra;gpu")
set_tests_properties(HdWolfiPluginSupportTest HdWolfiHeadlessDiscoveryTest PROPERTIES LABELS "hydra;cpu")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(OpenGL REQUIRED COMPONENTS OpenGL GLX)
    add_executable(HdWolfiPresentationContextTest PresentationContextTest.cpp)
    target_compile_features(HdWolfiPresentationContextTest PRIVATE cxx_std_20)
    target_compile_definitions(HdWolfiPresentationContextTest PRIVATE
        HD_WOLFI_TEST_PLUGIN_ROOT="${CMAKE_BINARY_DIR}/plugin/usd/$<CONFIG>/hdWolfi/resources"
        HD_WOLFI_TEST_SCENE="${CMAKE_CURRENT_SOURCE_DIR}/resources/viewport-quad.usda"
        HD_WOLFI_TEST_Z_UP_SCENE="${CMAKE_CURRENT_SOURCE_DIR}/resources/viewport-quad-z-up.usda")
    target_link_libraries(HdWolfiPresentationContextTest PRIVATE
        ${HD_WOLFI_HOST_VULKAN} usdImagingGL usdGeom usd hd hdx hgi garch plug OpenGL::GLX X11::X11)
    add_dependencies(HdWolfiPresentationContextTest hdWolfi)
    add_test(NAME HdWolfiPresentationContextTest COMMAND HdWolfiPresentationContextTest)
    set_tests_properties(HdWolfiPresentationContextTest PROPERTIES
        SKIP_RETURN_CODE 77 LABELS "hydra;gpu;viewport" TIMEOUT 45)
endif()

find_package(Threads REQUIRED)
add_executable(HdWolfiSceneSnapshotTest SceneSnapshotTest.cpp)
target_compile_features(HdWolfiSceneSnapshotTest PRIVATE cxx_std_20)
target_include_directories(HdWolfiSceneSnapshotTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
# hdWolfi brings in hgiVulkan even for CPU-only scene tests; keep the host
# loader first here too so OpenUSD's Xlib presentation symbol resolves.
target_link_libraries(HdWolfiSceneSnapshotTest PRIVATE
    ${HD_WOLFI_HOST_VULKAN} hdWolfi hd usd Threads::Threads)
add_test(NAME HdWolfiSceneSnapshotTest COMMAND HdWolfiSceneSnapshotTest)
set_tests_properties(HdWolfiSceneSnapshotTest PROPERTIES LABELS "hydra;cpu")

add_executable(HdWolfiTextureLoadQueueTest TextureLoadQueueTest.cpp)
target_compile_features(HdWolfiTextureLoadQueueTest PRIVATE cxx_std_20)
target_include_directories(HdWolfiTextureLoadQueueTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(HdWolfiTextureLoadQueueTest PRIVATE Threads::Threads)
add_test(NAME HdWolfiTextureLoadQueueTest COMMAND HdWolfiTextureLoadQueueTest)
set_tests_properties(HdWolfiTextureLoadQueueTest PROPERTIES LABELS "hydra;cpu" TIMEOUT 20)

add_executable(WhazabiSurfaceBatchTest SurfaceBatchTest.cpp)
target_link_libraries(WhazabiSurfaceBatchTest PRIVATE whazabi_engine)
add_test(NAME WhazabiSurfaceBatchTest COMMAND WhazabiSurfaceBatchTest)
set_tests_properties(WhazabiSurfaceBatchTest PROPERTIES LABELS "engine;cpu")

add_executable(WhazabiEngineRendererTest EngineRendererTest.cpp)
target_include_directories(WhazabiEngineRendererTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiEngineRendererTest PRIVATE whazabi_engine)
target_compile_definitions(WhazabiEngineRendererTest PRIVATE
    ENGINE_TEST_SHADERS="${CMAKE_SOURCE_DIR}/src/engine/shaders")
add_test(NAME WhazabiEngineRendererTest COMMAND WhazabiEngineRendererTest)
set_tests_properties(WhazabiEngineRendererTest PROPERTIES LABELS "engine;gpu" TIMEOUT 60)

add_executable(WhazabiEngineShadowPrecisionTest EngineShadowPrecisionTest.cpp)
target_include_directories(WhazabiEngineShadowPrecisionTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiEngineShadowPrecisionTest PRIVATE whazabi_engine)
target_compile_definitions(WhazabiEngineShadowPrecisionTest PRIVATE
    ENGINE_TEST_SHADERS="${CMAKE_SOURCE_DIR}/src/engine/shaders")
add_test(NAME WhazabiEngineShadowPrecisionTest COMMAND WhazabiEngineShadowPrecisionTest)
set_tests_properties(WhazabiEngineShadowPrecisionTest PROPERTIES LABELS "engine;gpu" TIMEOUT 60)

add_executable(WhazabiDynamicRenderingTest DynamicRenderingTest.cpp)
target_include_directories(WhazabiDynamicRenderingTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiDynamicRenderingTest PRIVATE whazabi_engine)
target_compile_definitions(WhazabiDynamicRenderingTest PRIVATE
    ATTACHMENT_SHADER="${CMAKE_CURRENT_SOURCE_DIR}/resources/attachment-draw.slang")
add_test(NAME WhazabiDynamicRenderingTest COMMAND WhazabiDynamicRenderingTest)
set_tests_properties(WhazabiDynamicRenderingTest PROPERTIES LABELS "engine;gpu" TIMEOUT 30)

add_executable(WhazabiPipelineTest PipelineTest.cpp)
target_include_directories(WhazabiPipelineTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiPipelineTest PRIVATE whazabi_engine)
target_compile_definitions(WhazabiPipelineTest PRIVATE
    ATTACHMENT_SHADER="${CMAKE_CURRENT_SOURCE_DIR}/resources/attachment-draw.slang")
add_test(NAME WhazabiPipelineTest COMMAND WhazabiPipelineTest)
set_tests_properties(WhazabiPipelineTest PROPERTIES LABELS "engine;gpu" TIMEOUT 30)

add_executable(WhazabiEngineDepthPyramidTest EngineDepthPyramidTest.cpp)
target_include_directories(WhazabiEngineDepthPyramidTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiEngineDepthPyramidTest PRIVATE whazabi_engine)
target_compile_definitions(WhazabiEngineDepthPyramidTest PRIVATE
    ENGINE_TEST_SHADERS="${CMAKE_SOURCE_DIR}/src/engine/shaders")
add_test(NAME WhazabiEngineDepthPyramidTest COMMAND WhazabiEngineDepthPyramidTest)
set_tests_properties(WhazabiEngineDepthPyramidTest PROPERTIES LABELS "engine;gpu" TIMEOUT 60)

add_executable(WhazabiEngineCullingTest EngineCullingTest.cpp)
target_include_directories(WhazabiEngineCullingTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiEngineCullingTest PRIVATE whazabi_engine)
target_compile_definitions(WhazabiEngineCullingTest PRIVATE
    ENGINE_TEST_SHADERS="${CMAKE_SOURCE_DIR}/src/engine/shaders")
add_test(NAME WhazabiEngineCullingTest COMMAND WhazabiEngineCullingTest)
set_tests_properties(WhazabiEngineCullingTest PROPERTIES LABELS "engine;gpu" TIMEOUT 60)

add_executable(WhazabiEngineShaderReferenceTest EngineShaderReferenceTest.cpp)
target_include_directories(WhazabiEngineShaderReferenceTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiEngineShaderReferenceTest PRIVATE whazabi_engine)
target_compile_definitions(WhazabiEngineShaderReferenceTest PRIVATE
    ENGINE_TEST_SHADERS="${CMAKE_SOURCE_DIR}/src/engine/shaders")
add_test(NAME WhazabiEngineShaderReferenceTest COMMAND WhazabiEngineShaderReferenceTest)
set_tests_properties(WhazabiEngineShaderReferenceTest PROPERTIES LABELS "engine;gpu" TIMEOUT 60)

# M0 of materialx-implementation-plan.md: libraries load, stock MaterialX
# Slang generation works and its output compiles to SPIR-V.
whazabi_material_library_target(WhazabiMaterialXTestLibraries
    "${CMAKE_CURRENT_BINARY_DIR}/materialx")
add_executable(WhazabiMaterialXToolchainTest MaterialXToolchainTest.cpp)
target_link_libraries(WhazabiMaterialXToolchainTest PRIVATE whazabi_material slang::slang)
add_dependencies(WhazabiMaterialXToolchainTest WhazabiMaterialXTestLibraries)
add_test(NAME WhazabiMaterialXToolchainTest
    COMMAND WhazabiMaterialXToolchainTest
        "${CMAKE_CURRENT_BINARY_DIR}/materialx"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/mtlx/examples"
        "${CMAKE_CURRENT_BINARY_DIR}/materialx-generated")
set_tests_properties(WhazabiMaterialXToolchainTest PROPERTIES LABELS "engine;cpu" TIMEOUT 120)

# M3: genwolfi generation, normalization keys and parameter layouts.
add_executable(WhazabiMaterialGeneratorTest MaterialGeneratorTest.cpp)
target_include_directories(WhazabiMaterialGeneratorTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiMaterialGeneratorTest PRIVATE whazabi_material whazabi_engine)
add_dependencies(WhazabiMaterialGeneratorTest WhazabiMaterialXTestLibraries)
add_test(NAME WhazabiMaterialGeneratorTest
    COMMAND WhazabiMaterialGeneratorTest
        "${CMAKE_CURRENT_BINARY_DIR}/materialx"
        "${CMAKE_SOURCE_DIR}/src/engine/shaders"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/mtlx/examples"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/mtlx/wolfi"
        "${CMAKE_CURRENT_BINARY_DIR}/materialx-wolfi")
set_tests_properties(WhazabiMaterialGeneratorTest PROPERTIES LABELS "engine;gpu" TIMEOUT 180)

# M4: the renderer draws MaterialX materials with generated shaders.
add_executable(WhazabiEngineMaterialXTest EngineMaterialXTest.cpp)
target_include_directories(WhazabiEngineMaterialXTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiEngineMaterialXTest PRIVATE whazabi_engine)
add_dependencies(WhazabiEngineMaterialXTest WhazabiMaterialXTestLibraries)
add_test(NAME WhazabiEngineMaterialXTest
    COMMAND WhazabiEngineMaterialXTest
        "${CMAKE_SOURCE_DIR}/src/engine/shaders"
        "${CMAKE_CURRENT_BINARY_DIR}/materialx"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/gltf/emissive_quad.gltf")
set_tests_properties(WhazabiEngineMaterialXTest PROPERTIES LABELS "engine;gpu" TIMEOUT 120)

# M5: Hydra material networks (UsdPreviewSurface, inline MaterialX and .mtlx
# references) through hdMtlx to generated shaders.
add_executable(HdWolfiMaterialXTest HydraMaterialXTest.cpp)
target_compile_features(HdWolfiMaterialXTest PRIVATE cxx_std_20)
target_include_directories(HdWolfiMaterialXTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(HdWolfiMaterialXTest PRIVATE
    ${HD_WOLFI_HOST_VULKAN} hdWolfi hd hdx hgi usd usdImaging)
add_test(NAME HdWolfiMaterialXTest
    COMMAND HdWolfiMaterialXTest
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/mtlx/hydra/materials.usda")
set_tests_properties(HdWolfiMaterialXTest PROPERTIES
    LABELS "hydra;gpu" TIMEOUT 120 SKIP_RETURN_CODE 77)

add_executable(WhazabiShaderCompilerTest ShaderCompilerTest.cpp)
target_include_directories(WhazabiShaderCompilerTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiShaderCompilerTest PRIVATE whazabi_core)
add_test(NAME WhazabiShaderCompilerTest
    COMMAND WhazabiShaderCompilerTest "${CMAKE_SOURCE_DIR}/src/engine/shaders")
set_tests_properties(WhazabiShaderCompilerTest PROPERTIES LABELS "engine;cpu" TIMEOUT 120)

add_executable(WhazabiShaderReflectionTest ShaderReflectionTest.cpp)
target_include_directories(WhazabiShaderReflectionTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiShaderReflectionTest PRIVATE whazabi_engine)
add_test(NAME WhazabiShaderReflectionTest
    COMMAND WhazabiShaderReflectionTest "${CMAKE_SOURCE_DIR}/src/engine/shaders")
set_tests_properties(WhazabiShaderReflectionTest PROPERTIES LABELS "engine;cpu" TIMEOUT 120)

if(SLANGC_EXECUTABLE AND NOT Python3_EXECUTABLE)
    find_package(Python3 QUIET COMPONENTS Interpreter)
endif()
if(SLANGC_EXECUTABLE AND Python3_EXECUTABLE)
    add_test(NAME WhazabiSlangShaderInterfaceTest
        COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/SlangShaderInterfaceTest.py"
            "${SLANGC_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/src/engine/shaders")
    set_tests_properties(WhazabiSlangShaderInterfaceTest PROPERTIES LABELS "engine;cpu" TIMEOUT 60)
endif()

# Manual benchmark: HdWolfiAnimationBenchmark SCENE [frames] [width] [height].
add_executable(HdWolfiAnimationBenchmark AnimationBenchmark.cpp)
target_compile_features(HdWolfiAnimationBenchmark PRIVATE cxx_std_20)
target_include_directories(HdWolfiAnimationBenchmark PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(HdWolfiAnimationBenchmark PRIVATE
    ${HD_WOLFI_HOST_VULKAN} hdWolfi hd hdx hdsi hgi usd usdGeom usdImaging)

add_executable(WhazabiEngineSkinningTest EngineSkinningTest.cpp)
target_include_directories(WhazabiEngineSkinningTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(WhazabiEngineSkinningTest PRIVATE whazabi_engine)
target_compile_definitions(WhazabiEngineSkinningTest PRIVATE
    ENGINE_TEST_SHADERS="${CMAKE_SOURCE_DIR}/src/engine/shaders")
add_test(NAME WhazabiEngineSkinningTest COMMAND WhazabiEngineSkinningTest)
set_tests_properties(WhazabiEngineSkinningTest PROPERTIES LABELS "engine;gpu" TIMEOUT 60)

add_executable(HdWolfiSkinningSceneIndexTest SkinningSceneIndexTest.cpp)
target_compile_features(HdWolfiSkinningSceneIndexTest PRIVATE cxx_std_20)
target_include_directories(HdWolfiSkinningSceneIndexTest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(HdWolfiSkinningSceneIndexTest PRIVATE
    HD_WOLFI_TEST_SKINNED_SCENE="${CMAKE_CURRENT_SOURCE_DIR}/resources/skinned-mesh.usda")
target_link_libraries(HdWolfiSkinningSceneIndexTest PRIVATE
    ${HD_WOLFI_HOST_VULKAN} hdWolfi whazabi_engine usdImaging hdsi hd usd Threads::Threads)
add_test(NAME HdWolfiSkinningSceneIndexTest COMMAND HdWolfiSkinningSceneIndexTest)
set_tests_properties(HdWolfiSkinningSceneIndexTest PROPERTIES LABELS "hydra;cpu" TIMEOUT 60)

# Hydra renderers cache compiled shaders in the user's cache directory by
# default (HdWolfiCacheDirectory); tests use one in the build tree.
get_property(_wolfi_tests DIRECTORY PROPERTY TESTS)
foreach(_wolfi_test IN LISTS _wolfi_tests)
  if(_wolfi_test MATCHES "^HdWolfi")
    set_property(TEST ${_wolfi_test} APPEND PROPERTY ENVIRONMENT
                 "HD_WOLFI_SHADER_CACHE=${CMAKE_CURRENT_BINARY_DIR}/hdwolfi-cache")
  endif()
endforeach()
