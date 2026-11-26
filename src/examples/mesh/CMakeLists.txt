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
endforeach()

# Copy the resources directory but exclude models subfolder
file(COPY resources DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")

# Create the models directory if it doesn't exist
add_custom_command(
    TARGET Mesh PRE_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory
            ${CMAKE_CURRENT_BINARY_DIR}/resources/models
    COMMENT "Creating models directory"
)

# Find all model files in the source directory
file(GLOB MODEL_FILES ${CMAKE_CURRENT_SOURCE_DIR}/../resources/models/*)

# Create individual symlinks for each model file (or copy on Windows)
foreach(MODEL_FILE ${MODEL_FILES})
    get_filename_component(FILE_NAME ${MODEL_FILE} NAME)
    if(WIN32)
        # Copy files on Windows to avoid permission issues
        add_custom_command(
            TARGET Mesh POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                    ${MODEL_FILE}
                    ${CMAKE_CURRENT_BINARY_DIR}/resources/models/${FILE_NAME}
            COMMENT "Copying ${FILE_NAME}"
        )
    else()
        # Use symlinks on Unix-like systems
        add_custom_command(
            TARGET Mesh POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E create_symlink
                    ${MODEL_FILE}
                    ${CMAKE_CURRENT_BINARY_DIR}/resources/models/${FILE_NAME}
            COMMENT "Creating symlink for ${FILE_NAME}"
        )
    endif()
endforeach()

# Set installation rules for deployment
install(TARGETS ${TARGET_NAMES}
        RUNTIME DESTINATION bin)
        
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources
        DESTINATION bin)

add_custom_target(DeferredShaderResources
    COMMAND ${CMAKE_COMMAND} -E rm -rf "$<TARGET_FILE_DIR:Deferred>/resources/engine-shaders"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/src/engine/shaders"
        "$<TARGET_FILE_DIR:Deferred>/resources/engine-shaders")
install(CODE [[
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/shaders/gpuCulling.comp")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/culling.comp")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/cullingCompact.slang")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/frame.glsl")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/fullscreen.vert")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/geometry.frag")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/geometry.vert")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/lighting.frag")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/lines.frag")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/lines.vert")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/shadow.frag")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/shadow.vert")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/ssao.comp")
    file(REMOVE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/bin/resources/engine-shaders/surface.glsl")
]])
install(DIRECTORY "${CMAKE_SOURCE_DIR}/src/engine/shaders/" DESTINATION bin/resources/engine-shaders)

add_dependencies(Deferred DeferredShaderResources)
add_dependencies(MeshGPUCull DeferredShaderResources)
