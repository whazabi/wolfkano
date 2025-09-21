cmake_minimum_required(VERSION 3.15)

project(TriangleExample)
file(GLOB_RECURSE sources CONFIGURE_DEPENDS *.cpp *.h)

set(TARGET_NAME "Triangle")

add_executable(${TARGET_NAME} ${sources})

target_compile_features(${TARGET_NAME} PUBLIC cxx_std_20)
set_target_properties(${TARGET_NAME} PROPERTIES CMAKE_CXX_STANDARD 20)

target_include_directories(${TARGET_NAME} PRIVATE ${PROJECT_SOURCE_DIR}/../..)
target_link_libraries(${TARGET_NAME} PUBLIC whazabi_core glfw imgui ${RequiredVulkanSDKLIBS} )
file(COPY resources DESTINATION "${CMAKE_CURRENT_BINARY_DIR}")

message("Resources copied to ${CMAKE_CURRENT_BINARY_DIR}")

# Set installation rules for deployment
install(TARGETS ${TARGET_NAME}
        RUNTIME DESTINATION bin)
        
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/resources
        DESTINATION bin)