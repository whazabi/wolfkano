cmake_minimum_required(VERSION 3.15)

project(MeshExample)
file(GLOB_RECURSE Mesh_sources CONFIGURE_DEPENDS main.cpp *.h)
file(GLOB_RECURSE MeshDirect_sources CONFIGURE_DEPENDS main_direct.cpp *.h)

set(TARGET_NAMES "Mesh""MeshDirect")

foreach(target ${TARGET_NAMES})
        add_executable(${target} ${${target}_sources})

        target_compile_features(${target} PUBLIC cxx_std_20)
        set_target_properties(${target} PROPERTIES CMAKE_CXX_STANDARD 20)

        target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/../..)
        target_link_libraries(${target} PUBLIC whazabi_core whazabi_engine glfw imgui ${RequiredVulkanSDKLIBS} )
endforeach()
file(COPY resources DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")

# Set installation rules for deployment
install(TARGETS ${TARGET_NAMES}
        RUNTIME DESTINATION bin)
        
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources
        DESTINATION bin)