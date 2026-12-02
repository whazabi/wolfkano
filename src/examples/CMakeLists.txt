function(stage_example_shaders target)
    set(destination "resources/shaders/${target}")
    set(build_destination "$<TARGET_FILE_DIR:${target}>/${destination}")
    add_custom_target(${target}ShaderResources
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${build_destination}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${build_destination}"
        COMMAND ${CMAKE_COMMAND} -E copy ${ARGN} "${build_destination}"
        VERBATIM)
    add_dependencies(${target} ${target}ShaderResources)
    install(FILES ${ARGN} DESTINATION "bin/${destination}")
endfunction()

function(set_example_slang_runtime target)
    if(UNIX AND NOT APPLE)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
    elseif(APPLE)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "@loader_path/../lib")
    endif()
endfunction()

# The old build rules copied shaders directly into these directories.
foreach(example mesh triangle)
    file(GLOB legacy_shaders LIST_DIRECTORIES FALSE
        "${CMAKE_CURRENT_BINARY_DIR}/${example}/resources/shaders/*")
    if(legacy_shaders)
        file(REMOVE ${legacy_shaders})
    endif()
endforeach()

install(CODE [[
    file(REMOVE_RECURSE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/shaders")
]])
install(IMPORTED_RUNTIME_ARTIFACTS slang::slang slang::slang-glslang
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin)

add_subdirectory(mesh)
add_subdirectory(triangle)
