cmake_minimum_required(VERSION 3.15)

project(DeferredExample)

add_executable(Deferred main_deferred.cpp)
target_compile_features(Deferred PUBLIC cxx_std_20)
target_include_directories(Deferred PRIVATE ${PROJECT_SOURCE_DIR}/..)
target_link_libraries(Deferred PUBLIC whazabi_core whazabi_engine glfw)
if(UNIX AND NOT APPLE)
    set_target_properties(Deferred PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
elseif(APPLE)
    set_target_properties(Deferred PROPERTIES INSTALL_RPATH "@loader_path/../lib")
endif()

# The engine's shaders, compiled at runtime.
set(engine_shader_dir "${CMAKE_SOURCE_DIR}/src/engine/shaders")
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

# Models: symlinked into the build tree (copied on Windows).
set(model_dir "$<TARGET_FILE_DIR:Deferred>/resources/models")
add_custom_target(DeferredModelResources
    COMMAND ${CMAKE_COMMAND} -E make_directory "${model_dir}"
    VERBATIM)
file(GLOB model_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/resources/models/*")
foreach(model IN LISTS model_files)
    get_filename_component(filename "${model}" NAME)
    if(WIN32)
        set(stage_model copy_if_different)
    else()
        set(stage_model create_symlink)
    endif()
    add_custom_command(TARGET DeferredModelResources POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E ${stage_model} "${model}" "${model_dir}/${filename}"
        VERBATIM)
endforeach()
if(WIN32)
    add_custom_command(TARGET DeferredModelResources POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:slang::slang>" "$<TARGET_FILE:slang::slang-glslang>"
            "$<TARGET_FILE_DIR:Deferred>"
        VERBATIM)
endif()
add_dependencies(Deferred DeferredModelResources)

install(TARGETS Deferred RUNTIME DESTINATION bin)
install(IMPORTED_RUNTIME_ARTIFACTS slang::slang slang::slang-glslang
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin)
install(CODE [[
    file(REMOVE_RECURSE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders")
]])
install(DIRECTORY "${engine_shader_dir}/" DESTINATION bin/resources/engine-shaders
    FILES_MATCHING PATTERN "*.slang")
