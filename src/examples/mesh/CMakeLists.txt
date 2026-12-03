cmake_minimum_required(VERSION 3.15)

project(MeshExample)
file(GLOB_RECURSE Mesh_sources CONFIGURE_DEPENDS main.cpp *.h)
file(GLOB_RECURSE MeshDirect_sources CONFIGURE_DEPENDS main_direct.cpp *.h)
file(GLOB_RECURSE MeshIndirect_sources CONFIGURE_DEPENDS main_indirect.cpp *.h)
file(GLOB_RECURSE MeshGPUCull_sources CONFIGURE_DEPENDS main_gpuCulling.cpp *.h)
file(GLOB_RECURSE Deferred_sources CONFIGURE_DEPENDS main_deferred.cpp *.h)

set(TARGET_NAMES "Mesh" "MeshDirect" "MeshIndirect" "MeshGPUCull" "Deferred")

foreach(target ${TARGET_NAMES})
        add_executable(${target} ${${target}_sources})

        target_compile_features(${target} PUBLIC cxx_std_20)
        set_target_properties(${target} PROPERTIES CMAKE_CXX_STANDARD 20)

        target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/../..)
        target_link_libraries(${target} PUBLIC whazabi_core whazabi_engine glfw)
        set_example_slang_runtime(${target})
endforeach()

add_library(whazabi_mesh_upload STATIC MeshUpload.cpp)
target_link_libraries(whazabi_mesh_upload PUBLIC whazabi_engine
    PRIVATE meshoptimizer::meshoptimizer)
foreach(target Mesh MeshDirect MeshIndirect MeshGPUCull)
        target_link_libraries(${target} PRIVATE whazabi_mesh_upload)
endforeach()

set(example_shader_dir "${CMAKE_CURRENT_SOURCE_DIR}/resources/shaders")
set(engine_shader_dir "${CMAKE_SOURCE_DIR}/src/engine/shaders")

stage_example_shaders(Mesh
    "${example_shader_dir}/bindful.slang" "${example_shader_dir}/common.slang")
stage_example_shaders(MeshDirect
    "${example_shader_dir}/direct.slang" "${example_shader_dir}/common.slang")
stage_example_shaders(MeshIndirect
    "${example_shader_dir}/indirect.slang" "${example_shader_dir}/common.slang")
stage_example_shaders(MeshGPUCull
    "${example_shader_dir}/indirect.slang" "${example_shader_dir}/common.slang"
    # The examples keep 28-byte draw records and one bin; the engine's
    # culling.slang reads 32-byte SurfaceDrawCommands.
    "${example_shader_dir}/culling.slang")

set(deferred_shader_dir "$<TARGET_FILE_DIR:Deferred>/resources/engine-shaders")
add_custom_target(DeferredShaderResources
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${deferred_shader_dir}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${engine_shader_dir}" "${deferred_shader_dir}"
    VERBATIM)
add_dependencies(Deferred DeferredShaderResources)
# MaterialX library for glTF materials (material/MaterialLibrary.h).
whazabi_material_library_target(DeferredMaterialXResources
    "$<TARGET_FILE_DIR:Deferred>/resources/materialx")
add_dependencies(Deferred DeferredMaterialXResources)

# All mesh example executables share their output directory in each configuration.
set(model_dir "$<TARGET_FILE_DIR:Mesh>/resources/models")
add_custom_target(MeshModelResources
    COMMAND ${CMAKE_COMMAND} -E make_directory "${model_dir}"
    VERBATIM)
file(GLOB model_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../resources/models/*")
foreach(model IN LISTS model_files)
    get_filename_component(filename "${model}" NAME)
    if(WIN32)
        set(stage_model copy_if_different)
    else()
        set(stage_model create_symlink)
    endif()
    add_custom_command(TARGET MeshModelResources POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E ${stage_model} "${model}" "${model_dir}/${filename}"
        VERBATIM)
endforeach()
if(WIN32)
    add_custom_command(TARGET MeshModelResources POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:slang::slang>" "$<TARGET_FILE:slang::slang-glslang>"
            "$<TARGET_FILE_DIR:Mesh>"
        VERBATIM)
endif()
foreach(target IN LISTS TARGET_NAMES)
    add_dependencies(${target} MeshModelResources)
endforeach()

install(TARGETS ${TARGET_NAMES} RUNTIME DESTINATION bin)
install(CODE [[
    file(REMOVE_RECURSE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders")
]])
install(DIRECTORY "${engine_shader_dir}/" DESTINATION bin/resources/engine-shaders
    FILES_MATCHING PATTERN "*.slang")
