# MaterialX code generation for the engine. Kept apart from whazabi_engine so
# only consumers of MaterialX materials link MaterialX, and so it never links
# USD: Hydra converts its networks to MaterialX documents before handing them
# over.
add_library(whazabi_material STATIC
    MaterialGenerator.cpp
    MaterialGenerator.h
    MaterialLibrary.cpp
    MaterialLibrary.h
    WolfiShaderGenerator.cpp
    WolfiShaderGenerator.h
)
target_include_directories(whazabi_material PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../../)
target_compile_features(whazabi_material PUBLIC cxx_std_20)
target_link_libraries(whazabi_material PUBLIC
    MaterialXCore
    MaterialXFormat
    MaterialXGenShader
    MaterialXGenSlang
)
set_target_properties(whazabi_material PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Library root layout shared by the build tree, tests and the plugin bundle:
#   <root>/libraries  MaterialX standard library (from the MaterialX package)
#   <root>/wolfi      Wolfi's definitions (src/engine/material/mtlx)
# whazabi_material_library_target(<name> <root>) adds a target that copies
# both into <root>, like hdWolfiShaderResources does for engine shaders.
set(WHAZABI_MATERIALX_STDLIB_DIR "${MATERIALX_STDLIB_DIR}" CACHE INTERNAL "")
set(WHAZABI_MATERIAL_WOLFI_DIR "${CMAKE_CURRENT_LIST_DIR}/mtlx" CACHE INTERNAL "")
function(whazabi_material_library_target name root)
    add_custom_target(${name}
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${root}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${WHAZABI_MATERIALX_STDLIB_DIR}" "${root}/libraries"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${WHAZABI_MATERIAL_WOLFI_DIR}" "${root}/wolfi"
        VERBATIM)
endfunction()
